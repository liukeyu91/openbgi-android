/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;

import android.app.*;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.*;
import android.graphics.drawable.*;
import android.view.*;
import android.widget.*;

/** Small native UI vocabulary shared by the library and its settings. */
final class Ui {
    static final int BG=0xfff6faf8, PAPER=0xffffffff, INK=0xff17201e, MUTED=0xff495c56,
        LINE=0xffdce6e1, ACCENT=0xff006b58, TINT=0xffc6f1e3, DANGER=0xffba3430,
        SURFACE=0xffe8f2ed, DARK=0xff00382d;
    static int dp(Context c,float value){return Math.round(value*c.getResources().getDisplayMetrics().density);}
    static GradientDrawable shape(Context c,int color,int radius){
        GradientDrawable d=new GradientDrawable();d.setColor(color);d.setCornerRadius(dp(c,radius));return d;
    }
    static GradientDrawable border(Context c,int color,int radius){
        GradientDrawable d=shape(c,color,radius);d.setStroke(dp(c,1),LINE);return d;
    }
    static Drawable touch(Context c,int color,int radius){
        return new RippleDrawable(ColorStateList.valueOf(0x23006b58),shape(c,color,radius),shape(c,PAPER,radius));
    }
    static TextView text(Context c,String value,int size,int color,boolean bold){
        TextView t=new TextView(c);t.setText(value);t.setTextSize(size);t.setTextColor(color);
        t.setFontFeatureSettings("kern");t.setIncludeFontPadding(true);
        t.setTypeface(Typeface.create(bold?"sans-serif-medium":"sans-serif",Typeface.NORMAL));
        t.setLineSpacing(dp(c,3),1);return t;
    }
    static LinearLayout column(Context c){LinearLayout l=new LinearLayout(c);l.setOrientation(LinearLayout.VERTICAL);return l;}
    static LinearLayout row(Context c){LinearLayout l=new LinearLayout(c);l.setGravity(Gravity.CENTER_VERTICAL);return l;}
    static TextView heading(Context c,String title){
        TextView t=text(c,title,30,INK,false);
        t.setTypeface(Typeface.create("sans-serif",Typeface.BOLD));
        t.setAccessibilityHeading(true);
        return t;
    }
    static void space(LinearLayout parent,int height){parent.addView(new View(parent.getContext()),new LinearLayout.LayoutParams(1,dp(parent.getContext(),height)));}
    static Button button(Context c,String label,boolean primary,Runnable action){
        Button b=new Button(c);b.setText(label);b.setTextSize(14);b.setAllCaps(false);b.setLetterSpacing(.01f);
        b.setTypeface(Typeface.create("sans-serif-medium",0));b.setTextColor(primary?PAPER:INK);
        b.setStateListAnimator(null);b.setElevation(0);b.setBackground(touch(c,primary?ACCENT:TINT,28));b.setMinHeight(dp(c,48));b.setMinimumHeight(dp(c,48));
        b.setMinWidth(0);b.setMinimumWidth(0);b.setPadding(dp(c,18),dp(c,8),dp(c,18),dp(c,8));
        b.setOnClickListener(v->action.run());return b;
    }
    static ImageView iconButton(Context c,String name,String description,Runnable action){
        ImageView v=new ImageView(c);v.setImageDrawable(new Icon(name,INK));v.setScaleType(ImageView.ScaleType.FIT_CENTER);
        int pad=dp(c,13);v.setPadding(pad,pad,pad,pad);v.setBackground(touch(c,0x00000000,14));
        v.setContentDescription(description);v.setFocusable(true);v.setOnClickListener(w->action.run());
        v.setLayoutParams(new LinearLayout.LayoutParams(dp(c,48),dp(c,48)));return v;
    }
    static void style(AlertDialog dialog){
        if(dialog.getWindow()!=null)dialog.getWindow().setBackgroundDrawable(shape(dialog.getContext(),BG,28));
        for(int which:new int[]{AlertDialog.BUTTON_POSITIVE,AlertDialog.BUTTON_NEGATIVE,AlertDialog.BUTTON_NEUTRAL}){
            Button b=dialog.getButton(which);if(b!=null){b.setTextColor(new ColorStateList(new int[][]{{android.R.attr.state_enabled},{}},new int[]{ACCENT,0x6117201e}));b.setAllCaps(false);b.setLetterSpacing(0);}
        }
    }
    static void sizePanel(Activity a, Window window) {
        window.setBackgroundDrawableResource(android.R.color.transparent);
        android.util.DisplayMetrics display = a.getResources().getDisplayMetrics();
        window.setLayout(Math.min(dp(a,600),display.widthPixels-dp(a,20)),
            Math.min(dp(a,820),(int)(display.heightPixels*.93f)));
        window.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
    }

