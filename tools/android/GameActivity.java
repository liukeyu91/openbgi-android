/* SPDX-License-Identifier: GPL-2.0-only */
package org.openbgi.port;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Button;
import android.widget.HorizontalScrollView;
import android.hardware.input.InputManager;
import android.view.InputDevice;
import android.view.ViewConfiguration;
import android.view.Gravity;
import android.view.Choreographer;
import android.media.AudioManager;
import java.nio.charset.StandardCharsets;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowManager;
import android.widget.Toast;
import java.io.File;
import java.io.IOException;
import java.util.Properties;

/** A single session in :engine. Android UI never calls into the VM directly. */
public final class GameActivity extends Activity implements SurfaceHolder.Callback, InputManager.InputDeviceListener {
    static { System.loadLibrary("openbgi"); }
    static final String UPSTREAM = "upstream";
    static final String PLAN_TOKEN = "launchPlan", ENTRY_ID = "entryId";
    private final Object preparationMonitor = new Object();
    private volatile boolean destroyed;
    private Thread preparationWorker;
    private PreparedLaunch pendingLaunch;
    private boolean ready, resumed, focused, surfaceReady, framePosted;
    private SurfaceView surface;
    private GameSettings settings;
    private PreparedLaunch activeLaunch;
    private TouchInput touch;
    private VirtualMouse virtualMouse;
    private View mouseCursor;
    private boolean virtualMouseOn;
    private InputKeys keys;
    private InputManager inputManager;
    private int canvasW=1280,canvasH=720,mouseButtons;
    private GameAudioFocus audioFocus;
    private LinearLayout interruption;
    private TextView interruptionText;
    private Button skipButton;
    private Button mouseButton;
    private TextInput textInput;
    private AlertDialog messageDialog;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private native void nativeInputResult(int serial, byte[][] values, int month, int day);
    private native void nativeDialogResult(int serial, int result);
    private native void nativeEditChanged(byte[] text, int revision, boolean ime);
    private native boolean nativeCreate(String internal, String external, int scaleMode,long sessionEpoch,boolean upstream,
        String plannedProfile,String plannedEncoding,String plannedLanguage,String plannedProduct,
        int specifiedCaps,int enabledCaps,int displayMask);
    private native void nativeFontFamily(String family);
    private native void nativeSurface(Surface surface);
    private native void nativeVsync();
    private native int nativeAudioStatus();
    private native int nativeMovieStatus();
    private boolean audioWarningShown;
    private boolean movieWarningShown;
    private final Runnable audioCheck = new Runnable() {
        public void run() {
            if(!ready || !resumed)return;
            int status=nativeAudioStatus();
            if(status<0 && !audioWarningShown) {
                audioWarningShown=true;
                Toast.makeText(GameActivity.this,getString(R.string.audio_output_error),Toast.LENGTH_LONG).show();
            } else if(status>0)audioWarningShown=false;
            int movie=nativeMovieStatus();
            if(movie<0&&!movieWarningShown){movieWarningShown=true;Toast.makeText(GameActivity.this,getString(R.string.movie_skipped),Toast.LENGTH_LONG).show();}
            else if(movie>=0)movieWarningShown=false;
            ui.postDelayed(this,1000);
        }
    };
    private final Choreographer.FrameCallback frames = time -> onFrame();
    private boolean rendering() { return ready && resumed && surfaceReady && audioFocus!=null && audioFocus.running(); }
    private void onFrame() {
        framePosted=false;
        if(rendering()) { nativeVsync(); updateFrames(); }
    }
    private void updateFrames() {
        if(rendering() && !framePosted) { framePosted=true;Choreographer.getInstance().postFrameCallback(frames); }
        else if(!rendering() && framePosted) { framePosted=false;Choreographer.getInstance().removeFrameCallback(frames); }
    }
    private native void nativeState(boolean resumed, boolean focused);
    private native void nativeDestroy();
    private native void nativeKey(int action, int key, int repeat);
    private native void nativePointer(int action,int button,float x,float y,float wheel,int width,int height);

