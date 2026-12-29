package org.fastota.client;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.bluetooth.*;
import android.bluetooth.le.*;
import android.content.*;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.database.Cursor;
import android.graphics.Typeface;
import android.graphics.drawable.*;
import android.net.Uri;
import android.os.*;
import android.provider.OpenableColumns;
import android.provider.Settings;
import android.view.*;
import android.widget.*;

import java.io.*;
import java.util.*;
import java.util.concurrent.*;

import static org.fastota.client.BleSession.Phase.*;
import static org.fastota.client.Protocol.*;

@SuppressLint("MissingPermission")
@SuppressWarnings("deprecation")
public final class MainActivity extends Activity implements BleSession.Listener {
    private static final int INK=0xff122b38, GRAY=0xff4e6470, TEAL=0xff006d62,
            MINT=0xffd9f4ed, WARN=0xff964107, WHITE=0xffffffff;
    private static final int BIN=1, PATCH=2, PERMISSIONS=3, ENABLE=4, ADVERTISE=5;
    private final Handler ui=new Handler(Looper.getMainLooper());
    private final ExecutorService files=Executors.newSingleThreadExecutor();
    private final Map<String,Button> results=new LinkedHashMap<>();
    private BluetoothAdapter adapter;
    private BluetoothLeScanner scanner;
    private ScanCallback scan;
    private BleSession session;
    private Image image;
    private Plan plan;
    private byte[] sidecar;
    private Selection selection=Selection.AUTO;
    private String imageName, patchName, deviceName, message="", fileMessage="";
    private boolean loading, showSettings;
    private BleSession.Phase renderedPhase;
    private int revision;
    private ScrollView scroll;
    private LinearLayout devices;
    private TextView board,link,notice,binInfo,patchInfo,warning,route,hint,digest,stats;
    private Spinner modeSelect;
    private CheckBox useReverse;
    private Button search,settings,bin,patch,action;
    private ProgressBar progress;
    private final Runnable scanTimeout=()->stopScan(true);

