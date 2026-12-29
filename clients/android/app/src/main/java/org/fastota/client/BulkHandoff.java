package org.fastota.client;

import android.annotation.SuppressLint;
import android.bluetooth.*;
import android.bluetooth.le.*;
import android.content.Context;
import android.os.Handler;
import android.os.ParcelUuid;

import java.util.Arrays;
import java.util.UUID;

/** Temporary rendezvous server. No image bytes or approvals go through this service. */
@SuppressLint("MissingPermission")
final class BulkHandoff {
    interface Listener {
        void advertised(byte[] request);
        void attached(int mtu);
        void unavailable(boolean requested);
    }
    private final UUID token=UUID.randomUUID();
    private final Protocol.Handoff state=new Protocol.Handoff();
    private final BluetoothDevice peer;
    private final Handler handler;
    private final Listener listener;
    private BluetoothLeAdvertiser advertiser;
    private BluetoothGattServer server;
    private BluetoothGattDescriptor cccd;
    private boolean closed,connected,subscribed;
    private int mtu=23;
    private final Runnable timeout=this::fail;

    BulkHandoff(Handler handler,BluetoothDevice peer,Listener listener) {
        this.handler=handler;
        this.peer=peer;
        this.listener=listener;
    }
    void start(Context context) {
        try {
            BluetoothManager manager=context.getSystemService(BluetoothManager.class);
            advertiser=manager.getAdapter().getBluetoothLeAdvertiser();
            if (advertiser==null) { fail(); return; }
            server=manager.openGattServer(context,callbacks);
            BluetoothGattService service=new BluetoothGattService(token,BluetoothGattService.SERVICE_TYPE_PRIMARY);
            BluetoothGattCharacteristic wake=new BluetoothGattCharacteristic(BleSession.uuid(13),
                    BluetoothGattCharacteristic.PROPERTY_NOTIFY,0);
            cccd=new BluetoothGattDescriptor(BleSession.CCC,BluetoothGattDescriptor.PERMISSION_WRITE);
            if (server==null || !wake.addDescriptor(cccd) || !service.addCharacteristic(wake) ||
                    !server.addService(service)) { fail(); return; }
            handler.postDelayed(timeout,15000);
        } catch (RuntimeException e) { fail(); }
    }
    private void post(Runnable task) {
        handler.post(()->{
            if (closed) return;
            try { task.run(); } catch (RuntimeException e) { fail(); }
        });
    }
    private void fail() {
        if (closed) return;
        close();
        listener.unavailable(state.requested());
    }
    void close() {
        if (closed) return;
        closed=true;
        handler.removeCallbacks(timeout);
        if (advertiser!=null) try { advertiser.stopAdvertising(advertising); } catch (RuntimeException ignored) {}
        if (server!=null) try { server.close(); } catch (RuntimeException ignored) {}
    }
    void acknowledged() { state.confirm(); }
    void disconnected() {
        state.closed();
        tryAttach();
    }
    private void tryAttach() {
        if (state.attach()) {
            handler.removeCallbacks(timeout);
            listener.attached(mtu);
        }
    }
    private final AdvertiseCallback advertising=new AdvertiseCallback() {
        @Override public void onStartFailure(int code) { post(BulkHandoff.this::fail); }
        @Override public void onStartSuccess(AdvertiseSettings settings) {
            post(()->listener.advertised(state.request(token)));
        }
    };
    private final BluetoothGattServerCallback callbacks=new BluetoothGattServerCallback() {
        @Override public void onServiceAdded(int status,BluetoothGattService service) {
            post(()->{
                if (status!=BluetoothGatt.GATT_SUCCESS || !token.equals(service.getUuid())) { fail(); return; }
                advertiser.startAdvertising(new AdvertiseSettings.Builder().setConnectable(true)
                        .setTimeout(15000).setAdvertiseMode(AdvertiseSettings.ADVERTISE_MODE_LOW_LATENCY).build(),
                        new AdvertiseData.Builder().addServiceUuid(new ParcelUuid(token)).build(),advertising);
            });
        }
        @Override public void onConnectionStateChange(BluetoothDevice device,int status,int next) {
            post(()->{
                if (!peer.equals(device) || !state.expectingPeer()) return;
                if (status!=0 || next==BluetoothProfile.STATE_DISCONNECTED) {
                    connected=false;
                    mtu=23;
                    if (subscribed) fail();
                } else if (next==BluetoothProfile.STATE_CONNECTED) connected=true;
            });
        }
        @Override public void onMtuChanged(BluetoothDevice device,int value) {
            post(()->{ if (peer.equals(device) && value>=23 && value<=517) mtu=value; });
        }
        @Override public void onDescriptorWriteRequest(BluetoothDevice device,int id,BluetoothGattDescriptor desc,
                boolean prepared,boolean response,int offset,byte[] data) {
            post(()->{
                boolean selected=peer.equals(device);
                boolean valid=connected && desc==cccd && response && !prepared && offset==0 &&
                        Arrays.equals(data,BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE);
                boolean accept=state.subscribe(selected,valid);
                boolean ok=response && server.sendResponse(device,id,accept?
                        BluetoothGatt.GATT_SUCCESS:BluetoothGatt.GATT_WRITE_NOT_PERMITTED,0,null);
                if (!accept || !ok) {
                    if (selected && state.expectingPeer()) fail();
                    return;
                }
                subscribed=true;
                advertiser.stopAdvertising(advertising);
                tryAttach();
            });
        }
    };
}
