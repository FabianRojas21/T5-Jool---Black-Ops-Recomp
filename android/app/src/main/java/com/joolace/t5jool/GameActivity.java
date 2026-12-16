package com.joolace.t5jool;

import android.content.Intent;
import android.os.Bundle;
import android.os.Process;
import android.util.DisplayMetrics;
import android.util.Log;

import org.libsdl.app.SDL;
import org.libsdl.app.SDLActivity;

import java.io.File;
import java.io.FileOutputStream;
import java.util.List;

/**
 * The game: SDLActivity with libmain.so (Campaign and Zombies) or libmain_mp.so (Multiplayer), extra "mp".
 * Gira nel processo ":game"; quando l'attivita' finisce il processo termina (il motore non riparte due volte).
 */
public class GameActivity extends SDLActivity {
    private static final String TAG = "T5Jool";
    private T5Settings mSettings;
    private LoadingView mLoading;

    /** Extra: true = Multiplayer (libmain_mp.so), false = Campaign and Zombies (libmain.so). */
    static final String EXTRA_MP = "mp";

    private String gameLibrary() {
        return getIntent().getBooleanExtra(EXTRA_MP, false) ? "main_mp" : "main";
    }

    private android.net.wifi.WifiManager.MulticastLock mLanLock;

    // 0.18: a PlayStation controller's touchpad (DualSense, DualShock 4) reaches the app as touch or
    // pointer events and moved the view. Events from a touchpad, or from a Sony device that are not
    // its sticks and buttons, are dropped before SDL sees them; the screen's own touches pass.
    private static boolean controllerTouchpad(android.view.MotionEvent ev) {
        if (ev.isFromSource(android.view.InputDevice.SOURCE_TOUCHSCREEN)
            && !ev.isFromSource(android.view.InputDevice.SOURCE_TOUCHPAD)) {
            android.view.InputDevice d = ev.getDevice();
            if (d == null || d.getVendorId() != 0x054C)
                return false;
        }
        if (ev.isFromSource(android.view.InputDevice.SOURCE_TOUCHPAD))
            return true;
        android.view.InputDevice d = ev.getDevice();
        return d != null && d.getVendorId() == 0x054C && !ev.isFromSource(android.view.InputDevice.SOURCE_JOYSTICK);
    }

    @Override
    public boolean dispatchTouchEvent(android.view.MotionEvent ev) {
        if (controllerTouchpad(ev))
            return true;
        return super.dispatchTouchEvent(ev);
    }

    @Override
    public boolean dispatchGenericMotionEvent(android.view.MotionEvent ev) {
        if (controllerTouchpad(ev))
            return true;
        return super.dispatchGenericMotionEvent(ev);
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        mSettings = T5Settings.load(this);
        // LAN games: many phones drop Wi-Fi broadcasts unless an app holds this lock,
        // and the host must hear the "is anyone hosting?" query of the other players
        try {
            android.net.wifi.WifiManager wifi = (android.net.wifi.WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE);
            if (wifi != null) {
                mLanLock = wifi.createMulticastLock("t5jool-lan");
                mLanLock.setReferenceCounted(false);
                mLanLock.acquire();
            }
        } catch (Exception e) {
            Log.w(TAG, "lan lock: " + e);
        }
        // "partita in corso": il gioco lo cancella all'uscita pulita; se resta, il lanciatore salva i log del crash
        try {
            new FileOutputStream(T5Settings.marker(this)).close();
        } catch (Exception e) {
            Log.w(TAG, "marker: " + e);
        }
        super.onCreate(savedInstanceState);
        applyResolution();
        // schermata di caricamento sopra il nero dell'avvio del motore, finche' il gioco disegna (gameReady)
        String cmd = getIntent().getStringExtra("cmd");
        String map = getIntent().getStringExtra("map");
        mLoading = LoadingView.show(this, cmd != null ? cmd : map != null ? "map " + map : null, cmd != null);
        getWindow().getDecorView().postDelayed(this::gameReady, 90000); // al massimo 90 s, qualunque cosa succeda
        registerBack();
    }

    /** Chiamato dal gioco (bo1_android_game_ready) quando ha mostrato i primi frame: via la schermata di caricamento. */
    public void gameReady() {
        runOnUiThread(() -> {
            if (mLoading != null) {
                mLoading.hide();
                mLoading = null;
            }
        });
    }