    static ImageView glyph(Context c, String name, int color, int size) {
        ImageView icon = new ImageView(c);
        icon.setImageDrawable(new Icon(name, color));
        icon.setLayoutParams(new LinearLayout.LayoutParams(dp(c,size),dp(c,size)));
        icon.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        return icon;
    }

    static void leading(Button button, String icon) {
        Context c = button.getContext();
        Icon image = new Icon(icon, button.getCurrentTextColor());
        image.setBounds(0,0,dp(c,21),dp(c,21));
        button.setCompoundDrawablesRelative(image,null,null,null);
        button.setCompoundDrawablePadding(dp(c,8));
    }

    static void field(EditText edit) {
        Context c = edit.getContext();
        edit.setBackground(border(c,PAPER,14));
        edit.setTextColor(INK);
        edit.setHintTextColor(MUTED);
        edit.setMinHeight(dp(c,50));
        edit.setPadding(dp(c,14),dp(c,10),dp(c,14),dp(c,10));
        edit.setTextSize(16);
    }

    static LinearLayout action(Context c, String icon, String label, int color, Runnable run) {
        LinearLayout row = row(c);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setMinimumHeight(dp(c,56));
        row.setPadding(dp(c,16),dp(c,10),dp(c,16),dp(c,10));
        row.setBackground(touch(c,Color.TRANSPARENT,16));
        row.addView(glyph(c,icon,color == DANGER ? DANGER : ACCENT,23));
        TextView text = text(c,label,16,color,false);
        text.setPadding(dp(c,18),0,0,0);
        row.addView(text,new LinearLayout.LayoutParams(0,-2,1));
        row.setFocusable(true);
        row.setOnClickListener(v -> run.run());
        return row;
    }

