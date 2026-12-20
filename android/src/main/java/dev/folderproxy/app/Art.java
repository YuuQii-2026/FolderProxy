package dev.folderproxy.app;

import android.content.Context;
import android.graphics.*;
import android.view.View;
import android.widget.FrameLayout;

// Draw the small icon set on a common 24-unit grid; no icon font or bitmaps.
final class Art extends View {
    static final int HOME=0, ROUTE=1, SOURCE=2, SETTINGS=3, POWER=4,
            NEXT=5, ADD=6, SHIELD=7, GLOBE=8, FILE=9, REFRESH=10, TICK=11, LOG=12;
    private final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path=new Path();
    private final int kind;
    public Art(Context c){this(c,HOME,0xff006d59);}
    Art(Context c,int k,int color) {
        super(c);kind=k;
        p.setColor(color);p.setStyle(Paint.Style.STROKE);
        p.setStrokeCap(Paint.Cap.ROUND);p.setStrokeJoin(Paint.Join.ROUND);
        p.setStrokeWidth(1.8f);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
    }
    @Override protected void onDraw(Canvas c) {
        float scale=Math.min(getHeight(),getWidth())/24f;
        c.translate((getWidth()-scale*24)/2,(getHeight()-scale*24)/2);
        c.scale(scale,scale);
        path.rewind();
        switch(kind) {
            case HOME:
                path.moveTo(3,10);path.lineTo(12,3);path.lineTo(21,10);path.lineTo(21,19);
                path.quadTo(21,21,19,21);path.lineTo(5,21);path.quadTo(3,21,3,19);path.close();
                c.drawLine(10,16,14,16,p);break;
            case ROUTE:
                c.drawCircle(5,18,2.5f,p);c.drawCircle(19,6,2.5f,p);
                path.moveTo(7.5f,18);path.lineTo(14,18);path.cubicTo(19,18,19,12,14,12);
                path.lineTo(10,12);path.cubicTo(5,12,5,6,10,6);path.lineTo(16.5f,6);break;
            case SOURCE:
                path.moveTo(2,7);path.lineTo(12,2.5f);path.lineTo(22,7);path.lineTo(12,11.5f);path.close();
                for (int y=12;y<=17;y+=5) {path.moveTo(2,y);path.lineTo(12,y+4.5f);path.lineTo(22,y);}
                break;
            case SETTINGS:
                for(int y=7;y<=17;y+=10) {
                    int x=y==7?9:15;
                    c.drawLine(3,y,x-3,y,p);c.drawCircle(x,y,3,p);c.drawLine(x+3,y,21,y,p);
                }break;
            case POWER:
                c.drawArc(3,3,21,21,-55,290,false,p);c.drawLine(12,2,12,11,p);break;
            case NEXT: path.moveTo(9,6);path.lineTo(15,12);path.lineTo(9,18);break;
            case ADD: c.drawLine(5,12,19,12,p);c.drawLine(12,5,12,19,p);break;
            case SHIELD:
                path.moveTo(12,2);path.lineTo(20,5);path.lineTo(20,11);path.quadTo(20,18,12,22);
                path.quadTo(4,18,4,11);path.lineTo(4,5);path.close();
                path.moveTo(9,12);path.lineTo(11,14);path.lineTo(15,10);break;
            case GLOBE:
                c.drawCircle(12,12,9,p);c.drawOval(8,3,16,21,p);c.drawLine(3,12,21,12,p);break;
            case FILE:
                c.drawRoundRect(5,2,19,22,3,3,p);c.drawLine(9,9,15,9,p);c.drawLine(9,14,14,14,p);break;
            case REFRESH:
                c.drawArc(4,4,20,20,-30,298,false,p);path.moveTo(9,1);path.lineTo(12,4);path.lineTo(9,7);break;
            case TICK: path.moveTo(4,13);path.lineTo(10,18);path.lineTo(20,6);break;
            case LOG:
                c.drawRoundRect(3,3,21,21,5,5,p);
                path.moveTo(5.5f,12);path.lineTo(9,12);path.lineTo(11,7);
                path.lineTo(14,17);path.lineTo(16,12);path.lineTo(18.5f,12);break;
        }
        c.drawPath(path,p);
    }

    static class Sky extends FrameLayout {
        private final Paint p=new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Paint ink=new Paint(Paint.ANTI_ALIAS_FLAG);
        private final Path line=new Path();
        private final boolean on;
        private final float d;
        private final Path path=new Path();
        public Sky(Context c){this(c,false);}
        Sky(Context c,boolean active) {
            super(c);on=active;d=getResources().getDisplayMetrics().density;
            setWillNotDraw(false);
        }
        @Override protected void onSizeChanged(int w,int h,int a,int b) {
            p.setShader(new LinearGradient(0,0,w,h,0xff122439,on?0xff006f69:0xff24495f,Shader.TileMode.CLAMP));
            path.reset();
            path.addRoundRect(0,0,w,h,26*d,26*d,Path.Direction.CW);
        }
        @Override protected void onDraw(Canvas c) {
            c.save();c.clipPath(path);c.drawPath(path,p);
            c.scale(d,d);
            float w=getWidth()/d,h=getHeight()/d;
            ink.setStyle(Paint.Style.STROKE);ink.setStrokeWidth(.85f);
            for (int i=0;i<24;i++) {
                line.reset();line.moveTo(-8,119+i*2);
                line.cubicTo(w*.48f,87+i*4.5f,w*.59f,216-i*1.8f,w+5,92+i*3.1f);
                ink.setColor(Color.argb(75-i*2,117,231,218));c.drawPath(line,ink);
            }
            ink.setColor(0x24b7f9e5);
            c.drawCircle(w-65,68,52,ink);
            ink.setStyle(Paint.Style.FILL);
            ink.setColor(0x19b7f9e5);c.drawCircle(w-65,68,44,ink);
            ink.setColor(0x35ffffff);c.drawRect(w/2,h-57,w/2+1,h-19,ink);
            c.restore();
        }
    }
}
