package dev.folderproxy.app;

import android.text.TextUtils;
import android.view.*;
import android.widget.*;
import org.json.JSONObject;
import java.time.*;
import java.time.format.DateTimeFormatter;
import java.util.Locale;
import static android.view.ViewGroup.LayoutParams.*;

final class SubscriptionCard {
    private static final DateTimeFormatter STAMP=DateTimeFormatter.ofPattern("yyyy-MM-dd HH:mm",Locale.ROOT);
    private static String date(long time) {
        if(time<=0)return "尚未更新";
        return STAMP.format(Instant.ofEpochMilli(time).atZone(ZoneId.systemDefault()));
    }

    static void add(Home h,JSONObject source) {
        Usage u=Usage.parse(source.optString("usage"),null);
        String url=source.optString("url");
        LinearLayout card=h.card();
        card.setPadding(h.dp(17),h.dp(9),h.dp(13),h.dp(16));
        h.click(card,h.paper,20,()->h.sourceMenu(source));
        LinearLayout header=h.layout(false);
        header.setMinimumHeight(h.dp(48));
        header.addView(new Art(h,url.isEmpty()?Art.FILE:Art.SOURCE,h.green),h.dp(22),h.dp(22));
        h.gap(header,9);
        TextView title=h.text(source.optString("label"),16,h.ink,true);
        title.setSingleLine();
        title.setEllipsize(TextUtils.TruncateAt.END);
        h.fill(header,title);
        if(!url.isEmpty()){
            FrameLayout refresh=new FrameLayout(h);
            refresh.setContentDescription("刷新用量 · "+source.optString("label"));
            refresh.addView(new Art(h,Art.REFRESH,h.green),
                    new FrameLayout.LayoutParams(h.dp(20),h.dp(20),Gravity.CENTER));
            h.click(refresh,0,24,()->h.importSource(url,source,null,true));
            header.addView(refresh,h.dp(48),h.dp(48));
        }
        card.addView(header);
        h.gap(card,2);
        boolean low=u.left()==0 || (u.fraction()>=0 && u.fraction()<0.1f);
        int color=low?(h.dark?0xffffb88a:0xffa84519):h.green;
        LinearLayout detail=h.layout(true);
        h.click(detail,0,10,()->details(h,source));
        LinearLayout balance=h.layout(false);
        h.fill(balance,h.text(u.summary(),u.left()>=0?21:16,u.left()>=0?color:h.ink,true));
        if(u.total>0 && u.left()>=0)balance.addView(h.text("共 "+Usage.bytes(u.total),13,h.gray,false));
        detail.addView(balance);
        if(u.fraction()>=0) {
            h.gap(detail,10);
            LinearLayout rail=h.layout(false);
            rail.setBackground(h.box(h.line,6));
            rail.setWeightSum(1);
            if(u.fraction()>0){
                View fill=new View(h);fill.setBackground(h.box(color,6));
                rail.addView(fill,new LinearLayout.LayoutParams(0,MATCH_PARENT,u.fraction()));
            }
            detail.addView(rail,MATCH_PARENT,h.dp(6));
        }
        if(u.used()>=0 || u.expire>=0){
            h.gap(detail,9);
            detail.addView(h.text((u.used()>=0?"已用 "+Usage.bytes(u.used())+"   ·   ":"")+u.expiry(),13,h.gray,false));
        }
        h.gap(detail,7);
        String stamp=source.has("usageTime")?date(source.optLong("usageTime")):
                (url.isEmpty()?date(source.optLong("updated")):"请刷新用量");
        detail.addView(h.text(source.optJSONArray("nodes").length()+" 个节点   ·   "+stamp,12,h.gray,false));
        detail.setMinimumHeight(h.dp(52));
        card.addView(detail);
    }
    static void details(Home h,JSONObject s) {
        Usage u=Usage.parse(s.optString("usage"),null);
        String message="剩余    "+Usage.bytes(u.left())+"\n"+
                "总量    "+(u.total>0?Usage.bytes(u.total):"未提供")+"\n"+
                "已用    "+Usage.bytes(u.used())+"\n"+
                "上传    "+Usage.bytes(u.upload)+"\n"+
                "下载    "+Usage.bytes(u.download)+"\n\n"+u.expiry()+"\n"+
                "用量更新    "+date(s.optLong("usageTime"))+"\n节点更新    "+date(s.optLong("updated"));
        android.app.AlertDialog.Builder dialog=h.alert(s.optString("label"),message)
                .setNegativeButton("关闭",null).setNeutralButton("管理来源",(d,w)->h.sourceMenu(s));
        if(!s.optString("url").isEmpty())
            dialog.setPositiveButton("刷新用量",(d,w)->h.importSource(s.optString("url"),s,null,true));
        dialog.show();
    }
}