    @Override
    public void loadLibraries() {
        SDL.loadLibrary("SDL2", this);
        // T5Jool 0.9: a native 64-bit engine, loaded like any library (no more low-address loader)
        SDL.loadLibrary(gameLibrary(), this);
    }

    @Override
    protected String getMainSharedObject() {
        return getApplicationInfo().nativeLibraryDir + "/lib" + gameLibrary() + ".so";
    }

    @Override
    protected String[] getArguments() {
        List<String> args = mSettings.arguments(this, getIntent().getStringExtra("map"), getIntent().getStringExtra("cmd"));
        Log.i(TAG, "argomenti: " + args);
        return args.toArray(new String[0]);
    }

    /** Scala della risoluzione: la superficie si rende piu' piccola e il compositore la ingrandisce. */
    private void applyResolution() {
        // T5Jool: non piu' usato. La scala di rendering la fa il gioco (T5_RENDER_SCALE) e DXVK ingrandisce con
        // l'upscaler: una superficie piu' piccola (setFixedSize) qui non veniva ingrandita dal compositore.
        if (true)
            return;
        DisplayMetrics dm = new DisplayMetrics();
        getWindowManager().getDefaultDisplay().getRealMetrics(dm);
        int w = Math.max(dm.widthPixels, dm.heightPixels) * mSettings.resolution / 100;
        int h = Math.min(dm.widthPixels, dm.heightPixels) * mSettings.resolution / 100;
        mSurface.getHolder().setFixedSize(w & ~1, h & ~1);
        Log.i(TAG, "risoluzione " + mSettings.resolution + "%: " + w + "x" + h);
    }

    /**
     * Chiamato dal gioco (bo1_android_relaunch) prima di una nuova mappa: il motore ha bisogno di memoria sotto i 2 GB
     * in pezzi grandi, e dopo una partita e' frammentata. Il lanciatore riapre il gioco in un processo nuovo che esegue cmd.
     */
    public void relaunchGame(String cmd) {
        Intent i = new Intent(this, LauncherActivity.class);
        i.putExtra(LauncherActivity.EXTRA_RELAUNCH, cmd);
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TOP);
        startActivity(i);
        runOnUiThread(this::finish);
    }

    /** T5Jool: Back (or the pad B that Android turns into Back) never closes the game: SDL already gives it
     *  to the game as Escape. Leaving is Quit in the game's menu, or Home. */
    @Override
    public void onBackPressed() {
    }

    /** 0.24 (target 37): from Android 16 an app targeting 36 or later gets no Back key event and no
     *  onBackPressed; the gesture goes to a callback. It gives the game the same Back key as before. */
    private Object mBackCallback;

    private void registerBack() {
        if (android.os.Build.VERSION.SDK_INT < 33 || mBackCallback != null)
            return;
        android.window.OnBackInvokedCallback cb = () -> {
            try {
                org.libsdl.app.SDLActivity.onNativeKeyDown(android.view.KeyEvent.KEYCODE_BACK);
                org.libsdl.app.SDLActivity.onNativeKeyUp(android.view.KeyEvent.KEYCODE_BACK);
            } catch (Throwable t) {
                Log.w(TAG, "back: " + t);
            }
        };
        getOnBackInvokedDispatcher().registerOnBackInvokedCallback(android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, cb);
        mBackCallback = cb;
    }

    /** 0.20: Home or another app. The game keeps running behind (paused by SDL); the app icon opens the
     *  launcher's task, which sees this file and brings the game back instead of reporting a crash. */
    @Override
    protected void onStop() {
        super.onStop();
        if (!isFinishing()) {
            try { new FileOutputStream(T5Settings.background(this)).close(); } catch (Exception e) { }
        }
    }

    @Override
    protected void onStart() {
        super.onStart();
        T5Settings.background(this).delete();
    }

    @Override
    protected void onDestroy() {
        T5Settings.background(this).delete();
        try { if (mLanLock != null) mLanLock.release(); } catch (Exception e) { }
        super.onDestroy();
        // il motore non si puo' riavviare nello stesso processo
        Process.killProcess(Process.myPid());
    }
}
