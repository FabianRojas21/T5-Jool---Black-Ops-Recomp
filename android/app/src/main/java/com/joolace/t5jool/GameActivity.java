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
     * A menu text field (server name, password, ...): a dialog with the phone's keyboard. Called from the game
     * thread (bo1_android_edit_text), which waits until it is closed. Returns the text, or null when cancelled.
     */
    public String editText(final String title, final String initial, final int maxChars, final boolean password,
                           final boolean digits) {
        final java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
        final String[] result = { null };
        runOnUiThread(() -> {
            try {
                final android.widget.EditText field = new android.widget.EditText(this);
                field.setSingleLine(true);
                field.setText(initial != null ? initial : "");
                field.setSelection(field.getText().length());
                field.setFilters(new android.text.InputFilter[] {
                    new android.text.InputFilter.LengthFilter(Math.max(1, maxChars)) });
                int type = digits ? android.text.InputType.TYPE_CLASS_NUMBER : android.text.InputType.TYPE_CLASS_TEXT;
                if (password)
                    type |= digits ? android.text.InputType.TYPE_NUMBER_VARIATION_PASSWORD
                                   : android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD;
                field.setInputType(type);
                field.setImeOptions(android.view.inputmethod.EditorInfo.IME_FLAG_NO_EXTRACT_UI
                    | android.view.inputmethod.EditorInfo.IME_ACTION_DONE);
                android.widget.FrameLayout box = new android.widget.FrameLayout(this);
                int pad = (int) (20 * getResources().getDisplayMetrics().density);
                box.setPadding(pad, pad / 2, pad, 0);
                box.addView(field);
                final android.app.AlertDialog dialog = new android.app.AlertDialog.Builder(this)
                    .setTitle(title != null && !title.isEmpty() ? title : "Enter text")
                    .setView(box)
                    .setPositiveButton(android.R.string.ok, (d, w) -> result[0] = field.getText().toString())
                    .setNegativeButton(android.R.string.cancel, null)
                    .setOnDismissListener(d -> done.countDown())
                    .create();
                field.setOnEditorActionListener((v, action, ev) -> {
                    if (action == android.view.inputmethod.EditorInfo.IME_ACTION_DONE) {
                        result[0] = field.getText().toString();
                        dialog.dismiss();
                        return true;
                    }
                    return false;
                });
                if (dialog.getWindow() != null)
                    dialog.getWindow().setSoftInputMode(
                        android.view.WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE);
                dialog.show();
                field.requestFocus();
            } catch (Throwable t) {
                Log.w(TAG, "text field dialog: " + t);
                done.countDown();
            }
        });
        try {
            done.await();
        } catch (InterruptedException ignored) {
        }
        return result[0];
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
