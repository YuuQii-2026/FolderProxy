package dev.folderproxy.app;

import android.content.Context;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.AtomicFile;
import org.json.*;
import java.io.*;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.KeyStore;
import java.util.*;
import javax.crypto.*;
import javax.crypto.spec.GCMParameterSpec;
import javax.net.ssl.HttpsURLConnection;

final class Profile {
    static final String DIRECT = "DIRECT", REJECT = "REJECT";
    static final String[] TYPES = {"PROCESS-NAME", "DOMAIN-SUFFIX", "DOMAIN-KEYWORD", "IP-CIDR", "DST-PORT"};
    static final String[] KINDS = {"应用", "域名及子域名", "域名关键词", "IPv4 / 网段", "目标端口"};
    final List<JSONObject> sources = new ArrayList<>(), rules = new ArrayList<>();
    String fallback = DIRECT, revision = "", portal = "";
    String front = "";
    final Map<String,String> nativeFront=new HashMap<>();
    static JSONObject obj(Object... kv) {
        JSONObject o = new JSONObject();
        try {
            for (int i=0; i<kv.length; i+=2) o.put((String)kv[i],kv[i+1]);
        } catch (JSONException e) { throw new IllegalArgumentException(e); }
        return o;
    }
    Profile() {}
    Profile(String s) throws JSONException {
        JSONObject root = new JSONObject(s);
        fallback = root.getString("default");
        revision = root.optString("revision");
        portal = root.optString("portal");
        front = root.optString("front");
        copy(root.getJSONArray("sources"), sources);
        copy(root.getJSONArray("rules"), rules);
        // Older imports didn't retain response headers. Recover published
        // node hints locally; upgrading never fetches a provider on its own.
        for(JSONObject source:sources) {
            if(source.has("usage"))continue;
            Usage usage=new Usage();
            JSONArray nodes=source.getJSONArray("nodes");
            for(int i=0;i<nodes.length();i++)usage.notice(nodes.getJSONObject(i).optString("name"));
            source.put("usage",usage.encode());
            if(!usage.encode().isEmpty())source.put("usageTime",source.optLong("updated"));
        }
    }
    private static void copy(JSONArray from, List<JSONObject> to) throws JSONException {
        for (int i=0;i<from.length();i++) to.add(from.getJSONObject(i));
    }
    String json() {
        return obj("default",fallback,"revision",revision,"portal",portal,"front",front,
                "sources",new JSONArray(sources),"rules",new JSONArray(rules)).toString();
    }
    Map<String,String> exits() {
        nativeFront.clear();
        Map<String,String> result = new LinkedHashMap<>();
        result.put(DIRECT,"直连");
        result.put(REJECT,"拦截");
        for (JSONObject s : sources) {
            JSONArray nodes=s.optJSONArray("nodes");
            for (int i=0;i<nodes.length();i++) {
                String n=nodes.optJSONObject(i).optString("name");
                String prefix=s.optString("id")+"/";
                result.put(prefix+n, n+"  ·  "+s.optString("label"));
                String via=nodes.optJSONObject(i).optString("dialer-proxy");
                if(!via.isEmpty())nativeFront.put(prefix+n,prefix+via);
            }
        }
        return result;
    }
    boolean uses(String id) {
        if (fallback.startsWith(id+"/") || front.startsWith("via:"+id+"/")) return true;
        for (JSONObject r:rules) if (r.optString("out").startsWith(id+"/") ||
                r.optString("front").startsWith("via:"+id+"/")) return true;
        return false;
    }
    static boolean proxy(String id){return !DIRECT.equals(id) && !REJECT.equals(id);}
    String first(String out,String choice){
        if(choice.isEmpty())return nativeFront.getOrDefault(out,"");
        if(choice.startsWith("via:"))return choice.substring(4);
        return "";
    }
    List<String> path(Map<String,String> nodes,String out,String choice,String shared){
        if(!nodes.containsKey(out))throw new IllegalArgumentException("出口已失效");
        List<String> path=new ArrayList<>();
        path.add(out);
        if(proxy(out)){
            String key="inherit".equals(choice)?shared:first(out,choice);
            while(!key.isEmpty()){
                if(!nodes.containsKey(key) || !proxy(key))throw new IllegalArgumentException("前置节点已失效");
                if(path.contains(key))throw new IllegalArgumentException("链路成环，请更换前置或出口");
                if(path.size()>=16)throw new IllegalArgumentException("链路不能超过 16 跳");
                path.add(key);
                key=nativeFront.getOrDefault(key,"");
            }
        }
        Collections.reverse(path);
        return path;
    }
    void validatePaths(Map<String,String> nodes,String out,String choice){
        String shared=first(out,choice);
        if(!shared.isEmpty() && !nodes.containsKey(shared))throw new IllegalArgumentException("默认前置节点已失效");
        path(nodes,out,choice,shared);
        for(JSONObject rule:rules){
            try{path(nodes,rule.optString("out"),rule.optString("front"),shared);}
            catch(IllegalArgumentException e){throw new IllegalArgumentException("策略「"+rule.optString("label")+"」："+e.getMessage());}
        }
    }
    private static SecretKey key(boolean create) throws Exception {
        KeyStore store=KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        String name="folderproxy.v1";
        SecretKey k=(SecretKey)store.getKey(name,null);
        if (k!=null || !create) return k;
        KeyGenerator gen=KeyGenerator.getInstance("AES","AndroidKeyStore");
        gen.init(new KeyGenParameterSpec.Builder(name,KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).setKeySize(256).build());
        return gen.generateKey();
    }
    static AtomicFile file(Context c) {
        return new AtomicFile(new File(c.getNoBackupFilesDir(),"profile.bin"));
    }
    // AtomicFile alone doesn't serialize the activity and :vpn processes.
    static synchronized Profile read(Context c) throws Exception {
        try(RandomAccessFile guard=new RandomAccessFile(new File(c.getNoBackupFilesDir(),"profile.lock"),"rw");
            java.nio.channels.FileLock lock=guard.getChannel().lock()){
            return readLocked(c);
        }
    }
    private static Profile readLocked(Context c) throws Exception {
        AtomicFile file=file(c);
        if (!file.getBaseFile().exists()) return new Profile();
        byte[] blob=file.readFully();
        Cipher cipher=Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(Cipher.DECRYPT_MODE,key(false),new GCMParameterSpec(128,blob,0,12));
        return new Profile(new String(cipher.doFinal(blob,12,blob.length-12),StandardCharsets.UTF_8));
    }
    static synchronized void save(Context c,String json) throws Exception {
        try(RandomAccessFile guard=new RandomAccessFile(new File(c.getNoBackupFilesDir(),"profile.lock"),"rw");
            java.nio.channels.FileLock lock=guard.getChannel().lock()){
            saveLocked(c,json);
        }
    }
    private static void saveLocked(Context c,String json) throws Exception {
        Cipher cipher=Cipher.getInstance("AES/GCM/NoPadding");
        cipher.init(Cipher.ENCRYPT_MODE,key(true));
        byte[] data=cipher.doFinal(json.getBytes(StandardCharsets.UTF_8));
        AtomicFile file=file(c);
        FileOutputStream out=file.startWrite();
        try {
            out.write(cipher.getIV());
            out.write(data);
            file.finishWrite(out);
        } catch (Exception e) {file.failWrite(out); throw e;}
    }
    static String load(InputStream in) throws IOException {
        try (InputStream input=in; ByteArrayOutputStream data=new ByteArrayOutputStream()) {
            byte[] block=new byte[16384];
            int n;
            while ((n=input.read(block))!=-1) {
                if (data.size()+n>4194304) throw new IOException();
                data.write(block,0,n);
            }
            return data.toString("UTF-8");
        }
    }
    static final class Download {
        final String body;
        final Usage usage;
        Download(String body,String header) {
            this.body=body;
            this.usage=Usage.parse(header,body);
        }
    }
    static Download fetch(String url,boolean usageOnly) throws IOException {
        HttpsURLConnection conn=(HttpsURLConnection)new URL(url).openConnection();
        try {
            conn.setConnectTimeout(12000);
            conn.setReadTimeout(15000);
            conn.setInstanceFollowRedirects(false);
            conn.setUseCaches(false);
            conn.setRequestProperty("User-Agent","clash.meta/1.19.34 FolderProxy/0.2");
            if (conn.getResponseCode()!=200) throw new IOException();
            String header=conn.getHeaderField("Subscription-Userinfo");
            if(usageOnly) {
                // A complete response header is enough. No need to read a
                // potentially large list of credentials just to show quota.
                Download snapshot=new Download("",header);
                if(snapshot.usage.complete())return snapshot;
            }
            return new Download(load(conn.getInputStream()),header);
        } finally {conn.disconnect();}
    }
}
