package dev.folderproxy.app;

import android.app.*;
import android.content.*;
import android.net.VpnService;
import android.os.*;
import java.util.concurrent.*;

public final class Tunnel extends VpnService {
    static final int OFF=0, STARTING=1, ON=2, STOPPING=3;
    static volatile int state;
    private static volatile String error="", revision="";
    private static volatile boolean lockdown, always;
    private static volatile long since;
    private static volatile Tunnel running;
    static final String STOP="stop";
    static final ExecutorService worker=Executors.newSingleThreadExecutor();
    private boolean ended;
    private PortalWifi wifi;
    private final Handler main=new Handler(Looper.getMainLooper());

    // Only Control in this process reads these fields. The activity receives
    // a fresh snapshot on return, including after it was removed from Recents.
    static void snapshot(Bundle b,boolean refreshSettings) {
        Tunnel service=running;
        if(refreshSettings && service!=null && state==ON) {
            try {
                always=service.isAlwaysOn();
                lockdown=service.isLockdownEnabled();
            } catch(RuntimeException ignored) {}
        }
        b.putInt("state",state);
        b.putLong("since",since);
        b.putString("error",error);
        b.putString("revision",revision);
        b.putBoolean("always",always);
        b.putBoolean("lockdown",lockdown);
    }
    private void publish(int value) {
        state=value;
        getContentResolver().notifyChange(Control.uri(this),null,false);
    }
    static void applied(String next,int count) {
        Tunnel service=running;
        if(service==null || state!=ON)return;
        revision=next;
        service.main.post(()->{
            if(service.ended || state!=ON || service!=running)return;
            service.status("分流运行中 · "+count+" 条策略");
            service.publish(ON);
        });
    }

    private void status(String text) {
        NotificationManager nm=getSystemService(NotificationManager.class);
        nm.createNotificationChannel(new NotificationChannel("vpn","网络连接",NotificationManager.IMPORTANCE_LOW));
        PendingIntent open=PendingIntent.getActivity(this,0,new Intent(this,Home.class),PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder notice=new Notification.Builder(this,"vpn").setSmallIcon(R.drawable.small)
                .setContentTitle("FolderProxy").setContentText(text).setContentIntent(open)
                .setCategory(Notification.CATEGORY_SERVICE)
                .setOngoing(true).setOnlyAlertOnce(true);
        if(Build.VERSION.SDK_INT>=31)notice.setForegroundServiceBehavior(Notification.FOREGROUND_SERVICE_IMMEDIATE);
        startForeground(1,notice.build());
    }

    @Override public int onStartCommand(Intent intent,int flags,int startId) {
        if (intent!=null && STOP.equals(intent.getAction())) {
            finish(""); return START_NOT_STICKY;
        }
        if (ended) return START_NOT_STICKY;
        if (state!=OFF) return START_STICKY;
        error="";
        running=this;
        publish(STARTING);
        try {
            status("正在启动分流");
            lockdown=isLockdownEnabled();
            always=isAlwaysOn();
        } catch (RuntimeException e) {
            finish("无法启动前台服务，请检查 VPN 权限");
            return START_NOT_STICKY;
        }
        worker.execute(this::startTunnel);
        return START_STICKY;
    }
    private void startTunnel() {
        try {
            Profile profile=Profile.read(this);
            Core.init(this);
            String message=Core.call(2,profile.json(),-1);
            if (!message.isEmpty()) { main.post(()->finish(message)); return; }
            if (state!=STARTING) return;
            Core.vpn=this;
            // Only IPv4 is configured. VpnService blocks the unconfigured family.
            ParcelFileDescriptor pfd=new Builder().setSession("FolderProxy").setMtu(1500)
                    .addAddress("198.18.0.1",30).addDnsServer("198.18.0.2")
                    .addRoute("0.0.0.0",0).setMetered(false).establish();
            if (pfd==null) throw new IllegalStateException();
            // sing-tun takes ownership and closes the file descriptor on shutdown.
            String failure=Control.start(this,pfd.detachFd());
            main.post(()->{
                if (ended) return;
                if (!failure.isEmpty()) {finish(failure);return;}
                since=SystemClock.elapsedRealtime();
                revision=profile.revision;
                wifi=new PortalWifi(getSystemService(android.net.ConnectivityManager.class),main);
                status("分流运行中 · "+profile.rules.size()+" 条策略");
                publish(ON);
            });
        } catch (Exception | LinkageError e) {
            main.post(()->finish("启动失败，请检查配置、设备架构和 VPN 授权"));
        }
    }
    private void finish(String why) {
        if (ended) return;
        ended=true;
        if(wifi!=null)wifi.close();
        error=why;
        publish(STOPPING);
        worker.execute(()->{
            try { Control.stop(); Core.vpn=null; } catch (LinkageError ignored) {}
            main.post(()->{
                stopForeground(STOP_FOREGROUND_REMOVE);
                stopSelf();
                running=null;
                publish(OFF);
            });
        });
    }
    // Task removal deliberately isn't a stop signal (stopWithTask=false).
    // The system may still revoke the VPN, which must tear it down.
    @Override public void onRevoke() {main.post(()->finish("VPN 授权已撤销"));}
    @Override public void onDestroy() {finish(error);super.onDestroy();}
}
