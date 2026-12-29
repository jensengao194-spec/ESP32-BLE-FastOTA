package org.fastota.client;

import android.annotation.SuppressLint;
import android.bluetooth.*;
import android.content.Context;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;

import java.util.Arrays;
import java.util.UUID;

import static org.fastota.client.Protocol.*;

/** One active GATT at a time, serialized on the main looper. A closed instance is never reused. */
@SuppressLint("MissingPermission")
@SuppressWarnings("deprecation")
final class BleSession extends BluetoothGattCallback {
    interface Listener {
        void changed();
        default void linkPrepared() {}
        void stopped(int message, int code);
    }
    enum Phase { CONNECTING, AVAILABLE, HANDOFF, SUBMITTING, AUTHORIZING, PREPARING, SENDING, CHECKING, SELECTED, CANCELING, RESETTING }
    private enum Op { NONE, CONNECT, DISCOVER, MTU, SUBSCRIBE, SNAPSHOT, SWITCH, READ, FIRST, SECOND, DATA, POLL, COMMIT, CANCEL, RESET }
    static UUID uuid(int n) {
        return Protocol.serviceId(n);
    }
    static final UUID CCC=UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");
    private static final int[] READS={4,11,5,6,9,10,14,15};
    private final Listener listener;
    // Keep all GATT callbacks serialized with lifecycle events on the main
    // looper. Async messages can pass a pending UI traversal barrier.
    private final Handler handler=Build.VERSION.SDK_INT>=28
            ?Handler.createAsync(Looper.getMainLooper()):new Handler(Looper.getMainLooper());
    private BluetoothGatt gatt;
    private BluetoothGattService service;
    private BluetoothGattCharacteristic control,data,status;
    private int index, writeType, retries;
    private final Runnable retry=()->safely(this::attach);
    private Op op=Op.NONE;
    private long opSince,deadline,lastProgress,lastPoll,lastRender;
    private Context context;
    private BluetoothDevice peer;
    private BulkInfo original;
    private RadioHistory history;
    private String radioKey;
    private int appliedMap=255;
    private boolean learn;
    private BulkHandoff handoff;
    private Plan pendingPlan;
    private Image pendingImage;
    private boolean request2M,disconnecting,inbound,preparingLink,preparedLink,attempted;
    private boolean secondNeeded,headerDone,paired,shortPair;
    private byte[] tail;
    Phase phase=Phase.CONNECTING;
    String product;
    boolean fast,zlib,compact,xz,preErase;
    int mtu=23,txPhy,rxPhy,interval,dle;
    long capacity,started,ended;
    int slot;
    byte[] base;
    Window flow;

