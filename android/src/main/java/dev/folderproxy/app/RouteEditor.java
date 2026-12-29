package dev.folderproxy.app;

import android.app.AlertDialog;
import android.graphics.Color;
import android.view.ViewGroup;
import android.widget.*;
import java.util.*;
import java.util.function.BiConsumer;
import static dev.folderproxy.app.Profile.*;

// Work on a draft; cancelling either picker must not alter routing or the VPN.
final class RouteEditor {
    private final Home h;
    private final Profile profile;
    private final boolean shared;
    private final LinearLayout box;
    private final AlertDialog dialog;
    private final BiConsumer<String,String> commit;
    private String out,front;

    static String summary(Home h,String out,String front){
        try {
            Profile p=h.data;
            List<String> keys=p.path(h.exits,out,front,p.first(p.fallback,p.front));
            if(keys.size()==1)return h.label(out);
            return h.label(keys.get(0))+(keys.size()>2?" → … → ":" → ")+h.label(out);
        }catch(IllegalArgumentException ex){return ex.getMessage();}
    }

    RouteEditor(Home home,String title,boolean shared,String out,String front,BiConsumer<String,String> commit){
        h=home;profile=h.data;this.shared=shared;this.out=out;this.front=front;this.commit=commit;
        box=h.layout(true);
        box.setPadding(h.dp(8),h.dp(8),h.dp(8),0);
        ScrollView scroll=new ScrollView(h);
        scroll.addView(box);
        dialog=new AlertDialog.Builder(h).setTitle(title).setView(scroll)
                .setNegativeButton("取消",null).setPositiveButton("保存",null).show();
        dialog.getButton(-1).setOnClickListener(v->{
            if(!h.editable()||profile!=h.data)return;
            dialog.dismiss();
            this.commit.accept(this.out,this.front);
        });
        render();
    }
    private Map<String,String> options(){
        Map<String,String> opts=new LinkedHashMap<>();
        if(!shared){
            String key=profile.first(profile.fallback,profile.front);
            opts.put("inherit","跟随默认前置  ·  "+(key.isEmpty()?"当前无前置":h.label(key)));
        }
        opts.put("off","关闭前置  ·  只用出口节点");
        opts.put("","节点原配置  ·  "+(profile.nativeFront.containsKey(out)?"使用来源链路":"无前置"));
        for(Map.Entry<String,String> e:h.exits.entrySet()){
            if(proxy(e.getKey())&&!out.equals(e.getKey()))opts.put("via:"+e.getKey(),e.getValue());
        }
        return opts;
    }
    private void render(){
        box.removeAllViews();
        boolean use=proxy(out);
        String sharedKey=shared?profile.first(out,front):profile.first(profile.fallback,profile.front);
        String message;
        boolean valid=true;
        try{
            List<String> keys=profile.path(h.exits,out,front,sharedKey);
            if(shared)profile.validatePaths(h.exits,out,front);
            StringBuilder path=new StringBuilder(use?keys.size()+" 跳 · 连接顺序":h.label(out));
            if(use){
                for(int i=0;i<keys.size();i++)path.append("\n").append(i+1).append("   ").append(h.label(keys.get(i)));
            }else path.append(shared?" · 仅代理策略可使用默认前置":" · 不使用代理节点");
            message=path.toString();
        }catch(IllegalArgumentException bad){message=bad.getMessage();valid=false;}
        TextView preview=h.text(message,14,valid?h.green:Color.rgb(186,65,48),true);
        preview.setPadding(h.dp(14),h.dp(12),h.dp(14),h.dp(12));
        preview.setLineSpacing(h.dp(3),1);
        preview.setBackground(h.box(valid?h.tint:0xffffe9e5,14));
        LinearLayout.LayoutParams lp=new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.setMargins(h.dp(12),0,h.dp(12),0);
        box.addView(preview,lp);
        if(use||shared){
            Map<String,String> opts=options();
            h.row(box,Art.ROUTE,shared?"默认前置":"前置节点",opts.getOrDefault(front,"请重新选择前置"),
                ()->h.choose("选择前置",opts,front,id->{front=id;render();}));
        }
        h.row(box,Art.GLOBE,"最终出口",h.label(out),()->h.choose("选择出口",h.exits,out,id->{
            out=id;
            if(!shared&&!proxy(id))front="off";
            render();
        }));
        dialog.getButton(-1).setEnabled(valid);
    }
}
