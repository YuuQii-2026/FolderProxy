package dev.folderproxy.app;

import android.content.pm.*;
import android.graphics.Typeface;
import android.os.*;
import android.text.*;
import android.util.LruCache;
import android.view.*;
import android.widget.*;
import org.json.*;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.*;
import static android.view.ViewGroup.LayoutParams.*;

// One bounded snapshot, fetched only while the log page is visible.
// ListView reuses its rows; new events don't move a reader away from an older row.
final class LogPanel {
    private static final String[] FILTERS={"全部","代理","直连","拦截","失败"};
    private static final String[] ACTIONS={"","PROXY","DIRECT","REJECT",""};
    private final Home h;
    final LinearLayout panel;
    private final LruCache<String,String> names=new LruCache<>(128);
    private final List<Row> visible=new ArrayList<>();
    private final List<Row> all=new ArrayList<>();
    private final TextView[] chips=new TextView[FILTERS.length];
    private final SimpleDateFormat time=new SimpleDateFormat("HH:mm:ss",Locale.ROOT);
    private TextView clear,empty,summary;
    private LinearLayout filterBar;
    private EditText search;
    private Switch toggle;
    private ListView list;
    private Adapter adapter;
    private boolean enabled,working;
    private String version="",query="";
    private int filter,generation;
    private final Runnable refresh=()->update(Control.LOG,null);

    LogPanel(Home home,LinearLayout panel){this.h=home;this.panel=panel;}

