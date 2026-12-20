package dev.folderproxy.app;

import android.content.*;
import android.database.Cursor;
import android.net.Uri;
import android.os.Binder;
import android.os.Bundle;
import android.os.SharedMemory;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;

// Non-exported binder endpoint in :vpn. The activity never loads a second
// Go runtime, binds the service lifetime to its task, or reads stale statics.
public final class Control extends ContentProvider {
    static final String STATUS="status", RATES="rates", LOG="log", ENABLE="enable",
            CLEAR="clear", VALIDATE="validate", IMPORT="import", APPLY="apply";
    private static final int MAX=16<<20;
    private static final Object journalLock=new Object();
    private static boolean session, hadSession;
    private static final String START=Long.toString(android.os.SystemClock.elapsedRealtimeNanos());
    static Uri uri(Context c) {return Uri.parse("content://"+c.getPackageName()+".control");}
    static Bundle request(Context c,String op,String arg,Bundle extra) throws IOException {
        Bundle b=c.getContentResolver().call(uri(c),op,arg,extra);
        if(b==null)throw new IOException("No service response");
        return b;
    }
    // An inline subscription can be larger than Binder's transaction limit.
    // Reuse an anonymous, caller-owned buffer for the response; no files.
    static String extract(Context c,String source) throws Exception {
        byte[] raw=source.getBytes(StandardCharsets.UTF_8);
        if(raw.length==0 || raw.length>4*1024*1024)throw new IOException();
        try(SharedMemory memory=SharedMemory.create("nodes",MAX)) {
            ByteBuffer buffer=memory.mapReadWrite();
            try {
                buffer.put(raw);
                Bundle extra=new Bundle();
                extra.putParcelable("memory",memory);
                extra.putInt("length",raw.length);
                int size=request(c,IMPORT,null,extra).getInt("length",-1);
                if(size<=0 || size>MAX) throw new IOException();
                buffer.position(0);
                byte[] response=new byte[size];
                buffer.get(response);
                return new String(response,StandardCharsets.UTF_8);
            } finally {SharedMemory.unmap(buffer);}
        }
    }
    private void nodes(Bundle in,Bundle out) {
        try(SharedMemory memory=in.getParcelable("memory")) {
            int len=in.getInt("length");
            if(memory==null || len<=0 || len>4194304 || memory.getSize()!=MAX)return;
            ByteBuffer buffer=memory.mapReadWrite();
            try {
                byte[] raw=new byte[len];
                buffer.get(raw);
                Core.init(getContext());
                byte[] data=Core.bytes(1,raw);
                if(data.length>MAX)return;
                buffer.position(0);
                buffer.put(data);
                out.putInt("length",data.length);
            } finally {SharedMemory.unmap(buffer);}
        } catch(Exception | LinkageError ignored) {out.putInt("length",-1);}
    }
    private static SharedPreferences prefs(Context c) {
        return c.getSharedPreferences("vpn_settings",Context.MODE_PRIVATE);
    }
    static String start(Context c,int fd) {
        synchronized(journalLock) {
            session=hadSession=true;
            return Core.call(3,prefs(c).getBoolean(LOG,false)?"1":"0",fd);
        }
    }
    static void stop() {
        synchronized(journalLock) {
            if(session) {
                try { Core.call(5,"",-1); }
                finally {session=false;}
            }
        }
    }
    private String applySaved(String requested) {
        try {
            Profile profile=Profile.read(getContext());
            if(!profile.revision.equals(requested))return "配置已发生变化，请重新打开应用";
            synchronized(journalLock) {
                if(!session || Tunnel.state!=Tunnel.ON)return "VPN 未连接";
                String error=Core.call(10,profile.json(),-1);
                if(error.isEmpty())Tunnel.applied(profile.revision,profile.rules.size());
                return error;
            }
        } catch(Exception | LinkageError e) {return "无法应用更改，请检查配置后重试";}
    }
    private void journal(String op,String arg,Bundle out) {
        synchronized(journalLock) {
            SharedPreferences prefs=prefs(getContext());
            boolean enabled=prefs.getBoolean(LOG,false);
            if(ENABLE.equals(op)) {
                boolean on="1".equals(arg);
                if(on!=enabled) {
                    if(session || (!on && hadSession)) check(Core.call(7,arg,-1));
                    enabled=on;
                    if(!prefs.edit().putBoolean(LOG,on).commit()) out.putBoolean("storeError",true);
                }
            } else if(CLEAR.equals(op) && enabled && hadSession) {
                check(Core.call(9,"",-1));
            }
            out.putBoolean(LOG,enabled);
            if(enabled && LOG.equals(op)) {
                // A cold :vpn process cannot have old records. Reading the
                // remembered switch alone must not start the native runtime.
                if(!hadSession) {
                    out.putBoolean("empty",true);
                    return;
                }
                String version=arg!=null && arg.startsWith(START+":")?arg.substring(START.length()+1):"";
                byte[] json=Core.bytes(8,version.getBytes(StandardCharsets.US_ASCII));
                if(json.length>0)out.putByteArray("rows",json);
                out.putString("instance",START);
            }
        }
    }
    private static void check(String error) {
        if(!error.isEmpty()) throw new IllegalStateException(error);
    }
    @Override public Bundle call(String op,String arg,Bundle extra) {
        if(Binder.getCallingUid()!=android.os.Process.myUid()) throw new SecurityException();
        Bundle out=new Bundle();
        switch(op) {
            case IMPORT: nodes(extra,out);return out;
            case APPLY: out.putString("result",applySaved(arg));break;
            case VALIDATE:
                Core.init(getContext());
                out.putString("result",Core.call(6,arg,-1));return out;
            case RATES:
                if(Tunnel.state==Tunnel.ON) out.putString("speed",Core.call(4,"",-1));
                break;
            case LOG: case CLEAR: case ENABLE:
                journal(op,arg,out);break;
            case STATUS:break;
            default:throw new IllegalArgumentException();
        }
        Tunnel.snapshot(out,STATUS.equals(op));
        return out;
    }
    @Override public boolean onCreate(){return true;}
    @Override public Cursor query(Uri u,String[] p,String s,String[] a,String sort){return null;}
    @Override public String getType(Uri u){return null;}
    @Override public Uri insert(Uri u,ContentValues v){throw new UnsupportedOperationException();}
    @Override public int update(Uri u,ContentValues v,String s,String[] a){throw new UnsupportedOperationException();}
    @Override public int delete(Uri u,String s,String[] a){throw new UnsupportedOperationException();}
}
