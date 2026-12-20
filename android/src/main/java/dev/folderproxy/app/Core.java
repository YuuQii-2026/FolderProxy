package dev.folderproxy.app;

import android.content.Context;
import android.net.ConnectivityManager;
import java.net.InetSocketAddress;
import java.nio.charset.StandardCharsets;

final class Core {
    static volatile Tunnel vpn;
    private static native byte[] exchange(int op, byte[] body, int fd);
    static { System.loadLibrary("folder"); }

    static byte[] bytes(int op,byte[] body) {
        return exchange(op,body,-1);
    }

    static String call(int op, String data, int fd) {
        return new String(exchange(op, data.getBytes(StandardCharsets.UTF_8), fd), StandardCharsets.UTF_8);
    }
    static void init(Context context) {
        call(0, context.getNoBackupFilesDir().getAbsolutePath(), -1);
    }
    static boolean exempt(int fd) {
        Tunnel service = vpn;
        return service != null && service.protect(fd);
    }
    static String owner(int protocol, String src, int sp, String dst, int dp) {
        Tunnel service = vpn;
        if (service == null) return null;
        ConnectivityManager manager = service.getSystemService(ConnectivityManager.class);
        int uid = manager.getConnectionOwnerUid(protocol, new InetSocketAddress(src, sp),
                new InetSocketAddress(dst, dp));
        if (uid < 0) return null;
        String[] apps = service.getPackageManager().getPackagesForUid(uid);
        return apps != null && apps.length == 1 ? apps[0] : null;
    }
}