    void show(){
        clear=h.text("清空",15,h.green,true);
        clear.setGravity(Gravity.CENTER);
        h.click(clear,0,18,()->{
            if(!working)h.alert("清空日志？","将删除内存中的所有连接记录。")
                    .setNegativeButton("取消",null)
                    .setPositiveButton("清空",(d,w)->update(Control.CLEAR,null)).show();
        });
        h.bar.addView(clear,h.dp(60),h.dp(48));
        if(toggle==null) build();
        clear.setVisibility(enabled?View.VISIBLE:View.GONE);
        resume();
    }
    private void build(){
        LinearLayout top=h.layout(false);
        top.setPadding(h.dp(17),h.dp(14),h.dp(14),h.dp(14));
        top.setBackground(h.box(h.paper,18));
        LinearLayout title=h.layout(true);
        title.addView(h.text("记录连接",16,h.ink,true));
        h.gap(title,6);
        summary=h.text("正在读取状态…",12,h.gray,false);
        title.addView(summary);
        h.fill(top,title);
        toggle=new Switch(h);
        toggle.setContentDescription("记录连接");
        toggle.setEnabled(false);
        toggle.setMinHeight(h.dp(48));
        toggle.setOnClickListener(v->update(Control.ENABLE,toggle.isChecked()?"1":"0"));
        top.addView(toggle);
        panel.addView(top);
        h.gap(panel,12);
        search=new EditText(h);
        search.setSingleLine();search.setTextSize(14);
        search.setTextColor(h.ink);search.setHintTextColor(h.gray);
        search.setHint("搜索应用、目标、规则或节点");
        search.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        search.setBackground(h.box(h.paper,15));
        search.setPadding(h.dp(15),0,h.dp(12),0);
        search.addTextChangedListener(new TextWatcher(){
            public void beforeTextChanged(CharSequence s,int a,int b,int c){}
            public void onTextChanged(CharSequence s,int a,int b,int c){}
            public void afterTextChanged(Editable e){query=e.toString().trim().toLowerCase(Locale.ROOT);apply(false);}
        });
        panel.addView(search,MATCH_PARENT,h.dp(48));
        filterBar=h.layout(false);
        for(int i=0;i<chips.length;i++){
            TextView chip=h.text(FILTERS[i],14,h.gray,true);
            chip.setGravity(Gravity.CENTER);chip.setMinHeight(h.dp(36));
            chips[i]=chip;h.fill(filterBar,chip);
        }
        panel.addView(filterBar,MATCH_PARENT,h.dp(58));
        list=new ListView(h);
        list.setBackground(h.box(h.paper,18));
        list.setClipToOutline(true);
        list.setDivider(new android.graphics.drawable.ColorDrawable(h.line));list.setDividerHeight(1);
        adapter=new Adapter();list.setAdapter(adapter);
        list.setOnItemClickListener((p,v,i,id)->details(visible.get(i)));
        panel.addView(list,new LinearLayout.LayoutParams(MATCH_PARENT,0,1));
        empty=h.text("",14,h.gray,false);
        empty.setGravity(Gravity.CENTER);empty.setLineSpacing(h.dp(5),1);
        empty.setPadding(h.dp(14),0,h.dp(14),h.dp(40));
        panel.addView(empty,new LinearLayout.LayoutParams(MATCH_PARENT,0,1));
        select(0);
        setEnabled(false);
    }
    private void select(int index) {
        filter=index;
        for(int i=0;i<chips.length;i++){
            int k=i;
            chips[i].setTextColor(i==index?h.green:h.gray);
            chips[i].setSelected(i==index);
            h.click(chips[i],i==index?h.tint:0,18,()->select(k));
        }
        apply(false);
    }
    void resume(){
        if(h.visible && h.page==3 && toggle!=null && !working){
            h.handler.removeCallbacks(refresh);
            h.handler.post(refresh);
        }
    }
    void pause(){
        generation++;
        working=false;
        h.handler.removeCallbacks(refresh);
    }
    private void setEnabled(boolean value){
        enabled=value;
        toggle.setChecked(value);
        search.setVisibility(value?View.VISIBLE:View.GONE);
        filterBar.setVisibility(value?View.VISIBLE:View.GONE);
        clear.setVisibility(value?View.VISIBLE:View.GONE);
        if(!value){
            all.clear();visible.clear();version="";
            if(search.length()>0)search.setText("");
            select(0);
        }
    }
    private void update(String op,String value){
        if(!h.visible || h.page!=3)return;
        h.handler.removeCallbacks(refresh);
        int id=++generation;
        boolean action=!op.equals(Control.LOG);
        if(action) {working=true;toggle.setEnabled(false);}
        String known=action?"":version;
        Home.calls.execute(()->{
            try{
                if(action){
                    Bundle reply=Control.request(h,op,value,null);
                    if(reply.getBoolean("storeError"))throw new IllegalStateException();
                }
                Bundle result=Control.request(h,Control.LOG,known,null);
                byte[] json=result.getByteArray("rows");
                List<Row> rows=new ArrayList<>();
                String tag=known;
                if(json!=null) {
                    JSONObject snapshot=new JSONObject(new String(json,StandardCharsets.UTF_8));
                    tag=result.getString("instance")+":"+snapshot.getString("version");
                    JSONArray events=snapshot.getJSONArray("rows");
                    for(int i=0;i<events.length();i++)rows.add(new Row(events.getJSONObject(i)));
                }
                String fresh=tag;
                h.handler.post(()->{
                    if(id!=generation || !h.visible || h.page!=3)return;
                    working=false;toggle.setEnabled(true);
                    boolean on=result.getBoolean(Control.LOG);
                    if(on!=enabled || action)setEnabled(on);
                    if(result.getBoolean("empty")){
                        all.clear();version="";
                    } else if(on && json!=null){
                        all.clear();all.addAll(rows);version=fresh;
                    }
                    if(json!=null || !on || action || all.isEmpty())apply(!action);
                    // State changes wake the panel via Home's ContentObserver.
                    if(on && result.getInt("state")!=Tunnel.OFF) h.handler.postDelayed(refresh,1500);
                });
            }catch(Exception ex){
                h.handler.post(()->{
                    if(id!=generation || !h.visible)return;
                    working=false;toggle.setEnabled(true);toggle.setChecked(enabled);
                    summary.setText("无法同步，正在重试");
                    if(action)h.toast("操作失败，请重试");
                    h.handler.postDelayed(refresh,2000);
                });
            }
        });
    }
    private void apply(boolean preserve) {
        int position=list.getFirstVisiblePosition();
        View top=list.getChildAt(0);
        int offset=top==null?0:top.getTop();
        Row anchor=preserve && position>0 && position<visible.size()?visible.get(position):null;
        visible.clear();
        int next=-1;
        for(Row r:all){
            if(filter==4?!r.failed:filter>0 && !ACTIONS[filter].equals(r.action))continue;
            if(!query.isEmpty() && !r.index.contains(query))continue;
            if(anchor!=null && anchor.at==r.at && anchor.index.equals(r.index))next=visible.size();
            visible.add(r);
        }
        adapter.notifyDataSetChanged();
        if(next>=0)list.setSelectionFromTop(next,offset);
        else if(anchor==null)list.setSelection(0);
        summary.setText(enabled?"显示 "+visible.size()+" / "+all.size()+" 条  ·  关闭即清空":"关闭时不采集，不写入磁盘");
        list.setVisibility(visible.isEmpty()?View.GONE:View.VISIBLE);
        empty.setVisibility(visible.isEmpty()?View.VISIBLE:View.GONE);
        if(!enabled)empty.setText("开启后可查看哪些应用走了代理\n仅在内存保留最近 240 条记录\n关闭记录即清空，不影响分流");
        else if(!all.isEmpty())empty.setText("没有匹配的连接\n试试其他筛选条件");
        else empty.setText(h.lastState==Tunnel.ON?"正在等待新连接…\n打开需要排查的应用，再回来查看":"日志已开启\n连接 VPN 后开始记录");
    }
    private String name(String id) {
        if(id.isEmpty())return "应用未识别";
        String result=names.get(id);
        if(result!=null)return result;
        try{
            PackageManager pm=h.getPackageManager();
            result=pm.getApplicationLabel(pm.getApplicationInfo(id,0)).toString();
        }catch(PackageManager.NameNotFoundException | RuntimeException e){result=id;}
        names.put(id,result);return result;
    }
    static String rule(String raw) {
        if(raw.equals("Match"))return "默认出口";
        String[] types={"ProcessName","DomainSuffix","DomainKeyword","IPCIDR","DstPort"};
        for(int i=0;i<types.length;i++){
            if(raw.startsWith(types[i]+"(") && raw.endsWith(")"))
                return Profile.KINDS[i]+" · "+raw.substring(types[i].length()+1,raw.length()-1);
        }
        return raw;
    }
    final class Row {
        final long at;
        final String app,title,net,target,rule,action,node,index,stamp;
        final boolean failed;
        final int repeats;
        Row(JSONObject item)throws JSONException{
            at=item.getLong("at");app=item.getString("app");title=name(app);
            net=item.getString("network");target=item.getString("target");
            rule=rule(item.getString("rule"));action=item.getString("action");node=item.optString("node");
            failed=item.optBoolean("failed");
            repeats=item.optInt("repeats");
            stamp=time.format(new Date(at));
            index=(app+" "+title+" "+target+" "+rule+" "+node+" "+net+" "+action).toLowerCase(Locale.ROOT);
        }
        String route(){
            return action.equals("PROXY")?"代理":action.equals("DIRECT")?"直连":"拦截";
        }
    }
    private void details(Row r) {
        String description=r.title+(r.app.isEmpty()||r.title.equals(r.app)?"":"\n"+r.app)+
                "\n\n目标    "+r.target+"\n协议    "+r.net+"\n时间    "+
                android.text.format.DateFormat.format("MM-dd HH:mm:ss",r.at)+
                "\n命中    "+r.rule+"\n出口    "+r.route()+(r.node.isEmpty()?"":" · "+r.node)+
                (r.failed?"\n\n"+(r.repeats>0?"连续 "+(r.repeats+1)+" 次":"")+"拨号失败，不代表已经通过该出口传输。":"");
        android.app.AlertDialog.Builder dialog=h.alert("连接详情",description).setNegativeButton("关闭",null);
        if(r.action.equals("PROXY") && !r.app.isEmpty()) {
            dialog.setPositiveButton("将应用设为直连",(d,w)->{
                if(!h.editable())return;
                h.alert("优先直连？",r.title+" 的新规则将放在第一条，优先于现有代理和拦截策略。请在首页点「应用更改」或重新连接。")
                        .setNegativeButton("取消",null)
                        .setPositiveButton("确认添加",(a,b)->{
                            if(!h.editable())return;
                            h.data.rules.removeIf(old->"PROCESS-NAME".equals(old.optString("kind")) &&
                                    r.app.equals(old.optString("value")) && Profile.DIRECT.equals(old.optString("out")));
                            h.data.rules.add(0,Profile.obj("kind","PROCESS-NAME","value",r.app,
                                    "label",r.title,"out",Profile.DIRECT));h.save();
                        }).show();
            });
        }
        dialog.show();
    }
    private final class Adapter extends BaseAdapter {
        public int getCount(){return visible.size();}
        public Row getItem(int position){return visible.get(position);}
        public long getItemId(int position){return position;}
        public View getView(int pos,View converted,ViewGroup parent){
            Parts p=converted==null?new Parts():(Parts)converted.getTag();
            Row r=getItem(pos);
            int color=r.failed||r.action.equals("REJECT")?(h.dark?0xffffb297:0xffa24426):
                    r.action.equals("PROXY")?h.green:h.gray;
            p.action.setTextColor(color);
            p.action.setText(TextUtils.concat(r.route(),r.failed?"失败":""));
            p.addr.setText(r.target);
            p.stamp.setText(r.stamp);
            p.info.setText(TextUtils.concat(r.title,"  ·  ",r.net,r.repeats>0?"  ·  "+(r.repeats+1)+" 次":"","  ·  ",r.node.isEmpty()?r.rule:r.node));
            return p.view;
        }
    }
    private final class Parts {
        final LinearLayout view=h.layout(true);
        final TextView action=h.text("",13,h.green,true),addr=h.text("",15,h.ink,true),
                stamp=h.text("",12,h.gray,false),info=h.text("",13,h.gray,false);
        Parts(){
            view.setTag(this);view.setPadding(h.dp(14),h.dp(13),h.dp(14),h.dp(13));
            LinearLayout top=h.layout(false);
            top.addView(action);h.gap(top,10);
            addr.setSingleLine();addr.setEllipsize(TextUtils.TruncateAt.MIDDLE);
            h.fill(top,addr);h.gap(top,7);
            stamp.setTypeface(Typeface.MONOSPACE);top.addView(stamp);
            view.addView(top);h.gap(view,6);
            info.setSingleLine();info.setEllipsize(TextUtils.TruncateAt.END);view.addView(info);
        }
    }
}