    BleSession(Listener listener) { this.listener=listener; }
    private static long now() { return SystemClock.elapsedRealtime(); }
    private void pending(Op operation) { op=operation; opSince=now(); }
    private static void check(boolean accepted) {
        if (!accepted) throw new IllegalStateException("GATT rejected");
    }
    private void safely(Runnable action) {
        try { action.run(); }
        catch (Invalid e) { stop(R.string.bad_status,0); }
        catch (SecurityException e) { stop(R.string.permission,0); }
        catch (RuntimeException e) { stop(R.string.gatt_error,0); }
    }
    void connect(Context context, BluetoothDevice device, boolean phy2) {
        safely(()->{
            this.context=context.getApplicationContext();
            peer=device;
            request2M=phy2;
            attach();
        });
    }
    private void attach() {
        pending(Op.CONNECT);
        gatt=peer.connectGatt(context,inbound,this,BluetoothDevice.TRANSPORT_LE,
                BluetoothDevice.PHY_LE_1M_MASK | (request2M?BluetoothDevice.PHY_LE_2M_MASK:0),handler);
        check(gatt!=null);
        handler.postDelayed(tick,250);
    }
    void close() {
        preparingLink=false; preparedLink=false;
        handler.removeCallbacks(retry);
        handler.removeCallbacks(tick);
        if (handoff!=null) handoff.close();
        handoff=null;
        pendingImage=null;
        pendingPlan=null;
        BluetoothGatt old=gatt;
        gatt=null;
        if (old!=null) {
            try { old.disconnect(); } catch (RuntimeException ignored) {}
            try { old.close(); } catch (RuntimeException ignored) {}
        }
    }
    private void stop(int message,int code) {
        if (message!=R.string.reset_sent && (phase==Phase.SELECTED || phase==Phase.RESETTING)) message=R.string.after_ready;
        close();
        listener.stopped(message,code);
    }
    private final Runnable tick=new Runnable() {
        @Override public void run() {
            if (gatt==null) return;
            long t=now();
            if ((op!=Op.NONE && t-opSince>(op==Op.CONNECT?20000:10000)) ||
                    (waiting() && t>=deadline) || (phase==Phase.SENDING && t-lastProgress>=20000)) {
                stop(R.string.timeout,0);
                return;
            }
            safely(BleSession.this::pump);
            if (gatt!=null) handler.postDelayed(this,paired && phase==Phase.SENDING?100:250);
        }
    };
    private boolean waiting() {
        return phase==Phase.SUBMITTING || phase==Phase.AUTHORIZING || phase==Phase.PREPARING || phase==Phase.CHECKING;
    }
    @Override public void onConnectionStateChange(BluetoothGatt g,int result,int state) {
        if (g!=gatt) return;
        if (disconnecting && state==BluetoothProfile.STATE_DISCONNECTED) {
            safely(()->{
                disconnecting=false;
                handler.removeCallbacks(tick);
                gatt=null;
                g.close();
                handoff.disconnected();
            });
        } else if (result!=0 || state==BluetoothProfile.STATE_DISCONNECTED) {
            int delay=initialRetryMs(result,retries,state==BluetoothProfile.STATE_DISCONNECTED &&
                    phase==Phase.CONNECTING && op==Op.CONNECT && flow==null && !inbound && handoff==null);
            if (delay==0) { stop(R.string.disconnected,result); return; }
            handler.removeCallbacks(tick);
            gatt=null;
            op=Op.NONE;
            safely(()->{
                g.close();
                retries++;
                check(handler.postDelayed(retry,delay));
            });
        } else if (state==BluetoothProfile.STATE_CONNECTED && op==Op.CONNECT) safely(()->{
            if (!inbound) g.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_HIGH);
            if (request2M) try {
                g.setPreferredPhy(BluetoothDevice.PHY_LE_2M_MASK,BluetoothDevice.PHY_LE_2M_MASK,
                        BluetoothDevice.PHY_OPTION_NO_PREFERRED);
            } catch (UnsupportedOperationException ignored) { /* 1M remains usable. */ }
            pending(Op.DISCOVER);
            check(g.discoverServices());
        });
    }
    @Override public void onServicesDiscovered(BluetoothGatt g,int result) {
        if (g!=gatt || op!=Op.DISCOVER) return;
        safely(()->{
            check(result==0);
            service=g.getService(uuid(1));
            check(service!=null);
            control=service.getCharacteristic(uuid(2));
            data=service.getCharacteristic(uuid(3));
            status=service.getCharacteristic(uuid(4));
            check(control!=null && data!=null && status!=null && service.getCharacteristic(uuid(11))!=null);
            writeType=(data.getProperties()&BluetoothGattCharacteristic.PROPERTY_WRITE_NO_RESPONSE)!=0
                    ? BluetoothGattCharacteristic.WRITE_TYPE_NO_RESPONSE : BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT;
            pending(Op.MTU);
            if ((inbound && mtu>23) || !g.requestMtu(hasBulk()?498:247)) subscribe();
        });
    }
    @Override public void onMtuChanged(BluetoothGatt g,int value,int result) {
        if (g!=gatt) return;
        if (result==0 && value>=23) mtu=value;
        if (op==Op.MTU) safely(this::subscribe);
    }
    private void subscribe() {
        check(gatt.setCharacteristicNotification(status,true));
        BluetoothGattDescriptor d=status.getDescriptor(CCC);
        check(d!=null);
        pending(Op.SUBSCRIBE);
        byte[] enable=BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE;
        if (Build.VERSION.SDK_INT>=33) check(gatt.writeDescriptor(d,enable)==BluetoothStatusCodes.SUCCESS);
        else check(d.setValue(enable) && gatt.writeDescriptor(d));
    }
    @Override public void onDescriptorWrite(BluetoothGatt g,BluetoothGattDescriptor d,int result) {
        if (g!=gatt || op!=Op.SUBSCRIBE || !CCC.equals(d.getUuid())) return;
        if (result!=0) stop(R.string.gatt_error,result);
        else safely(()->{
            // A single read on both links avoids a train of round trips.
            if (hasBulk() && mtu>=100) {
                pending(Op.SNAPSHOT);
                if (g.readCharacteristic(service.getCharacteristic(uuid(17)))) return;
            }
            check(!inbound);
            readNext();
        });
    }
    private boolean hasBulk() {
        for (int id:new int[]{5,6,9,10,12,14,15,17})
            if (service.getCharacteristic(uuid(id))==null) return false;
        return true;
    }
    private void snapshot(byte[] bytes) {
        if (inbound && history!=null) {
            appliedMap=RadioHistory.applied(bytes);
            bytes=Arrays.copyOf(bytes,bytes.length-1);
        }
        BulkInfo info=new BulkInfo(bytes);
        if (info.status.state!=IDLE && info.status.state!=ERROR) { stop(R.string.busy,0); return; }
        if (inbound) require(original.sameTarget(info),Fault.STATUS);
        else {
            original=info;
            shortPair=service.getCharacteristic(uuid(19))!=null && service.getCharacteristic(uuid(20))!=null;
        }
        fast=zlib=compact=xz=preErase=true;
        interval=info.interval; txPhy=info.tx; rxPhy=info.rx; dle=info.dle;
        product=info.product; base=info.base;
        capacity=info.status.capacity; slot=info.status.slot;
        op=Op.NONE;
        if (inbound) {
            preparingLink=false;
            preparedLink=true;
            if (pendingPlan!=null) submit();
            else listener.linkPrepared();
        } else {
            phase=Phase.AVAILABLE;
            listener.changed();
        }
    }
    private void readNext() {
        while (index<READS.length) {
            BluetoothGattCharacteristic c=service.getCharacteristic(uuid(READS[index]));
            if (c!=null) {
                pending(Op.READ);
                if (gatt.readCharacteristic(c)) return;
            }
            check(index>=2);
            index++;
        }
        op=Op.NONE;
        phase=Phase.AVAILABLE;
        listener.changed();
    }
    @Override public void onCharacteristicRead(BluetoothGatt g,BluetoothGattCharacteristic c,int result) {
        onCharacteristicRead(g,c,c.getValue(),result);
    }
    @Override public void onCharacteristicRead(BluetoothGatt g,BluetoothGattCharacteristic c,byte[] value,int result) {
        if (g!=gatt) return;
        safely(()->{
            if (op==Op.SNAPSHOT && c.getUuid().equals(uuid(17))) {
                if (result==0) snapshot(value);
                else { check(!inbound); readNext(); }
            } else if (op==Op.POLL && c.getUuid().equals(uuid(4))) {
                op=Op.NONE;
                check(result==0);
                observe(new Status(value));
                if (gatt!=null) pump();
            } else if (op==Op.READ && c.getUuid().equals(uuid(READS[index]))) {
                if (result==0 && value!=null) {
                    switch (READS[index]) {
                        case 4 -> {
                            Status s=new Status(value);
                            if (s.state!=IDLE && s.state!=ERROR) { stop(R.string.busy,0); return; }
                            capacity=s.capacity; slot=s.slot;
                        }
                        case 11 -> {
                            product=ascii(value,0,value.length);
                            require(value.length<=31 && product.matches("[ -~]+"),Fault.PRODUCT);
                        }
                        case 5 -> zlib=ascii(value,0,value.length).equals("ZL01");
                        case 6 -> {
                            if (value.length==36 && ascii(value,0,4).equals("DP01"))
                                base=Arrays.copyOfRange(value,4,36);
                        }
                        case 9 -> {
                            fast=value.length==10 && ascii(value,0,4).equals("FT01");
                            if (fast) {
                                interval=u16(value,4); txPhy=value[6]&255; rxPhy=value[7]&255; dle=u16(value,8);
                            }
                        }
                        case 10 -> compact=ascii(value,0,value.length).equals("DP02");
                        case 15 -> preErase=ascii(value,0,value.length).equals("PE01");
                        case 14 -> xz=ascii(value,0,value.length).equals("XZ01");
                    }
                } else check(index>=2);
                index++;
                readNext();
            }
        });
    }
    @Override public void onCharacteristicChanged(BluetoothGatt g,BluetoothGattCharacteristic c,byte[] value) {
        if (g==gatt && c.getUuid().equals(uuid(4)) && flow!=null && phase!=Phase.HANDOFF)
            safely(()->{ observe(new Status(value)); if (gatt!=null) pump(); });
    }
    @Override public void onCharacteristicChanged(BluetoothGatt g,BluetoothGattCharacteristic c) {
        onCharacteristicChanged(g,c,c.getValue());
    }
    boolean canReverse(Plan plan) {
        return original!=null && original.ready() && request2M && plan.mode==XZ01;
    }
    boolean reverseLinked() { return preparedLink; }
    boolean warming() { return preparingLink || preparedLink; }
    // Only move the peer-checked handoff earlier. No image bytes,
    // BEGIN, flash preparation or user approval are implied by this step.
    void preflight() {
        if (phase!=Phase.AVAILABLE || op!=Op.NONE || flow!=null || attempted ||
                original==null || !original.ready() || !request2M) return;
        safely(this::switchLink);
    }
    void start(Plan plan,Image image,boolean reverse) {
        if (phase!=Phase.AVAILABLE) return;
        safely(()->{
            flow=new Window(plan.wire,fast);
            pendingPlan=plan;
            pendingImage=image;
            if (preparingLink) {
                phase=Phase.HANDOFF;
                listener.changed();
                return; // The pending image is submitted by snapshot().
            }
            if (preparedLink || attempted || !reverse || !canReverse(plan)) { submit(); return; }
            phase=Phase.HANDOFF;
            listener.changed();
            switchLink();
        });
    }
    private void switchLink() {
        attempted=true;
        if (service.getCharacteristic(uuid(18))!=null) {
            // Use a local per-board key. No raw Bluetooth address or firmware is stored.
            radioKey=UUID.nameUUIDFromBytes((peer.getAddress()+"/"+product)
                    .getBytes(java.nio.charset.StandardCharsets.UTF_8)).toString();
            String saved=null;
            try { saved=context.getSharedPreferences("rf01",Context.MODE_PRIVATE).getString(radioKey,null); }
            catch (RuntimeException ignored) { /* Optional history. */ }
            history=new RadioHistory(saved,System.currentTimeMillis());
        }
        preparingLink=true;
        handoff=new BulkHandoff(handler,peer,new BulkHandoff.Listener() {
            @Override public void advertised(byte[] request) {
                safely(()->{
                    boolean warm=service.getCharacteristic(uuid(19))!=null && (pendingPlan==null ||
                            (pendingPlan.mode==XZ01 && pendingPlan.wire.length>=512*1024));
                    write(Op.SWITCH,history==null?request:history.request(request,warm));
                });
            }
            @Override public void attached(int value) {
                safely(()->{
                    check(gatt==null);
                    inbound=true;
                    mtu=value;
                    attach();
                });
            }
            @Override public void unavailable(boolean requested) {
                // Never repeat an uncertain switch or a firmware write.
                if (requested || gatt==null) {
                    stop(phase==Phase.HANDOFF?R.string.handoff_error:R.string.disconnected,0);
                    return;
                }
                handoff=null;
                preparingLink=false;
                if (pendingPlan!=null) safely(BleSession.this::submit);
                else listener.linkPrepared();
            }
        });
        handoff.start(context);
    }
    private void submit() {
        require(pendingImage.product.equals(product) && pendingImage.raw.length<=capacity,Fault.PRODUCT);
        learn=preparedLink && history!=null && appliedMap<4 && pendingPlan.mode==XZ01 &&
                txPhy==2 && rxPhy==2 && dle==251 && mtu>=498;
        tail=finishHeader(pendingImage,pendingPlan.mode,preErase,mtu);
        phase=Phase.SUBMITTING;
        deadline=now()+150000;
        lastPoll=now();
        byte[] start=Protocol.start(pendingPlan,pendingImage.hash,fast);
        paired=preparedLink && service.getCharacteristic(uuid(19))!=null &&
                (canPair(fast,pendingPlan.mode,pendingPlan.wire.length,mtu,tail.length) ||
                 canPairShort(shortPair && service.getCharacteristic(uuid(20))!=null,
                              fast,pendingPlan.mode,pendingPlan.wire.length,mtu,tail.length));
        if (paired) write(Op.SECOND,pairedHeader(start,tail));
        else write(Op.FIRST,start);
        pendingImage=null;
        pendingPlan=null;
        listener.changed();
    }
    void cancel() {
        if (!cancelable()) return;
        if (phase==Phase.HANDOFF) { stop(R.string.before_start,0); return; }
        phase=Phase.CANCELING;
        listener.changed();
        safely(this::pump);
    }
    boolean cancelable() {
        return phase==Phase.HANDOFF || phase==Phase.SUBMITTING || phase==Phase.AUTHORIZING || phase==Phase.PREPARING || phase==Phase.SENDING;
    }
    void reboot() {
        if (phase!=Phase.SELECTED) return;
        phase=Phase.RESETTING;
        listener.changed();
        safely(this::pump);
    }
    private void write(Op operation,byte[] bytes) {
        BluetoothGattCharacteristic c=operation==Op.DATA?data:control;
        int type=operation==Op.DATA?writeType:BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT;
        pending(operation);
        if (Build.VERSION.SDK_INT>=33) check(gatt.writeCharacteristic(c,bytes,type)==BluetoothStatusCodes.SUCCESS);
        else {
            c.setWriteType(type);
            check(c.setValue(bytes) && gatt.writeCharacteristic(c));
        }
        if (operation==Op.DATA) flow.accepted(bytes.length);
    }
    @Override public void onCharacteristicWrite(BluetoothGatt g,BluetoothGattCharacteristic c,int result) {
        if (g!=gatt) return;
        if (result!=0) { stop(R.string.gatt_error,result); return; }
        safely(()->{
            check(c.getUuid().equals(uuid(op==Op.DATA?3:2)));
            switch (op) {
                case SWITCH -> {
                    handoff.acknowledged();
                    disconnecting=true;
                    g.disconnect();
                }
                case FIRST -> secondNeeded=true;
                case SECOND -> headerDone=true;
                case CANCEL -> { stop(R.string.canceled,0); return; }
                case RESET -> { stop(R.string.reset_sent,0); return; }
                case COMMIT, DATA -> { /* Local completion only. ACK comes from Status. */ }
                default -> throw new IllegalStateException();
            }
            op=Op.NONE;
            pump();
        });
    }
    private void observe(Status s) {
        if (phase==Phase.SELECTED || phase==Phase.RESETTING || phase==Phase.CANCELING) return;
        if (s.state==ERROR || s.error!=0) { stop(R.string.board_error,s.error); return; }
        require(s.capacity==capacity && s.slot==slot,Fault.STATUS);
        if (s.state==CONFIRM && phase==Phase.SUBMITTING) {
            require(headerDone || op==Op.SECOND,Fault.STATUS);
            phase=Phase.AUTHORIZING;
            listener.changed();
        }
        if (s.state==PREPARE && (phase==Phase.SUBMITTING || phase==Phase.AUTHORIZING)) {
            phase=Phase.PREPARING;
            listener.changed();
        }
        if (s.state==RECEIVE && phase!=Phase.CHECKING) {
            require(headerDone || op==Op.SECOND,Fault.STATUS);
            boolean first=phase!=Phase.SENDING;
            int previous=flow.ack;
            flow.update(s,mtu);
            if (first) {
                phase=Phase.SENDING;
                started=now();
            }
            if (first || previous!=flow.ack) lastProgress=now();
            if (first || now()-lastRender>=150) {
                lastRender=now();
                listener.changed();
            }
        }
        // The queue callback is not a wire-speed measurement. Time the
        // final durable acknowledgement even if COMMIT was sent earlier.
        if (paired && phase==Phase.CHECKING && ended==0 && flow.acknowledgeFinish(s)) {
            ended=now();
            // If only READY made it through, the sample includes validation.
            if (s.state==READY) learn=false;
            listener.changed();
        }
        if (s.state==READY) {
            require(phase==Phase.CHECKING && committedReady(s,flow.wire.length),Fault.STATUS);
            phase=Phase.SELECTED;
            if (learn) {
                String sample=history.record(appliedMap,flow.wire.length,ended-started,System.currentTimeMillis());
                if (sample!=null) try {
                    context.getSharedPreferences("rf01",Context.MODE_PRIVATE).edit().putString(radioKey,sample).apply();
                } catch (RuntimeException ignored) { /* READY is already final. */ }
            }
            listener.changed();
        }
    }
    // Even WRITE_TYPE_NO_RESPONSE has local Android completion/backpressure.
    // Never retry an uncertain write, and never overlap a poll with another operation.
    private void pump() {
        if (gatt==null || op!=Op.NONE || flow==null) return;
        if (phase==Phase.CANCELING) { write(Op.CANCEL,new byte[]{4}); return; }
        if (phase==Phase.RESETTING) { write(Op.RESET,new byte[]{5}); return; }
        if (phase==Phase.SELECTED) return;
        if (secondNeeded) {
            secondNeeded=false;
            write(Op.SECOND,tail);
            return;
        }
        if (!headerDone) return;
        if (phase==Phase.SENDING && flow.canCommit(paired)) {
            if (flow.ack==flow.wire.length) ended=now();
            phase=Phase.CHECKING;
            deadline=now()+30000;
            write(Op.COMMIT,new byte[]{3});
            listener.changed();
            return;
        }
        long t=now();
        boolean stuck=phase==Phase.SENDING && paired && flow.creditStalled(t-lastProgress,t-lastPoll);
        if (stuck || (t-lastPoll>=850 && (waiting() || t-lastProgress>=850))) {
            lastPoll=t;
            pending(Op.POLL);
            check(gatt.readCharacteristic(status));
            return;
        }
        if (phase==Phase.SENDING) {
            byte[] packet=flow.next();
            if (packet!=null) write(Op.DATA,packet);
        }
    }
}