    /** A scrollable action sheet on phones and a centered dialog on wide windows. */
    static final class Sheet extends Dialog {
        final LinearLayout items;
        Sheet(Activity activity, String title) {
            super(activity);
            requestWindowFeature(Window.FEATURE_NO_TITLE);
            LinearLayout body = column(activity);
            body.setBackground(shape(activity,BG,28));
            body.setPadding(dp(activity,12),dp(activity,10),dp(activity,12),dp(activity,14));
            LinearLayout bar = row(activity);
            TextView heading = text(activity,title,21,INK,true);
            heading.setAccessibilityHeading(true);
            heading.setMaxLines(2);
            heading.setEllipsize(android.text.TextUtils.TruncateAt.END);
            heading.setPadding(dp(activity,16),dp(activity,6),0,dp(activity,6));
            bar.addView(heading,new LinearLayout.LayoutParams(0,-2,1));
            bar.addView(iconButton(activity,"close",activity.getString(R.string.cancel),this::dismiss));
            body.addView(bar);
            space(body,6);
            ScrollView scroll = new ScrollView(activity);
            items = column(activity);
            scroll.addView(items);
            body.addView(scroll,new LinearLayout.LayoutParams(-1,-2,1));
            setContentView(body);
            setCanceledOnTouchOutside(true);
            Window window = getWindow();
            window.setBackgroundDrawableResource(android.R.color.transparent);
            window.setDimAmount(.36f);
            boolean narrow = activity.getResources().getConfiguration().screenWidthDp < 600;
            if (narrow) window.setGravity(Gravity.BOTTOM);
            window.setLayout(narrow ? -1 : dp(activity,480), -2);
        }
        void add(String icon, String label, Runnable run) {
            add(icon,label,INK,run);
        }
        void add(String icon, String label, int color, Runnable run) {
            items.addView(action(getContext(),icon,label,color,() -> {
                dismiss();
                run.run();
            }));
        }
        void divider() {
            View line = new View(getContext());
            line.setBackgroundColor(LINE);
            LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1,dp(getContext(),1));
            p.setMargins(dp(getContext(),16),dp(getContext(),6),dp(getContext(),16),dp(getContext(),6));
            items.addView(line,p);
        }
    }

    static final class Icon extends Drawable {
        private final String name;private final Paint p=new Paint(3);private final int color;
        Icon(String name,int color){this.name=name;this.color=color;}
        public int getIntrinsicWidth(){return 24;}public int getIntrinsicHeight(){return 24;}
        public void draw(Canvas c){
            Rect b=getBounds();c.save();c.translate(b.left,b.top);c.scale(b.width()/24f,b.height()/24f);
            p.setColor(color);p.setStyle(Paint.Style.STROKE);p.setStrokeWidth(1.65f);p.setStrokeCap(Paint.Cap.ROUND);p.setStrokeJoin(Paint.Join.ROUND);
            Path path=new Path();
            switch(name){
                case "plus":c.drawLine(12,5,12,19,p);c.drawLine(5,12,19,12,p);break;
                case "more":p.setStyle(Paint.Style.FILL);for(int y=5;y<21;y+=7)c.drawCircle(12,y,1.6f,p);break;
                case "search":c.drawCircle(10,10,6,p);c.drawLine(14.5f,14.5f,20,20,p);break;
                case "play":p.setStyle(Paint.Style.FILL);path.moveTo(8,5);path.lineTo(19,12);path.lineTo(8,19);path.close();c.drawPath(path,p);break;
                case "arrow":c.drawLine(5,12,19,12,p);c.drawLine(14,7,19,12,p);c.drawLine(14,17,19,12,p);break;
                case "down":c.drawLine(7,10,12,15,p);c.drawLine(12,15,17,10,p);break;
                case "back":c.drawLine(4,12,20,12,p);c.drawLine(4,12,11,5,p);c.drawLine(4,12,11,19,p);break;
                case "next":c.drawLine(9,6,15,12,p);c.drawLine(15,12,9,18,p);break;
                case "sort":c.drawLine(3,6,21,6,p);c.drawLine(3,12,16,12,p);c.drawLine(3,18,10,18,p);break;
                case "disc":c.drawCircle(12,12,9,p);c.drawCircle(12,12,2,p);c.drawArc(6,6,18,18,185,63,false,p);break;
                case "zip":c.drawRoundRect(5,3,19,21,2,2,p);for(int i=0;i<5;i++)c.drawLine(10+i%2*2,4+i*2,12+i%2*2,4+i*2,p);c.drawRoundRect(10,14,14,18,1,1,p);break;
                case "edit":path.moveTo(4,16);path.lineTo(16,4);path.lineTo(20,8);path.lineTo(8,20);path.lineTo(4,20);path.close();c.drawPath(path,p);c.drawLine(13,7,17,11,p);break;
                case "image":c.drawRoundRect(3,4,21,20,2,2,p);c.drawCircle(8,9,1.4f,p);path.moveTo(4,18);path.lineTo(10,13);path.lineTo(13,16);path.lineTo(17,12);path.lineTo(21,16);c.drawPath(path,p);break;
                case "delete":c.drawLine(3,6,21,6,p);c.drawLine(9,3,15,3,p);c.drawRoundRect(6,6,18,21,2,2,p);c.drawLine(10,10,10,17,p);c.drawLine(14,10,14,17,p);break;
                case "settings":for(int i=0;i<3;i++){int y=5+7*i,x=i==1?15:9;c.drawLine(3,y,x-2,y,p);c.drawLine(x+2,y,21,y,p);c.drawCircle(x,y,2,p);}break;
                case "source":c.drawLine(8,7,3,12,p);c.drawLine(3,12,8,17,p);c.drawLine(16,7,21,12,p);c.drawLine(21,12,16,17,p);c.drawLine(14,4,10,20,p);break;
                case "language":c.drawCircle(12,12,9,p);c.drawOval(8,3,16,21,p);c.drawLine(3,12,21,12,p);break;
                case "time":c.drawCircle(12,12,9,p);c.drawLine(12,7,12,12,p);c.drawLine(12,12,16,14,p);break;
                case "upload":c.drawLine(12,3,12,15,p);c.drawLine(7,8,12,3,p);c.drawLine(17,8,12,3,p);c.drawLine(4,20,20,20,p);break;
                case "check":c.drawCircle(12,12,9,p);c.drawLine(8,12,11,15,p);c.drawLine(11,15,16,9,p);break;
                case "close":c.drawLine(6,6,18,18,p);c.drawLine(18,6,6,18,p);break;
                case "library":c.drawRoundRect(4,4,9,20,1,1,p);c.drawRoundRect(12,4,17,20,1,1,p);c.drawLine(19,5,22,19,p);break;
                case "guide":c.drawRoundRect(4,3,20,21,3,3,p);c.drawLine(8,8,16,8,p);c.drawLine(8,12,16,12,p);c.drawLine(8,16,13,16,p);break;
                case "info":c.drawCircle(12,12,9,p);c.drawLine(12,11,12,17,p);p.setStyle(Paint.Style.FILL);c.drawCircle(12,7,1,p);break;
                case "folder":path.moveTo(3,7);path.lineTo(9,7);path.lineTo(11,9);path.lineTo(21,9);path.lineTo(21,20);path.lineTo(3,20);path.close();c.drawPath(path,p);break;
                case "download":c.drawLine(12,3,12,15,p);c.drawLine(7,10,12,15,p);c.drawLine(17,10,12,15,p);path.moveTo(4,16);path.lineTo(4,21);path.lineTo(20,21);path.lineTo(20,16);c.drawPath(path,p);break;
                default:c.drawRoundRect(4,4,20,20,4,4,p);c.drawLine(9,8,9,16,p);c.drawLine(13,8,17,12,p);c.drawLine(17,12,13,16,p);
            }
            c.restore();
        }
        public void setAlpha(int alpha){p.setAlpha(alpha);}public void setColorFilter(ColorFilter filter){p.setColorFilter(filter);}
        public int getOpacity(){return PixelFormat.TRANSLUCENT;}
    }
}
