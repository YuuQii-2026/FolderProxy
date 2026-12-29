package dev.folderproxy.app;

import android.app.*;
import android.content.*;
import android.content.pm.*;
import android.content.res.Configuration;
import android.database.ContentObserver;
import android.graphics.*;
import android.graphics.drawable.*;
import android.net.*;
import android.os.*;
import android.provider.Settings;
import android.text.*;
import android.view.*;
import android.widget.*;
import org.json.*;
import java.util.*;
import java.util.concurrent.*;
import java.util.function.Consumer;
import static android.view.ViewGroup.LayoutParams.*;
import static dev.folderproxy.app.Profile.*;

public final class Home extends Activity {
    static final String[] TABS={"首页","策略","订阅","日志","设置"};
    static final int[] ICONS={Art.HOME, Art.ROUTE, Art.SOURCE, Art.LOG, Art.SETTINGS};
    static final ExecutorService io=Executors.newSingleThreadExecutor();
    static final ExecutorService calls=Executors.newSingleThreadExecutor();
    final Handler handler=new Handler(Looper.getMainLooper());
    Profile data;
    Map<String,String> exits;
    LinearLayout root,bar,body,nav;
    ScrollView scroll;
    int ink=0xff142a39,gray=0xff586e7f,bg=0xfff3f6f9,paper=Color.WHITE,
            tint=0xffe0f5ef,green=0xff006d59,line=0xffe6ecf0;
    int page,lastState=-1;
    boolean dark,busy,visible,connectedToService;
    Bundle vpn=new Bundle();
    LogPanel logs;
    int pollId;
    TextView up,down,clock;
    String saved;
    private Boolean cardExcluded;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        dark=(getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK)==Configuration.UI_MODE_NIGHT_YES;
        if (dark) {
            ink=0xffe5f0f4;gray=0xffa3b6c3;bg=0xff0d1720;paper=0xff172530;
            tint=0xff173e39;green=0xff81efd0;line=0xff233743;
        }
        getWindow().setStatusBarColor(bg);
        getWindow().setNavigationBarColor(paper);
        if (Build.VERSION.SDK_INT>=30) getWindow().setDecorFitsSystemWindows(false);
        setContentView(R.layout.home);
        root=findViewById(R.id.root);bar=findViewById(R.id.bar);nav=findViewById(R.id.nav);
        body=findViewById(R.id.content);scroll=findViewById(R.id.scroll);
        logs=new LogPanel(this,findViewById(R.id.journal));
        root.setBackgroundColor(bg);nav.setBackgroundColor(paper);
        if (Build.VERSION.SDK_INT>=30) {
            root.setOnApplyWindowInsetsListener((v,i)->{
                Insets s=i.getInsets(WindowInsets.Type.systemBars()|WindowInsets.Type.displayCutout()|WindowInsets.Type.ime());
                int margin=Math.max(0,(v.getWidth()-dp(560))/2);
                v.setPadding(Math.max(s.left,margin),s.top,Math.max(s.right,margin),s.bottom);
                return i;
            });
            root.requestApplyInsets();
        }
        page=state==null?0:state.getInt("page");
        reload();
    }
    @Override protected void onSaveInstanceState(Bundle out) {super.onSaveInstanceState(out);out.putInt("page",page);}
    void reload() {
        io.execute(()->{
            try {
                Profile profile=Profile.read(this);
                runOnUiThread(()->{
                    if (isDestroyed()) return;
                    data=profile;saved=data.json();show(page);
                });
            } catch (Exception e) {
                runOnUiThread(()->{
                    if (!isDestroyed()) alert("无法读取配置","请先检查设备是否已解锁。原配置未覆盖。")
                            .setPositiveButton("重试",(a,b)->reload()).show();
                });
            }
        });
    }
    final ContentObserver observer=new ContentObserver(handler){
        @Override public void onChange(boolean self){if(visible)poll(true);}
    };
    @Override protected void onResume() {
        super.onResume();
        visible=true;
        cardExcluded=null;
        getContentResolver().registerContentObserver(Control.uri(this),false,observer);
        poll(true);
        if(page==3 && data!=null)logs.resume();
    }
    @Override protected void onPause() {
        visible=false;pollId++;
        getContentResolver().unregisterContentObserver(observer);
        handler.removeCallbacks(tick);
        logs.pause();
        super.onPause();
    }
    // API 29–32 dispatch the back button here; newer versions dispatch through
    // the native callback below, leaving home-to-launcher transitions to Android.
    @android.annotation.SuppressLint("GestureBackNavigation")
    @Override public void onBackPressed() {if(page!=0 && data!=null) show(0);else super.onBackPressed();}
    private Runnable removeBack;
    private void backGesture(){
        if(Build.VERSION.SDK_INT<33)return;
        if(page!=0 && removeBack==null){
            android.window.OnBackInvokedCallback back=()->show(0);
            getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                    android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT,back);
            removeBack=()->getOnBackInvokedDispatcher().unregisterOnBackInvokedCallback(back);
        } else if(page==0 && removeBack!=null){
            removeBack.run();
            removeBack=null;
        }
    }

    int dp(int v){return Math.round(v*getResources().getDisplayMetrics().density);}
    GradientDrawable box(int color,int radius) {
        GradientDrawable g=new GradientDrawable();g.setColor(color);g.setCornerRadius(dp(radius));return g;
    }
    void click(View v,int color,int radius,Runnable action) {
        v.setBackground(new RippleDrawable(android.content.res.ColorStateList.valueOf(0x2684adb4),
                box(color,radius),box(Color.WHITE,radius)));
        v.setOnClickListener(x->action.run());
    }
    TextView text(String s,int size,int color,boolean bold) {
        TextView v=new TextView(this);v.setText(s);v.setTextSize(size);v.setTextColor(color);
        v.setIncludeFontPadding(false);v.setGravity(Gravity.CENTER_VERTICAL);
        if(bold) v.setTypeface(Typeface.create("sans-serif-medium",Typeface.NORMAL));
        return v;
    }
    LinearLayout layout(boolean vertical) {
        LinearLayout l=new LinearLayout(this);
        l.setOrientation(vertical?LinearLayout.VERTICAL:LinearLayout.HORIZONTAL);
        l.setGravity(Gravity.CENTER_VERTICAL);return l;
    }
    void gap(LinearLayout parent,int n) {
        if (parent.getOrientation()==LinearLayout.VERTICAL) parent.addView(new Space(this),1,dp(n));
        else parent.addView(new Space(this),dp(n),1);
    }
    void fill(LinearLayout parent,View child) {parent.addView(child,new LinearLayout.LayoutParams(0,WRAP_CONTENT,1));}
    void section(String s) {
        gap(body,21);
        TextView label=text(s,13,gray,true);
        label.setPadding(dp(6),0,0,dp(10));body.addView(label);
    }
    LinearLayout card() {
        LinearLayout c=layout(true);c.setBackground(box(paper,20));body.addView(c);return c;
    }
    void hint(String s) {
        TextView h=text(s,13,gray,false);h.setLineSpacing(dp(3),1);
        h.setPadding(dp(6),dp(10),dp(6),dp(8));body.addView(h);
    }
    void row(LinearLayout parent,int icon,String name,String details,Runnable action) {
        if(parent.getChildCount()>0) {
            View divider=new View(this);divider.setBackgroundColor(line);
            LinearLayout.LayoutParams l=new LinearLayout.LayoutParams(MATCH_PARENT,1);
            l.leftMargin=dp(66);l.rightMargin=dp(16);parent.addView(divider,l);
        }
        LinearLayout r=layout(false);r.setMinimumHeight(dp(72));
        click(r,Color.TRANSPARENT,18,action);r.setPadding(dp(15),dp(14),dp(12),dp(14));
        FrameLayout tile=new FrameLayout(this);tile.setBackground(box(tint,12));
        tile.addView(new Art(this,icon,green),new FrameLayout.LayoutParams(dp(21),dp(21),Gravity.CENTER));
        r.addView(tile,dp(38),dp(38));gap(r,13);
        LinearLayout labels=layout(true);
        TextView title=text(name,16,ink,true);title.setSingleLine();title.setEllipsize(TextUtils.TruncateAt.END);
        labels.addView(title);
        if(!details.isEmpty()) {
            gap(labels,5);
            TextView desc=text(details,13,gray,false);
            desc.setMaxLines(2);desc.setEllipsize(TextUtils.TruncateAt.END);labels.addView(desc);
        }
        fill(r,labels);gap(r,6);r.addView(new Art(this,Art.NEXT,gray),dp(18),dp(18));parent.addView(r);
    }
    void show(int target) {
        page=target;lastState=vpn.getInt("state");
        if(Build.VERSION.SDK_INT>=33)setRecentsScreenshotEnabled(page!=3);
        backGesture();
        scroll.setVisibility(page==3?View.GONE:View.VISIBLE);
        logs.panel.setVisibility(page==3?View.VISIBLE:View.GONE);
        if(page!=3)logs.pause();
        bar.removeAllViews();body.removeAllViews();nav.removeAllViews();
        scroll.scrollTo(0,0);exits=data.exits();
        if(page==0) {
            ImageView mark=new ImageView(this);mark.setImageResource(R.drawable.mark);
            bar.addView(mark,dp(34),dp(34));gap(bar,10);
        }
        fill(bar,text(page==0?"FolderProxy":TABS[page],page==0?23:26,ink,true));
        if(page==0 && connectedToService && lastState==Tunnel.ON) {
            TextView close=text("收起界面",14,green,true);
            close.setGravity(Gravity.CENTER);
            close.setContentDescription("收起界面，保留 VPN 连接");
            click(close,tint,20,this::closePanel);
            bar.addView(close,dp(88),dp(40));
        }
        if(page==1||page==2) {
            FrameLayout f=new FrameLayout(this);
            f.addView(new Art(this,Art.ADD,green),new FrameLayout.LayoutParams(dp(24),dp(24),Gravity.CENTER));
            f.setContentDescription(page==1?"添加策略":"添加订阅");
            click(f,tint,24,()->{if(editable()){if(page==1)addRule();else addSource();}});
            bar.addView(f,dp(48),dp(48));
        }
        for(int i=0;i<TABS.length;i++) {
            int dest=i,color=i==page?green:gray;
            LinearLayout tab=layout(true);tab.setGravity(Gravity.CENTER);
            FrameLayout plate=new FrameLayout(this);
            if(i==page)plate.setBackground(box(tint,18));
            plate.addView(new Art(this,ICONS[i],color),new FrameLayout.LayoutParams(dp(23),dp(23),Gravity.CENTER));
            tab.addView(plate,dp(58),dp(32));gap(tab,4);
            TextView caption=text(TABS[i],12,color,i==page);
            caption.setGravity(Gravity.CENTER);
            tab.addView(caption);
            tab.setSelected(i==page);
            click(tab,Color.TRANSPARENT,20,()->show(dest));fill(nav,tab);
        }
        switch(page) {
            case 0: home();break;
            case 1: policies();break;
            case 2: sources();break;
            case 3: logs.show();break;
            case 4: settings();break;
        }
        if(busy) hint("正在处理，请稍候…");
        if(visible && page==0 && connectedToService && lastState==Tunnel.ON) schedulePoll(0);
    }
    String label(String out){return exits.getOrDefault(out,"节点已失效");}
    void home() {
        boolean active=lastState==Tunnel.ON,changing=!connectedToService||lastState==Tunnel.STARTING||lastState==Tunnel.STOPPING;
        int mint=0xff8cf2d1,pale=0xffc7dce5;
        Art.Sky sky=new Art.Sky(this,active);
        body.addView(sky,MATCH_PARENT,dp(235));
        LinearLayout info=layout(true);info.setGravity(Gravity.TOP);
        info.setPadding(dp(23),dp(25),dp(120),0);
        info.addView(text("●   "+(active?"分流运行中":changing?"正在切换":"本地 VPN"),13,mint,true));
        gap(info,10);
        info.addView(text(!connectedToService?"检查中":new String[]{"未连接","启动中","已连接","停止中"}[lastState],29,Color.WHITE,true));
        gap(info,7);
        clock=text(active?"00:00:00":changing?"请稍候":"轻触开关启动",14,pale,false);
        info.addView(clock);
        sky.addView(info);
        FrameLayout power=new FrameLayout(this);
        power.addView(new Art(this,Art.POWER,active?0xff006451:0xff15344b),
                new FrameLayout.LayoutParams(dp(34),dp(34),Gravity.CENTER));
        power.setContentDescription(active?"停止分流":"启动分流");
        click(power,active?mint:Color.WHITE,40,this::toggle);power.setEnabled(!changing);
        FrameLayout.LayoutParams lp=new FrameLayout.LayoutParams(dp(74),dp(74),Gravity.END|Gravity.TOP);
        lp.rightMargin=dp(28);lp.topMargin=dp(31);sky.addView(power,lp);
        LinearLayout rates=layout(false);
        for(int i=0;i<2;i++) {
            LinearLayout col=layout(true);col.setPadding(dp(23),0,0,0);
            col.addView(text(i==0?"↓   下载":"↑   上传",13,pale,false));gap(col,5);
            TextView v=text("0 B/s",19,Color.WHITE,true);
            if(i==0) down=v; else up=v;
            col.addView(v);fill(rates,col);
        }
        sky.addView(rates,new FrameLayout.LayoutParams(MATCH_PARENT,dp(78),Gravity.BOTTOM));
        String error=vpn.getString("error","");
        if(!error.isEmpty()) hint(error);
        boolean pending=active && !data.revision.equals(vpn.getString("revision",""));
        if(pending) {
            gap(body,12);
            row(card(),Art.REFRESH,"应用更改","配置已保存，点此切换，无需关闭 VPN",this::applyChanges);
        }
        section("路由");
        LinearLayout c=card();
        defaultRow(c);
        row(c,Art.ROUTE,"分流策略",data.rules.isEmpty()?"按应用或目标分配出口":data.rules.size()+" 条规则，按顺序匹配",()->show(1));
        row(c,Art.SOURCE,"节点来源",sourceSummary(),()->show(2));
        if(!pending && data.rules.isEmpty() && DIRECT.equals(data.fallback))
            hint("当前所有流量直连。导入节点后，可在「默认出口」选择代理，或仅为指定应用添加策略。");
        if(!pending && !DIRECT.equals(data.fallback) && !REJECT.equals(data.fallback))
            hint("未命中策略的流量也会走代理。若只想代理指定应用，请把默认出口改为直连。");
        if(active && vpn.getBoolean("lockdown")) hint("系统已开启「阻止未使用 VPN 的连接」。");
        else if(active && vpn.getBoolean("always")) hint("系统已开启「始终开启 VPN」。");
    }
    static String speed(long n){
        if(n<1024)return n+" B/s";
        return String.format(Locale.US,"%.1f %s/s",n<1048576?n/1024d:n/1048576d,n<1048576?"KB":"MB");
    }
    final Runnable tick=()->poll(false);
    void schedulePoll(long delay){
        handler.removeCallbacks(tick);
        if(visible)handler.postDelayed(tick,delay);
    }
    void poll(boolean full) {
        if(!visible)return;
        handler.removeCallbacks(tick);
        int id=++pollId;
        String op=!full && page==0?Control.RATES:Control.STATUS;
        calls.execute(()->{
            try{
                Bundle result=Control.request(this,op,null,null);
                handler.post(()->{
                    if(!visible || id!=pollId)return;
                    int state=result.getInt("state");
                    boolean change=!connectedToService || lastState!=state ||
                            !vpn.getString("error","").equals(result.getString("error","")) ||
                            !vpn.getString("revision","").equals(result.getString("revision","")) ||
                            vpn.getBoolean("always")!=result.getBoolean("always") ||
                            vpn.getBoolean("lockdown")!=result.getBoolean("lockdown");
                    connectedToService=true;
                    vpn=result;
                    if(cardExcluded==null || lastState!=state)updateCard(state);
                    if(data!=null && change && page==0)show(0);
                    if(data!=null && change && page==4)show(4);
                    lastState=state;
                    if(data!=null && change && page==3)logs.resume();
                    if(page==0 && state==Tunnel.ON && data!=null) {
                        String[] s=vpn.getString("speed","0,0").split(",");
                        if(s.length==2) {
                            up.setText(speed(Long.parseLong(s[0])));down.setText(speed(Long.parseLong(s[1])));
                        }
                        long sec=Math.max(0,SystemClock.elapsedRealtime()-vpn.getLong("since"))/1000;
                        clock.setText(String.format(Locale.US,"%02d:%02d:%02d",sec/3600,sec/60%60,sec%60));
                        schedulePoll(vpn.containsKey("speed")?1000:0);
                    } else if(state==Tunnel.STARTING || state==Tunnel.STOPPING) schedulePoll(400);
                });
            }catch(Exception e){
                handler.post(()->{if(visible && id==pollId)schedulePoll(1500);});
            }
        });
    }
    // Finish our own UI task, not the started foreground service. This avoids
    // asking an OEM recent-apps cleaner to close the package on our behalf.
    void closePanel() {
        if(!editable() || !connectedToService || lastState!=Tunnel.ON)return;
        if(isTaskRoot())finishAndRemoveTask();
        else finish();
    }
    void toggle() {
        if(busy || !connectedToService)return;
        if(lastState==Tunnel.ON) {
            if(vpn.getBoolean("always")) {
                alert("系统正在维持 VPN 连接","要停止分流，请在系统 VPN 设置中关闭「始终开启 VPN」。如需恢复普通联网，先关闭「阻止未使用 VPN 的连接」。")
                        .setNegativeButton("取消",null).setPositiveButton("前往设置",(d,i)->openVpnSettings()).show();
                return;
            }
            startService(new Intent(this,Tunnel.class).setAction(Tunnel.STOP));return;
        }
        if(lastState!=Tunnel.OFF)return;
        if(data.rules.isEmpty()&&DIRECT.equals(data.fallback)) {
            alert("尚未选择代理","启动后仅接管网络，所有连接仍直连。可以先添加订阅并选择默认出口。")
                    .setPositiveButton("仍然启动",(a,b)->authorize()).setNeutralButton("选择出口",(a,b)->fallback())
                    .setNegativeButton("取消",null).show();
        } else authorize();
    }
    void applyChanges(){
        if(!editable() || lastState!=Tunnel.ON)return;
        alert("应用已保存的分流配置？","VPN 保持开启。已有网络连接会重置，下载或通话可能短暂中断。")
            .setNegativeButton("取消",null).setPositiveButton("立即应用",(d,i)->{
                if(!editable() || lastState!=Tunnel.ON)return;
                busy=true;
                String revision=data.revision;
                calls.execute(()->{
                    Bundle response;
                    try{response=Control.request(this,Control.APPLY,revision,null);}
                    catch(Exception e){response=new Bundle();}
                    String error=response.getString("result","未能确认结果，请检查连接");
                    Bundle result=response;
                    handler.post(()->{
                        if(isDestroyed())return;
                        busy=false;
                        if(result.containsKey("state"))vpn=result;
                        show(page);
                        toast(error.isEmpty()?"已应用分流配置":error);
                        poll(true);
                    });
                });
            }).show();
    }
    void authorize() {
        Intent ask=VpnService.prepare(this);
        if(ask!=null)startActivityForResult(ask,1);
        else notificationsAndStart();
    }
    void notificationsAndStart(){
        if(Build.VERSION.SDK_INT>=33 &&
                checkSelfPermission(android.Manifest.permission.POST_NOTIFICATIONS)!=PackageManager.PERMISSION_GRANTED &&
                !getPreferences(MODE_PRIVATE).getBoolean("asked",false)){
            getPreferences(MODE_PRIVATE).edit().putBoolean("asked",true).apply();
            requestPermissions(new String[]{android.Manifest.permission.POST_NOTIFICATIONS},3);
            return;
        }
        try{startForegroundService(new Intent(this,Tunnel.class));schedulePoll(300);}
        catch(RuntimeException e){toast("无法启动 VPN，请检查系统权限");}
    }
    @Override public void onRequestPermissionsResult(int code,String[] names,int[] results) {
        super.onRequestPermissionsResult(code,names,results);
        if(code==3)notificationsAndStart();
    }
    @Override protected void onActivityResult(int code,int result,Intent intent) {
        super.onActivityResult(code,result,intent);
        if(result!=RESULT_OK)return;
        if(code==1)notificationsAndStart();
        if(code==2 && intent!=null && intent.getData()!=null && editable()) {
            importSource("",null,intent.getData());
        }
    }

    void toast(String s) {Toast.makeText(this,s,Toast.LENGTH_LONG).show();}
    AlertDialog.Builder alert(String title,String msg) {
        return new AlertDialog.Builder(this).setTitle(title).setMessage(msg);
    }
    void menu(String title,String[] options,Consumer<Integer> action) {
        new AlertDialog.Builder(this).setTitle(title).setItems(options,(a,b)->action.accept(b))
            .setNegativeButton("取消",null).show();
    }
    void input(String title,String hint,Consumer<String> done) {
        EditText field=new EditText(this);field.setSingleLine();field.setHint(hint);field.setTextSize(15);
        field.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_URI|InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        LinearLayout box=layout(true);box.setPadding(dp(20),dp(12),dp(20),0);box.addView(field);
        AlertDialog dlg=new AlertDialog.Builder(this).setTitle(title).setView(box)
                .setPositiveButton("确定",null).setNegativeButton("取消",null).create();
        dlg.show();
        dlg.getButton(-1).setOnClickListener(v->{
            String value=field.getText().toString().trim();
            if(value.isEmpty()){field.setError("不能为空");return;}
            dlg.dismiss();done.accept(value);
        });
    }
    void choose(String title,Map<String,String> choices,String selected,Consumer<String> done) {
        List<String> keys=new ArrayList<>(choices.keySet());
        LinearLayout box=layout(true);box.setPadding(dp(16),dp(6),dp(16),0);
        EditText query=new EditText(this);query.setSingleLine();query.setHint("搜索");query.setTextSize(15);
        box.addView(query);
        ListView list=new ListView(this);
        BaseAdapter adapter=new BaseAdapter(){
            public int getCount(){return keys.size();}
            public String getItem(int pos){return keys.get(pos);}
            public long getItemId(int pos){return pos;}
            public View getView(int pos,View convert,ViewGroup parent){
                String id=keys.get(pos);
                TextView label=convert instanceof TextView?(TextView)convert:text("",15,ink,false);
                boolean current=id.equals(selected);
                label.setMinHeight(dp(52));label.setPadding(dp(8),dp(8),dp(8),dp(8));
                label.setTextColor(current?green:ink);
                label.setText(TextUtils.concat(current?"✓  ":"",choices.get(id)));
                return label;
            }
        };
        list.setAdapter(adapter);
        box.addView(list,MATCH_PARENT,Math.min(dp(340),Math.max(dp(120),getResources().getDisplayMetrics().heightPixels/2)));
        AlertDialog dlg=new AlertDialog.Builder(this).setTitle(title).setView(box).setNegativeButton("取消",null).create();
        query.addTextChangedListener(new TextWatcher(){
            public void beforeTextChanged(CharSequence s,int a,int b,int c){}
            public void onTextChanged(CharSequence s,int a,int b,int c){}
            public void afterTextChanged(Editable e) {
                String q=e.toString().toLowerCase(Locale.ROOT);keys.clear();
                for(String k:choices.keySet())
                    if((choices.get(k)+" "+k).toLowerCase(Locale.ROOT).contains(q))keys.add(k);
                adapter.notifyDataSetChanged();
            }
        });
        list.setOnItemClickListener((p,v,pos,id)->{dlg.dismiss();done.accept(keys.get(pos));});
        dlg.show();
    }
    boolean editable() {
        if(data==null||busy){toast("请等待当前操作完成");return false;}
        return true;
    }
    void save() {
        save(true);
    }
    void save(boolean routingChanged) {
        save(routingChanged,null);
    }
    void save(boolean routingChanged,String success) {
        busy=true;
        if(routingChanged)data.revision=UUID.randomUUID().toString();
        String json=data.json();
        io.execute(()->{
            try {
                Profile.save(this,json);
                runOnUiThread(()->{
                    if(isDestroyed())return;
                    saved=json;busy=false;show(page);
                    if(routingChanged && (lastState==Tunnel.ON || lastState==Tunnel.STARTING)) {
                        toast("已保存，回到首页点「应用更改」生效");
                    } else if(success!=null) toast(success);
                });
            } catch(Exception e){
                runOnUiThread(()->{
                    if(isDestroyed())return;
                    busy=false;
                    try{data=new Profile(saved);show(page);}catch(JSONException bad){reload();}
                    toast("保存失败，未覆盖之前的配置");
                });
            }
        });
    }
    void fallback(){
        if(editable())defaultRoute(data.fallback);
    }
    void defaultRoute(String out){
        new RouteEditor(this,"默认链路",true,out,data.front,(id,f)->{
            if(id.equals(data.fallback)&&f.equals(data.front))return;
            data.fallback=id;data.front=f;save();
        });
    }
    void defaultRow(LinearLayout card){
        String label=RouteEditor.summary(this,data.fallback,data.front);
        if(!proxy(data.fallback)&&data.front.startsWith("via:"))label+="  ·  策略前置："+label(data.front.substring(4));
        row(card,Art.GLOBE,"默认出口与前置",label,this::fallback);
    }
    void policies() {
        hint("从上到下匹配，首条命中即生效。未命中时使用默认出口。");
        if(data.rules.isEmpty()){
            row(card(),Art.ADD,"添加第一条策略","例如：仅让浏览器使用代理",()->{if(editable())addRule();});
        } else {
            LinearLayout c=card();
            int i=0;
            for(JSONObject r:data.rules) {
                int k=Arrays.asList(TYPES).indexOf(r.optString("kind"));
                row(c,k==0?Art.HOME:Art.ROUTE,(++i)+"   "+r.optString("label"),
                        KINDS[k]+"  ·  "+RouteEditor.summary(this,r.optString("out"),r.optString("front")),()->editRule(r));
            }
        }
        section("未命中");
        defaultRow(card());
    }
    void editRule(JSONObject r){
        if(!editable())return;
        int i=data.rules.indexOf(r);
        menu(r.optString("value"),new String[]{"编辑出口与前置","上移","下移","删除策略"},op->{
            if(op==0){
                new RouteEditor(this,"策略链路",false,r.optString("out"),r.optString("front"),(id,f)->{
                    if(id.equals(r.optString("out"))&&f.equals(r.optString("front")))return;
                    data.rules.set(i,obj("kind",r.optString("kind"),"value",r.optString("value"),
                            "label",r.optString("label"),"out",id,"front",f));save();
                });
            }else if(op==3){
                alert("删除策略？",r.optString("label")).setNegativeButton("取消",null)
                        .setPositiveButton("删除",(a,b)->{data.rules.remove(i);save();}).show();
            }else{
                int dest=i+(op==1?-1:1);
                if(dest<0||dest>=data.rules.size()){toast("已到边界");return;}
                Collections.swap(data.rules,i,dest);save();
            }
        });
    }
    void addRule(){
        menu("匹配条件",KINDS,k->{
            if(k==0)pickApp();
            else input(KINDS[k],new String[]{"","example.org","example","192.168.0.0/16","443"}[k],
                    value->route(k,value,value));
        });
    }
    void pickApp(){
        busy=true;
        io.execute(()->{
            PackageManager pm=getPackageManager();
            List<ResolveInfo> apps=pm.queryIntentActivities(new Intent(Intent.ACTION_MAIN)
                    .addCategory(Intent.CATEGORY_LAUNCHER),0);
            apps.sort(new ResolveInfo.DisplayNameComparator(pm));
            Map<String,String> labels=new LinkedHashMap<>();
            for(ResolveInfo app:apps) {
                String id=app.activityInfo.packageName;
                if(!id.equals(getPackageName()))labels.put(id,app.loadLabel(pm).toString());
            }
            runOnUiThread(()->{
                if(isDestroyed())return;
                busy=false;
                Map<String,String> list=new LinkedHashMap<>();
                for(String id:labels.keySet())list.put(id,labels.get(id)+"\n"+id);
                choose("选择应用",list,"",id->route(0,id,labels.get(id)));
            });
        });
    }
    void route(int k,String value,String name) {
        JSONObject r=obj("kind",TYPES[k],"value",value);
        busy=true;
        io.execute(()->{
            String error;
            try {error=Control.request(this,Control.VALIDATE,r.toString(),null).getString("result","校验失败");}
            catch(Exception e){failed("无法校验规则，请重试");return;}
            runOnUiThread(()->{
                if(isDestroyed())return;
                busy=false;
                if(!error.isEmpty()){toast(error);return;}
                choose(name+" 的出口",exits,"",id->{
                    java.util.function.BiConsumer<String,String> commit=(out,front)->{
                        data.rules.add(obj("kind",TYPES[k],"value",value,"label",name,"out",out,"front",front));save();
                    };
                    if(proxy(id))new RouteEditor(this,"策略链路",false,id,"inherit",commit);
                    else commit.accept(id,"off");
                });
            });
        });
    }
    String sourceSummary(){
        if(data.sources.isEmpty())return "添加订阅或导入本地文件";
        String summary=data.sources.size()+" 个来源  ·  "+(exits.size()-2)+" 个节点";
        for(JSONObject s:data.sources) {
            if(data.sources.size()==1 || data.fallback.startsWith(s.optString("id")+"/")){
                Usage usage=Usage.parse(s.optString("usage"),null);
                if(usage.left()>=0 || usage.used()>=0)return summary+"  ·  "+usage.summary();
            }
        }
        return summary;
    }
    void sources(){
        for(JSONObject s:data.sources) {
            SubscriptionCard.add(this,s);
            gap(body,12);
        }
        if(!data.sources.isEmpty())section("添加来源");
        LinearLayout buttons=card();
        row(buttons,Art.ADD,"添加订阅","使用 HTTPS 订阅链接",()->{if(editable())url();});
        row(buttons,Art.FILE,"导入本地文件","Clash / Mihomo YAML 或 JSON",()->{if(editable())file();});
        hint("余量来自订阅方，不是手机实时计数。点刷新只更新用量，点来源可更新节点。仅导入 proxies，不使用订阅中的规则。");
    }
    void addSource(){menu("添加来源",new String[]{"HTTPS 订阅","导入文件"},i->{if(i==0)url();else file();});}
    void url(){
        input("添加 HTTPS 订阅","https://",s->{
            Uri uri=Uri.parse(s);
            if(!"https".equalsIgnoreCase(uri.getScheme())||TextUtils.isEmpty(uri.getHost())||uri.getUserInfo()!=null) {
                toast("请填写完整的 HTTPS 链接");return;
            }
            importSource(s,null,null);
        });
    }
    void file(){
        startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*"),2);
    }
    void sourceMenu(JSONObject source){
        if(!editable())return;
        String link=source.optString("url");
        menu(source.optString("label"),link.isEmpty()?new String[]{"选择默认节点","重命名","删除来源","用量详情"}:
                new String[]{"选择默认节点","重命名","删除来源","用量详情","更新节点和用量"},op->{
            String id=source.optString("id");
            if(op==0) {
                Map<String,String> opts=new LinkedHashMap<>();
                for(String key:exits.keySet())if(key.startsWith(id+"/"))opts.put(key,exits.get(key));
                choose("设为默认出口",opts,data.fallback,this::defaultRoute);
            }else if(op==1) {
                input("来源名称","输入便于识别的名称",name->{
                    try{source.put("label",name);save(data.uses(id));}catch(JSONException e){toast("名称无效");}
                });
            }else if(op==2){
                if(data.uses(id)){toast("请先更换正在引用该来源的前置或出口");return;}
                alert("删除来源？","将同时删除该来源的所有节点。").setPositiveButton("删除",(a,b)->{
                    data.sources.remove(source);save(false);
                }).setNegativeButton("取消",null).show();
            }else if(op==3)SubscriptionCard.details(this,source);
            else importSource(link,source,null);
        });
    }
    void importSource(String link,JSONObject existing,Uri uri) {
        importSource(link,existing,uri,false);
    }
    void importSource(String link,JSONObject existing,Uri uri,boolean usageOnly) {
        if(!editable())return;
        busy=true;show(page);
        io.execute(()->{
            try {
                Download download=uri==null?Profile.fetch(link,usageOnly):
                        new Download(Profile.load(getContentResolver().openInputStream(uri)),null);
                Usage usage=download.usage;
                JSONArray nodes=new JSONArray();
                if(!usageOnly || !usage.complete()) {
                    String raw=Control.extract(this,download.body);
                    if(!raw.startsWith("[")){
                        if(!usageOnly){failed(raw);return;}
                    }else{
                        JSONArray parsed=new JSONArray(raw);
                        for(int i=0;i<parsed.length();i++){
                            JSONObject node=parsed.getJSONObject(i);
                            usage.notice(node.optString("name"));
                            if(!usageOnly)nodes.put(node);
                        }
                    }
                }
                String previous=existing==null?"":existing.optString("usage");
                boolean keep=!previous.isEmpty() && !usage.canReplace(previous);
                if(usageOnly && (keep || usage.encode().isEmpty())){
                    failed(keep?"本次用量信息不完整，已保留上次数据":"订阅方未提供用量信息");return;
                }
                runOnUiThread(()->{
                    if(isDestroyed())return;
                    long now=System.currentTimeMillis();
                    if(usageOnly){
                        try {
                            existing.put("usage",usage.encode()).put("usageTime",now);
                            save(false,"订阅用量已刷新");
                        }catch(JSONException e){failed("用量更新失败");}
                        return;
                    }
                    String id=existing==null?UUID.randomUUID().toString():existing.optString("id");
                    String name=existing!=null?existing.optString("label"):
                            (uri==null?Uri.parse(link).getHost():"本地文件")+" · "+(data.sources.size()+1);
                    JSONObject next=obj("id",id,"url",link,"label",name,"nodes",nodes,"updated",now,
                            "usage",keep?previous:usage.encode(),"usageTime",keep?existing.optLong("usageTime"):now);
                    if(existing==null)data.sources.add(next);
                    else{
                        int i=data.sources.indexOf(existing);data.sources.set(i,next);
                        Map<String,String> updated=data.exits();
                        try{data.validatePaths(updated,data.fallback,data.front);}
                        catch(IllegalArgumentException e){
                            data.sources.set(i,existing);data.exits();failed(e.getMessage()+"，已保留旧配置");return;
                        }
                    }
                    save(existing!=null && data.uses(id) &&
                            !existing.optJSONArray("nodes").toString().equals(nodes.toString()),
                            existing==null?"已导入 "+nodes.length()+" 个节点":keep?"节点已更新，用量保留上次数据":"节点和用量已更新");
                });
            }catch(Exception | LinkageError e){failed(usageOnly?"用量刷新失败，请检查订阅和网络。原数据未更改。":"导入失败，请检查网络、文件格式及大小（最多 4 MB）");}
        });
    }
    void failed(String message){
        runOnUiThread(()->{if(!isDestroyed()){busy=false;show(page);toast(message);}});
    }
    private static boolean colorOS() {
        String vendor=(Build.BRAND+" "+Build.MANUFACTURER).toLowerCase(Locale.ROOT);
        return vendor.contains("oneplus") || vendor.contains("oppo") || vendor.contains("一加");
    }
    private boolean restricted(){
        return getSystemService(ActivityManager.class).isBackgroundRestricted();
    }
    private boolean protectCard(){
        return getPreferences(MODE_PRIVATE).getBoolean("protectCard",false);
    }
    // Only change the task rooted at our own launcher. Keep the launcher,
    // VPN notification, Android's VPN entry and the stop switch available.
    private void updateCard(int state){
        boolean exclude=state==Tunnel.ON && protectCard();
        if(Boolean.valueOf(exclude).equals(cardExcluded))return;
        cardExcluded=exclude;
        try {
            for(ActivityManager.AppTask task:getSystemService(ActivityManager.class).getAppTasks()){
                ActivityManager.RecentTaskInfo info=task.getTaskInfo();
                if(info.taskId!=getTaskId() || !getComponentName().equals(info.baseActivity))continue;
                boolean hidden=(info.baseIntent.getFlags() & Intent.FLAG_ACTIVITY_EXCLUDE_FROM_RECENTS)!=0;
                if(hidden!=exclude)task.setExcludeFromRecents(exclude);
                return;
            }
        } catch(RuntimeException ignored) {}
        if(exclude)toast("系统未允许隐藏卡片，请改用首页「收起界面」");
    }
    void cardSettings(){
        boolean enabled=protectCard();
        alert("防误清理","连接期间不在最近任务中显示 FolderProxy 卡片，避免上划误清理。仍可从桌面或通知打开，手动断开后恢复显示。\n\n这不能阻止系统强制结束应用。")
                .setNegativeButton("取消",null)
                .setPositiveButton(enabled?"关闭":"开启",(d,i)->{
                    getPreferences(MODE_PRIVATE).edit().putBoolean("protectCard",!enabled).apply();
                    updateCard(lastState);
                    show(4);
                }).show();
    }
    void settings(){
        LinearLayout c=card();
        String guide=colorOS()?"ColorOS · 后台活动与自启动":"独立 VPN 进程 · 后台权限与自启动";
        row(c,Art.REFRESH,"后台常驻",restricted()?"系统已限制后台运行，点此查看设置":
                vpn.getBoolean("always") && lastState==Tunnel.ON?"系统已开启「始终开启 VPN」":guide,this::background);
        row(c,Art.HOME,"防误清理",protectCard()?"已开启 · 连接时隐藏最近任务卡片":"已关闭 · 上划卡片会断线时开启",this::cardSettings);
        row(c,Art.SHIELD,"系统断网保护","始终开启 VPN · 阻止无 VPN 连接",this::vpnSettings);
        row(c,Art.GLOBE,"校园网认证",data.portal.isEmpty()?"自动识别系统登录页 · 设置域名关键词":
                "Wi-Fi 直连 · "+data.portal,this::portal);
        row(c,Art.GLOBE,"网络与 DNS","IPv4 · Fake-IP · DNS over HTTPS",()->
            alert("网络与 DNS","应用流量进入本地 VPN，IPv6 默认阻断。默认使用 223.5.5.5 和 1.1.1.1 的 DoH，独立于节点直连。校园网认证直连使用 Wi-Fi 解析。应用归属识别失败时会继续匹配后续规则。")
                    .setPositiveButton("知道了",null).show());
        section("关于");
        row(card(),Art.FILE,"FolderProxy","0.3.0  ·  Mihomo 1.19.34",()->
            alert("FolderProxy","Java 原生界面与 Mihomo 内核。\n配置信息使用 Android Keystore 加密存储。\n\nMihomo © MetaCubeX  ·  GPLv3")
                    .setPositiveButton("关闭",null).setNeutralButton("开源许可",(a,b)->startActivity(
                        new Intent(Intent.ACTION_VIEW,Uri.parse("https://github.com/MetaCubeX/mihomo/blob/v1.19.34/LICENSE")))).show());
        hint("日志默认关闭，只保存在内存里。修改策略后，在首页点「应用更改」或重新连接。");
    }
    void portal(){
        EditText field=new EditText(this);
        field.setSingleLine();
        field.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_URI|InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        field.setHint("域名关键词或 IPv4 地址");
        field.setText(data.portal);
        field.selectAll();
        LinearLayout box=layout(true);
        box.setPadding(dp(20),dp(8),dp(20),0);
        box.addView(field);
        AlertDialog dlg=alert("校园网认证","Wi-Fi 尚未通过验证时，自动识别系统登录页。若仍空白，填写认证域名中有辨识度的一段，留空恢复自动识别。\n\n仅对已判为直连的 TCP 连接生效。匹配的域名会在所有 Wi-Fi 下使用该网络解析和连接。")
                .setView(box).setPositiveButton("保存",null).setNegativeButton("取消",null).show();
        dlg.getButton(-1).setOnClickListener(v->{
            String value=field.getText().toString().trim().toLowerCase(Locale.ROOT);
            if(!value.isEmpty() && (!value.matches("[a-z0-9][a-z0-9.-]{1,251}[a-z0-9]") ||
                    value.contains("..") || (value.matches("[0-9.]+") && !android.util.Patterns.IP_ADDRESS.matcher(value).matches()))){
                field.setError("请输入至少 3 个字符的域名关键词或完整 IPv4，不含网址和端口");
                return;
            }
            dlg.dismiss();
            if(!value.equals(data.portal)){data.portal=value;save();}
        });
    }
    void background(){
        boolean notice=getSystemService(NotificationManager.class).areNotificationsEnabled();
        boolean color=colorOS();
        String always=lastState!=Tunnel.ON?"连接后可检查":vpn.getBoolean("always")?"已开启":"未开启";
        String guide="始终开启 VPN："+always+(restricted()?"\n系统限制了后台运行":"")+
                (notice?"":"\n通知未开启，可在应用信息中允许")+
                "\n\n上划卡片会断线？请改用首页「收起界面」，或在设置开启「防误清理」。"+
                "\n\n在「应用信息 → "+(color?"耗电管理":"电池")+"」允许后台活动。"+
                (color?"检查自启动权限；用一键清理时可锁定任务卡片。":"")+
                "\n\n在「VPN 设置」点 FolderProxy 旁的齿轮，开启「始终开启 VPN」让系统按需重连。不需要开启断网保护。";
        AlertDialog dialog=alert(color?"后台常驻 · ColorOS":"后台常驻",guide)
            .setNegativeButton("关闭",null).setNeutralButton("VPN 设置",(a,b)->openVpnSettings())
            .setPositiveButton("应用信息",(a,b)->{
                try{startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,Uri.parse("package:"+getPackageName())));}
                catch(ActivityNotFoundException e){startActivity(new Intent(Settings.ACTION_SETTINGS));}
            }).show();
        if(Build.VERSION.SDK_INT>=30)io.execute(()->{
            String reason=lastVpnExit();
            handler.post(()->{
                if(!isDestroyed() && dialog.isShowing())dialog.setMessage(guide+"\n\n"+reason);
            });
        });
    }
    private String lastVpnExit(){
        if(Build.VERSION.SDK_INT<30)return "";
        // The provider can run while disconnected. Report a process exit,
        // never claim it was a tunnel failure or collect the stack trace.
        try {
            String name=getPackageName()+":vpn";
            for(ApplicationExitInfo exit:getSystemService(ActivityManager.class)
                    .getHistoricalProcessExitReasons(getPackageName(),0,20)) {
                if(!name.equals(exit.getProcessName()))continue;
                String reason;
                switch(exit.getReason()){
                    case ApplicationExitInfo.REASON_USER_REQUESTED: reason="清理或停止请求";break;
                    case ApplicationExitInfo.REASON_LOW_MEMORY: reason="内存不足";break;
                    case ApplicationExitInfo.REASON_CRASH: reason="应用崩溃";break;
                    case ApplicationExitInfo.REASON_CRASH_NATIVE: reason="原生代码崩溃";break;
                    case ApplicationExitInfo.REASON_ANR: reason="应用无响应";break;
                    case ApplicationExitInfo.REASON_SIGNALED: reason="系统信号 "+exit.getStatus();break;
                    case ApplicationExitInfo.REASON_PACKAGE_UPDATED: reason="应用更新";break;
                    default: reason="系统原因码 "+exit.getReason();
                }
                return "最近一次 VPN 进程退出（不一定是断线）\n"+
                        android.text.format.DateFormat.format("MM-dd HH:mm",exit.getTimestamp())+" · "+reason;
            }
        }catch(RuntimeException ignored){}
        return "暂无可用的 VPN 进程退出记录";
    }
    void openVpnSettings(){
        try{startActivity(new Intent(Settings.ACTION_VPN_SETTINGS));}
        catch(ActivityNotFoundException e){startActivity(new Intent(Settings.ACTION_SETTINGS));}
    }
    void vpnSettings(){
        alert("系统断网保护","在系统 VPN 设置中，点开 FolderProxy 旁的齿轮，开启「始终开启 VPN」和「阻止未使用 VPN 的连接」。此后 VPN 未就绪时，其他应用可能无法上网。")
            .setNegativeButton("取消",null).setPositiveButton("前往设置",(a,b)->openVpnSettings()).show();
    }
}