    @Override protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        BluetoothManager manager=getSystemService(BluetoothManager.class);
        adapter=manager==null?null:manager.getAdapter();
        buildUi();
        render();
    }
    @Override protected void onStop() {
        super.onStop();
        if (scan!=null) stopScan(false);
    }
    @Override protected void onDestroy() {
        revision++;
        files.shutdownNow();
        if (session!=null) session.close();
        ui.removeCallbacksAndMessages(null);
        super.onDestroy();
    }
    private int dp(int n) { return Math.round(n*getResources().getDisplayMetrics().density); }
    private GradientDrawable shape(int color,int radius) {
        GradientDrawable d=new GradientDrawable();
        d.setColor(color); d.setCornerRadius(dp(radius));
        return d;
    }
    private LinearLayout box(LinearLayout parent,boolean horizontal,int gap) {
        LinearLayout l=new LinearLayout(this);
        l.setOrientation(horizontal?LinearLayout.HORIZONTAL:LinearLayout.VERTICAL);
        if (horizontal) l.setGravity(Gravity.CENTER_VERTICAL);
        if (parent!=null) add(parent,l,gap);
        return l;
    }
    private void add(LinearLayout parent,View view,int gap) {
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(
                parent.getOrientation()==LinearLayout.HORIZONTAL?-2:-1,-2);
        lp.topMargin=dp(gap);
        parent.addView(view,lp);
    }
    private TextView label(LinearLayout parent,int size,int color,boolean bold,int gap) {
        TextView v=new TextView(this);
        v.setTextColor(color);
        v.setTextSize(size);
        v.setLineSpacing(0,1.08f);
        if (bold) v.setTypeface(Typeface.create("sans-serif-medium",Typeface.NORMAL));
        add(parent,v,gap);
        if (parent.getOrientation()==LinearLayout.HORIZONTAL)
            v.setLayoutParams(new LinearLayout.LayoutParams(0,-2,1));
        return v;
    }
    private Button button(LinearLayout parent,int gap,View.OnClickListener click) {
        Button b=new Button(this);
        b.setAllCaps(false); b.setTextSize(15); b.setMinHeight(dp(48)); b.setMinimumHeight(dp(48));
        b.setPadding(dp(14),dp(8),dp(14),dp(8));
        b.setStateListAnimator(null);
        style(b,TEAL,MINT);
        b.setOnClickListener(click); add(parent,b,gap);
        return b;
    }
    private void style(Button b,int fg,int bg) {
        b.setTextColor(fg);
        b.setBackground(new RippleDrawable(ColorStateList.valueOf(0x30269180),shape(bg,13),null));
    }
    private LinearLayout card(LinearLayout parent,int number,int title) {
        LinearLayout panel=box(parent,false,14);
        panel.setBackground(shape(WHITE,20));
        panel.setPadding(dp(18),dp(16),dp(18),dp(18));
        LinearLayout row=box(panel,true,0);
        TextView badge=label(row,13,TEAL,true,0);
        badge.setLayoutParams(new LinearLayout.LayoutParams(dp(32),dp(28)));
        badge.setGravity(Gravity.CENTER); badge.setBackground(shape(MINT,9));
        badge.setText(String.format(Locale.US,"%02d",number));
        TextView header=label(row,19,INK,true,0);
        header.setPadding(dp(10),0,0,0); header.setText(title);
        return panel;
    }
    private void buildUi() {
        LinearLayout root=box(null,false,0);
        root.setBackgroundColor(INK);
        root.setOnApplyWindowInsetsListener((v,in)->{
            v.setPadding(in.getSystemWindowInsetLeft(),in.getSystemWindowInsetTop(),
                    in.getSystemWindowInsetRight(),in.getSystemWindowInsetBottom());
            return in.consumeSystemWindowInsets();
        });
        LinearLayout head=box(root,true,0);
        head.setPadding(dp(14),dp(14),dp(18),dp(16));
        ImageView icon=new ImageView(this);
        icon.setImageResource(R.drawable.mark);
        head.addView(icon,new LinearLayout.LayoutParams(dp(46),dp(46)));
        LinearLayout brand=box(head,false,0);
        brand.setPadding(dp(6),0,0,0);
        label(brand,24,WHITE,true,0).setText(R.string.app_name);
        label(brand,13,0xffa6d8d3,false,0).setText(R.string.tag);
        scroll=new ScrollView(this);
        root.addView(scroll,new LinearLayout.LayoutParams(-1,0,1));
        scroll.setBackgroundColor(0xfff1f5f6);
        // Apply the outer gutter before measuring the cards. Changing it
        // after layout clips their rounded corners on the first frame.
        LinearLayout content=new LinearLayout(this) {
            @Override protected void onMeasure(int widthSpec,int heightSpec) {
                int pad=Math.max(dp(14),(MeasureSpec.getSize(widthSpec)-dp(620))/2);
                if (getPaddingLeft()!=pad) setPadding(pad,0,pad,dp(28));
                super.onMeasure(widthSpec,heightSpec);
            }
        };
        content.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(content,new ScrollView.LayoutParams(-1,-2));
        LinearLayout first=card(content,1,R.string.device);
        LinearLayout row=box(first,true,12);
        board=label(row,15,INK,false,0);
        board.setPadding(0,0,dp(8),0);
        search=button(row,0,v->deviceAction());
        link=label(first,13,GRAY,false,8);
        notice=label(first,14,WARN,false,10);
        notice.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        settings=button(first,8,v->startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,
                Uri.parse("package:"+getPackageName()))));
        settings.setText(R.string.settings);
        devices=box(first,false,0);
        LinearLayout second=card(content,2,R.string.firmware);
        row=box(second,true,12);
        binInfo=label(row,14,GRAY,false,0);
        binInfo.setPadding(0,0,dp(8),0);
        bin=button(row,0,v->pick(BIN));
        label(second,13,GRAY,false,10).setText(R.string.selection_label);
        modeSelect=new Spinner(this);
        ArrayAdapter<CharSequence> choices=ArrayAdapter.createFromResource(this,R.array.transfer_modes,
                android.R.layout.simple_spinner_item);
        choices.setDropDownViewResource(android.R.layout.simple_spinner_dropdown_item);
        modeSelect.setAdapter(choices);
        modeSelect.setSelection(selection.ordinal());
        modeSelect.setOnItemSelectedListener(new android.widget.AdapterView.OnItemSelectedListener() {
            @Override public void onItemSelected(android.widget.AdapterView<?> parent,View view,int position,long id) {
                Selection next=Selection.values()[position];
                if (next!=selection) { selection=next; fileMessage=""; prepare(); }
            }
            @Override public void onNothingSelected(android.widget.AdapterView<?> parent) {}
        });
        add(second,modeSelect,4);
        row=box(second,true,12);
        patchInfo=label(row,14,GRAY,false,0);
        patchInfo.setPadding(0,0,dp(8),0);
        patch=button(row,0,v->{
            if (sidecar==null) pick(PATCH);
            else { sidecar=null; fileMessage=""; prepare(); }
        });
        warning=label(second,14,WARN,false,10);
        LinearLayout third=card(content,3,R.string.transfer);
        route=label(third,16,TEAL,true,12);
        useReverse=new CheckBox(this);
        useReverse.setText(R.string.reverse);
        useReverse.setTextColor(TEAL);
        useReverse.setChecked(true);
        add(third,useReverse,6);
        hint=label(third,15,INK,false,10);
        hint.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        digest=label(third,16,INK,true,10);
        digest.setTypeface(Typeface.MONOSPACE);
        digest.setTextIsSelectable(true);
        progress=new ProgressBar(this,null,android.R.attr.progressBarStyleHorizontal);
        progress.setProgressTintList(ColorStateList.valueOf(TEAL)); progress.setMax(1000);
        add(third,progress,12);
        stats=label(third,14,GRAY,false,4);
        action=button(third,14,v->{
            if (session==null) return;
            if (session.cancelable()) session.cancel();
            else if (session.phase==SELECTED) session.reboot();
            else if (plan!=null && !loading) {
                boolean reverse=useReverse.isChecked() && session.canReverse(plan);
                if (reverse && Build.VERSION.SDK_INT>=31 &&
                        checkSelfPermission(Manifest.permission.BLUETOOTH_ADVERTISE)!=PackageManager.PERMISSION_GRANTED) {
                    requestPermissions(new String[]{Manifest.permission.BLUETOOTH_ADVERTISE},ADVERTISE);
                    return;
                }
                session.start(plan,image,reverse);
                scroll.post(()->scroll.fullScroll(View.FOCUS_DOWN));
            }
        });
        label(content,13,GRAY,false,14).setText(R.string.keep);
        setContentView(root);
    }

    private void deviceAction() {
        if (scan!=null) { stopScan(false); return; }
        if (session!=null) {
            session.close(); session=null;
            message=""; prepare(); return;
        }
        showSettings=false; message="";
        if (adapter==null) { message=getString(R.string.unsupported); render(); return; }
        String[] required=Build.VERSION.SDK_INT>=31
                ? new String[]{Manifest.permission.BLUETOOTH_SCAN,Manifest.permission.BLUETOOTH_CONNECT}
                : new String[]{Manifest.permission.ACCESS_FINE_LOCATION};
        boolean optional=Build.VERSION.SDK_INT>=31 && useReverse.isChecked() &&
                checkSelfPermission(Manifest.permission.BLUETOOTH_ADVERTISE)!=PackageManager.PERMISSION_GRANTED;
        if (optional) {
            requestPermissions(new String[]{Manifest.permission.BLUETOOTH_SCAN,
                    Manifest.permission.BLUETOOTH_CONNECT,Manifest.permission.BLUETOOTH_ADVERTISE},PERMISSIONS);
            return;
        }
        for (String p:required) if (checkSelfPermission(p)!=PackageManager.PERMISSION_GRANTED) {
            requestPermissions(required,PERMISSIONS); return;
        }
        try {
            if (!adapter.isEnabled()) {
                startActivityForResult(new Intent(BluetoothAdapter.ACTION_REQUEST_ENABLE),ENABLE);
                return;
            }
            if (Build.VERSION.SDK_INT<31 && Settings.Secure.getInt(getContentResolver(),
                    Settings.Secure.LOCATION_MODE,0)==0) {
                message=getString(R.string.location); render(); return;
            }
            scanner=adapter.getBluetoothLeScanner();
            if (scanner==null) throw new IllegalStateException();
            clearResults();
            scan=new ScanCallback() {
                @Override public void onScanResult(int type,ScanResult r) {
                    if (scan!=this) return;
                    BluetoothDevice device=r.getDevice();
                    String id=device.getAddress();
                    String name=r.getScanRecord()==null?null:r.getScanRecord().getDeviceName();
                    String title=(name==null?"FastOTA":name)+"\n"+id;
                    Button item=results.get(id);
                    if (item==null) {
                        item=button(devices,8,v->connect(device,title));
                        item.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);
                        results.put(id,item);
                    }
                    item.setText(getString(R.string.signal,title,r.getRssi()));
                }
                @Override public void onScanFailed(int code) {
                    if (scan==this) scanError(code);
                }
            };
            scanner.startScan(Collections.singletonList(new ScanFilter.Builder()
                    .setServiceUuid(new ParcelUuid(BleSession.uuid(1))).build()),
                    new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(),scan);
            ui.postDelayed(scanTimeout,15000);
            render();
        } catch (RuntimeException e) { scanError(0); }
    }
    private void clearResults() { results.clear(); devices.removeAllViews(); }
    private void scanError(int code) {
        stopScan(false);
        message=getString(R.string.scan_failed)+" ("+code+")"; render();
    }
    private void stopScan(boolean timeout) {
        ui.removeCallbacks(scanTimeout);
        ScanCallback old=scan; scan=null;
        if (old!=null) try { scanner.stopScan(old); } catch (RuntimeException ignored) {}
        if (timeout && results.isEmpty()) message=getString(R.string.no_device);
        render();
    }
    private void connect(BluetoothDevice device,String title) {
        stopScan(false); clearResults();
        deviceName=title; message="";
        session=new BleSession(this);
        render();
        try { session.connect(this,device,adapter.isLe2MPhySupported()); }
        catch (SecurityException denied) { stopped(R.string.permission,0); }
    }
    @Override public void onRequestPermissionsResult(int request,String[] names,int[] grants) {
        super.onRequestPermissionsResult(request,names,grants);
        if (request==ADVERTISE) {
            boolean granted=grants.length==1 && grants[0]==PackageManager.PERMISSION_GRANTED;
            useReverse.setChecked(granted);
            if (session!=null && session.phase==AVAILABLE && plan!=null && !loading)
                session.start(plan,image,granted);
            return;
        }
        if (request!=PERMISSIONS) return;
        if (Build.VERSION.SDK_INT>=31 &&
                checkSelfPermission(Manifest.permission.BLUETOOTH_ADVERTISE)!=PackageManager.PERMISSION_GRANTED) useReverse.setChecked(false);
        int required=Build.VERSION.SDK_INT>=31?2:1;
        if (grants.length>=required && Arrays.stream(grants,0,required).allMatch(g->g==PackageManager.PERMISSION_GRANTED))
            deviceAction();
        else {
            showSettings=true;
            message=getString(Build.VERSION.SDK_INT>=31?R.string.permission:R.string.location); render();
        }
    }
    private void pick(int request) {
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                .setType("*/*"),request);
    }
    @Override protected void onActivityResult(int request,int result,Intent data) {
        super.onActivityResult(request,result,data);
        if (request==ENABLE) {
            if (result==RESULT_OK) deviceAction();
            else { message=getString(R.string.enable); render(); }
            return;
        }
        if (result!=RESULT_OK || data==null || data.getData()==null) return;
        Uri uri=data.getData();
        int ticket=++revision;
        loading=true; plan=null; fileMessage="";
        if (request==BIN) { image=null; sidecar=null; } else sidecar=null;
        render();
        files.execute(()->{
            try {
                String name=displayName(uri);
                byte[] bytes=read(uri);
                Image checked=request==BIN?new Image(bytes):null;
                ui.post(()->{
                    if (ticket!=revision) return;
                    if (request==BIN) { imageName=name; image=checked; }
                    else { patchName=name; sidecar=bytes; }
                    loading=false;
                    prepare();
                });
            } catch (IOException | RuntimeException e) {
                ui.post(()->{
                    if (ticket!=revision) return;
                    loading=false;
                    fileMessage=getString(e instanceof Invalid invalid?reason(invalid.fault):R.string.read_error);
                    prepare();
                });
            }
        });
    }
    private String displayName(Uri uri) {
        try (Cursor c=getContentResolver().query(uri,new String[]{OpenableColumns.DISPLAY_NAME},null,null,null)) {
            if (c!=null && c.moveToFirst() && c.getString(0)!=null) return c.getString(0);
        } catch (RuntimeException ignored) {}
        return "ESP-IDF";
    }
    private byte[] read(Uri uri) throws IOException {
        try (InputStream in=getContentResolver().openInputStream(uri)) {
            if (in==null) throw new IOException();
            ByteArrayOutputStream out=new ByteArrayOutputStream();
            byte[] buf=new byte[16384];
            for (int n;(n=in.read(buf))!=-1;) {
                if (n>FILE_LIMIT-out.size() || Thread.currentThread().isInterrupted()) throw new IOException();
                out.write(buf,0,n);
            }
            return out.toByteArray();
        }
    }
    private void prepare() {
        plan=null;
        if (image==null || session==null || session.phase!=AVAILABLE || loading) { render(); return; }
        int ticket=++revision;
        BleSession target=session;
        Image selectedImage=image;
        byte[] patchBytes=sidecar;
        Selection selectedPolicy=selection;
        loading=true; fileMessage=""; render();
        files.execute(()->{
            try {
                Plan selected=XzCompression.choose(selectedImage,target.product,target.capacity,target.zlib,target.base,
                        target.compact,target.xz,selectedPolicy,patchBytes);
                ui.post(()->planned(ticket,target,selected,null));
            } catch (Invalid invalid) { ui.post(()->planned(ticket,target,null,invalid.fault)); }
        });
    }
    private void planned(int ticket,BleSession target,Plan selected,Fault fault) {
        if (ticket!=revision) return;
        loading=false;
        if (target!=session) { prepare(); return; }
        plan=selected;
        if (fault!=null) fileMessage=getString(reason(fault));
        else if (plan.skipped!=null)
            fileMessage=getString(R.string.fallback,getString(reason(plan.skipped)),mode());
        render();
    }
    private int reason(Fault fault) {
        return switch (fault) {
            case IMAGE -> R.string.image;
            case CHECKSUM -> R.string.checksum;
            case HASH -> R.string.hash;
            case PRODUCT -> R.string.product;
            case SIZE -> R.string.size;
            case BASE -> R.string.base;
            case PATCH -> R.string.patch_bad;
            case XZ -> R.string.xz_bad;
            case LARGER -> R.string.larger;
            case UNSUPPORTED -> R.string.codec;
            case SIDECAR -> R.string.delta_missing;
            case MODE -> R.string.delta_mode;
            default -> R.string.bad_status;
        };
    }
    private String mode() {
        return switch (plan.mode) {
            case ZL01 -> "zlib";
            case DP01 -> "DP01";
            case DP02 -> "DP02";
            case XZ01 -> "XZ01";
            default -> getString(R.string.raw);
        };
    }
    private String selectionName() {
        return switch (selection) {
            case AUTO -> getString(R.string.mode_auto);
            case FULL -> getString(R.string.mode_full);
            case DELTA -> getString(R.string.mode_delta);
        };
    }
    @Override public void linkPrepared() {
        if (session!=null && session.phase==AVAILABLE) render();
    }
    @Override public void changed() {
        if (session.phase==SENDING && renderedPhase==SENDING) updateProgress(session);
        else if (session.phase==AVAILABLE) {
            if (useReverse.isChecked() && selection!=Selection.DELTA &&
                    (Build.VERSION.SDK_INT<31 || checkSelfPermission(Manifest.permission.BLUETOOTH_ADVERTISE)
                            ==PackageManager.PERMISSION_GRANTED))
                session.preflight();
            if (session!=null) prepare();
        }
        else render();
    }
    @Override public void stopped(int reason,int code) {
        session=null; plan=null;
        message=getString(reason);
        if (reason==R.string.board_error) {
            String[] errors=getString(R.string.errors).split(",");
            message+=" · "+errors[code<errors.length?code:0];
        }
        if (code!=0) message+=" ("+code+")";
        render();
        scroll.post(()->scroll.smoothScrollTo(0,0));
    }
    private static String size(long bytes) { return String.format(Locale.US,"%,d B",bytes); }
    private static void show(View v,boolean visible) { v.setVisibility(visible?View.VISIBLE:View.GONE); }
    private static void display(TextView v,String value) {
        show(v,!value.isEmpty()); if (!value.contentEquals(v.getText())) v.setText(value);
    }
    private void render() {
        BleSession s=session;
        boolean active=s!=null && s.flow!=null;
        renderedPhase=s==null?null:s.phase;
        boolean connected=s!=null && s.phase!=CONNECTING;
        boolean editable=!active && !loading;
        if (active) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        search.setText(scan!=null?R.string.stop:s!=null?R.string.disconnect:R.string.scan);
        show(search,!active);
        board.setText(s!=null?deviceName:getString(scan==null?R.string.device_hint:R.string.scanning));
        String info="";
        if (connected) {
            info=s.product+"  ·  "+getString(R.string.slot,s.slot,size(s.capacity))+"\n"+
                    (s.reverseLinked()?"RB01 / FT01":s.fast?"FT01":"BLE")+"  ·  MTU "+s.mtu+
                    (s.txPhy==2 && s.rxPhy==2?"  ·  2M":"")+
                    (s.interval>0?"  ·  "+(s.interval*1.25)+" ms":"")+
                    (s.dle>0?"  ·  DLE "+s.dle:"")+
                    (s.xz?"  ·  XZ01":"");
            if (s.base!=null) info+="\nDP01"+(s.compact?" / DP02":"")+"  ·  "+hex(s.base).substring(0,16);
        } else if (s!=null) info=getString(R.string.connecting);
        display(link,info);
        display(notice,message); show(settings,showSettings);
        binInfo.setText(image==null?getString(R.string.bin_hint):
                imageName+"\n"+image.product+"  ·  "+image.version+"\n"+size(image.raw.length));
        bin.setText(image==null?R.string.bin:R.string.replace);
        bin.setEnabled(editable); patch.setEnabled(editable && image!=null);
        modeSelect.setEnabled(editable);
        patch.setAlpha(patch.isEnabled()?1f:.55f);
        patchInfo.setText(sidecar==null?getString(R.string.optional):patchName);
        patch.setText(sidecar==null?R.string.patch:R.string.remove);
        display(warning,loading?getString(R.string.reading):fileMessage);
        display(route,plan==null?"":getString(R.string.route,selectionName(),mode(),size(plan.wire.length)));
        display(digest,image==null?"":"SHA-256  "+hex(image.hash).substring(0,16));
        int description=plan!=null?R.string.ready_tip:image!=null?R.string.choose_device:
                connected?R.string.choose_bin:R.string.idle;
        if (connected && image!=null && plan==null) description=0;
        if (active) description=switch (s.phase) {
            case HANDOFF -> R.string.handoff;
            case SUBMITTING -> R.string.submit;
            case AUTHORIZING -> R.string.confirm;
            case PREPARING -> R.string.prepare;
            case SENDING -> R.string.sending;
            case CHECKING -> R.string.verifying;
            case SELECTED -> R.string.selected;
            case RESETTING -> R.string.resetting;
            case CANCELING -> R.string.canceling;
            default -> R.string.idle;
        };
        show(useReverse,!active && (s==null || s.warming() || (plan!=null && s.canReverse(plan))));
        useReverse.setEnabled(s==null || (!s.warming() && s.phase==AVAILABLE));
        display(hint,description==0?"":getString(description));
        show(progress,active); show(stats,active && s.started>0);
        if (active) updateProgress(s);
        boolean reboot=active && s.phase==SELECTED;
        boolean cancel=active && s.cancelable();
        action.setText(reboot?R.string.reboot:cancel?R.string.cancel:R.string.start);
        show(action,!active || reboot || cancel);
        action.setEnabled(cancel || reboot || (!active && plan!=null && !loading));
        style(action,cancel?WARN:WHITE,cancel?0xffffecdf:action.isEnabled()?TEAL:0xff72868c);
    }
    private void updateProgress(BleSession s) {
        int ack=s.flow.ack,total=s.flow.wire.length;
        progress.setProgress((int)(1000L*ack/total));
        long elapsed=(s.ended>0?s.ended:SystemClock.elapsedRealtime())-s.started;
        stats.setText(String.format(Locale.US,"%.1f%%   ·   %,d / %,d B   ·   %.1f KiB/s",
                ack*100.0/total,ack,total,ack*1000.0/Math.max(1,elapsed)/1024));
    }
}