    @Override protected void attachBaseContext(android.content.Context base){super.attachBaseContext(AppLanguage.wrap(base));}
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_PAN);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_FULLSCREEN | WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        LinearLayout loading = Ui.column(this);
        loading.setBackgroundColor(0xff101c19);
        loading.setGravity(Gravity.CENTER);
        android.widget.ImageView logo = new android.widget.ImageView(this);
        logo.setImageResource(R.drawable.ic_launcher);
        loading.addView(logo,new LinearLayout.LayoutParams(Ui.dp(this,56),Ui.dp(this,56)));
        Ui.space(loading,16);
        loading.addView(Ui.text(this,getString(R.string.verifying_launch),16,0xffe0eee9,true),
            new LinearLayout.LayoutParams(-2,-2));
        Ui.space(loading,12);
        android.widget.ProgressBar bar = new android.widget.ProgressBar(this,null,android.R.attr.progressBarStyleHorizontal);
        bar.setIndeterminate(true);
        bar.setIndeterminateTintList(android.content.res.ColorStateList.valueOf(Ui.TINT));
        loading.addView(bar,new LinearLayout.LayoutParams(Ui.dp(this,180),-2));
        setContentView(loading);
        final String token=getIntent().getStringExtra(PLAN_TOKEN), entryId=getIntent().getStringExtra(ENTRY_ID);
        final boolean upstream=BuildFeatures.DUAL_CORE && getIntent().getBooleanExtra(UPSTREAM,false);
        preparationWorker=new Thread(()->prepareLaunch(token,entryId,upstream),"launch-plan-verification");
        preparationWorker.start();
    }
    /** Locks belong to the worker until atomically handed to the UI (or destroyed). */
    private static final class PreparedLaunch implements AutoCloseable {
        File game,storage,data,external;
        GameSettings settings;
        LaunchPlan plan;
        GameDataLock saveLock,patchLock;

        void lockData() throws IOException {
            if (DirectGame.linked(game) || ContainerGame.linked(game)) {
                saveLock = GameDataLock.acquire(game);
                return;
            }
            if (!game.equals(storage)) patchLock = GameDataLock.acquire(game);
            saveLock = GameDataLock.acquire(storage);
        }

        void prepareData() throws IOException {
            if (ContainerGame.linked(game)) {
                data = ContainerGame.data(game);
                if (data == null) data = ContainerGame.data(game, null);
            } else {
                data = DirectGame.data(game, storage);
            }
            SaveRestore.recover(data);
            settings = TranslationRuntime.prepare(game, storage);
        }

        void verify(boolean upstream, Properties saved) throws IOException {
            try (ResourceLayers layers = ResourceLayers.of(game, storage)) {
                plan = LaunchPlan.verify(layers, settings, upstream, new NativeProgramInspector(), saved);
            }
            // Resolved defaults are session-only. Leave the player's choices on disk.
            settings.encoding = plan.encoding;
            settings.archiveLanguage = plan.archiveLanguage;
            settings.profile = plan.profile;
        }

        @Override public void close(){
            if(saveLock!=null)saveLock.close();
            if(patchLock!=null)patchLock.close();
        }
    }
    private boolean preparationCancelled() {
        return destroyed || Thread.currentThread().isInterrupted();
    }
    private void prepareLaunch(String token,String entryId,boolean upstream){
        PreparedLaunch launch=new PreparedLaunch();boolean handedOff=false;
        try{
            Properties saved=LaunchPlanFile.read(getFilesDir(),token,entryId);
            launch.game=GameSettings.activeGame(getFilesDir());
            if(!entryId.equals(launch.game.getName()))throw new IOException("启动计划不是当前游戏，请返回游戏库重新启动");
            launch.external=getExternalFilesDir(null);
            launch.storage=DirectGame.resources(launch.game);
            if(launch.game.getName().equals("external")){
                if(launch.external==null)throw new IOException(getString(R.string.game_folder_unavailable));
                launch.storage=new File(launch.external,"game");
            }
            if(preparationCancelled())return;
            launch.lockData();
            if (preparationCancelled()) return;
            launch.prepareData();
            if (preparationCancelled()) return;
            synchronized (NativeProgramInspector.class) {
                if (preparationCancelled()) return;
                launch.verify(upstream, saved);
            }
            if (!entryId.equals(GameSettings.activeGame(getFilesDir()).getName()))
                throw new IOException("当前游戏已变化，请返回游戏库重新启动");
            synchronized(preparationMonitor){
                if(preparationCancelled())return;
                pendingLaunch=launch;handedOff=true;
            }
            runOnUiThread(()->completeLaunch(launch,upstream));
        }catch(IOException|RuntimeException error){
            if(!destroyed){
                CrashLogs.recordStartFailure(this,launch.game,error.getMessage());
                runOnUiThread(()->{
                    if(destroyed || isFinishing())return;
                    Toast.makeText(this,error.getMessage(),Toast.LENGTH_LONG).show();engineFinished();
                });
            }
        }finally{if(!handedOff)launch.close();}
    }
    private void completeLaunch(PreparedLaunch launch,boolean upstream){
        synchronized(preparationMonitor){
            if(pendingLaunch!=launch)return;
            pendingLaunch=null;
            if(destroyed || isFinishing()){launch.close();return;}
            activeLaunch=launch;
        }
        File game=launch.game,storage=launch.storage,data=launch.data,external=launch.external;
        settings=launch.settings;
        long sessionEpoch=CrashLogs.beginSession(this,game,storage,data,settings,upstream);
        nativeFontFamily(settings.fontFamily);
        ready = nativeCreate(getFilesDir().getAbsolutePath(), external == null ? "" : external.getAbsolutePath(), settings.scale,sessionEpoch,upstream,
            launch.plan.profile,launch.plan.encoding,launch.plan.archiveLanguage,launch.plan.product,
            launch.plan.specifiedCaps,launch.plan.enabledCaps,launch.plan.displayMask);
        if(!ready) {
            CrashLogs.recordStartFailure(this,game,getString(R.string.engine_start_error));
            Toast.makeText(this, getString(R.string.engine_start_error), Toast.LENGTH_LONG).show();
            engineFinished(); return;
        }
        keys=new InputKeys((action,vk,repeat)->{if(ready)nativeKey(action,vk,repeat);});
        touch=new TouchInput((action,button,x,y,w,h,wheel)->{if(ready)nativePointer(action,button,x,y,wheel,w,h);},
            (action,ms)->ui.postDelayed(action,ms),settings.touch==1,
            ViewConfiguration.get(this).getScaledTouchSlop(),ViewConfiguration.getLongPressTimeout());
        inputManager=(InputManager)getSystemService(INPUT_SERVICE);
        inputManager.registerInputDeviceListener(this,ui);
        surface = new SurfaceView(this) {
            @Override public boolean onTouchEvent(MotionEvent e) { return handleTouch(e); }
            @Override public boolean onGenericMotionEvent(MotionEvent e) {
                if(ready && e.getActionMasked()==MotionEvent.ACTION_SCROLL) {
                    nativePointer(TouchInput.WHEEL,0,e.getX(),e.getY(),e.getAxisValue(MotionEvent.AXIS_VSCROLL),getWidth(),getHeight());return true;
                }
                if(e.isFromSource(InputDevice.SOURCE_MOUSE) &&
                    (e.getActionMasked()==MotionEvent.ACTION_BUTTON_PRESS || e.getActionMasked()==MotionEvent.ACTION_BUTTON_RELEASE)) {
                    int button=e.getActionButton()==MotionEvent.BUTTON_SECONDARY?1:0;
                    if(ready)nativePointer(e.getActionMasked()==MotionEvent.ACTION_BUTTON_PRESS?TouchInput.DOWN:TouchInput.UP,
                        button,e.getX(),e.getY(),0,getWidth(),getHeight());return true;
                }
                return super.onGenericMotionEvent(e);
            }
        };
        surface.setFocusableInTouchMode(true);
        surface.getHolder().addCallback(this);
        FrameLayout root = new FrameLayout(this);
        root.addView(surface, new FrameLayout.LayoutParams(-1, -1));
        textInput = new TextInput(this, root, surface, settings.scale, new TextInput.Listener() {
            public void changed(byte[] text, int revision, boolean ime) { if(ready) nativeEditChanged(text, revision, ime); }
            public void finished() {
                if(ready) keys.tap(0x0d);
            }
        });
        if(settings.virtualKeys) {
            addVirtualKeys(root);
            addMouseCursor(root);
        }
        interruption = Ui.column(this);
        interruption.setGravity(Gravity.CENTER);
        interruption.setBackgroundColor(0xc00b1815);
        interruption.setClickable(true);
        LinearLayout notice = Ui.column(this);
        notice.setGravity(Gravity.CENTER);
        notice.setBackground(Ui.shape(this,Ui.BG,28));
        int pad = Ui.dp(this,24);
        notice.setPadding(pad,pad,pad,pad);
        interruptionText = Ui.text(this,"",17,Ui.INK,true);
        interruptionText.setGravity(Gravity.CENTER);
        notice.addView(interruptionText);
        Ui.space(notice,18);
        Button resumeGame = Ui.button(this,getString(R.string.resume_game),true,() -> {
            if (audioFocus != null) audioFocus.retry();
        });
        Ui.leading(resumeGame,"play");
        notice.addView(resumeGame,new LinearLayout.LayoutParams(-2,-2));
        interruption.addView(notice,new LinearLayout.LayoutParams(-2,-2));
        interruption.setVisibility(View.GONE);
        root.addView(interruption, new FrameLayout.LayoutParams(-1, -1));
        audioFocus = new GameAudioFocus(this, this::stateChanged);
        setVolumeControlStream(AudioManager.STREAM_MUSIC);
        setContentView(root);
        surface.requestFocus();
        immersive();
        // onResume may already have run while preparation was in the background.
        if(resumed)audioFocus.resume();
        stateChanged();
        ui.removeCallbacks(audioCheck);if(ready && resumed)ui.postDelayed(audioCheck,1000);
    }
    private boolean handleTouch(MotionEvent e) {
        if(!ready || !resumed || !focused || audioFocus==null || !audioFocus.running())return true;
        int action=e.getActionMasked();
        if(action==MotionEvent.ACTION_DOWN)stopFastForward();
        if(action==MotionEvent.ACTION_DOWN && textInput!=null)textInput.commit();
        int w=surface.getWidth(),h=surface.getHeight();
        if(e.isFromSource(InputDevice.SOURCE_MOUSE)) {
            if(action==MotionEvent.ACTION_DOWN)mouseButtons=e.getButtonState();
            int button=(mouseButtons&MotionEvent.BUTTON_SECONDARY)!=0?1:0;
            nativePointer(action==MotionEvent.ACTION_DOWN?TouchInput.DOWN:action==MotionEvent.ACTION_UP?TouchInput.UP:
                action==MotionEvent.ACTION_CANCEL?TouchInput.CANCEL:TouchInput.MOVE,button,e.getX(),e.getY(),0,w,h);
            return true;
        }
        if(virtualMouseOn) {
            handleVirtualMouse(e);
            return true;
        }
        if(action==MotionEvent.ACTION_DOWN)touch.down(e.getPointerId(0),e.getX(),e.getY(),w,h,
            new Viewport(w,h,canvasW,canvasH,settings.scale).contains(e.getX(),e.getY()));
        else if(action==MotionEvent.ACTION_POINTER_DOWN)touch.secondPointer();
        else if(action==MotionEvent.ACTION_MOVE){int i=e.findPointerIndex(touch.pointerId());if(i<0)touch.cancel();else touch.move(e.getX(i),e.getY(i));}
        else if(action==MotionEvent.ACTION_UP || (action==MotionEvent.ACTION_POINTER_UP &&
            (touch.twoFingers() || e.getPointerId(e.getActionIndex())==touch.pointerId()))) {
            int i=e.findPointerIndex(touch.pointerId());if(i<0)i=e.getActionIndex();touch.up(e.getX(i),e.getY(i));
        } else if(action==MotionEvent.ACTION_CANCEL)touch.cancel();
        return true;
    }
    private void cancelInput() {
        if(touch!=null)touch.cancel();if(keys!=null)keys.clear();mouseButtons=0;
        if(virtualMouse!=null)virtualMouse.cancel();
        updateSkipButton();
        if(ready && surface!=null)nativePointer(TouchInput.CANCEL,0,0,0,0,surface.getWidth(),surface.getHeight());
    }
    private void shortcut(int vk) {
        if(!ready || !resumed || audioFocus==null || !audioFocus.running())return;
        stopFastForward();
        if(textInput!=null)textInput.pause();
        if(vk!=0)keys.tap(vk);
        else {
            boolean atCursor=virtualMouseOn && virtualMouse.available();
            nativePointer(TouchInput.WHEEL,0,atCursor?virtualMouse.x():surface.getWidth()/2f,
                atCursor?virtualMouse.y():surface.getHeight()/2f,1,surface.getWidth(),surface.getHeight());
        }
    }
    private void updateSkipButton(){
        if (skipButton == null) return;
        boolean on = keys != null && keys.shortcutHeld();
        skipButton.setText(on ? R.string.stop_skip : R.string.skip);
        selectKey(skipButton,on);
    }
    private void stopFastForward(){if(keys!=null)keys.releaseShortcut();updateSkipButton();}
    private void toggleFastForward(){
        if(!ready || !resumed || !focused || keys==null || audioFocus==null || !audioFocus.running())return;
        if(textInput!=null)textInput.pause();
        keys.toggleShortcut(settings.skipKey);updateSkipButton();
    }
    private void addMouseCursor(FrameLayout root) {
        Path arrow = new Path();
        arrow.moveTo(2, 2);
        arrow.lineTo(2, 19);
        arrow.lineTo(7, 14);
        arrow.lineTo(11, 22);
        arrow.lineTo(14, 20);
        arrow.lineTo(10, 12);
        arrow.lineTo(17, 12);
        arrow.close();
        mouseCursor = new View(this) {
            private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
            @Override protected void onDraw(Canvas canvas) {
                canvas.save();
                canvas.scale(getWidth()/20f, getHeight()/24f);
                paint.setStyle(Paint.Style.FILL);
                paint.setColor(0xffffffff);
                canvas.drawPath(arrow, paint);
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(1.5f);
                paint.setStrokeJoin(Paint.Join.ROUND);
                paint.setColor(0xff101915);
                canvas.drawPath(arrow, paint);
                canvas.restore();
            }
        };
        mouseCursor.setVisibility(View.INVISIBLE);
        mouseCursor.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        root.addView(mouseCursor,new FrameLayout.LayoutParams(Ui.dp(this,20),Ui.dp(this,24),Gravity.TOP|Gravity.LEFT));
        virtualMouse = new VirtualMouse((action,button,x,y,w,h,wheel)->{
            if(ready)nativePointer(action,button,x,y,wheel,w,h);
            if(action==TouchInput.MOVE)updateMouseCursor();
        },ViewConfiguration.get(this).getScaledTouchSlop(),Ui.dp(this,32));
    }
    private void updateMouseCursor() {
        if(mouseCursor==null)return;
        boolean shown=virtualMouseOn && virtualMouse.available() && focused && rendering();
        if(shown){
            mouseCursor.setTranslationX(virtualMouse.x()-Ui.dp(this,2));
            mouseCursor.setTranslationY(virtualMouse.y()-Ui.dp(this,2));
        }
        mouseCursor.setVisibility(shown?View.VISIBLE:View.INVISIBLE);
    }
    private void layoutVirtualMouse() {
        if(virtualMouse==null)return;
        int w=surface.getWidth(), h=surface.getHeight();
        virtualMouse.layout(new Viewport(w,h,canvasW,canvasH,settings.scale),w,h);
        updateMouseCursor();
        if(virtualMouseOn && focused && rendering())virtualMouse.hover();
    }
    private void toggleVirtualMouse() {
        if(!rendering() || !focused)return;
        cancelInput();
        if(textInput!=null)textInput.pause();
        virtualMouseOn=!virtualMouseOn;
        selectKey(mouseButton,virtualMouseOn);
        updateMouseCursor();
        if(virtualMouseOn){
            virtualMouse.hover();
            Toast.makeText(this,R.string.virtual_mouse_gestures,Toast.LENGTH_LONG).show();
        }
    }
    private void handleVirtualMouse(MotionEvent e) {
        int action=e.getActionMasked(), count=e.getPointerCount();
        if(action==MotionEvent.ACTION_CANCEL || count>2){virtualMouse.cancel();return;}
        float x=e.getX(), y=e.getY();
        if(count==2){x=(x+e.getX(1))*.5f;y=(y+e.getY(1))*.5f;}
        switch(action){
            case MotionEvent.ACTION_DOWN: virtualMouse.down(x,y); break;
            case MotionEvent.ACTION_POINTER_DOWN: virtualMouse.secondDown(x,y); break;
            case MotionEvent.ACTION_MOVE: virtualMouse.move(x,y); break;
            case MotionEvent.ACTION_POINTER_UP:
            case MotionEvent.ACTION_UP: virtualMouse.up(x,y); break;
        }
    }
    private void selectKey(Button key, boolean selected) {
        key.setSelected(selected);
        key.setTextColor(selected ? Ui.DARK : 0xfff3faf7);
        key.setBackground(Ui.touch(this,selected ? Ui.TINT : 0x00ffffff,24));
    }

    private Button addKey(LinearLayout row, int name, Runnable run) {
        Button key = Ui.button(this,getString(name),false,run);
        key.setTextSize(14);
        key.setPadding(Ui.dp(this,14),0,Ui.dp(this,14),0);
        key.setMaxLines(1);
        selectKey(key,false);
        row.addView(key,new LinearLayout.LayoutParams(-2,Ui.dp(this,48)));
        return key;
    }

    private void addVirtualKeys(FrameLayout root) {
        LinearLayout dock = Ui.row(this);
        dock.setBackground(Ui.shape(this,0xe5192825,26));
        HorizontalScrollView scroll = new HorizontalScrollView(this);
        scroll.setHorizontalScrollBarEnabled(false);
        scroll.setVisibility(View.GONE);
        Button toggle = addKey(dock,R.string.shortcuts,() -> {});
        LinearLayout row = Ui.row(this);
        scroll.addView(row,new FrameLayout.LayoutParams(-2,-2));
        dock.addView(scroll,new LinearLayout.LayoutParams(-2,-2));
        addKey(row,R.string.menu,() -> shortcut(settings.menuKey));
        addKey(row,R.string.backlog,() -> shortcut(settings.backlogKey));
        addKey(row,R.string.quick_save,() -> shortcut(settings.saveKey));
        addKey(row,R.string.quick_load,() -> shortcut(settings.loadKey));
        skipButton = addKey(row,R.string.skip,this::toggleFastForward);
        mouseButton = addKey(row,R.string.virtual_mouse,this::toggleVirtualMouse);
        toggle.setOnClickListener(v -> {
            boolean open = scroll.getVisibility() != View.VISIBLE;
            if (!open) stopFastForward();
            scroll.setVisibility(open ? View.VISIBLE : View.GONE);
            toggle.setText(open ? R.string.shortcuts_collapse : R.string.shortcuts);
            selectKey(toggle,open);
        });
        FrameLayout.LayoutParams floating = new FrameLayout.LayoutParams(-2,-2,Gravity.TOP|Gravity.START);
        int margin = Ui.dp(this,12);
        floating.setMargins(margin,margin,margin,0);
        root.addView(dock,floating);
    }
    @Override public void onInputDeviceAdded(int deviceId) {}
    @Override public void onInputDeviceChanged(int deviceId) { if(keys!=null)keys.releaseDevice(deviceId); }
    @Override public void onInputDeviceRemoved(int deviceId) { if(keys!=null)keys.releaseDevice(deviceId); }
    @Override public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if(ready && resumed && focused && audioFocus!=null && audioFocus.running() && !textInput.hasFocus() && e.isFromSource(InputDevice.SOURCE_JOYSTICK)) {
            keys.axes(e.getDeviceId(),e.getAxisValue(MotionEvent.AXIS_X),e.getAxisValue(MotionEvent.AXIS_Y),
                e.getAxisValue(MotionEvent.AXIS_HAT_X),e.getAxisValue(MotionEvent.AXIS_HAT_Y),
                Math.max(e.getAxisValue(MotionEvent.AXIS_LTRIGGER),e.getAxisValue(MotionEvent.AXIS_BRAKE)),
                Math.max(e.getAxisValue(MotionEvent.AXIS_RTRIGGER),e.getAxisValue(MotionEvent.AXIS_GAS)));return true;
        }
        return super.dispatchGenericMotionEvent(e);
    }
    private void immersive() {
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN |
            View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY);
    }
    private void stateChanged() {
        boolean running = resumed && audioFocus != null && audioFocus.running();
        if(!running)InitialTextRepairDialog.dismissAll(this);
        if(!running || !focused)cancelInput();
        if(ready) nativeState(running, focused);
        updateFrames();
        updateMouseCursor();
        if(interruption != null) {
            boolean paused = resumed && audioFocus != null && !audioFocus.running();
            interruption.setVisibility(paused ? View.VISIBLE : View.GONE);
            if(paused) { interruptionText.setText(audioFocus.message()); if(textInput != null) textInput.suspend(); }
        }
    }
    @Override protected void onResume() { super.onResume(); resumed = true; if(audioFocus != null) audioFocus.resume(); stateChanged(); immersive(); ui.removeCallbacks(audioCheck); if(ready)ui.postDelayed(audioCheck,1000); }
    @Override protected void onPause() {
        resumed=false;ui.removeCallbacks(audioCheck);InitialTextRepairDialog.dismissAll(this);
        if(textInput!=null)textInput.suspend();if(audioFocus!=null)audioFocus.pause();stateChanged();super.onPause();
    }
    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus); focused = hasFocus; stateChanged(); if(hasFocus) { immersive(); if(textInput != null) textInput.windowFocusGained(); }
    }
    @Override protected void onDestroy() {
        synchronized(preparationMonitor){
            destroyed=true;
            if(preparationWorker!=null)preparationWorker.interrupt();
            if(pendingLaunch!=null){pendingLaunch.close();pendingLaunch=null;}
        }
        // Do not join the worker or close its local locks while verification/recovery uses them.
        InitialTextRepairDialog.dismissAll(this);
        cancelInput();if(inputManager!=null)inputManager.unregisterInputDeviceListener(this);
        resumed = false; if(audioFocus != null) audioFocus.close();
        surfaceReady=false;updateFrames();
        if(ready) { ready = false; nativeDestroy(); }
        if(activeLaunch!=null)activeLaunch.close();
        if(messageDialog != null) messageDialog.dismiss();
        ui.removeCallbacksAndMessages(null);
        super.onDestroy();
    }
    @Override public void surfaceCreated(SurfaceHolder holder) { /* Attach once dimensions are known. */ }
    @Override public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        cancelInput();surfaceReady=true;if(ready) nativeSurface(holder.getSurface());updateFrames();
        layoutVirtualMouse();
    }
    @Override public void surfaceDestroyed(SurfaceHolder holder) { cancelInput();surfaceReady=false;updateFrames();updateMouseCursor();if(ready) nativeSurface(null); }
    @Override public boolean dispatchKeyEvent(KeyEvent event) {
        if(resumed && audioFocus != null && !audioFocus.running()) return super.dispatchKeyEvent(event);
        if(textInput != null && textInput.hasFocus()) return super.dispatchKeyEvent(event);
        int vk=InputKeys.map(event.getKeyCode(),settings!=null && settings.swapAB);
        if(event.getAction()==KeyEvent.ACTION_DOWN && vk!=0 && (settings==null || vk!=settings.skipKey))stopFastForward();
        if(ready && !focused && vk!=0)return true;
        if(ready && vk!=0 && (event.getAction()==KeyEvent.ACTION_DOWN || event.getAction()==KeyEvent.ACTION_UP)){
            keys.physical(event.getDeviceId(),event.getKeyCode(),vk,event.getAction()==KeyEvent.ACTION_DOWN,event.getRepeatCount());return true;
        }
        return super.dispatchKeyEvent(event);
    }
    @Override public void onBackPressed() {
        if(resumed && audioFocus != null && !audioFocus.running()) return;
        stopFastForward();
        if(textInput != null && textInput.hasFocus()) textInput.pause();
        else if(ready) keys.tap(0x1b);
    }
    /** Worker calls only enqueue UI work, so modal waits never block Android's UI. */
    public void editCommand(int op, int a, int b, int c, int d, int revision, int encoding, byte[] text) {
        ui.post(() -> {
            if(op==11){canvasW=a;canvasH=b;layoutVirtualMouse();}
            if(op==4 && a!=0)cancelInput();
            if(ready && !isDestroyed() && textInput!=null)textInput.apply(op,a,b,c,d,revision,encoding,text);
        });
    }
    public void showMessageBox(byte[] text, byte[] caption, int flags, int serial) {
        ui.post(() -> {
            int kind = flags & 15;
            int cancel = kind == 4 ? 7 : kind == 0 ? 1 : 2;
            if(!ready || isFinishing() || isDestroyed()) { nativeDialogResult(serial, cancel); return; }
            AlertDialog.Builder builder = new AlertDialog.Builder(this)
                .setTitle(new String(caption, StandardCharsets.UTF_8)).setMessage(new String(text, StandardCharsets.UTF_8));
            if(kind == 4) builder.setPositiveButton(getString(R.string.yes), (d, w) -> nativeDialogResult(serial, 6)).setNegativeButton(getString(R.string.no), (d, w) -> nativeDialogResult(serial, 7));
            else if(kind == 5) builder.setPositiveButton(getString(R.string.retry), (d, w) -> nativeDialogResult(serial, 4)).setNegativeButton(getString(R.string.cancel), (d, w) -> nativeDialogResult(serial, 2));
            else {
                builder.setPositiveButton(getString(R.string.ok), (d, w) -> nativeDialogResult(serial, 1));
                if(kind == 1) builder.setNegativeButton(getString(R.string.cancel), (d, w) -> nativeDialogResult(serial, 2));
            }
            builder.setOnCancelListener(d -> nativeDialogResult(serial, cancel));
            messageDialog = builder.create(); messageDialog.setCanceledOnTouchOutside(false);
            messageDialog.setOnDismissListener(d -> { InitialTextRepairDialog.dismissAll(this);messageDialog = null; immersive(); });
            messageDialog.show();
            Ui.style(messageDialog);
            if((flags & 256) != 0 && kind != 0) messageDialog.getButton(AlertDialog.BUTTON_NEGATIVE).requestFocus();
        });
    }
    public void showInputDialog(int serial, int encoding, byte[] title, byte[][] labels, byte[][] initial,
            int[] limits, int[] digits, int month, int day, boolean compact) {
        ui.post(() -> {
            if(!ready || isFinishing() || isDestroyed()) { nativeInputResult(serial, null, 0, 0); return; }
            InitialTextRepairDialog.dismissAll(this);
            messageDialog = InputDialogs.show(this, encoding, title, labels, initial, limits, digits, month, day, compact,
                (values, selectedMonth, selectedDay) -> nativeInputResult(serial, values, selectedMonth, selectedDay));
            messageDialog.setOnDismissListener(d -> { InitialTextRepairDialog.dismissAll(this);messageDialog = null; immersive(); });
        });
    }
    /** Called after OS_Shutdown on the worker, including when this Activity was destroyed. */
    public void engineFinished() {
        new Handler(Looper.getMainLooper()).post(() -> {
            finish();
            new Handler(Looper.getMainLooper()).post(() -> Process.killProcess(Process.myPid()));
        });
    }
}
