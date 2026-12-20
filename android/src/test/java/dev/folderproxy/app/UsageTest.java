package dev.folderproxy.app;

public final class UsageTest {
    private static void check(boolean ok) {if(!ok)throw new AssertionError();}
    public static void main(String[] args) {
        Usage u=Usage.parse("UPLOAD=10;download=90; expire=1893456000000; total=120",null);
        check(u.used()==100 && u.left()==20 && u.expire==1893456000L && u.complete());
        check(Math.abs(u.fraction()-1f/6)<0.001f);
        Usage over=Usage.parse("upload=9223372036854775807;download=20;total=123",null);
        check(over.used()==Long.MAX_VALUE && over.left()==0 && over.fraction()==0);
        Usage invalid=Usage.parse("download=-1;total=not-a-number;upload=9223372036854775808;expire=999999999999",null);
        check(invalid.encode().isEmpty() && invalid.used()==-1 && invalid.left()==-1);
        Usage partial=Usage.parse("total=120, upload=12",null);
        check(partial.left()==-1 && partial.used()==-1 && partial.fraction()==-1 && !partial.complete());
        Usage zero=Usage.parse("upload=0;download=0;total=0;expire=0",null);
        check(zero.used()==0 && zero.left()==-1 && zero.expire==0);
        Usage merged=Usage.parse("upload=1;total=40", "\ufeff # Subscription-Userinfo: upload=0; download=3; total=15\n");
        check(merged.used()==4 && merged.left()==36);
        merged.notice("剩余流量：50 GB");
        check(merged.left()==36);
        Usage n=Usage.parse(null,null);
        n.notice("📊 剩余流量：1.5 GB");
        n.notice("套餐到期: 2032-02-29 23:00");
        check(n.left()==1610612736L && n.expire>0);
        check(Usage.bytes(n.left()).equals("1.5 GiB"));
        check(Usage.parse(n.encode(),null).encode().equals(n.encode()));
        check(Usage.parse("total=100;remaining=120",null).fraction()==1);
        check(!Usage.parse(null,"# Subscription-Userinfo: download=0\n").canReplace(u.encode()));
        check(!Usage.parse("expire=0",null).canReplace(u.encode()));
        check(!Usage.parse(null,null).canReplace(u.encode()));
        check(Usage.parse("remaining=0",null).canReplace(u.encode()));
        check(Usage.parse("download=0",null).canReplace(""));
        check(Usage.parse("upload=0;download=0;total=120",null).canReplace(u.encode()));
        System.out.println("UsageTest OK: counters / quota / header precedence / fallback / round-trip");
    }
}
