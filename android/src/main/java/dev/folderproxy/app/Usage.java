package dev.folderproxy.app;

import java.math.BigDecimal;
import java.text.DecimalFormat;
import java.text.DecimalFormatSymbols;
import java.time.*;
import java.time.format.DateTimeFormatter;
import java.util.Locale;
import java.util.regex.*;

// All counters represent the provider's snapshot, never the local TUN speed.
// Missing, zero and invalid counters have deliberately different meanings.
final class Usage {
    long upload=-1, download=-1, total=-1, expire=-1, remaining=-1;
    private static final Pattern COMMENT=Pattern.compile(
            "(?im)^[\\t \\uFEFF]*#[\\t ]*subscription-userinfo[\\t ]*:[\\t ]*([^\\r\\n]*)");
    private static final Pattern LEFT=Pattern.compile(
            "(?i)(?:剩余流量|流量剩余|可用流量|traffic left|remaining traffic)\\s*[:：]\\s*"+
            "([0-9]+(?:\\.[0-9]+)?)\\s*([KMGTPE]?)I?B\\s*$");
    private static final Pattern END=Pattern.compile(
            "(?i)(?:套餐到期(?:时间)?|到期时间|过期时间|expire date|expires)\\s*[:：]\\s*"+
            "(\\d{4}-\\d{2}-\\d{2}(?:[ T]\\d{2}:\\d{2}(?::\\d{2})?)?)\\s*$");
    private static final DateTimeFormatter DATE=DateTimeFormatter.ofPattern("yyyy-MM-dd",Locale.ROOT);
    static Usage parse(String header,String body) {
        Usage u=new Usage();
        if(header!=null) u.fields(header);
        if(body!=null) {
            Matcher m=COMMENT.matcher(body.substring(0,Math.min(body.length(),8192)));
            if(m.find()) u.fields(m.group(1));
        }
        return u;
    }
    private void fields(String header) {
        for(String part:header.split("[;,]")) {
            int eq=part.indexOf('=');
            if(eq<1) continue;
            String value=part.substring(eq+1).trim();
            if(!value.matches("[0-9]{1,19}(?:\\.0+)?")) continue;
            try {
                long n=new BigDecimal(value).longValueExact();
                switch(part.substring(0,eq).trim().toLowerCase(Locale.ROOT)) {
                    case "upload": if(upload<0) upload=n;break;
                    case "download": if(download<0) download=n;break;
                    case "total": if(total<0) total=n;break;
                    case "remaining": if(remaining<0) remaining=n;break;
                    case "expire":
                        if(n>=1_000_000_000_000L)n/=1000;
                        if(expire<0 && n<=253402300799L) expire=n;
                        break;
                }
            } catch(ArithmeticException ignored) {}
        }
    }
    // Some providers publish the remaining allowance as an informational node.
    void notice(String name) {
        if(name==null || name.length()>180) return;
        if(remaining<0 && (total<=0 || used()<0)) {
            Matcher m=LEFT.matcher(name);
            if(m.find()) try {
                int power=m.group(2).isEmpty()?0:"KMGTPE".indexOf(m.group(2).toUpperCase(Locale.ROOT))+1;
                remaining=new BigDecimal(m.group(1)).multiply(BigDecimal.valueOf(1024).pow(power))
                        .setScale(0,java.math.RoundingMode.DOWN).longValueExact();
            } catch(ArithmeticException ignored) {}
        }
        if(expire<0) {
            Matcher m=END.matcher(name);
            if(m.find()) try {
                String s=m.group(1);
                LocalDateTime end=s.length()==10?
                    LocalDate.parse(s).atTime(23,59,59):LocalDateTime.parse(s.replace(' ','T'));
                expire=end.atZone(ZoneId.systemDefault()).toEpochSecond();
            } catch(DateTimeException ignored) {}
        }
    }
    String encode() {
        StringBuilder s=new StringBuilder();
        if(upload>=0)s.append("upload=").append(upload).append(';');
        if(download>=0)s.append("download=").append(download).append(';');
        if(total>=0)s.append("total=").append(total).append(';');
        if(remaining>=0)s.append("remaining=").append(remaining).append(';');
        if(expire>=0)s.append("expire=").append(expire).append(';');
        return s.toString();
    }
    long used() {
        if(upload<0 || download<0)return -1;
        return Long.MAX_VALUE-upload<download?Long.MAX_VALUE:upload+download;
    }
    long left() {
        return total>0 && used()>=0?Math.max(0,total-used()):remaining;
    }
    boolean complete() {
        return left()>=0 && expire>=0;
    }
    // Do not turn a last-known balance into "download 0 B" if a later
    // response only sends one field. Never add counters from different dates.
    boolean canReplace(String saved) {
        if(encode().isEmpty())return false;
        Usage old=parse(saved,null);
        if(left()>=0)return true;
        if(old.left()>=0)return false;
        if(used()>=0)return true;
        if(old.used()>=0)return false;
        return upload>=0 || download>=0 || total>0 ||
                (old.upload<0 && old.download<0 && old.total<=0);
    }
    float fraction() {
        return total>0 && left()>=0?Math.min(1f,(float)left()/total):-1f;
    }
    static String bytes(long n) {
        if(n<0)return "未提供";
        int i=0;double v=n;
        while(v>=1024 && i<6){v/=1024;i++;}
        String[] units={"B","KiB","MiB","GiB","TiB","PiB","EiB"};
        return new DecimalFormat("0.##",DecimalFormatSymbols.getInstance(Locale.ROOT)).format(v)+" "+units[i];
    }
    String summary(){
        if(left()>=0)return "剩余 "+bytes(left());
        if(used()>=0)return "已用 "+bytes(used());
        if(total>0)return "总量 "+bytes(total);
        if(download>=0)return "下载 "+bytes(download);
        if(upload>=0)return "上传 "+bytes(upload);
        return "未提供流量信息";
    }
    String expiry(){
        if(expire<0)return "到期时间未提供";
        if(expire==0)return "无固定到期日";
        Instant t=Instant.ofEpochSecond(expire);
        return DATE.format(t.atZone(ZoneId.systemDefault()))+(t.isAfter(Instant.now())?" 到期":" 已到期");
    }
}
