package com.joolace.t5jool;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.SharedPreferences;
import android.content.pm.PackageInstaller;
import android.content.res.AssetManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.Switch;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import org.json.JSONArray;
import org.json.JSONObject;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Date;
import java.util.List;
import java.util.Locale;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/**
 * Lanciatore di T5Jool: schermata iniziale (Zombies / Multiplayer) e impostazioni a schede, navigabili
 * anche con il controller (d-pad + A). Controlla file e permessi, raccoglie impostazioni e log; se la
 * partita precedente e' crashata salva logcat.
 */
public class LauncherActivity extends Activity {

    /** 0.24: the launcher is laid out for a phone held sideways at the usual sizes. With a large system font or
     *  display size (Samsung's Screen zoom, Android's Display size) the screen was too short in dp: the version
     *  label stood one letter per line and the cards under the header got no room at all. Here the font is
     *  kept at 100% at most and the screen at least 360 dp high (shorter side), only for the launcher. */
    @Override
    protected void attachBaseContext(Context base) {
        Context ctx = base;
        try {
            android.content.res.Configuration c = new android.content.res.Configuration(base.getResources().getConfiguration());
            android.util.DisplayMetrics dm = base.getResources().getDisplayMetrics();
            boolean changed = false;
            if (c.fontScale > 1.0f) {
                c.fontScale = 1.0f;
                changed = true;
            }
            // Bold text (Android 12+ accessibility) widens every label the same way
            if (android.os.Build.VERSION.SDK_INT >= 31 && c.fontWeightAdjustment != 0
                    && c.fontWeightAdjustment != android.content.res.Configuration.FONT_WEIGHT_ADJUSTMENT_UNDEFINED) {
                c.fontWeightAdjustment = 0;
                changed = true;
            }
            final int shortPx = Math.min(dm.widthPixels, dm.heightPixels);
            final int minDp = 360;
            if (c.densityDpi > 0 && shortPx > 0 && shortPx * 160 / c.densityDpi < minDp) {
                c.densityDpi = Math.max(120, shortPx * 160 / minDp);
                c.screenWidthDp = dm.widthPixels * 160 / c.densityDpi;
                c.screenHeightDp = dm.heightPixels * 160 / c.densityDpi;
                c.smallestScreenWidthDp = shortPx * 160 / c.densityDpi;
                changed = true;
            }
            if (changed)
                ctx = base.createConfigurationContext(c);
        } catch (RuntimeException ignored) {
        }
        super.attachBaseContext(ctx);
    }
    private static final int REQ_DRIVER = 1;
    private static final int REQ_FOLDER = 2;
    private static final int REQ_LSFG_DLL = 3;
    private static final int REQ_MOD_FILES = 4;
    private static final int REQ_MOD_FOLDER = 5;
    private static final int REQ_SAVE_LOGS = 6;

    // tema (0.13, "tactical HUD"): quasi nero con una griglia tenue, pannelli squadrati, rosso per selezione e azioni
    private static final int BG = Color.rgb(7, 8, 10);
    private static final int CARD = Color.rgb(13, 15, 17);
    private static final int CARD_HI = Color.rgb(24, 20, 21);
    private static final int LINE = Color.argb(40, 255, 255, 255);
    private static final int ACCENT = Color.rgb(226, 36, 30);
    private static final int ACCENT_DIM = Color.argb(150, 226, 36, 30);
    private static final int TEXT = Color.rgb(233, 230, 226);
    private static final int TEXT_DIM = Color.rgb(169, 162, 156);
    private static final int MUTED = Color.rgb(140, 132, 126);
    private static final int OK_GREEN = Color.rgb(87, 217, 119);
    private static final int INFO_BLUE = Color.rgb(74, 168, 255);
    private static final int WARN_AMBER = Color.rgb(242, 184, 75);

    private T5Settings mSettings;
    private boolean mInSettings;
    private String mCrashNotice;
    private int mSettingsScroll;

    static final String EXTRA_RELAUNCH = "t5_relaunch";
    /** T5Jool 0.9: the next play() starts Multiplayer (libmain_mp.so) instead of Campaign and Zombies. */
    private boolean mPlayMp;
    private String mRelaunchCmd;
    private LoadingView mRelaunchLoading;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        mSettings = T5Settings.load(this);
        getWindow().getDecorView().setBackgroundColor(BG);
        registerBack();
        mRelaunchCmd = getIntent().getStringExtra(EXTRA_RELAUNCH);
        // animazione di avvio: solo all'apertura dell'app (non al ritorno dal gioco o al riavvio per una nuova mappa)
        if (savedInstanceState == null && mRelaunchCmd == null) {
            getWindow().getDecorView().post(() -> SplashView.show(this, null));
            getWindow().getDecorView().postDelayed(() -> checkUpdates(false), 4500); // dopo l'animazione
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        String cmd = intent.getStringExtra(EXTRA_RELAUNCH);
        if (cmd != null)
            mRelaunchCmd = cmd;
    }

    /** Il gioco ha chiesto di ripartire per la mappa successiva: si aspetta che il suo processo sia finito e lo si riapre. */
    /** 0.20: the game is still running in the background (the player pressed Home and then the app icon,
     *  which opens this task): bring the game back instead of showing the launcher and a crash report. */
    private boolean resumeBackgroundGame() {
        File bg = T5Settings.background(this);
        if (!bg.exists())
            return false;
        boolean alive = false;
        ActivityManager am = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
        if (am != null && am.getRunningAppProcesses() != null)
            for (ActivityManager.RunningAppProcessInfo p : am.getRunningAppProcesses())
                if (p.processName != null && p.processName.endsWith(":game"))
                    alive = true;
        if (!alive) {
            bg.delete();   // Android closed it in the background
            return false;
        }
        Intent i = new Intent(this, GameActivity.class);
        i.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_REORDER_TO_FRONT);
        try {
            startActivity(i);
            return true;
        } catch (Exception e) {
            android.util.Log.w("T5Jool", "resume game: " + e);
            return false;
        }
    }

    private void relaunchWhenGameExited(String cmd, int tries) {
        boolean alive = false;
        ActivityManager am = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
        if (am != null && am.getRunningAppProcesses() != null)
            for (ActivityManager.RunningAppProcessInfo p : am.getRunningAppProcesses())
                if (p.processName != null && p.processName.endsWith(":game"))
                    alive = true;
        if (alive && tries < 40) {
            new Handler(Looper.getMainLooper()).postDelayed(() -> relaunchWhenGameExited(cmd, tries + 1), 100);
            return;
        }
        Intent i = new Intent(this, GameActivity.class);
        // T5Jool 0.9: "+t5mode mp|sp" = the engine's SP <-> MP button (NX_ChainLoadSibling)
        if (cmd != null && cmd.startsWith("+t5mode ")) {
            i.putExtra(GameActivity.EXTRA_MP, cmd.endsWith("mp"));
        } else {
            i.putExtra("cmd", cmd);
        }
        startActivity(i);
        // il gioco ha la sua schermata uguale: questa si toglie quando il lanciatore non si vede piu'
        final LoadingView v = mRelaunchLoading;
        mRelaunchLoading = null;
        if (v != null)
            new Handler(Looper.getMainLooper()).postDelayed(v::hide, 1500);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (mRelaunchCmd != null) {
            String cmd = mRelaunchCmd;
            mRelaunchCmd = null;
            getIntent().removeExtra(EXTRA_RELAUNCH);
            showHome();
            // tra la chiusura del gioco e la riapertura: la schermata di caricamento, non il lanciatore
            mRelaunchLoading = LoadingView.show(this, cmd, true);
            relaunchWhenGameExited(cmd, 0);
            return;
        }
        if (launchRequestedMap())
            return;
        if (resumeBackgroundGame())
            return;
        checkPreviousCrash();
        if (hasStorage())   // after the storage access, not two requests at once
            askLocalNetwork();
        if (mInMapping)
            showMapping();
        else if (mInSettings)
            showSettings();
        else
            showHome();
    }

    /** 0.24 (target 37): from Android 16 Back reaches an app targeting 36 or later only through a callback
     *  (no onBackPressed, no Back key). It runs the same steps; on the home page the launcher goes to the
     *  background, as Back did. */
    private void registerBack() {
        if (android.os.Build.VERSION.SDK_INT < 33)
            return;
        getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
            android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT, this::handleBack);
    }

    private void handleBack() {
        if (mTouchLayout == null && !mInMapping && !mInSettings)
            moveTaskToBack(true);
        else
            onBackPressed();
    }

    /** 0.24 (target 37): Android 17 blocks the local network (LAN games on the same Wi-Fi) until the user
     *  allows it; internet games are not affected. Asked once, at the first start. */
    private void askLocalNetwork() {
        if (android.os.Build.VERSION.SDK_INT < 37)
            return;
        final String perm = "android.permission.ACCESS_LOCAL_NETWORK";
        android.content.SharedPreferences p = getSharedPreferences("t5jool_perms", MODE_PRIVATE);
        if (checkSelfPermission(perm) == android.content.pm.PackageManager.PERMISSION_GRANTED || p.getBoolean("lan_asked", false))
            return;
        p.edit().putBoolean("lan_asked", true).apply();
        try {
            requestPermissions(new String[] { perm }, 7);
        } catch (Exception e) {
            android.util.Log.w("T5Jool", "local network permission: " + e);
        }
    }

    @Override
    public void onBackPressed() {
        if (mTouchLayout != null) {
            mTouchLayout.save();
            leaveTouchLayout();
        } else if (mInMapping) {
            mInMapping = false;
            mSettings.save(this);
            showSettings();
        } else if (mInSettings) {
            mSettings.save(this);
            showHome();
        } else {
            super.onBackPressed();
        }
    }

    // ------------------------------------------------------------------------------------- stile
    private int dp(float v) {
        return Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()));
    }

    private GradientDrawable box(int fill, int stroke, int strokeDp, int radiusDp) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(fill);
        d.setCornerRadius(dp(Math.min(radiusDp, 2)));   // 0.13: squared panels
        if (strokeDp > 0)
            d.setStroke(dp(strokeDp), stroke);
        return d;
    }

    /** sfondo di un elemento selezionabile: bordo che si accende con il focus (controller) o il tocco */
    private StateListDrawable selectable(int fill, int radiusDp) {
        return hud(fill, 0);
    }

    /** pannello HUD: bordo sottile; selezionato (controller) o premuto, angoli rossi e bordo piu' chiaro */
    private StateListDrawable hud(int fill, int bar) {
        float d = getResources().getDisplayMetrics().density;
        int hi = fill == Color.TRANSPARENT ? Color.argb(40, 226, 36, 30) : CARD_HI;
        StateListDrawable s = new StateListDrawable();
        s.addState(new int[] { android.R.attr.state_pressed }, new HudDrawable(d, hi, Color.argb(120, 255, 255, 255), ACCENT, bar));
        s.addState(new int[] { android.R.attr.state_focused }, new HudDrawable(d, hi, Color.argb(150, 255, 255, 255), ACCENT, bar));
        s.addState(new int[] {}, new HudDrawable(d, fill, LINE, 0, bar));
        return s;
    }

    /** sfondo delle pagine: griglia tenue con il bagliore rosso in basso a destra */
    private android.graphics.drawable.Drawable gridBackground() {
        return new HudDrawable.Grid(getResources().getDisplayMetrics().density, BG, Color.argb(70, 226, 36, 30));
    }

    /** etichette tecniche (stato, numeri, suggerimenti dei tasti): monospace spaziato */
    private TextView mono(String s, float sp, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        t.setTypeface(Typeface.MONOSPACE);
        t.setLetterSpacing(0.12f);
        return t;
    }

    private TextView text(String s, float sp, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        if (bold)
            t.setTypeface(Typeface.create("sans-serif-condensed", Typeface.BOLD));
        return t;
    }

    /**
     * Pad dopo il touch: toccando una voce Android entra in "modalita' touch" e, ricostruita la pagina, nessuna voce
     * ha piu' il fuoco; i tasti del pad/della console non facevano nulla. Al primo tasto si esce dalla modalita'
     * touch e si mette il fuoco sulla prima voce visibile.
     */
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        if (e.getAction() == KeyEvent.ACTION_DOWN && isPadKey(e.getKeyCode())) {
            View f = getCurrentFocus();
            if (f == null || !f.isShown() || f.isInTouchMode()) {
                View target = (f != null && f.isShown()) ? f : firstFocusable(getWindow().getDecorView());
                if (target != null) {
                    target.requestFocusFromTouch();
                    return true;
                }
            }
        }
        return super.dispatchKeyEvent(e);
    }

    private static boolean isPadKey(int k) {
        switch (k) {
            case KeyEvent.KEYCODE_DPAD_UP: case KeyEvent.KEYCODE_DPAD_DOWN: case KeyEvent.KEYCODE_DPAD_LEFT:
            case KeyEvent.KEYCODE_DPAD_RIGHT: case KeyEvent.KEYCODE_DPAD_CENTER: case KeyEvent.KEYCODE_BUTTON_A:
            case KeyEvent.KEYCODE_BUTTON_X: case KeyEvent.KEYCODE_BUTTON_Y: case KeyEvent.KEYCODE_BUTTON_L1:
            case KeyEvent.KEYCODE_BUTTON_R1: case KeyEvent.KEYCODE_ENTER:
                return true;
            default:
                return false;
        }
    }

    private static View firstFocusable(View v) {
        if (v == null || v.getVisibility() != View.VISIBLE)
            return null;
        if (v.isFocusable() && v.isEnabled() && v.isShown() && !(v instanceof ViewGroup && ((ViewGroup) v).getChildCount() > 0 && !v.isClickable()))
            return v;
        if (v instanceof ViewGroup) {
            ViewGroup g = (ViewGroup) v;
            for (int i = 0; i < g.getChildCount(); ++i) {
                View r = firstFocusable(g.getChildAt(i));
                if (r != null)
                    return r;
            }
        }
        return null;
    }

    private TouchLayoutView mTouchLayout;

    /** editor della disposizione dei comandi touch, a tutto schermo come in partita */
    private void showTouchLayout(String mode) {
        mSettings.save(this);
        mTouchLayout = new TouchLayoutView(this, mSettings.touchScale / 100.0f, mode, () -> {
            toast("Touch layout saved");
            leaveTouchLayout();
        });
        setContentView(mTouchLayout);
        // a tutto schermo come in partita: le posizioni sono frazioni dello schermo
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
            | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
    }

    private void leaveTouchLayout() {
        getWindow().getDecorView().setSystemUiVisibility(0);
        mTouchLayout = null;
        showSettings();
    }

    static final String DISCORD_URL = "https://discord.gg/rcMeKZcShx";

    private void openDiscord() {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(DISCORD_URL)));
        } catch (Exception e) {
            toast("Discord: " + DISCORD_URL);
        }
    }

    private View outlinedButton(String label, View.OnClickListener l) {
        TextView b = text(label, 15, ACCENT, true);
        b.setAllCaps(true);
        b.setLetterSpacing(0.08f);
        b.setGravity(Gravity.CENTER);
        b.setPadding(dp(18), dp(10), dp(18), dp(10));
        b.setBackground(hud(Color.TRANSPARENT, 0));
        b.setFocusable(true);
        b.setClickable(true);
        b.setOnClickListener(l);
        return b;
    }

    // ------------------------------------------------------------------------------------- home
    /** larghezza dello schermo in dp: la home si adatta da 640 dp (console 16:9) a 900+ (telefoni 20:9) */
    private int homeWidthDp() {
        return getResources().getConfiguration().screenWidthDp;
    }

    private void showHome() {
        mInSettings = false;
        final int w = homeWidthDp();
        FrameLayout root = new FrameLayout(this);
        root.setBackground(gridBackground());

        // lo sfondo personale (o l'immagine di Zombies), molto scurito: la griglia resta il fondo della pagina
        Bitmap bgImage = customBackground();
        if (bgImage != null) {
            ImageView iv = new ImageView(this);
            iv.setImageBitmap(bgImage);
            iv.setScaleType(ImageView.ScaleType.CENTER_CROP);
            iv.setAlpha(0.22f);
            root.addView(iv, new FrameLayout.LayoutParams(-1, -1));
        }

        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(dp(32), dp(20), dp(32), dp(14));
        root.addView(content, new FrameLayout.LayoutParams(-1, -1));

        // ---- intestazione: logo, nome, versione; a destra lo stato in breve
        LinearLayout header = new LinearLayout(this);
        header.setGravity(Gravity.CENTER_VERTICAL);
        Bitmap logo = drawable("logo_t5");
        if (logo != null) {
            ImageView lv = new ImageView(this);
            lv.setImageBitmap(logo);
            lv.setAdjustViewBounds(true);
            LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(-2, dp(52));
            llp.rightMargin = dp(16);
            header.addView(lv, llp);
        }
        LinearLayout titles = new LinearLayout(this);
        titles.setOrientation(LinearLayout.VERTICAL);
        LinearLayout titleRow = new LinearLayout(this);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = text("T5JOOL", 30, TEXT, true);
        title.setLetterSpacing(0.18f);
        titleRow.addView(title);
        TextView pill = mono(("ALPHA " + versionName().replace("-alpha", "")).toUpperCase(Locale.US), 10, Color.rgb(11, 11, 12));
        pill.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        pill.setSingleLine(true);
        pill.setPadding(dp(8), dp(3), dp(8), dp(3));
        pill.setBackgroundColor(ACCENT);
        LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(-2, -2);
        plp.leftMargin = dp(12);
        titleRow.addView(pill, plp);
        titles.addView(titleRow);
        titles.addView(mono("BLACK OPS RECOMP // NATIVE ARM64", 10, TEXT_DIM));
        header.addView(titles, new LinearLayout.LayoutParams(0, -2, 1));
        String problem = gameFilesProblem();
        LinearLayout chips = new LinearLayout(this);
        chips.setGravity(Gravity.CENTER_VERTICAL);
        View dot = new View(this);
        GradientDrawable dotBg = new GradientDrawable();
        dotBg.setShape(GradientDrawable.OVAL);
        dotBg.setColor(problem == null ? OK_GREEN : WARN_AMBER);
        dot.setBackground(dotBg);
        LinearLayout.LayoutParams dlp = new LinearLayout.LayoutParams(dp(8), dp(8));
        dlp.rightMargin = dp(8);
        chips.addView(dot, dlp);
        TextView state = mono(problem == null ? "SYSTEM READY" : "CHECK GAME FILES", 10, TEXT_DIM);
        state.setSingleLine(true);
        chips.addView(state);
        TextView api = mono(mSettings.renderer == 1 ? "OPENGL ES" : mSettings.renderer == 2 ? "VULKAN NATIVE" : "VULKAN / DXVK", 10, TEXT_DIM);
        api.setPadding(dp(20), 0, 0, 0);
        api.setSingleLine(true);
        if (w >= 640)   // on a narrow screen the renderer is in Settings; the header keeps its room
            chips.addView(api);
        header.addView(chips);
        content.addView(header);

        // ---- corpo: Campaign e Zombies grande, Multiplayer e i tre pulsanti al centro, lo stato a destra
        LinearLayout body = new LinearLayout(this);
        LinearLayout.LayoutParams bodyLp = new LinearLayout.LayoutParams(-1, 0, 1);
        bodyLp.topMargin = dp(18);
        bodyLp.bottomMargin = dp(12);
        content.addView(body, bodyLp);

        Bitmap zmImage = userImage("card_zombies");
        View playBtn = modeCard("OP-01", "CAMPAIGN\n& ZOMBIES", "The story missions and every Zombies map you own",
            zmImage != null ? zmImage : drawable("card_zombies"), Color.rgb(42, 15, 13), true,
            v -> { mPlayMp = false; playCampaignOrModMap(); });
        LinearLayout.LayoutParams zlp = new LinearLayout.LayoutParams(0, -1, 1.35f);
        zlp.rightMargin = dp(16);
        body.addView(playBtn, zlp);

        LinearLayout middle = new LinearLayout(this);
        middle.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams mlp = new LinearLayout.LayoutParams(0, -1, 1);
        mlp.rightMargin = dp(16);
        body.addView(middle, mlp);
        // il gioco si apre sulla pagina Multiplayer del menu (bo1_menu_start, ui/bo1_menu.cpp)
        Bitmap mpImage = userImage("card_mp");
        LinearLayout.LayoutParams mpLp = new LinearLayout.LayoutParams(-1, 0, 1);
        mpLp.bottomMargin = dp(12);
        middle.addView(modeCard("OP-02", "MULTIPLAYER", "Bots, Host Match and the server browser",
            mpImage != null ? mpImage : drawable("card_mp"), Color.rgb(22, 26, 29), false,
            v -> { mPlayMp = true; play(null, null); }), mpLp);
        LinearLayout small = new LinearLayout(this);
        small.addView(smallButton(IconView.DRIVER, "SETTINGS", v -> showSettings()), smallLp(true));
        small.addView(smallButton(IconView.BUG, "REPORT BUG", v -> reportBug(false)), smallLp(true));
        small.addView(smallButton(IconView.DISCORD, "DISCORD", v -> openDiscord()), smallLp(false));
        middle.addView(small, new LinearLayout.LayoutParams(-1, dp(66)));

        ScrollView rightScroll = new ScrollView(this);
        LinearLayout right = new LinearLayout(this);
        right.setOrientation(LinearLayout.VERTICAL);
        rightScroll.addView(right);
        body.addView(rightScroll, new LinearLayout.LayoutParams(dp(w >= 820 ? 250 : w >= 700 ? 210 : 180), -1));
        TextView feed = mono("STATUS FEED", 10, MUTED);
        feed.setPadding(0, 0, 0, dp(8));
        right.addView(feed);
        if (mCrashNotice != null)
            right.addView(infoCard(0, "LAST GAME CRASHED", mCrashNotice, Color.rgb(255, 110, 90), v -> reportBug(true)), infoLp());
        right.addView(infoCard(0, "GAME FILES", problem != null ? problem : "Ready to play",
            problem != null ? WARN_AMBER : OK_GREEN, v -> openSettings(0)), infoLp());
        right.addView(infoCard(0, "GRAPHICS", graphicsSummary() + "\nDriver: "
            + (mSettings.renderer == 1 ? "OpenGL ES (system)" : mSettings.driver.isEmpty() ? "system" : mSettings.driver),
            INFO_BLUE, v -> openSettings(1)), infoLp());
        Stats stats = readStats();
        if (stats.playSeconds > 0) {
            String best = null;
            int bestRound = 0;
            for (String[] m : stats.maps) {
                int r = 0;
                try { r = Integer.parseInt(m[2]); } catch (NumberFormatException ignored) { }
                if (r > bestRound) { bestRound = r; best = mapTitle(m[0]); }
            }
            right.addView(infoCard(0, "STATS", duration(stats.playSeconds) + " played · " + stats.kills + " kills"
                + (best != null ? "\nBest round " + bestRound + " · " + best : ""), INFO_BLUE, v -> openSettings(5)), infoLp());
        }
        int achievements = achievementCount();
        right.addView(infoCard(0, "ACHIEVEMENTS", achievements == 0 ? "None yet: they unlock as you play"
            : achievements + " unlocked", WARN_AMBER, v -> openSettings(5)), infoLp());
        String latest = updatePrefs().getString("latestTag", "0");
        boolean updateReady = compareVersions(latest, versionName()) > 0;
        right.addView(infoCard(0, updateReady ? "UPDATE AVAILABLE" : "VERSION",
            updateReady ? latest.replaceAll("^.*?(\\d+(?:\\.\\d+)*).*$", "$1") + " is out: tap to update"
                        : versionName() + " · " + BuildConfig.CPU_VARIANT.toUpperCase(Locale.US),
            updateReady ? WARN_AMBER : ACCENT, v -> { if (updateReady) checkUpdates(true); else openSettings(CATEGORIES.length - 1); }),
            infoLp());

        // ---- piede: nota legale e i tasti del controller
        LinearLayout foot = new LinearLayout(this);
        foot.setGravity(Gravity.CENTER_VERTICAL);
        TextView legal = mono("Fan project, not affiliated with Activision or Treyarch. Uses your own copy of the game.", 9, MUTED);
        legal.setLetterSpacing(0.04f);
        foot.addView(legal, new LinearLayout.LayoutParams(0, -2, 1));
        foot.addView(mono("(A) SELECT   (B) BACK", 9, MUTED));
        content.addView(foot);

        setContentView(root);
        playBtn.requestFocus();
    }

    /** statistiche del gioco (home/stats.txt, t5_stats.cpp): tempo totale, uccisioni, e per mappa tempo e round migliore */
    private static final class Stats {
        long playSeconds, kills;
        final List<String[]> maps = new ArrayList<>();   // { map, seconds, best round }
    }

    private Stats readStats() {
        Stats st = new Stats();
        File f = new File(new File(T5Settings.root(), "home"), "stats.txt");
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f))) {
            for (String line; (line = r.readLine()) != null;) {
                String[] p = line.split("\t");
                try {
                    if (p.length >= 2 && p[0].equals("playtime"))
                        st.playSeconds = Long.parseLong(p[1].trim());
                    else if (p.length >= 2 && p[0].equals("kills"))
                        st.kills = Long.parseLong(p[1].trim());
                    else if (p.length >= 4 && p[0].equals("map"))
                        st.maps.add(new String[] { p[1], p[2].trim(), p[3].trim() });
                } catch (NumberFormatException ignored) {
                }
            }
        } catch (Exception ignored) {
        }
        return st;
    }

    /** "12h 05m", "34m" */
    private static String duration(long seconds) {
        long h = seconds / 3600, m = (seconds / 60) % 60;
        return h > 0 ? String.format(Locale.US, "%dh %02dm", h, m) : m + "m";
    }

    /** "zombie_theater" -> "Kino der Toten" for the Zombies maps; otherwise the file name, tidied */
    private static String mapTitle(String map) {
        switch (map) {
            case "zombie_theater": return "Kino der Toten";
            case "zombie_pentagon": return "\"Five\"";
            case "zombie_cod5_prototype": return "Nacht der Untoten";
            case "zombie_cod5_asylum": return "Verruckt";
            case "zombie_cod5_sumpf": return "Shi No Numa";
            case "zombie_cod5_factory": return "Der Riese";
            case "zombie_cosmodrome": return "Ascension";
            case "zombie_coast": return "Call of the Dead";
            case "zombie_temple": return "Shangri-La";
            case "zombie_moon": return "Moon";
            default: {
                String n = map.replace('_', ' ');
                return n.isEmpty() ? map : Character.toUpperCase(n.charAt(0)) + n.substring(1);
            }
        }
    }

    /** achievement sbloccati (home/achievements.txt, una riga ciascuno) */
    private int achievementCount() {
        int n = 0;
        File f = new File(new File(T5Settings.root(), "home"), "achievements.txt");
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f))) {
            for (String line; (line = r.readLine()) != null;)
                if (!line.trim().isEmpty())
                    ++n;
        } catch (Exception ignored) {
        }
        return n;
    }

    private void openSettings(int category) {
        mCategory = category;
        mSettingsScroll = 0;
        showSettings();
    }

    /** "1600 x 900  -  60 FPS  -  FXAA  -  Frame gen 2x" */
    private String graphicsSummary() {
        int[] screen = T5Settings.screenSize(this);
        int h = Math.round(mSettings.renderScale(this) * screen[1]);
        int w = (Math.round(screen[0] * h / (float) Math.max(1, screen[1])) + 1) & ~1;
        StringBuilder s = new StringBuilder();
        s.append(w).append(" x ").append(h).append("  -  ");
        s.append(mSettings.fps == 0 ? "Unlimited FPS" : mSettings.fps + " FPS");
        s.append("  -  ").append(T5Settings.QUALITY_LABELS[Math.max(0, Math.min(3, mSettings.quality))]).append(" quality");
        if (mSettings.renderer == 1)
            s.append("  -  OpenGL ES");
        else if (mSettings.renderer == 2)
            s.append("  -  Vulkan native");
        else if (mSettings.postAa == 1)
            s.append("  -  FXAA");
        if (mSettings.renderer == 0 && mSettings.lsfg && T5Settings.lsfgDll(this).isFile())
            s.append("\nFrame generation ").append(T5Settings.LSFG_MULT_LABELS[Math.max(0, Math.min(2, mSettings.lsfgMultiplier))]);
        return s.toString();
    }

    private LinearLayout.LayoutParams buttonLp(int bottom) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.bottomMargin = bottom;
        return lp;
    }

    private LinearLayout.LayoutParams smallLp(boolean gap) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, -2, 1);
        lp.rightMargin = gap ? dp(10) : 0;
        return lp;
    }

    private LinearLayout.LayoutParams infoLp() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.bottomMargin = dp(12);
        return lp;
    }

    /** pulsante grande con icona: pieno (rosso) per Gioca, scuro con il bordo per gli altri */
    private View bigButton(int icon, String title, String subtitle, boolean primary, View.OnClickListener l) {
        LinearLayout b = new LinearLayout(this);
        b.setGravity(Gravity.CENTER_VERTICAL);
        b.setPadding(dp(20), dp(primary ? 18 : 14), dp(20), dp(primary ? 18 : 14));
        StateListDrawable bg = new StateListDrawable();
        int fill = primary ? ACCENT : Color.argb(200, 28, 20, 20);
        int focusFill = primary ? Color.rgb(240, 70, 56) : Color.argb(230, 60, 26, 24);
        bg.addState(new int[] { android.R.attr.state_focused }, box(focusFill, Color.WHITE, 3, 14));
        bg.addState(new int[] { android.R.attr.state_pressed }, box(focusFill, Color.WHITE, 2, 14));
        bg.addState(new int[] {}, box(fill, primary ? fill : ACCENT_DIM, 1, 14));
        b.setBackground(bg);
        b.setFocusable(true);
        b.setClickable(true);
        b.setOnClickListener(l);
        IconView iv = new IconView(this, icon, primary ? Color.WHITE : ACCENT);
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(dp(primary ? 34 : 28), dp(primary ? 34 : 28));
        ilp.rightMargin = dp(16);
        b.addView(iv, ilp);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        TextView t = text(title, primary ? 24 : 18, TEXT, true);
        t.setLetterSpacing(0.06f);
        col.addView(t);
        col.addView(text(subtitle, 12, primary ? Color.rgb(255, 225, 220) : TEXT_DIM, false));
        b.addView(col, new LinearLayout.LayoutParams(0, -2, 1));
        b.addView(text("›", 30, primary ? Color.WHITE : ACCENT, true));
        return b;
    }

    /** pulsante quadrato: icona sopra, etichetta monospace sotto */
    private View smallButton(int icon, String label, View.OnClickListener l) {
        LinearLayout b = new LinearLayout(this);
        b.setOrientation(LinearLayout.VERTICAL);
        b.setGravity(Gravity.CENTER);
        b.setPadding(dp(6), dp(8), dp(6), dp(8));
        b.setBackground(hud(CARD, 0));
        b.setFocusable(true);
        b.setClickable(true);
        b.setOnClickListener(l);
        IconView iv = new IconView(this, icon, icon == IconView.DISCORD ? Color.rgb(120, 132, 255) : TEXT);
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(dp(20), dp(20));
        ilp.bottomMargin = dp(5);
        b.addView(iv, ilp);
        b.setContentDescription(label);
        if (homeWidthDp() >= 760) {   // stretti: solo l'icona
            TextView lt = mono(label, 9, TEXT);
            lt.setSingleLine(true);
            lt.setEllipsize(android.text.TextUtils.TruncateAt.END);
            b.addView(lt);
        }
        return b;
    }

    /** voce dello "status feed": barra colorata a sinistra, etichetta del colore della barra, valore; si tocca per la voce giusta */
    private View infoCard(int icon, String label, String value, int color, View.OnClickListener l) {
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(14), dp(10), dp(12), dp(10));
        c.setBackground(hud(Color.argb(10, 255, 255, 255), color));
        c.setFocusable(true);
        c.setClickable(true);
        c.setOnClickListener(l);
        c.addView(mono(label, 9, color));
        TextView vt = text(value, 12, TEXT, false);
        vt.setPadding(0, dp(3), 0, 0);
        c.addView(vt);
        return c;
    }

    /**
     * scheda di una modalita': immagine scurita, codice ("OP-01"), titolo grande, descrizione; la principale ha anche
     * il pulsante "DEPLOY". Selezionata (controller) ha gli angoli rossi.
     */
    private View modeCard(String code, String title, String subtitle, Bitmap image, int tint, boolean primary,
                          View.OnClickListener l) {
        FrameLayout card = new FrameLayout(this);
        card.setFocusable(true);
        card.setClickable(true);
        card.setOnClickListener(l);
        float d = getResources().getDisplayMetrics().density;
        StateListDrawable fg = new StateListDrawable();
        fg.addState(new int[] { android.R.attr.state_focused }, new HudDrawable(d, Color.TRANSPARENT, Color.argb(150, 255, 255, 255), ACCENT, 0));
        fg.addState(new int[] { android.R.attr.state_pressed }, new HudDrawable(d, Color.argb(40, 255, 255, 255), Color.WHITE, ACCENT, 0));
        fg.addState(new int[] {}, new HudDrawable(d, Color.TRANSPARENT, LINE, primary ? ACCENT_DIM : 0, 0));
        card.setForeground(fg);
        card.setBackground(new GradientDrawable(GradientDrawable.Orientation.TL_BR, new int[] { tint, Color.rgb(10, 6, 7) }));
        if (image != null) {
            ImageView iv = new ImageView(this);
            iv.setImageBitmap(image);
            iv.setScaleType(ImageView.ScaleType.CENTER_CROP);
            iv.setAlpha(0.75f);
            card.addView(iv, new FrameLayout.LayoutParams(-1, -1));
        }
        View shade = new View(this);
        shade.setBackground(new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
            new int[] { Color.argb(60, 0, 0, 0), Color.argb(140, 0, 0, 0), Color.argb(235, 5, 5, 6) }));
        card.addView(shade, new FrameLayout.LayoutParams(-1, -1));

        TextView codeView = mono(code + (primary ? " · PRIMARY" : ""), 10, primary ? ACCENT : MUTED);
        FrameLayout.LayoutParams clp = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.START);
        clp.leftMargin = dp(20);
        clp.topMargin = dp(16);
        card.addView(codeView, clp);

        LinearLayout labels = new LinearLayout(this);
        labels.setOrientation(LinearLayout.VERTICAL);
        labels.setPadding(dp(20), 0, dp(18), dp(primary ? 20 : 16));
        final int w = homeWidthDp();
        TextView t = text(title, primary ? (w >= 820 ? 38 : w >= 700 ? 30 : 24) : (w >= 820 ? 24 : 19), TEXT, true);
        t.setLetterSpacing(0.06f);
        t.setLineSpacing(0, 0.9f);
        t.setShadowLayer(10, 0, 2, Color.BLACK);
        labels.addView(t);
        TextView st = text(subtitle, 12, Color.rgb(201, 193, 187), false);
        st.setPadding(0, dp(4), 0, 0);
        labels.addView(st);
        if (primary) {
            LinearLayout deploy = new LinearLayout(this);
            deploy.setGravity(Gravity.CENTER_VERTICAL);
            deploy.setPadding(0, dp(14), 0, 0);
            TextView go = text("▶  DEPLOY", 15, Color.rgb(11, 11, 12), true);
            go.setLetterSpacing(0.16f);
            go.setPadding(dp(18), dp(9), dp(18), dp(9));
            go.setBackgroundColor(ACCENT);
            deploy.addView(go);
            TextView hint = mono("PRESS (A)", 10, TEXT_DIM);
            hint.setPadding(dp(14), 0, 0, 0);
            deploy.addView(hint);
            labels.addView(deploy);
        }
        card.addView(labels, new FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM));
        return card;
    }

    /** immagine delle schede (res/drawable-nodpi) */
    private Bitmap drawable(String name) {
        try {
            int id = getResources().getIdentifier(name, "drawable", getPackageName());
            return id != 0 ? BitmapFactory.decodeResource(getResources(), id) : null;
        } catch (Throwable t) {
            return null;
        }
    }

    /** sfondo, musica e anteprime delle mappe del menu del gioco (assets/media) in <home>/t5jool/, se cambiati */
    private void copyMenuMedia() {
        copyMediaDir("media", new File(T5Settings.root(), "home/t5jool"));
    }

    /** quando e' stato installato/aggiornato l'APK (i file copiati prima vanno rinnovati) */
    private long apkTime() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime;
        } catch (Exception e) {
            return 0;
        }
    }

    private void copyMediaDir(String path, File dir) {
        AssetManager am = getAssets();
        try {
            String[] list = am.list(path);
            if (list == null)
                return;
            dir.mkdirs();
            for (String name : list) {
                String child = path + "/" + name;
                String[] sub = am.list(child);
                if (sub != null && sub.length > 0) {
                    copyMediaDir(child, new File(dir, name));
                    continue;
                }
                File dest = new File(dir, name);
                long size = -1;
                try (android.content.res.AssetFileDescriptor fd = am.openFd(child)) {
                    size = fd.getLength();
                } catch (Exception ignored) {
                }
                // stessa dimensione e copiato dopo l'installazione dell'APK: e' gia' aggiornato
                if (dest.isFile() && (size < 0 || dest.length() == size) && dest.lastModified() >= apkTime())
                    continue;
                try (InputStream in = am.open(child); OutputStream out = new FileOutputStream(dest)) {
                    copy(in, out);
                }
            }
        } catch (Exception e) {
            android.util.Log.w("T5Jool", "copia media " + path + ": " + e);
        }
    }

    /** lo sfondo personale del menu (menu_bg.bmp), se c'e', anche come immagine della scheda Zombies */
    /** immagine scelta dall'utente per una scheda: <cartella T5Jool>/<nome>.jpg|.png|.webp (anche in home/t5jool/).
     *  Le immagini del gioco non sono nell'APK: chi vuole la copertina la mette qui. */
    private Bitmap userImage(String name) {
        String[] exts = { ".jpg", ".png", ".webp" };
        File[] dirs = { T5Settings.root(), new File(T5Settings.root(), "home/t5jool") };
        for (File d : dirs)
            for (String e : exts) {
                File f = new File(d, name + e);
                if (!f.isFile())
                    continue;
                try {
                    BitmapFactory.Options o = new BitmapFactory.Options();
                    o.inSampleSize = f.length() > 3_000_000 ? 2 : 1;
                    Bitmap b = BitmapFactory.decodeFile(f.getAbsolutePath(), o);
                    if (b != null)
                        return b;
                } catch (Throwable ignored) {
                }
            }
        return null;
    }

    private Bitmap customBackground() {
        File[] candidates = { new File(T5Settings.root(), "menu_bg.bmp"), new File(T5Settings.root(), "home/t5jool/menu_bg.bmp") };
        for (File f : candidates) {
            if (f.isFile()) {
                try {
                    BitmapFactory.Options o = new BitmapFactory.Options();
                    o.inSampleSize = 1;
                    Bitmap b = BitmapFactory.decodeFile(f.getAbsolutePath(), o);
                    if (b != null)
                        return b;
                } catch (Throwable ignored) {
                }
            }
        }
        return null;
    }

    // --------------------------------------------------------------------------------- impostazioni
    // Due colonne: a sinistra le categorie, a destra le voci della categoria scelta. Ogni voce ha il nome, una riga che
    // spiega a cosa serve e il valore attuale; le scelte con poche opzioni sono pulsanti affiancati (niente finestre).
    private LinearLayout mList;
    private int mCategory;
    private int mFocusCategory = -1; // dopo aver cambiato categoria il fuoco resta sul suo pulsante

    private static final String[] CATEGORIES = { "Game", "Graphics", "Controls", "Touch and gyro",
        "Advanced", "Stats and achievements", "Help and about" };
    private static final String[] CATEGORY_HINTS = { "Game files, name, mods", "Renderer, driver, quality, FPS",
        "Controller, aiming, vibration", "On-screen buttons, gyro", "Logs, command line", "Play time, best rounds, unlocked", "Bugs, updates, info" };

    private void showSettings() {
        mInSettings = true;
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackground(gridBackground());
        root.setPadding(dp(28), dp(16), dp(28), 0);

        LinearLayout top = new LinearLayout(this);
        top.setGravity(Gravity.CENTER_VERTICAL);
        View back = outlinedButton("◂ Back", v -> { mSettings.save(this); showHome(); });
        top.addView(back);
        Bitmap logo = drawable("logo_t5");
        if (logo != null) {
            ImageView lv = new ImageView(this);
            lv.setImageBitmap(logo);
            lv.setAdjustViewBounds(true);
            LinearLayout.LayoutParams llp0 = new LinearLayout.LayoutParams(-2, dp(34));
            llp0.leftMargin = dp(18);
            top.addView(lv, llp0);
        }
        LinearLayout heading = new LinearLayout(this);
        heading.setOrientation(LinearLayout.VERTICAL);
        heading.setPadding(dp(14), 0, 0, 0);
        TextView title = text("SETTINGS", 24, TEXT, true);
        title.setLetterSpacing(0.16f);
        heading.addView(title);
        heading.addView(mono("T5JOOL // " + CATEGORIES[mCategory].toUpperCase(Locale.US), 10, TEXT_DIM));
        top.addView(heading);
        TextView saved = mono("AUTO-SAVED", 10, MUTED);
        saved.setGravity(Gravity.END);
        top.addView(saved, new LinearLayout.LayoutParams(0, -2, 1));
        root.addView(top);
        // riga sotto l'intestazione: grigia, con un tratto rosso a sinistra
        LinearLayout line = new LinearLayout(this);
        line.setBackgroundColor(LINE);
        View mark = new View(this);
        mark.setBackgroundColor(ACCENT);
        line.addView(mark, new LinearLayout.LayoutParams(dp(120), -1));
        LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(-1, dp(2));
        llp.topMargin = dp(12);
        root.addView(line, llp);

        LinearLayout body = new LinearLayout(this);
        body.setOrientation(LinearLayout.HORIZONTAL);
        root.addView(body, new LinearLayout.LayoutParams(-1, 0, 1));

        // colonna delle categorie
        ScrollView sideScroll = new ScrollView(this);
        LinearLayout side = new LinearLayout(this);
        side.setOrientation(LinearLayout.VERTICAL);
        side.setPadding(0, dp(10), dp(14), dp(20));
        sideScroll.addView(side);
        body.addView(sideScroll, new LinearLayout.LayoutParams(dp(230), -1));
        View firstFocus = back;
        for (int i = 0; i < CATEGORIES.length; ++i) {
            final int index = i;
            final boolean sel = i == mCategory;
            LinearLayout b = new LinearLayout(this);
            b.setOrientation(LinearLayout.VERTICAL);
            b.setPadding(dp(16), dp(9), dp(12), dp(9));
            b.setBackground(hud(sel ? CARD_HI : Color.TRANSPARENT, sel ? ACCENT : 0));
            b.setFocusable(true);
            b.setClickable(true);
            LinearLayout nameRow = new LinearLayout(this);
            nameRow.setGravity(Gravity.CENTER_VERTICAL);
            TextView num = mono(String.format(Locale.US, "%02d", i + 1), 10, sel ? ACCENT : MUTED);
            num.setPadding(0, 0, dp(10), 0);
            nameRow.addView(num);
            nameRow.addView(text(CATEGORIES[i], 15, sel ? TEXT : TEXT_DIM, true));
            b.addView(nameRow);
            TextView hint = text(CATEGORY_HINTS[i], 11, sel ? TEXT_DIM : MUTED, false);
            hint.setPadding(dp(30), 0, 0, 0);
            b.addView(hint);
            b.setOnClickListener(v -> {
                if (mCategory != index) {
                    mCategory = index;
                    mSettingsScroll = 0;
                }
                mFocusCategory = index;
                showSettings();
            });
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(-1, -2);
            blp.bottomMargin = dp(6);
            side.addView(b, blp);
            if (i == (mFocusCategory >= 0 ? mFocusCategory : mCategory))
                firstFocus = b;
        }

        // voci della categoria
        final ScrollView scroll = new ScrollView(this);
        mList = new LinearLayout(this);
        mList.setOrientation(LinearLayout.VERTICAL);
        mList.setPadding(dp(6), dp(4), dp(4), dp(28));
        scroll.addView(mList);
        body.addView(scroll, new LinearLayout.LayoutParams(0, -1, 1));

        buildSettings();
        setContentView(root);
        scroll.post(() -> scroll.scrollTo(0, mSettingsScroll));
        scroll.getViewTreeObserver().addOnScrollChangedListener(() -> mSettingsScroll = scroll.getScrollY());
        firstFocus.requestFocus();
        mFocusCategory = -1;
    }

    private void section(String name) {
        section(name, null);
    }

    private void section(String name, String desc) {
        TextView t = mono("// " + name, 12, ACCENT);
        t.setPadding(dp(4), dp(18), 0, desc != null ? dp(2) : dp(8));
        mList.addView(t);
        if (desc != null) {
            TextView d = text(desc, 12, TEXT_DIM, false);
            d.setPadding(dp(4), 0, 0, dp(8));
            mList.addView(d);
        }
    }

    /** scheda con titolo, valore e (opzionale) controllo a destra */
    private LinearLayout card(String title, String value, View right, View.OnClickListener click) {
        return card(title, null, value, right, click);
    }

    /** scheda: titolo, descrizione (grigia), valore (rosso, sotto) e un controllo a destra */
    private LinearLayout card(String title, String desc, String value, View right, View.OnClickListener click) {
        LinearLayout c = new LinearLayout(this);
        c.setGravity(Gravity.CENTER_VERTICAL);
        c.setPadding(dp(18), dp(12), dp(16), dp(12));
        c.setBackground(selectable(CARD, 12));
        LinearLayout labels = new LinearLayout(this);
        labels.setOrientation(LinearLayout.VERTICAL);
        labels.addView(text(title, 15, TEXT, true));
        if (desc != null) {
            TextView d = text(desc, 12, TEXT_DIM, false);
            d.setPadding(0, dp(2), dp(8), 0);
            labels.addView(d);
        }
        if (value != null) {
            TextView v = mono(value, 12, Color.rgb(255, 120, 105));
            v.setPadding(0, dp(4), 0, 0);
            labels.addView(v);
        }
        c.addView(labels, new LinearLayout.LayoutParams(0, -2, 1));
        if (right != null)
            c.addView(right);
        if (click != null) {
            c.setFocusable(true);
            c.setClickable(true);
            c.setOnClickListener(click);
        }
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.bottomMargin = dp(8);
        mList.addView(c, lp);
        return c;
    }

    /** riquadro informativo (non selezionabile) */
    private void note(String s) {
        TextView t = text(s, 12, TEXT_DIM, false);
        t.setPadding(dp(16), dp(10), dp(16), dp(10));
        t.setBackground(new HudDrawable(getResources().getDisplayMetrics().density, Color.argb(10, 255, 255, 255), 0, 0, WARN_AMBER));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.bottomMargin = dp(8);
        mList.addView(t, lp);
    }

    private TextView chevron() {
        TextView t = mono("▸", 18, ACCENT);
        t.setLetterSpacing(0);
        return t;
    }

    private interface IntSetter { void set(int v); }

    /** tema dei dialoghi: scuro con le scelte nel rosso dell'app (res/values/themes.xml) */
    private int dialogTheme() {
        int id = getResources().getIdentifier("T5JoolDialog", "style", getPackageName());
        return id != 0 ? id : android.R.style.Theme_DeviceDefault_Dialog_Alert;
    }

    /** interruttori rossi come il resto dell'app (il verde/grigio di sistema non c'entrava) */
    private static void tintSwitch(Switch sw) {
        int[][] states = { { android.R.attr.state_checked }, { } };
        sw.setThumbTintList(new android.content.res.ColorStateList(states,
            new int[] { ACCENT, Color.rgb(150, 140, 140) }));
        sw.setTrackTintList(new android.content.res.ColorStateList(states,
            new int[] { Color.argb(140, 226, 36, 30), Color.argb(90, 255, 255, 255) }));
    }

    private void toggle(String title, boolean value, IntSetter setter) {
        toggle(title, null, value, setter);
    }

    private void toggle(String title, String desc, boolean value, IntSetter setter) {
        final Switch sw = new Switch(this);
        tintSwitch(sw);
        sw.setChecked(value);
        sw.setClickable(false);
        sw.setFocusable(false);
        card(title, desc, null, sw, v -> {
            sw.setChecked(!sw.isChecked());
            setter.set(sw.isChecked() ? 1 : 0);
            mSettings.save(this);
        });
    }

    private void choice(String title, String[] labels, int selected, IntSetter setter) {
        choice(title, null, labels, selected, setter);
    }

    /** fino a 4 opzioni brevi: pulsanti affiancati nella scheda; altrimenti una lista in una finestra */
    private void choice(String title, String desc, String[] labels, int selected, IntSetter setter) {
        final int sel = Math.max(0, Math.min(selected, labels.length - 1));
        boolean shortLabels = labels.length <= 4;
        for (String l : labels)
            if (l.length() > 14)
                shortLabels = false;
        if (!shortLabels) {
            card(title, desc, labels[sel], chevron(), v ->
                new AlertDialog.Builder(this, dialogTheme())
                    .setTitle(title)
                    .setSingleChoiceItems(labels, sel, (d, which) -> {
                        setter.set(which);
                        mSettings.save(this);
                        d.dismiss();
                        showSettings();
                    })
                    .show());
            return;
        }
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(18), dp(12), dp(16), dp(12));
        c.setBackground(new HudDrawable(getResources().getDisplayMetrics().density, CARD, LINE, 0, 0));
        c.addView(text(title, 15, TEXT, true));
        if (desc != null) {
            TextView d = text(desc, 12, TEXT_DIM, false);
            d.setPadding(0, dp(2), 0, 0);
            c.addView(d);
        }
        LinearLayout row = new LinearLayout(this);
        row.setPadding(0, dp(10), 0, 0);
        for (int i = 0; i < labels.length; ++i) {
            final int which = i;
            TextView b = text(labels[i], 14, i == sel ? Color.rgb(11, 11, 12) : TEXT_DIM, true);
            b.setGravity(Gravity.CENTER);
            b.setPadding(dp(14), dp(9), dp(14), dp(9));
            StateListDrawable bg = new StateListDrawable();
            int fill = i == sel ? ACCENT : Color.rgb(22, 24, 27);
            float dn = getResources().getDisplayMetrics().density;
            bg.addState(new int[] { android.R.attr.state_focused }, new HudDrawable(dn, fill, Color.WHITE, i == sel ? Color.WHITE : ACCENT, 0));
            bg.addState(new int[] { android.R.attr.state_pressed }, new HudDrawable(dn, fill, Color.WHITE, ACCENT, 0));
            bg.addState(new int[] {}, new HudDrawable(dn, fill, LINE, 0, 0));
            b.setBackground(bg);
            b.setFocusable(true);
            b.setClickable(true);
            b.setOnClickListener(v -> {
                setter.set(which);
                mSettings.save(this);
                showSettings();
            });
            LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(0, -2, 1);
            blp.rightMargin = i < labels.length - 1 ? dp(8) : 0;
            row.addView(b, blp);
        }
        c.addView(row);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.bottomMargin = dp(8);
        mList.addView(c, lp);
    }

    private void slider(String title, int min, int max, int value, String unit, IntSetter setter) {
        slider(title, null, min, max, value, unit, setter);
    }

    private void slider(String title, String desc, int min, int max, int value, String unit, IntSetter setter) {
        LinearLayout c = card(title, desc, null, null, null);
        final TextView label = text(value + unit, 14, TEXT, false);
        label.setGravity(Gravity.END);
        SeekBar sb = new SeekBar(this);
        sb.setProgressTintList(android.content.res.ColorStateList.valueOf(ACCENT));
        sb.setThumbTintList(android.content.res.ColorStateList.valueOf(ACCENT));
        sb.setProgressBackgroundTintList(android.content.res.ColorStateList.valueOf(Color.argb(110, 255, 255, 255)));
        sb.setMax(max - min);
        sb.setProgress(value - min);
        sb.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean user) { label.setText((p + min) + unit); setter.set(p + min); }
            @Override public void onStartTrackingTouch(SeekBar s) { }
            @Override public void onStopTrackingTouch(SeekBar s) { mSettings.save(LauncherActivity.this); }
        });
        c.addView(sb, new LinearLayout.LayoutParams(dp(240), -2));
        c.addView(label, new LinearLayout.LayoutParams(dp(56), -2));
    }

    /** voci dell'overlay di DXVK: scelta multipla */
    private void hudItemsCard() {
        final String[] keys = T5Settings.HUD_KEYS;
        java.util.List<String> on = java.util.Arrays.asList(mSettings.dxvkHudItems.split(","));
        StringBuilder summary = new StringBuilder();
        final boolean[] checked = new boolean[keys.length];
        for (int i = 0; i < keys.length; ++i) {
            checked[i] = on.contains(keys[i]);
            if (checked[i])
                summary.append(summary.length() > 0 ? ", " : "").append(T5Settings.HUD_LABELS[i]);
        }
        card("Overlay items", "What the graphics overlay shows", summary.length() > 0 ? summary.toString() : "FPS", chevron(), v ->
            new AlertDialog.Builder(this, dialogTheme())
                .setTitle("Overlay items")
                .setMultiChoiceItems(T5Settings.HUD_LABELS, checked, (d, which, isChecked) -> checked[which] = isChecked)
                .setPositiveButton("OK", (d, w) -> {
                    StringBuilder sb = new StringBuilder();
                    for (int i = 0; i < keys.length; ++i)
                        if (checked[i])
                            sb.append(sb.length() > 0 ? "," : "").append(keys[i]);
                    mSettings.dxvkHudItems = sb.length() > 0 ? sb.toString() : "fps";
                    mSettings.save(this);
                    showSettings();
                })
                .setNegativeButton("Cancel", null)
                .show());
    }

    private interface TextSetter { void set(String v); }

    private void textField(String title, String value, String hint, boolean multiline, TextSetter setter) {
        textField(title, null, value, hint, multiline, setter);
    }

    private void textField(String title, String desc, String value, String hint, boolean multiline, TextSetter setter) {
        card(title, desc, value == null || value.isEmpty() ? hint : value, chevron(), v -> {
            final EditText e = new EditText(this);
            e.setText(value);
            e.setTextColor(TEXT);
            e.setHint(hint);
            if (!multiline)
                e.setSingleLine(true);
            else
                e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_MULTI_LINE);
            new AlertDialog.Builder(this, dialogTheme())
                .setTitle(title)
                .setView(e)
                .setPositiveButton("OK", (d, w) -> { setter.set(e.getText().toString()); mSettings.save(this); showSettings(); })
                .setNegativeButton("Cancel", null)
                .show();
        });
    }

    // ------------------------------------------------------------------------------- preset grafici
    private static final String[] PRESET_LABELS = { "Potato", "Battery", "Balanced", "Quality", "Smooth" };
    private static final String[] PRESET_HINTS = {
        "360p, Potato quality, 30 FPS, no extras: for weak devices, as light as it gets",
        "720p, low quality, 30 FPS: cooler and longer battery",
        "About 900p, medium quality, 60 FPS, FXAA: the best mix for most devices",
        "Native resolution, high quality, 60 FPS, FXAA",
        "720p, medium quality, 120 FPS: for high refresh rate screens" };

    /** altezza di rendering piu' vicina a target tra quelle proposte (0 = nativa) */
    private int nearestHeight(int target) {
        int[] heights = T5Settings.renderHeights(this);
        if (target <= 0 || heights.length == 0 || target >= heights[0])
            return 0;
        int best = heights[0];
        for (int h : heights)
            if (Math.abs(h - target) < Math.abs(best - target))
                best = h;
        return best == heights[0] ? 0 : best;
    }

    private void applyPreset(int p) {
        int[] screen = T5Settings.screenSize(this);
        int h;
        switch (p) {
            case 0: h = nearestHeight(360); mSettings.quality = 3; mSettings.fps = 30; mSettings.postAa = 0; mSettings.effects = 2; mSettings.viewDistance = 3; break;
            case 1: h = nearestHeight(720); mSettings.quality = 0; mSettings.fps = 30; mSettings.postAa = 0; mSettings.effects = 1; mSettings.viewDistance = 1; break;
            case 2: h = nearestHeight(900); mSettings.quality = 1; mSettings.fps = 60; mSettings.postAa = 1; mSettings.effects = 0; mSettings.viewDistance = 0; break;
            case 3: h = 0; mSettings.quality = 2; mSettings.fps = 60; mSettings.postAa = 1; mSettings.effects = 0; mSettings.viewDistance = 0; break;
            default: h = nearestHeight(720); mSettings.quality = 1; mSettings.fps = 120; mSettings.postAa = 1; mSettings.effects = 1; mSettings.viewDistance = 0; break;
        }
        mSettings.renderHeight = h;
        mSettings.resolution = h == 0 || screen[1] <= 0 ? 100 : Math.round(h * 100f / screen[1]);
        mSettings.upscaler = 0;
        if (p == 0) { // Potato: anche le scritte a schermo che costano qualcosa
            mSettings.dxvkHud = false;
            mSettings.lsfg = false;
        }
        mSettings.save(this);
        toast(PRESET_LABELS[p] + " preset applied");
        showSettings();
    }

    // ------------------------------------------------------------------------------- voci per categoria
    private void buildSettings() {
        switch (mCategory) {
            case 0: buildGame(); break;
            case 1: buildGraphics(); break;
            case 2: buildControls(); break;
            case 3: buildTouch(); break;
            case 4: buildAdvanced(); break;
            case 5: buildAchievements(); break;
            default: buildAbout(); break;
        }
    }

    private void buildGame() {
        section("GAME FILES", "T5Jool needs your own copy of Call of Duty: Black Ops for PC");
        String folderProblem = gameFilesProblem();
        card("Game folder", folderProblem != null ? "Problem: " + folderProblem : "Ready: main/ and zone/ found",
            mSettings.gameDir, chevron(), v -> new AlertDialog.Builder(this, dialogTheme())
                .setTitle("Game folder")
                .setMessage("Folder with the Black Ops (PC) files: main/ and zone/.")
                .setPositiveButton("Choose folder", (d, w) -> pickFolder())
                .setNeutralButton("Type path", (d, w) -> typeFolder())
                .setNegativeButton("Cancel", null)
                .show());
        if (!hasStorage())
            card("Storage access", "Needed to read the game files", "Not granted: tap to allow", chevron(), v -> requestStorage());
        toggle("Shrink game files", "After conversion the original zone files (.ff) are emptied to 0 KB: the game only reads "
            + "the converted .kbz. Frees several GB, but to convert again (a new T5Jool that asks for it, or kbz/ deleted) "
            + "you have to copy zone/ from the PC again", mSettings.shrinkZones, v -> {
            mSettings.shrinkZones = v != 0;
            mSettings.save(this);
            if (mSettings.shrinkZones)
                new AlertDialog.Builder(this, dialogTheme())
                    .setTitle("Shrink game files")
                    .setMessage("Empty the zone files that are already converted now? Keep a copy of the game on your PC.")
                    .setPositiveButton("Empty them", (d, w) -> shrinkZonesNow())
                    .setNegativeButton("Later", null)
                    .show();
        });
        section("PLAYER");
        textField("Player name", "Shown to the other players in co-op", mSettings.playerName, "Player", false,
            v -> mSettings.playerName = v.trim());
        section("ONLINE");
        toggle("Direct connections only", "Join online games only when your phone can connect straight to the host. "
            + "Off: when it can't, the game goes through our relay server, which works almost always but adds ping. "
            + "The scoreboard shows Direct, Relay or LAN", mSettings.directOnly, v -> mSettings.directOnly = v != 0);
        section("VIEW");
        slider("Field of view", "Wider view in game. At 65 the game's own setting is used", 65, 120, mSettings.fov, "\u00b0",
            v -> mSettings.fov = v);
        section("MODS", "Community mods and custom maps made with the Black Ops mod tools");
        card("Install a mod or custom map", "From a .zip you downloaded, its .ff files or an extracted folder",
            "Pick", chevron(), v -> pickModSource());
        toggle("Jool Menu (mod menu)", "Built-in mod. On: open it by holding L3 + R3 on a controller or with the JOOL touch button, only in your own games "
            + "(solo, as host, campaign, Multiplayer vs bots). Off: not installed, nothing in the game",
            mSettings.modMenu, v -> mSettings.modMenu = v != 0);
        toggle("Split-screen (experimental)", "Two players on one screen in Zombies, for a TV: connect two controllers, "
            + "then pick Split-Screen on the Zombies main menu. The first controller is player 1, the second player 2. "
            + "The scene is drawn twice, so expect about half the frame rate", mSettings.splitScreen,
            v -> mSettings.splitScreen = v != 0);
        {
            // the weapon's camo without the Jool Menu: a look only on your screen, so it works in any game
            java.util.List<String> camos = T5Settings.camoNames();
            String[] labels = new String[camos.size() + 1];
            labels[0] = "Keep the in-game choice";
            int sel = 0;
            for (int i = 0; i < camos.size(); ++i) {
                labels[i + 1] = camos.get(i);
                if (camos.get(i).equals(mSettings.camo)) sel = i + 1;
            }
            choice("Weapon camo", "The weapon in your hands, in every game (only you see it). Custom camos come from the Camo editor",
                labels, sel, which -> mSettings.camo = which == 0 ? "" : camos.get(which - 1));
        }
        card("Camo editor", "Make weapon camos: patterns, colours, or an image from your gallery",
            "Open", chevron(), v -> startActivity(new android.content.Intent(this, CamoEditorActivity.class)));
        {
            List<String> mods = T5Settings.mods(mSettings.gameDir);
            String[] labels = new String[mods.size() + 1];
            labels[0] = "None (base game)";
            int sel = 0;
            for (int i = 0; i < mods.size(); ++i) {
                labels[i + 1] = mods.get(i);
                if (mods.get(i).equals(mSettings.mod))
                    sel = i + 1;
            }
            if (mods.isEmpty())
                card("Mod", "No mods found in " + new File(mSettings.gameDir, "mods").getPath(), "None", null, null);
            else
                choice("Mod", "The game starts with this mod. To play a mod online everyone needs the same one", labels, sel,
                    which -> mSettings.mod = which == 0 ? "" : mods.get(which - 1));
        }

    }

    private void buildGraphics() {
        section("RENDERER", "Vulkan through DXVK is the default. OpenGL ES is experimental: try it on GPUs whose Vulkan driver cannot run the game. Vulkan native is a test build of a renderer of our own");
        choice("Renderer", "Graphics API the game draws with", T5Settings.RENDERER_LABELS, mSettings.renderer,
            which -> { mSettings.renderer = which; showSettings(); });   // the upscaler and overlay rows below depend on it
        section("GRAPHICS DRIVER", "Turnip (Mesa) is usually faster and more compatible than the system driver on Adreno");
        choice("Vulkan driver", "Driver used by the game", driverLabels(), driverIndex(), which -> {
            List<String> names = driverNames();
            mSettings.driver = which == 0 || which > names.size() ? "" : names.get(which - 1);
            if (mSettings.driver.isEmpty()) // scelto a mano: niente piu' richiesta di scaricare Turnip
                updatePrefs().edit().putBoolean("trySystemDriver", true).apply();
        });
        card("Download a driver", isAdreno() ? "Get a tested Turnip driver from GitHub and install it automatically"
            : "Experimental: get the PanVK driver for Mali GPUs from GitHub", null, chevron(), v -> chooseDriverDownload(null));
        card("Import a driver", "A Turnip / Adreno driver .zip with meta.json", null, chevron(), v -> importDriver());
        if (!mSettings.driver.isEmpty())
            card("Delete selected driver", null, mSettings.driver, chevron(), v -> deleteDriver());

        section("QUICK PRESETS", "One tap sets resolution, quality, FPS limit and antialiasing. You can fine-tune below");
        for (int i = 0; i < PRESET_LABELS.length; ++i) {
            final int p = i;
            card(PRESET_LABELS[i], PRESET_HINTS[i], null, chevron(), v -> applyPreset(p));
        }

        section("IMAGE");
        {
            // risoluzioni vere (1920x1080, 1600x900, 1280x720...) calcolate dallo schermo
            int[] screen = T5Settings.screenSize(this);
            int[] heights = T5Settings.renderHeights(this);
            String[] labels = new String[heights.length];
            int selected = 0;
            int current = Math.round(mSettings.renderScale(this) * screen[1]);
            for (int i = 0; i < heights.length; ++i) {
                int w = (Math.round(screen[0] * heights[i] / (float) screen[1]) + 1) & ~1;
                labels[i] = w + " x " + heights[i] + (i == 0 ? "  (native)" : "  (" + Math.round(heights[i] * 100f / screen[1]) + "%)");
                if (Math.abs(heights[i] - current) < Math.abs(heights[selected] - current))
                    selected = i;
            }
            choice("Render resolution", "Lower = more FPS and less heat; the image is upscaled to the screen", labels,
                selected, which -> {
                    mSettings.renderHeight = which == 0 ? 0 : heights[which];
                    mSettings.resolution = which == 0 ? 100 : Math.round(heights[which] * 100f / screen[1]);
                });
        }
        if (mSettings.renderScale(this) < 0.99f && mSettings.renderer == 1) {
            // OpenGL ES (0.15): one upscaler, bilinear plus adaptive sharpening; stored as GSR so the setting
            // carries over if the renderer is switched back to Vulkan
            choice("Upscaler", "How the lower resolution is enlarged to the screen",
                new String[] { "Sharpened (recommended)", "Bilinear" }, mSettings.upscaler == 2 ? 1 : 0,
                which -> mSettings.upscaler = which == 1 ? 2 : 0);
        } else if (mSettings.renderScale(this) < 0.99f) {
            choice("Upscaler", "How the lower resolution is enlarged to the screen", T5Settings.UPSCALER_LABELS,
                mSettings.upscaler, which -> mSettings.upscaler = which);
            if (mSettings.upscaler == 0)
                choice("Upscaler sharpness", "Higher = sharper, but more shimmering edges", T5Settings.SHARP_LABELS,
                    indexOf(T5Settings.SHARP_VALUES, mSettings.sharpness), which -> mSettings.sharpness = T5Settings.SHARP_VALUES[which]);
        }
        choice("Antialiasing", "FXAA smooths jagged edges (about 1 ms per frame); it takes the place of the upscaler",
            new String[] { "Off", "FXAA" }, mSettings.postAa, which -> mSettings.postAa = which);
        choice("Graphics quality", "Texture detail and effects. Shadows: only on High, unless set below",
            T5Settings.QUALITY_LABELS, mSettings.quality, which -> mSettings.quality = which);
        choice("Shadows", "Shadows draw the scene again from the sun and from up to four lights, the biggest "
            + "frame rate cost on phones. Low: the sun's and one light's only. Auto follows the quality (Full with High)",
            T5Settings.SHADOWS_LABELS, mSettings.shadows, which -> mSettings.shadows = which);
        choice("Effects", "Fewer particles in fire, smoke and light beams: helps weak GPUs when an effect fills the screen",
            T5Settings.EFFECTS_LABELS, mSettings.effects, which -> mSettings.effects = which);
        choice("View distance", "Far-away buildings and objects are not drawn. On big Campaign and Multiplayer maps this "
            + "removes thousands of draw calls: try Medium or Near if the frame rate drops when you look at the horizon",
            T5Settings.VIEW_DISTANCE_LABELS, mSettings.viewDistance, which -> mSettings.viewDistance = which);
        choice("Model detail", "How soon models switch to simpler versions with fewer polygons as they get farther away. "
            + "Low or Lowest helps weak GPUs with many zombies on screen; Ultra keeps full detail farther (heavier)",
            T5Settings.MODEL_DETAIL_LABELS, mSettings.modelDetail, which -> mSettings.modelDetail = which);

        section("SMOOTHNESS");
        choice("FPS limit", "A lower limit keeps the device cooler and the frame rate steadier", T5Settings.FPS_LABELS,
            indexOf(T5Settings.FPS_VALUES, mSettings.fps), which -> mSettings.fps = T5Settings.FPS_VALUES[which]);
        toggle("V-Sync", "Off = less input lag (the FPS limit still applies)", mSettings.vsync, v -> mSettings.vsync = v != 0);

        section("LOSSLESS SCALING FRAME GENERATION", "Experimental. Adds generated frames between the real ones");
        note("Smoother motion with a little more input lag. It also uses the GPU, so the real frame rate can drop a bit: "
            + "it works best when the game already reaches its FPS limit. You need your own copy of Lossless Scaling "
            + "(Steam): import its Lossless.dll once, it stays in the app's private storage.");
        boolean hasDll = T5Settings.lsfgDll(this).isFile();
        card("Lossless.dll", "Steam/steamapps/common/Lossless Scaling/Lossless.dll",
            hasDll ? "Imported" : "Not imported: tap to pick it", chevron(), v -> {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("*/*");
                startActivityForResult(i, REQ_LSFG_DLL);
            });
        if (hasDll) {
            toggle("Frame generation", "Show FPS then shows both numbers, e.g. 60 FPS -> 120 LSFG", mSettings.lsfg,
                v -> { mSettings.lsfg = v != 0; showSettings(); });
            if (mSettings.lsfg) {
                choice("Multiplier", "Frames on screen for each real frame", T5Settings.LSFG_MULT_LABELS,
                    mSettings.lsfgMultiplier, which -> mSettings.lsfgMultiplier = which);
                choice("Flow scale", "Lower = lighter on the GPU, slightly less precise", T5Settings.LSFG_FLOW_LABELS,
                    mSettings.lsfgFlow, which -> mSettings.lsfgFlow = which);
                toggle("Performance mode", "A lighter model: faster, slightly lower quality", mSettings.lsfgPerformance,
                    v -> mSettings.lsfgPerformance = v != 0);
            }
        }

        section("ON-SCREEN INFO");
        toggle("Show FPS", "Frame counter at the top left", mSettings.showFps, v -> mSettings.showFps = v != 0);
        toggle(mSettings.renderer == 0 ? "DXVK overlay" : "Graphics overlay",
            mSettings.renderer == 1 ? "FPS, frame times, GPU time and driver (memory and the rest are Vulkan only)"
            : mSettings.renderer == 2 ? "CPU, GPU, RAM and FPS in one line, frame times, GPU and driver"
                                    : "Detailed graphics stats (GPU load, frame times...)", mSettings.dxvkHud,
            v -> { mSettings.dxvkHud = v != 0; showSettings(); });
        if (mSettings.dxvkHud) {
            hudItemsCard();
            choice("Overlay size", null, T5Settings.HUD_SCALE_LABELS, mSettings.dxvkHudScale, which -> mSettings.dxvkHudScale = which);
        }
    }

    private void buildControls() {
        section("CONTROLLER");
        card("Connected controller", null, connectedController(), null, null);
        choice("Controller type", T5Settings.PAD_PROFILE_HINTS[mSettings.padProfile], T5Settings.PAD_PROFILES,
            mSettings.padProfile, which -> mSettings.setPadProfile(which));
        boolean defaultMap = mSettings.padMap == null
            || mSettings.padMap.equals(T5Settings.PAD_PROFILE_DEFAULT_MAPS[mSettings.padProfile]);
        card("Button mapping", "Choose which button does what. Each controller type keeps its own",
            (defaultMap ? "Default" : "Custom") + " · " + T5Settings.PAD_PROFILES[mSettings.padProfile], chevron(), v -> showMapping());
        toggle("Swap sticks", "Left-handed: move with the right stick, look with the left", mSettings.padSwap,
            v -> mSettings.padSwap = v != 0);
        section("MOVEMENT AND AIMING");
        slider("Sight zoom", "Zoom when aiming with sights (iron sights, red dot). 100% is each weapon's own zoom, lower zooms less. Also in the game's options", 50, 150,
            mSettings.sightZoom, "%", v -> mSettings.sightZoom = v);
        slider("Scope zoom", "Zoom when aiming with scopes (snipers). 100% is each weapon's own zoom. Also in the game's options", 50, 150,
            mSettings.scopeZoom, "%", v -> mSettings.scopeZoom = v);
        toggle("Full speed strafing and backwards", "The game slows moving sideways (80%) and backwards (70%), on PC too. "
            + "On: full speed in every direction, in your own games and for everyone when you host", mSettings.fullSpeed,
            v -> mSettings.fullSpeed = v != 0);
        section("KEYBOARD AND MOUSE");
        slider("Mouse sensitivity", "How fast the camera turns with the mouse. 50 is the game's default (sensitivity 5.0), 100 is twice as fast", 5, 300,
            mSettings.mouseSens, "", v -> mSettings.mouseSens = v);
        toggle("Hold to aim (right mouse button)", "On: aim while the button is held. Off: a click aims, another click "
            + "stops, as the game's default", mSettings.kbmAdsHold, v -> mSettings.kbmAdsHold = v != 0);
        section("VIBRATION");
        toggle("Vibration", "Controller rumble, or the device's motor without a controller", mSettings.rumble,
            v -> mSettings.rumble = v != 0);
        slider("Vibration strength", null, 10, 100, mSettings.rumbleStrength, "%", v -> mSettings.rumbleStrength = v);
    }

    private void buildTouch() {
        section("ON-SCREEN CONTROLS");
        choice("Virtual controls", "When the touch buttons are shown",
            new String[] { "Automatic (hidden with a controller)", "Always visible", "Off" },
            mSettings.virtualControls, which -> mSettings.virtualControls = which);
        card("Edit layout", "Move and resize the on-screen buttons. Campaign, Zombies and Multiplayer each keep their own "
            + "layout (also in game: Pause > Touch controls layout)", null, chevron(), v ->
            new AlertDialog.Builder(this, dialogTheme())
                .setTitle("Edit the layout for")
                .setItems(new String[] { "Campaign", "Zombies", "Multiplayer" },
                    (d, which) -> showTouchLayout(new String[] { "sp", "zm", "mp" }[which]))
                .show());
        slider("Opacity", null, 10, 100, mSettings.touchOpacity, "%", v -> mSettings.touchOpacity = v);
        slider("Size", null, 60, 160, mSettings.touchScale, "%", v -> mSettings.touchScale = v);
        slider("Look speed", "How fast the camera turns when you drag", 20, 400, mSettings.touchLook, "%",
            v -> mSettings.touchLook = v);
        slider("Aim smoothing", "Higher is smoother, lower reacts faster. 0 turns it off", 0, 100, mSettings.touchSmooth, "%",
            v -> mSettings.touchSmooth = v);
        toggle("Aim while holding Fire and Aim", "Dragging a finger on the Fire or Aim button also turns the camera. "
            + "Off: those buttons only fire and aim, the camera stays still", mSettings.touchButtonLook,
            v -> mSettings.touchButtonLook = v != 0);
        toggle("AIM+FIRE button", "One button that aims down the sights and then fires on its own, as in phone shooters. "
            + "Move or resize it in the layout editor", mSettings.touchAdsFire,
            v -> mSettings.touchAdsFire = v != 0);
        toggle("Sprint with the stick", "Pushing the move stick past its ring sprints. Off: only the sprint button "
            + "(or L3) sprints", mSettings.touchAutoSprint, v -> mSettings.touchAutoSprint = v != 0);
        toggle("L3 and R3 buttons", "Two extra buttons for the stick clicks, for mods and menus that use them. "
            + "Sprint and melee still work as before. Move or resize them in the layout editor", mSettings.touchSticks,
            v -> mSettings.touchSticks = v != 0);
        section("GYRO AIMING", "Aim by moving the device");
        choice("Gyro aiming", null, T5Settings.GYRO_LABELS, Math.max(0, Math.min(2, mSettings.gyro)), which -> mSettings.gyro = which);
        if (mSettings.gyro != 0) {
            slider("Gyro sensitivity", null, 20, 500, mSettings.gyroSens, "%", v -> mSettings.gyroSens = v);
            toggle("Invert horizontal", null, mSettings.gyroInvertX, v -> mSettings.gyroInvertX = v != 0);
            toggle("Invert vertical", null, mSettings.gyroInvertY, v -> mSettings.gyroInvertY = v != 0);
        }
    }

    private void buildAdvanced() {
        section("ADVANCED", "Only change these if you know what they do");
        textField("Extra command line", "Passed to the game at start", mSettings.extraArgs, "None (e.g. +set developer 1)",
            false, v -> mSettings.extraArgs = v.trim());
        textField("Environment variables", "One NAME=value per line, for DXVK, Turnip or the game", mSettings.envVars,
            "None (e.g. TU_DEBUG=...)", true, v -> mSettings.envVars = v.trim());
        section("LOGS");
        choice("Game log detail", "More detail helps bug reports but costs a little performance", T5Settings.LOG_LABELS,
            Math.max(0, Math.min(2, mSettings.logLevel)), which -> mSettings.logLevel = which);
        card("Export logs to Download", "Zip with game.txt, crashes and logcat", null, chevron(), v -> exportLogs());
        card("Save logcat now", null, T5Settings.logsDir().getAbsolutePath(), chevron(), v -> {
            File f = dumpLogcat("logcat");
            toast(f != null ? "Saved " + f.getName() : "logcat failed");
        });
    }

    /** Black Ops' own achievements, as the game saved them (src/t5/t5_achievements.cpp): home/achievements.txt */
    private void buildAchievements() {
        Stats stats = readStats();
        section("STATISTICS", stats.playSeconds == 0 ? "Counted from 0.14 on: play a map and they show up here"
            : "Counted on this device from 0.14 on");
        if (stats.playSeconds > 0) {
            card("Time played", null, duration(stats.playSeconds), null, null);
            card("Kills", "Enemies you killed, in every mode", String.valueOf(stats.kills), null, null);
            java.util.Collections.sort(stats.maps, (a, b) -> Long.compare(Long.parseLong(b[1]), Long.parseLong(a[1])));
            for (String[] m : stats.maps) {
                boolean zm = m[0].startsWith("zombie_");
                card(mapTitle(m[0]), zm ? "Zombies" : null, duration(Long.parseLong(m[1]))
                    + (zm && !m[2].equals("0") ? "  ·  best round " + m[2] : ""), null, null);
            }
        }
        java.util.List<String[]> got = new java.util.ArrayList<>();
        File f = new File(new File(T5Settings.root(), "home"), "achievements.txt");
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f))) {
            for (String line; (line = r.readLine()) != null;) {
                String[] p = line.trim().split("\t");
                if (p.length > 0 && !p[0].isEmpty())
                    got.add(p);
            }
        } catch (Exception ignored) {
        }
        section("ACHIEVEMENTS", got.isEmpty()
            ? "None yet. The game's own achievements unlock as you play: Easter Eggs, campaign and Zombies challenges, Zork. Mods earn none, as in the original game"
            : got.size() + " unlocked. The game's own achievements, saved on this device; mods earn none, as in the original game");
        java.text.DateFormat df = java.text.DateFormat.getDateTimeInstance(java.text.DateFormat.MEDIUM,
            java.text.DateFormat.SHORT);
        for (int i = got.size() - 1; i >= 0; --i) {   // newest first
            String[] p = got.get(i);
            String when = null;
            if (p.length > 1)
                try {
                    when = df.format(new java.util.Date(Long.parseLong(p[1]) * 1000L));
                } catch (NumberFormatException ignored) {
                }
            card(achievementTitle(p[0]), p[0], when, null, null);
        }
    }

    /** "SP_ZOM_SILVERBACK" -> "Zom Silverback": the IDs are what the game keeps (Steam had the titles) */
    static String achievementTitle(String id) {
        String s = id;
        if (s.startsWith("SP_") || s.startsWith("MP_"))
            s = s.substring(3);
        if (s.startsWith("LVL_"))
            s = s.substring(4);
        StringBuilder b = new StringBuilder();
        for (String w : s.split("_")) {
            if (w.isEmpty())
                continue;
            if (b.length() > 0)
                b.append(' ');
            b.append(Character.toUpperCase(w.charAt(0))).append(w.substring(1).toLowerCase(java.util.Locale.ROOT));
        }
        return b.toString();
    }

    private void buildAbout() {
        section("HELP");
        card("Report a problem", "Bug or crash? Saves the logs and opens a GitHub issue or Discord", null, chevron(),
            v -> reportBug(false));
        card("Check for updates", "T5Jool " + versionName() + " - also checks your Turnip driver", null, chevron(),
            v -> checkUpdates(true));

        section("ABOUT");
        aboutHero();
        section("YOUR DEVICE");
        deviceGrid();
        discordBanner();
    }

    private static final int DISCORD_BLURPLE = Color.rgb(88, 101, 242);

    /** T5Jool: About nello stile della home: carta scura con filo rosso a sinistra, logo, nome spaziato,
     *  pillola squadrata e testo mono; sotto, righe chiave/valore (versione, build, renderer, motore, licenza) */
    private void aboutHero() {
        LinearLayout outer = new LinearLayout(this);
        outer.setBackgroundColor(CARD);
        View stripe = new View(this);
        stripe.setBackgroundColor(ACCENT);
        outer.addView(stripe, new LinearLayout.LayoutParams(dp(3), -1));
        LinearLayout c = new LinearLayout(this);
        c.setOrientation(LinearLayout.VERTICAL);
        c.setPadding(dp(20), dp(18), dp(20), dp(16));
        outer.addView(c, new LinearLayout.LayoutParams(0, -2, 1));

        LinearLayout header = new LinearLayout(this);
        header.setGravity(Gravity.CENTER_VERTICAL);
        Bitmap logo = drawable("logo_t5");
        if (logo != null) {
            ImageView lv = new ImageView(this);
            lv.setImageBitmap(logo);
            lv.setAdjustViewBounds(true);
            LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(-2, dp(52));
            llp.rightMargin = dp(16);
            header.addView(lv, llp);
        }
        LinearLayout titles = new LinearLayout(this);
        titles.setOrientation(LinearLayout.VERTICAL);
        LinearLayout titleRow = new LinearLayout(this);
        titleRow.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = text("T5JOOL", 26, TEXT, true);
        title.setLetterSpacing(0.18f);
        titleRow.addView(title);
        TextView pill = mono(("ALPHA " + versionName().replace("-alpha", "")).toUpperCase(Locale.US), 10, Color.rgb(11, 11, 12));
        pill.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        pill.setPadding(dp(8), dp(3), dp(8), dp(3));
        pill.setBackgroundColor(ACCENT);
        LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(-2, -2);
        plp.leftMargin = dp(12);
        titleRow.addView(pill, plp);
        titles.addView(titleRow);
        titles.addView(mono("BLACK OPS RECOMP // NATIVE ARM64", 10, TEXT_DIM));
        header.addView(titles, new LinearLayout.LayoutParams(0, -2, 1));
        c.addView(header);

        View rule = new View(this);
        rule.setBackgroundColor(Color.rgb(32, 34, 37));
        LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(-1, dp(1));
        rlp.topMargin = dp(14);
        rlp.bottomMargin = dp(10);
        c.addView(rule, rlp);

        String[][] rows = {
            { "VERSION", versionName() },
            { "BUILD", "arm64" + ("v8.2".equals(BuildConfig.CPU_VARIANT) ? " · ARMv8.2-A" : " · generic") },
            { "RENDERER", mSettings.renderer == 1 ? "OpenGL ES" : mSettings.renderer == 2 ? "Vulkan · native" : "Vulkan · DXVK" },
            { "ENGINE", "OpenBLOPS-NX, native port" },
            { "LICENSE", "GPL-3.0 · source on GitHub" },
        };
        for (String[] r : rows) {
            LinearLayout line = new LinearLayout(this);
            line.setPadding(0, dp(3), 0, dp(3));
            TextView key = mono(r[0], 10, TEXT_DIM);
            key.setLetterSpacing(0.12f);
            line.addView(key, new LinearLayout.LayoutParams(dp(110), -2));
            line.addView(mono(r[1], 11, TEXT), new LinearLayout.LayoutParams(0, -2, 1));
            c.addView(line);
        }
        TextView credits = mono("MADE BY JOOLACE · FAN PROJECT, NOT AFFILIATED WITH ACTIVISION OR TREYARCH", 9,
            Color.rgb(120, 112, 108));
        credits.setLetterSpacing(0.06f);
        credits.setPadding(0, dp(12), 0, 0);
        c.addView(credits);

        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.bottomMargin = dp(8);
        mList.addView(outer, lp);
    }

    /** nome commerciale del SoC e della GPU dal modello (Build.SOC_MODEL): "CQ8725S" -> Snapdragon 8 Elite, Adreno 830 */
    private String[] chipNames() {
        String soc = socName() == null ? "" : socName().toUpperCase(Locale.US);
        String[][] table = {
            { "CQ8725", "Snapdragon 8 Elite", "Adreno 830" }, { "SM8750", "Snapdragon 8 Elite", "Adreno 830" },
            { "SM8650", "Snapdragon 8 Gen 3", "Adreno 750" }, { "SM8635", "Snapdragon 8s Gen 3", "Adreno 735" },
            { "SM8550", "Snapdragon 8 Gen 2", "Adreno 740" }, { "QCS8550", "Snapdragon 8 Gen 2", "Adreno 740" },
            { "SM8475", "Snapdragon 8+ Gen 1", "Adreno 730" }, { "SM8450", "Snapdragon 8 Gen 1", "Adreno 730" },
            { "SM8350", "Snapdragon 888", "Adreno 660" }, { "SM8250", "Snapdragon 865", "Adreno 650" },
            { "SM7675", "Snapdragon 7+ Gen 3", "Adreno 732" }, { "SM7550", "Snapdragon 7 Gen 3", "Adreno 720" },
            { "SM7475", "Snapdragon 7+ Gen 2", "Adreno 725" }, { "SM6375", "Snapdragon 695", "Adreno 619" },
            { "SM6115", "Snapdragon 662", "Adreno 610" }, { "SM8150", "Snapdragon 855", "Adreno 640" },
        };
        for (String[] row : table)
            if (soc.startsWith(row[0]))
                return new String[] { row[1], row[2] };
        return new String[] { soc.isEmpty() ? Build.HARDWARE : soc, isAdreno() ? "Adreno" : "Mali / other" };
    }

    private View deviceTile(int icon, String label, String value) {
        LinearLayout t = new LinearLayout(this);
        t.setOrientation(LinearLayout.VERTICAL);
        t.setPadding(dp(14), dp(12), dp(12), dp(12));
        t.setBackground(box(CARD, Color.argb(60, 255, 255, 255), 1, 12));
        IconView iv = new IconView(this, icon, ACCENT);
        t.addView(iv, new LinearLayout.LayoutParams(dp(30), dp(30)));
        TextView l = text(label, 10, TEXT_DIM, true);
        l.setLetterSpacing(0.12f);
        l.setPadding(0, dp(8), 0, 0);
        t.addView(l);
        TextView v = text(value, 14, TEXT, true);
        v.setPadding(0, dp(2), 0, 0);
        t.addView(v);
        return t;
    }

    /** schede con icona: processore, GPU, RAM, sistema, schermo, driver, spazio libero */
    private void deviceGrid() {
        String[] chip = chipNames();
        int[] screen = T5Settings.screenSize(this);
        float hz = getWindowManager().getDefaultDisplay().getRefreshRate();
        long free = new File(mSettings.gameDir).getUsableSpace();
        String[][] items = {
            { "PROCESSOR", chip[0] + "\n" + socName() },
            { "GRAPHICS", chip[1] + "\n" + (mSettings.driver.isEmpty() ? "System driver" : mSettings.driver) },
            { "MEMORY", ramGb() + " RAM" },
            { "SYSTEM", "Android " + Build.VERSION.RELEASE + "\nAPI " + Build.VERSION.SDK_INT },
            { "DISPLAY", screen[0] + " x " + screen[1] + "\n" + Math.round(hz) + " Hz" },
            { "STORAGE", free > 0 ? String.format(Locale.US, "%.0f GB free", free / (1024.0 * 1024 * 1024)) : "n/a" },
        };
        int[] icons = { IconView.CPU, IconView.GPU, IconView.RAM, IconView.OS, IconView.SCREEN, IconView.STORAGE };
        TextView model = text(Build.MANUFACTURER + " " + Build.MODEL, 15, TEXT, true);
        model.setPadding(dp(4), 0, 0, dp(8));
        mList.addView(model);
        for (int r = 0; r < 2; ++r) {
            LinearLayout row = new LinearLayout(this);
            for (int i = 0; i < 3; ++i) {
                int k = r * 3 + i;
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, -1, 1);
                lp.rightMargin = i < 2 ? dp(8) : 0;
                row.addView(deviceTile(icons[k], items[k][0], items[k][1]), lp);
            }
            LinearLayout.LayoutParams rlp = new LinearLayout.LayoutParams(-1, -2);
            rlp.bottomMargin = dp(8);
            mList.addView(row, rlp);
        }
    }

    /** banner di Discord nei suoi colori, in fondo */
    private void discordBanner() {
        LinearLayout c = new LinearLayout(this);
        c.setGravity(Gravity.CENTER_VERTICAL);
        c.setPadding(dp(20), dp(16), dp(20), dp(16));
        StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[] { android.R.attr.state_focused }, box(DISCORD_BLURPLE, Color.WHITE, 3, 14));
        bg.addState(new int[] { android.R.attr.state_pressed }, box(Color.rgb(71, 82, 196), Color.WHITE, 2, 14));
        bg.addState(new int[] {}, box(DISCORD_BLURPLE, DISCORD_BLURPLE, 0, 14));
        c.setBackground(bg);
        c.setFocusable(true);
        c.setClickable(true);
        c.setOnClickListener(v -> openDiscord());
        IconView logo = new IconView(this, IconView.DISCORD, Color.WHITE);
        LinearLayout.LayoutParams ilp = new LinearLayout.LayoutParams(dp(46), dp(46));
        ilp.rightMargin = dp(16);
        c.addView(logo, ilp);
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.addView(text("Join us on Discord", 18, Color.WHITE, true));
        col.addView(text("News, help, bug reports and co-op partners", 12, Color.rgb(225, 228, 255), false));
        c.addView(col, new LinearLayout.LayoutParams(0, -2, 1));
        TextView go = text("JOIN", 13, DISCORD_BLURPLE, true);
        go.setLetterSpacing(0.1f);
        go.setPadding(dp(16), dp(8), dp(16), dp(8));
        go.setBackground(box(Color.WHITE, Color.WHITE, 0, 20));
        c.addView(go);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(18);
        lp.bottomMargin = dp(8);
        mList.addView(c, lp);
    }

    // ---------------------------------------------------------------------------- mappatura controller
    private boolean mInMapping;

    private void showMapping() {
        mInMapping = true;
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackground(gridBackground());
        root.setPadding(dp(28), dp(16), dp(28), 0);
        LinearLayout top = new LinearLayout(this);
        top.setGravity(Gravity.CENTER_VERTICAL);
        View back = outlinedButton("Back", v -> { mInMapping = false; mSettings.save(this); showSettings(); });
        top.addView(back);
        TextView title = text("CONTROLLER MAPPING", 24, TEXT, true);
        title.setPadding(dp(18), 0, 0, 0);
        top.addView(title, new LinearLayout.LayoutParams(0, -2, 1));
        top.addView(outlinedButton("Reset", v -> {
            mSettings.padMap = T5Settings.PAD_PROFILE_DEFAULT_MAPS[mSettings.padProfile];
            mSettings.save(this);
            showMapping();
        }));
        root.addView(top);
        View line = new View(this);
        line.setBackgroundColor(ACCENT);
        LinearLayout.LayoutParams llp = new LinearLayout.LayoutParams(-1, dp(2));
        llp.topMargin = dp(12);
        root.addView(line, llp);
        ScrollView scroll = new ScrollView(this);
        mList = new LinearLayout(this);
        mList.setOrientation(LinearLayout.VERTICAL);
        mList.setPadding(0, dp(10), 0, dp(28));
        scroll.addView(mList);
        root.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        TextView hint = text("Profile: " + T5Settings.PAD_PROFILES[mSettings.padProfile]
            + ". Select an action, then press the controller button you want for it.", 13, TEXT_DIM, false);
        hint.setPadding(dp(4), 0, 0, dp(8));
        mList.addView(hint);
        for (int i = 0; i < T5Settings.PAD_ACTIONS.length; ++i) {
            final String action = T5Settings.PAD_ACTIONS[i];
            final String label = T5Settings.PAD_ACTION_LABELS[i];
            String button = mSettings.padButtonFor(action);
            TextView b = text(T5Settings.buttonLabel(button, mSettings.padProfile), 18, action.equals(button) ? TEXT : ACCENT, true);
            card(label, null, b, v -> captureButton(action, label));
        }
        setContentView(root);
        back.requestFocus();
    }

    private AlertDialog mCapture;
    private String mCaptureAction;

    private static String buttonFromKey(int keyCode) {
        switch (keyCode) {
            case KeyEvent.KEYCODE_BUTTON_A: return "a";
            case KeyEvent.KEYCODE_BUTTON_B: return "b";
            case KeyEvent.KEYCODE_BUTTON_X: return "x";
            case KeyEvent.KEYCODE_BUTTON_Y: return "y";
            case KeyEvent.KEYCODE_BUTTON_L1: return "lb";
            case KeyEvent.KEYCODE_BUTTON_R1: return "rb";
            case KeyEvent.KEYCODE_BUTTON_L2: return "lt";
            case KeyEvent.KEYCODE_BUTTON_R2: return "rt";
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return "ls";
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return "rs";
            case KeyEvent.KEYCODE_BUTTON_START: return "start";
            case KeyEvent.KEYCODE_BUTTON_SELECT: return "back";
            case KeyEvent.KEYCODE_DPAD_UP: return "up";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "down";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "left";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return "right";
            default: return null;
        }
    }

    private void captureButton(String action, String label) {
        mCaptureAction = action;
        mCapture = new AlertDialog.Builder(this, dialogTheme())
            .setTitle(label)
            .setMessage("Press a controller button...\n(touch outside to cancel)")
            .setOnKeyListener((d, keyCode, e) -> {
                String b = buttonFromKey(keyCode);
                if (b == null)
                    return false;
                if (e.getAction() == KeyEvent.ACTION_UP)
                    finishCapture(b);
                return true;
            })
            .setOnDismissListener(d -> mCapture = null)
            .create();
        // grilletti analogici: arrivano come movimento, non come tasto
        mCapture.setOnShowListener(d -> mCapture.getWindow().getDecorView().setOnGenericMotionListener((v, e) -> {
            float l = Math.max(e.getAxisValue(android.view.MotionEvent.AXIS_LTRIGGER), e.getAxisValue(android.view.MotionEvent.AXIS_BRAKE));
            float r = Math.max(e.getAxisValue(android.view.MotionEvent.AXIS_RTRIGGER), e.getAxisValue(android.view.MotionEvent.AXIS_GAS));
            if (l > 0.6f) { finishCapture("lt"); return true; }
            if (r > 0.6f) { finishCapture("rt"); return true; }
            return false;
        }));
        mCapture.show();
    }

    private void finishCapture(String button) {
        if (mCapture == null || mCaptureAction == null)
            return;
        mSettings.setPadButton(mCaptureAction, button);
        mSettings.save(this);
        mCaptureAction = null;
        mCapture.dismiss();
        showMapping();
    }

    private String connectedController() {
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (d == null || d.isVirtual())
                continue;
            int src = d.getSources();
            if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD || (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK)
                return "Connected: " + d.getName();
        }
        return "None (touch controls)";
    }

    private String socName() {
        return Build.VERSION.SDK_INT >= 31 ? Build.SOC_MODEL : Build.HARDWARE;
    }

    private String ramGb() {
        ActivityManager am = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
        ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
        am.getMemoryInfo(mi);
        return String.format(Locale.US, "%.1f GB", mi.totalMem / (1024.0 * 1024 * 1024));
    }

    private static int indexOf(int[] values, int v) {
        for (int i = 0; i < values.length; ++i)
            if (values[i] == v)
                return i;
        return 0;
    }

    private String versionName() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (Exception e) {
            return "?";
        }
    }

    private void toast(String s) {
        Toast.makeText(this, s, Toast.LENGTH_LONG).show();
    }

    // ------------------------------------------------------------------------- cartella del gioco
    // ------------------------------------------------------------------------- mod installer (0.18)
    private File modsDir() {
        File d = new File(mSettings.gameDir, "mods");
        d.mkdirs();
        return d;
    }

    /**
     * 0.18: the game lists a mod's files separated by spaces (the file list a listen server sends to
     * itself), so a folder like "mods/Project 115" splits into extra names and every map stops with
     * "file sum/name mismatch". Rename such a folder once, before the game starts.
     */
    private void renameModWithSpaces() {
        String mod = mSettings.mod;
        if (mod == null || mod.isEmpty() || !mod.matches(".*[\\s;\"].*"))
            return;
        File from = new File(modsDir(), mod);
        String clean = ModInstaller.cleanName(mod);
        File to = new File(modsDir(), clean);
        for (int n = 2; to.exists() && !T5Settings.isMod(to); ++n)
            to = new File(modsDir(), clean + "_" + n);
        if (to.exists() || from.renameTo(to)) {
            mSettings.mod = to.getName();
            toast("Mod folder renamed to " + to.getName() + " (names with spaces stop the game)");
        }
    }

    private void pickModSource() {
        new AlertDialog.Builder(this, dialogTheme())
            .setTitle("Install a mod or custom map")
            .setMessage("Pick what you downloaded: a .zip, a .7z, or a Windows .exe installer (most are a 7-Zip or zip archive "
                + "inside), or the mod's files (mod.ff, the map's .ff and the rest), or a folder you already extracted.\n\n"
                + ".rar archives and some installers (Inno Setup, NSIS) cannot be opened here: extract them first, "
                + "with ZArchiver or on a PC, then pick the folder.")
            .setPositiveButton("Zip or files", (d, w) -> {
                Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                i.addCategory(Intent.CATEGORY_OPENABLE);
                i.setType("*/*");
                i.putExtra(Intent.EXTRA_ALLOW_MULTIPLE, true);
                try {
                    startActivityForResult(i, REQ_MOD_FILES);
                } catch (Exception e) {
                    toast("No file picker available");
                }
            })
            .setNeutralButton("Folder", (d, w) -> {
                try {
                    startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQ_MOD_FOLDER);
                } catch (Exception e) {
                    toast("No folder picker available");
                }
            })
            .setNegativeButton("Cancel", null)
            .show();
    }

    private String displayName(Uri uri) {
        try (android.database.Cursor c = getContentResolver().query(uri,
                new String[] { android.provider.OpenableColumns.DISPLAY_NAME }, null, null, null)) {
            if (c != null && c.moveToFirst() && c.getString(0) != null)
                return c.getString(0);
        } catch (Exception ignored) {
        }
        String last = uri.getLastPathSegment();
        return last == null ? "file" : last.substring(last.lastIndexOf('/') + 1);
    }

    private void installModFiles(List<Uri> uris) {
        if (uris.isEmpty())
            return;
        List<Uri> zips = new ArrayList<>(), loose = new ArrayList<>();
        List<String> zipNames = new ArrayList<>(), looseNames = new ArrayList<>();
        String unsupported = null;
        for (Uri u : uris) {
            String n = displayName(u), l = n.toLowerCase(Locale.US);
            // 0.18: .7z archives and self-extracting .exe installers (7-Zip or zip inside) open here too
            if (l.endsWith(".zip") || l.endsWith(".7z") || l.endsWith(".exe")) { zips.add(u); zipNames.add(n); }
            else if (l.endsWith(".rar")) unsupported = n;
            else { loose.add(u); looseNames.add(n); }
        }
        if (zips.isEmpty() && loose.isEmpty() && unsupported != null) {
            new AlertDialog.Builder(this, dialogTheme())
                .setTitle("Extract it first")
                .setMessage(unsupported + " is a RAR archive, which this cannot open. Extract it first, for example with "
                    + "ZArchiver, then come back and pick the folder.")
                .setPositiveButton("OK", null)
                .show();
            return;
        }
        if (!zips.isEmpty()) {
            runModInstall("Installing " + (zips.size() == 1 ? zipNames.get(0) : zips.size() + " archives"), progress -> {
                ModInstaller.Result all = new ModInstaller.Result();
                for (int k = 0; k < zips.size(); ++k) {
                    final Uri u = zips.get(k);
                    final String n = zipNames.get(k), l = n.toLowerCase(Locale.US);
                    ModInstaller.Result r;
                    if (l.endsWith(".zip"))
                        r = ModInstaller.installZip(() -> getContentResolver().openInputStream(u), n, modsDir(), progress);
                    else {
                        // 7-Zip needs to seek, and an .exe is searched for its archive: work on a local copy
                        File tmp = new File(getCacheDir(), "mod-install.tmp");
                        try {
                            progress.step("Copying " + n);
                            try (java.io.InputStream in = getContentResolver().openInputStream(u);
                                 java.io.OutputStream out = new java.io.FileOutputStream(tmp)) {
                                byte[] buf = new byte[1 << 16];
                                for (int c; (c = in.read(buf)) > 0; )
                                    out.write(buf, 0, c);
                            }
                            r = l.endsWith(".7z") ? ModInstaller.install7z(tmp, 0, n, modsDir(), progress)
                                                  : ModInstaller.installExe(tmp, n, modsDir(), progress);
                        } catch (Exception e) {
                            r = new ModInstaller.Result();
                            r.error = "Copying " + n + " failed: " + e.getMessage();
                        } finally {
                            tmp.delete();
                        }
                    }
                    all.installed.addAll(r.installed);
                    all.warnings.addAll(r.warnings);
                    if (r.error != null)
                        all.error = all.error == null ? r.error : all.error + "\n\n" + r.error;
                }
                return all;
            });
            return;
        }
        // loose files: they all go in one mod folder, named after the map they carry
        String guess = null;
        for (String n : looseNames) {
            String l = n.toLowerCase(Locale.US);
            if (l.endsWith(".ff") && !l.equals("mod.ff") && !l.startsWith("en_")) { guess = ModInstaller.stem(n); break; }
        }
        if (guess == null)
            guess = ModInstaller.stem(looseNames.get(0));
        final EditText name = new EditText(this);
        name.setText(guess);
        name.setSingleLine(true);
        new AlertDialog.Builder(this, dialogTheme())
            .setTitle("Mod folder name")
            .setMessage("The " + loose.size() + " files go in mods/<name>/. Use the mod's own name if you know it.")
            .setView(name)
            .setPositiveButton("Install", (d, w) -> {
                List<ModInstaller.Opener> openers = new ArrayList<>();
                for (Uri u : loose)
                    openers.add(() -> getContentResolver().openInputStream(u));
                String chosen = name.getText().toString();
                runModInstall("Installing " + ModInstaller.cleanName(chosen),
                    progress -> ModInstaller.installFiles(looseNames, openers, chosen, modsDir(), progress));
            })
            .setNegativeButton("Cancel", null)
            .show();
    }

    private interface ModJob { ModInstaller.Result run(ModInstaller.Progress progress); }

    private void runModInstall(String title, ModJob job) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24), dp(16), dp(24), dp(8));
        TextView status = text("Starting...", 14, TEXT, false);
        box.addView(status);
        android.widget.ProgressBar bar = new android.widget.ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setIndeterminate(true);
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(-1, -2);
        blp.topMargin = dp(16);
        box.addView(bar, blp);
        AlertDialog dlg = new AlertDialog.Builder(this, dialogTheme()).setTitle(title).setView(box).setCancelable(false).show();
        new Thread(() -> {
            ModInstaller.Result r;
            try {
                r = job.run(msg -> runOnUiThread(() -> status.setText(msg)));
            } catch (Exception e) {
                r = new ModInstaller.Result();
                r.error = "Install failed: " + e.getMessage();
            }
            final ModInstaller.Result res = r;
            runOnUiThread(() -> {
                dlg.dismiss();
                StringBuilder m = new StringBuilder();
                if (!res.installed.isEmpty())
                    m.append("Installed in mods/: ").append(String.join(", ", res.installed)).append(".\n\n")
                        .append("The launcher prepares its files the next time you play.");
                for (String w : res.warnings)
                    m.append("\n\n").append(w);
                if (res.error != null)
                    m.append(m.length() > 0 ? "\n\n" : "").append(res.error);
                AlertDialog.Builder b = new AlertDialog.Builder(this, dialogTheme())
                    .setTitle(res.installed.isEmpty() ? "Not installed" : "Mod installed")
                    .setMessage(m.toString());
                String first = null;
                for (String n : res.installed)
                    if (T5Settings.isMod(new File(modsDir(), n))) { first = n; break; }
                if (first != null) {
                    final String use = first;
                    b.setPositiveButton("Use " + use, (d, w) -> { mSettings.mod = use; mSettings.save(this); showSettings(); })
                        .setNegativeButton("Later", (d, w) -> showSettings());
                } else
                    b.setPositiveButton("OK", (d, w) -> showSettings());
                b.show();
            });
        }, "T5ModInstall").start();
    }

    private void pickFolder() {
        try {
            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), REQ_FOLDER);
        } catch (Exception e) {
            typeFolder();
        }
    }

    private void typeFolder() {
        final EditText e = new EditText(this);
        e.setText(mSettings.gameDir);
        e.setSingleLine(true);
        new AlertDialog.Builder(this, dialogTheme())
            .setTitle("Game folder path")
            .setView(e)
            .setPositiveButton("OK", (d, w) -> { mSettings.gameDir = e.getText().toString().trim(); mSettings.save(this); showSettings(); })
            .setNegativeButton("Cancel", null)
            .show();
    }

    /** "primary:Download/Black Ops" -> /storage/emulated/0/Download/Black Ops */
    private static String treeUriToPath(Uri uri) {
        String id = DocumentsContract.getTreeDocumentId(uri);
        int colon = id.indexOf(':');
        String volume = colon >= 0 ? id.substring(0, colon) : id;
        String rel = colon >= 0 ? id.substring(colon + 1) : "";
        String base = "primary".equalsIgnoreCase(volume) ? Environment.getExternalStorageDirectory().getAbsolutePath() : "/storage/" + volume;
        return rel.isEmpty() ? base : base + "/" + rel;
    }

    // ---------------------------------------------------------------------------- stato e permessi
    private boolean hasStorage() {
        if (Build.VERSION.SDK_INT >= 30)
            return Environment.isExternalStorageManager();
        return checkSelfPermission(android.Manifest.permission.WRITE_EXTERNAL_STORAGE) == android.content.pm.PackageManager.PERMISSION_GRANTED;
    }

    private void requestStorage() {
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName())));
            } catch (Exception e) {
                startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
            }
        } else {
            requestPermissions(new String[] { android.Manifest.permission.WRITE_EXTERNAL_STORAGE, android.Manifest.permission.READ_EXTERNAL_STORAGE }, 0);
        }
    }

    private String gameFilesProblem() {
        if (!hasStorage())
            return "Storage access not granted (Settings > Storage access)";
        File game = new File(mSettings.gameDir);
        if (!game.isDirectory())
            return "Game folder not found (Settings > Game > Game folder)";
        if (!new File(game, "zone").isDirectory() || !new File(game, "main").isDirectory())
            return "The game folder needs main/ and zone/ from Black Ops (PC)";
        return null;
    }

    // ------------------------------------------------------------------------------------- avvio
    /** 0.17: the game's CUSTOM MAPS screen picked a map of another mod. The engine cannot swap its mod in
     *  place, so it wrote home/t5jool_launch.txt ("mod\nmap") and closed: start it again with that mod. */
    private boolean launchRequestedMap() {
        File f = new File(new File(T5Settings.root(), "home"), "t5jool_launch.txt");
        if (!f.isFile())
            return false;
        String mod = null, map = null;
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f))) {
            mod = r.readLine();
            map = r.readLine();
        } catch (java.io.IOException ignored) {
        }
        f.delete();
        if (mod == null || map == null || mod.trim().isEmpty() || !map.trim().matches("[A-Za-z0-9_]+"))
            return false;
        File dir = new File(new File(mSettings.gameDir, "mods"), mod.trim());
        if (!T5Settings.isMod(dir))
            return false;
        mSettings.mod = mod.trim();
        mSettings.save(this);
        mPlayMp = false;
        showHome();
        play(map.trim(), null);
        return true;
    }

    /** 0.17: a mod with its own map (mods/<mod>/<map>.ff, listed in its mod.arena on PC) offers to start it,
     *  since the game's Zombies menu only lists the stock maps */
    private void playCampaignOrModMap() {
        String mod = mSettings.mod;
        List<String> maps = (mod == null || mod.isEmpty()) ? new ArrayList<>() : T5Settings.modMaps(mSettings.gameDir, mod);
        if (maps.isEmpty() || !T5Settings.isMod(new File(new File(mSettings.gameDir, "mods"), mod))) {
            play(null, null);
            return;
        }
        String[] items = new String[maps.size() + 1];
        for (int i = 0; i < maps.size(); ++i)
            items[i] = "Play " + maps.get(i);
        items[maps.size()] = "Main menu";
        new AlertDialog.Builder(this, dialogTheme())
            .setTitle(mod)
            .setItems(items, (d, which) -> play(which < maps.size() ? maps.get(which) : null, null))
            .setNegativeButton("Cancel", null)
            .show();
    }

    private void play(String map) {
        play(map, null);
    }

    // cmd: comandi in piu' per il gioco ("set a 1;set b 2"), passati con +set dopo quelli del launcher
    private void play(String map, String cmd) {
        renameModWithSpaces();
        mSettings.save(this);
        if ("v8.2".equals(BuildConfig.CPU_VARIANT) && !cpuHasArmV82()) {
            new AlertDialog.Builder(this, dialogTheme()).setTitle("Wrong version for this device")
                .setMessage("This T5Jool build is optimized for ARMv8.2 CPUs (Snapdragon 845 and newer), but your CPU is older.\n\n"
                    + "Download the \"arm64\" version (without \"v8.2\" in the name) from the releases page.")
                .setPositiveButton("Open releases", (d, w) -> openUrl("https://github.com/" + APP_REPO + "/releases"))
                .setNegativeButton("Cancel", null).show();
            return;
        }
        if (needsDriverSetup()) {
            driverSetup(() -> play(map, cmd));
            return;
        }
        if (!isAdreno() && !updatePrefs().getBoolean("otherGpuNotice", false)) {
            updatePrefs().edit().putBoolean("otherGpuNotice", true).apply();
            new AlertDialog.Builder(this, dialogTheme())
                .setTitle("Experimental GPU")
                .setMessage("T5Jool is tested on Adreno (Snapdragon) GPUs. Your GPU is not tested yet and the game may not start.\n\n"
                    + "Try it with the system driver first. On Mali GPUs (G57, G68, G77, G78, G52, G72, G76) you can also try the "
                    + "PanVK driver: Settings > Download a driver.\n\n"
                    + "Either way, please send us your logs (Settings > Report a problem): they help us add support for your device.")
                .setPositiveButton("Play", (d, w) -> play(map, cmd))
                .setNeutralButton("Get PanVK", (d, w) -> chooseDriverDownload(() -> play(map, cmd)))
                .setNegativeButton("Cancel", null)
                .show();
            return;
        }
        String problem = gameFilesProblem();
        if (problem != null) {
            if (!hasStorage())
                requestStorage();
            else
                new AlertDialog.Builder(this, dialogTheme()).setTitle("Cannot start").setMessage(problem)
                    .setPositiveButton("Settings", (d, w) -> showSettings()).setNegativeButton("Cancel", null).show();
            return;
        }
        T5Settings.root().mkdirs();
        new File(T5Settings.root(), "home").mkdirs();
        T5Settings.logsDir().mkdirs();
        copyAssets("t5jool", new File(mSettings.gameDir));
        copyMenuMedia();
        mCrashNotice = null;
        final boolean mp = mPlayMp;
        mPlayMp = false;
        // T5Jool 0.9: the 64-bit engine loads zones converted once to its layout (<game>/kbz)
        ensureZones(() -> afterOldGameClosed(0, () -> {
            Intent i = new Intent(this, GameActivity.class);
            i.putExtra(GameActivity.EXTRA_MP, mp);
            if (map != null)
                i.putExtra("map", map);
            if (cmd != null)
                i.putExtra("cmd", cmd);
            startActivity(i);
        }));
    }

    /** The pid of the game's process (":game"), or -1. */
    private int gamePid() {
        ActivityManager am = (ActivityManager) getSystemService(ACTIVITY_SERVICE);
        if (am != null && am.getRunningAppProcesses() != null)
            for (ActivityManager.RunningAppProcessInfo p : am.getRunningAppProcesses())
                if (p.processName != null && p.processName.endsWith(":game"))
                    return p.pid;
        return -1;
    }

    /** Play while a game is still running in the background (Home, then the launcher): the engine cannot run
     *  twice, and the new one stayed on a black screen. Close the old one first, then start. */
    private void afterOldGameClosed(int tries, Runnable start) {
        int pid = gamePid();
        if (pid < 0 || tries >= 50) {
            T5Settings.background(this).delete();
            start.run();
            return;
        }
        if (tries == 0) {
            android.util.Log.i("T5Jool", "closing the game left in the background (pid " + pid + ") before a new one");
            android.os.Process.killProcess(pid);
        }
        new Handler(Looper.getMainLooper()).postDelayed(() -> afterOldGameClosed(tries + 1, start), 100);
    }

    // ---------------------------------------------------------------------------------- zone conversion
    // Every zone/**/*.ff of the install becomes <game>/kbz/<name>.kbz (libt5convert.so, the converter of
    // tools/ffconv as an executable in the APK), then is compressed with zstd (libt5kbzpack.so).
    // Only missing or older zones are converted, so after the first time this is instant.
    private void findZones(File dir, List<File> out) {
        File[] list = dir.listFiles();
        if (list == null)
            return;
        for (File f : list) {
            if (f.isDirectory())
                findZones(f, out);
            else if (f.getName().toLowerCase(Locale.US).endsWith(".ff"))
                out.add(f);
        }
    }

    private static String zoneName(File ff) {
        String n = ff.getName();
        return n.substring(0, n.length() - 3);
    }

    private void ensureZones(Runnable then) {
        ensureZones(then, false);
    }

    // 0.18: one conversion at a time. Two Play taps started two threads on the same files: one
    // deleted or rewrote the .tmp while the other packed it ("cannot read", "no KBZ1 header"),
    // so a mod's mod.ff failed and the base game started instead.
    private static final java.util.concurrent.atomic.AtomicBoolean sConverting =
        new java.util.concurrent.atomic.AtomicBoolean();

    private void ensureZones(Runnable then, boolean anyway) {
        if (sConverting.get()) {
            toast("Already preparing the game files, please wait");
            return;
        }
        File game = new File(mSettings.gameDir);
        File kbz = new File(game, "kbz");
        List<File> all = new ArrayList<>();
        findZones(new File(game, "zone"), all);
        // 0.18: an incomplete or old copy of the game (common_zombie.ff without the update's
        // common_zombie_patch.ff) runs the stock Zombies maps, but custom maps stop at once with
        // "Could not find script ..." (maps/_zombiemode_ffotd, animscripts/traverse/zombie_jump_down_127)
        if (!anyway && mSettings.mod != null && !mSettings.mod.isEmpty()) {
            boolean zombie = false, patch = false;
            for (File ff : all) {
                String n = ff.getName().toLowerCase(Locale.US);
                zombie |= n.equals("common_zombie.ff");
                patch |= n.equals("common_zombie_patch.ff");
            }
            if (zombie && !patch) {
                new AlertDialog.Builder(this, dialogTheme())
                    .setTitle("Game not up to date")
                    .setMessage("zone/english/common_zombie_patch.ff is missing: this copy of Black Ops is incomplete or "
                        + "older than the last update. Custom Zombies maps need it and stop with \"Could not find script\". "
                        + "Copy the whole, up-to-date game folder from a PC with the Steam version.")
                    .setPositiveButton(android.R.string.ok, null)
                    .setNeutralButton("Play anyway", (d, w) -> ensureZones(then, true))
                    .show();
                return;
            }
        }
        // each target: the game's zones go to kbz/<name>.kbz, a mod's next to its .ff (mods/<mod>/mod.kbz):
        // the engine looks there, and every mod has its own "mod" zone
        List<File> todo = new ArrayList<>();
        List<File> targets = new ArrayList<>();
        int emptied = 0;
        String firstEmpty = null;
        for (File ff : all) {
            File out = new File(kbz, zoneName(ff) + ".kbz");
            if (ff.length() == 0) {
                // emptied by "Shrink game files" (its .kbz is the zone now), or a copy that did not finish
                if (!out.isFile()) {
                    if (firstEmpty == null)
                        firstEmpty = ff.getName();
                    ++emptied;
                }
                continue;
            }
            if (!out.isFile() || out.lastModified() < ff.lastModified()) {
                todo.add(ff);
                targets.add(out);
            }
        }
        for (String m : T5Settings.mods(mSettings.gameDir)) {
            File[] ffs = new File(new File(game, "mods"), m).listFiles((d, n) -> n.toLowerCase(Locale.US).endsWith(".ff"));
            if (ffs != null)
                for (File ff : ffs) {
                    File out = new File(ff.getParentFile(), zoneName(ff) + ".kbz");
                    if (ff.length() == 0)
                        continue;
                    if (!out.isFile() || out.lastModified() < ff.lastModified()) {
                        todo.add(ff);
                        targets.add(out);
                    }
                }
        }
        if (emptied > 0 && !anyway) {
            // T5Jool: a 0 KB .ff is not always ours: a copy from the PC (MTP, a cable unplugged, a full phone,
            // an archive that failed to extract) leaves empty files too. 0.18: the game no longer starts
            // behind this message (it used to, and stopped at once with "Missing game file").
            final boolean nx = new File(game, "switch").isDirectory() || game.getPath().contains("OpenBLOPS")
                || new File(game, "OpenBLOPS-NX.nro").isFile();
            final String msg = nx
                ? emptied + " zone files are empty (0 KB), for example " + firstEmpty + ", and this looks like the "
                  + "folder of the Switch version (OpenBLOPS-NX), which empties the zones it converted. Its kbz/ is "
                  + "not complete for T5Jool. Copy the zone folder from your PC into a folder of its own (internal "
                  + "storage is best) and choose that folder."
                : mSettings.shrinkZones
                ? emptied + " zone files were emptied by \"Shrink game files\", but their converted copy in kbz/ is "
                  + "gone. Copy the zone folder from your PC again."
                : emptied + " zone files are empty (0 KB), for example " + firstEmpty + ". The copy from your PC did "
                  + "not finish (phone full, cable unplugged, or an archive that failed to extract). Copy the zone "
                  + "folder from your PC again, and check that the files have their full size.";
            new AlertDialog.Builder(this, dialogTheme())
                .setTitle("Empty game files")
                .setMessage(msg + "\n\nThe game will stop with \"Missing game file\" on any map that needs them.")
                .setPositiveButton(android.R.string.ok, null)
                .setNeutralButton("Play anyway", (d, w) -> ensureZones(then, true))
                .show();
            return;
        }
        if (todo.isEmpty()) {
            then.run();
            return;
        }
        if (!sConverting.compareAndSet(false, true)) {
            toast("Already preparing the game files, please wait");
            return;
        }
        kbz.mkdirs();
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24), dp(16), dp(24), dp(8));
        TextView status = text("Preparing the game files (" + todo.size() + " zones). This happens once and takes a few minutes.",
            14, TEXT, false);
        box.addView(status);
        android.widget.ProgressBar bar = new android.widget.ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(todo.size());
        LinearLayout.LayoutParams blp = new LinearLayout.LayoutParams(-1, -2);
        blp.topMargin = dp(16);
        box.addView(bar, blp);
        AlertDialog dlg = new AlertDialog.Builder(this, dialogTheme()).setTitle("First start").setView(box)
            .setCancelable(false).show();
        final String lib = getApplicationInfo().nativeLibraryDir;
        Thread conv = new Thread(() -> {
            int failed = 0;
            StringBuilder log = new StringBuilder();
            for (int n = 0; n < todo.size(); ++n) {
                File ff = todo.get(n);
                final int done = n;
                final String name = zoneName(ff);
                runOnUiThread(() -> {
                    bar.setProgress(done);
                    status.setText("Preparing the game files: " + name + " (" + (done + 1) + "/" + todo.size() + ")");
                });
                File out = targets.get(n);
                File tmp = new File(out.getParentFile(), out.getName() + "." + System.nanoTime() + ".tmp");
                boolean ok = runTool(log, lib + "/libt5convert.so", ff.getAbsolutePath(), tmp.getAbsolutePath())
                    && runTool(log, lib + "/libt5kbzpack.so", tmp.getAbsolutePath(), out.getAbsolutePath());
                tmp.delete();
                if (!ok) {
                    out.delete();
                    ++failed;
                } else if (mSettings.shrinkZones) {
                    shrinkZone(ff, out);
                }
            }
            try (OutputStream o = new FileOutputStream(new File(kbz, "convert.log"))) {
                o.write(log.toString().getBytes());
            } catch (Exception ignored) {
            }
            final int bad = failed;
            sConverting.set(false);
            runOnUiThread(() -> {
                dlg.dismiss();
                if (bad > 0)
                    toast(bad + " zones could not be converted (see kbz/convert.log)");
                String m = mSettings.mod;
                if (m != null && !m.isEmpty() && T5Settings.isMod(new File(new File(mSettings.gameDir, "mods"), m))
                    && !new File(new File(new File(mSettings.gameDir, "mods"), m), "mod.kbz").isFile())
                    toast("The mod " + m + " could not be prepared: starting the base game (see kbz/convert.log)");
                then.run();
            });
        }, "T5ZoneConvert");
        conv.setUncaughtExceptionHandler((t, e) -> {
            sConverting.set(false);
            runOnUiThread(() -> { dlg.dismiss(); toast("Preparing the game files failed: " + e); });
        });
        conv.start();
    }

    /** Empties a converted .ff (0 bytes, the file stays: the engine checks it exists). Returns the bytes freed. */
    private static long shrinkZone(File ff, File kbz) {
        long size = ff.length();
        if (size == 0 || !kbz.isFile() || kbz.length() == 0 || kbz.lastModified() < ff.lastModified())
            return 0;
        try {
            new FileOutputStream(ff).close();   // truncates
            ff.setLastModified(kbz.lastModified());
            return size - ff.length();
        } catch (Exception e) {
            return 0;
        }
    }

    /** The game's and the mods' .ff that already have their .kbz: what "Shrink game files" can empty. */
    private List<File[]> shrinkableZones() {
        List<File[]> out = new ArrayList<>();
        File game = new File(mSettings.gameDir);
        List<File> all = new ArrayList<>();
        findZones(new File(game, "zone"), all);
        for (File ff : all)
            out.add(new File[] { ff, new File(new File(game, "kbz"), zoneName(ff) + ".kbz") });
        for (String m : T5Settings.mods(mSettings.gameDir)) {
            File[] ffs = new File(new File(game, "mods"), m).listFiles((d, n) -> n.toLowerCase(Locale.US).endsWith(".ff"));
            if (ffs != null)
                for (File ff : ffs)
                    out.add(new File[] { ff, new File(ff.getParentFile(), zoneName(ff) + ".kbz") });
        }
        List<File[]> ready = new ArrayList<>();
        for (File[] z : out)
            if (z[0].length() > 0 && z[1].isFile() && z[1].length() > 0 && z[1].lastModified() >= z[0].lastModified())
                ready.add(z);
        return ready;
    }

    private void shrinkZonesNow() {
        new Thread(() -> {
            long freed = 0;
            for (File[] z : shrinkableZones())
                freed += shrinkZone(z[0], z[1]);
            final long mb = freed / (1024 * 1024);
            runOnUiThread(() -> { toast("Freed " + mb + " MB"); showSettings(); });
        }, "T5ZoneShrink").start();
    }

    private static boolean runTool(StringBuilder log, String... cmd) {
        try {
            Process p = new ProcessBuilder(cmd).redirectErrorStream(true).start();
            try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream()))) {
                String line;
                int lines = 0;
                while ((line = r.readLine()) != null)
                    if (++lines <= 20)
                        log.append(line).append('\n');
            }
            int rc = p.waitFor();
            if (rc != 0)
                log.append("FAILED (").append(rc).append("): ").append(String.join(" ", cmd)).append('\n');
            return rc == 0;
        } catch (Exception e) {
            log.append("FAILED: ").append(e).append('\n');
            return false;
        }
    }

    // mods/ e main/ del port dentro la cartella del gioco (sovrascritti a ogni avvio: piccoli e versionati)
    private void copyAssets(String path, File dest) {
        AssetManager am = getAssets();
        try {
            String[] list = am.list(path);
            if (list == null || list.length == 0) {
                dest.getParentFile().mkdirs();
                try (InputStream in = am.open(path); OutputStream out = new FileOutputStream(dest)) {
                    copy(in, out);
                }
                return;
            }
            dest.mkdirs();
            for (String name : list)
                copyAssets(path + "/" + name, new File(dest, name));
        } catch (Exception e) {
            android.util.Log.w("T5Jool", "copia asset " + path + ": " + e);
        }
    }

    private static void copy(InputStream in, OutputStream out) throws java.io.IOException {
        byte[] buf = new byte[65536];
        int n;
        while ((n = in.read(buf)) > 0)
            out.write(buf, 0, n);
    }

    // ------------------------------------------------------------------------------------- crash e log
    private static String stamp() {
        return new SimpleDateFormat("yyyyMMdd-HHmmss", Locale.US).format(new Date());
    }

    // 0.18: the "running" marker stays when the game is swiped away from recents, so every such close
    // looked like a crash on the next start. A crash now needs proof: Android's exit reason for the
    // game process (crash, native crash, not responding) or a crash report written after the marker.
    private boolean lastSessionCrashed(File marker) {
        final long since = marker.lastModified();
        File[] reports = T5Settings.logsDir().listFiles((d, n) -> n.startsWith("crash-") && n.endsWith(".txt"));
        if (reports != null)
            for (File f : reports)
                if (f.lastModified() >= since - 2000)
                    return true;
        if (android.os.Build.VERSION.SDK_INT >= 30) {
            try {
                android.app.ActivityManager am = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
                java.util.List<android.app.ApplicationExitInfo> exits = am.getHistoricalProcessExitReasons(getPackageName(), 0, 8);
                for (android.app.ApplicationExitInfo e : exits) {
                    if (e.getProcessName() == null || !e.getProcessName().endsWith(":game") || e.getTimestamp() < since)
                        continue;
                    final int r = e.getReason();
                    return r == android.app.ApplicationExitInfo.REASON_CRASH
                        || r == android.app.ApplicationExitInfo.REASON_CRASH_NATIVE
                        || r == android.app.ApplicationExitInfo.REASON_ANR
                        || r == android.app.ApplicationExitInfo.REASON_INITIALIZATION_FAILURE;
                }
            } catch (Throwable ignored) {
            }
        }
        return false;
    }

    private void checkPreviousCrash() {
        File marker = T5Settings.marker(this);
        File vkFailed = T5Settings.vulkanFailed(this);
        if (vkFailed.exists() && mSettings.renderer == 0) {
            // Vulkan could not start on this GPU: offer OpenGL ES rather than a bug report
            vkFailed.delete();
            marker.delete();
            dumpLogcat("logcat-crash");
            getWindow().getDecorView().postDelayed(() -> {
                if (isFinishing())
                    return;
                new AlertDialog.Builder(this, dialogTheme())
                    .setTitle("Vulkan could not start")
                    .setMessage("This GPU's Vulkan driver could not run the game (the Vulkan renderer needs a Vulkan 1.3 driver). "
                        + "The OpenGL ES renderer usually works on these devices: switch to it, with the light Potato preset, and start again?\n\n"
                        + "You can change it back in Settings > Graphics > Renderer.")
                    .setPositiveButton("Use OpenGL ES", (d, w) -> {
                        mSettings.renderer = 1;
                        if (mSettings.quality != 3)
                            applyPreset(0);   // Potato: the GL renderer decodes textures on the CPU on most Mali
                        mSettings.save(this);
                        showHome();
                        play(null, null);
                    })
                    .setNeutralButton("Report a problem", (d, w) -> reportBug(true))
                    .setNegativeButton("Not now", null)
                    .show();
            }, 3600);
            return;
        }
        vkFailed.delete();
        if (!marker.exists())
            return;
        final boolean crashed = lastSessionCrashed(marker);
        marker.delete();
        if (!crashed)
            return;   // closed from recents, or killed by Android in the background: not a crash
        dumpLogcat("logcat-crash");
        mCrashNotice = "Last session crashed: logs saved. Settings > Report a problem";
        getWindow().getDecorView().postDelayed(() -> {
            if (!isFinishing())
                reportBug(true);
        }, 3600); // dopo l'animazione di avvio
    }

    private File dumpLogcat(String prefix) {
        File dir = T5Settings.logsDir();
        dir.mkdirs();
        File out = new File(dir, prefix + "-" + stamp() + ".txt");
        try {
            java.lang.Process p = Runtime.getRuntime().exec(new String[] { "logcat", "-d", "-v", "threadtime" });
            try (InputStream in = p.getInputStream(); OutputStream os = new FileOutputStream(out)) {
                copy(in, os);
            }
            p.waitFor();
            return out;
        } catch (Exception e) {
            android.util.Log.w("T5Jool", "logcat: " + e);
            return null;
        }
    }

    private void exportLogs() {
        File zip = buildLogsZip();
        if (zip != null)
            new AlertDialog.Builder(this, dialogTheme()).setTitle("Logs exported").setMessage(zip.getAbsolutePath())
                .setPositiveButton("OK", null).setNeutralButton("Report it", (d, w) -> reportBug(false)).show();
    }

    /** Zip dei log recenti in Download; null se non ce ne sono o non si riesce. */
    private File buildLogsZip() {
        dumpLogcat("logcat");
        File dir = T5Settings.logsDir();
        File[] files = dir.listFiles();
        if (files == null || files.length == 0) {
            toast("No logs yet");
            return null;
        }
        File zip = new File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), "T5Jool-logs-" + stamp() + ".zip");
        // solo i log utili: game.txt e game.prev.txt, e gli ultimi 4 logcat e 4 crash (prima finivano nello zip
        // tutti quelli degli ultimi 3 giorni, anche 140 file)
        java.util.Arrays.sort(files, (a, b) -> Long.compare(b.lastModified(), a.lastModified()));
        try (ZipOutputStream zos = new ZipOutputStream(new FileOutputStream(zip))) {
            int logcats = 0, crashes = 0;
            for (File f : files) {
                if (!f.isFile())
                    continue;
                String n = f.getName();
                if (n.startsWith("logcat") && ++logcats > 4)
                    continue;
                if (n.startsWith("crash") && ++crashes > 4)
                    continue;
                zos.putNextEntry(new ZipEntry(f.getName()));
                try (InputStream in = new FileInputStream(f)) {
                    copy(in, zos);
                }
                zos.closeEntry();
            }
            zos.putNextEntry(new ZipEntry("settings.txt"));
            zos.write(("args: " + mSettings.arguments(this) + "\ndevice: " + Build.MANUFACTURER + " " + Build.MODEL
                + " (" + socName() + "), Android " + Build.VERSION.RELEASE + "\n").getBytes());
            zos.closeEntry();
            return zip;
        } catch (Exception e) {
            toast("Export failed: " + e.getMessage());
            return null;
        }
    }

    // ------------------------------------------------------------------------------ segnalazione bug
    static final String ISSUES_URL = "https://github.com/Joolace/T5-Jool---Black-Ops-Recomp/issues/new";

    private String deviceInfo() {
        return "T5Jool " + versionName() + "\n"
            + "Device: " + Build.MANUFACTURER + " " + Build.MODEL + " (" + socName() + ")\n"
            + "Android: " + Build.VERSION.RELEASE + " (API " + Build.VERSION.SDK_INT + ")\n"
            + "Driver: " + (mSettings.driver == null || mSettings.driver.isEmpty() ? "system" : mSettings.driver) + "\n";
    }

    /**
     * Segnalazione: salva i log in Download e apre una issue GitHub gia' compilata o il Discord (con le informazioni
     * del dispositivo copiate negli appunti). Lo zip va allegato a mano: Android non permette di allegarlo da qui.
     */
    private File mReportZip;   // the zip "Save to..." copies

    private void reportBug(boolean afterCrash) {
        File zip = buildLogsZip();
        String where = zip != null ? "Download/" + zip.getName() : "(no logs found)";
        if (zip == null) {
            new AlertDialog.Builder(this, dialogTheme())
                .setTitle("Report a problem").setMessage("No logs found yet: play once, then try again.")
                .setPositiveButton("OK", null).show();
            return;
        }
        mReportZip = zip;
        String[] items = {
            "Send to Discord",
            "Share with another app (Telegram, mail, Drive...)",
            "Save the logs somewhere else...",
            "Open a GitHub issue",
        };
        TextView head = text((afterCrash ? "T5Jool closed unexpectedly last time.\n" : "")
            + "Logs saved to " + where + ". Describe what happened and send the logs:", 13, TEXT_DIM, false);
        head.setPadding(dp(24), dp(12), dp(24), dp(4));
        new AlertDialog.Builder(this, dialogTheme())
            .setTitle(afterCrash ? "Send a crash report?" : "Report a problem")
            .setView(head)
            .setItems(items, (d, w) -> {
                switch (w) {
                    case 0: shareLogs(zip, true); break;
                    case 1: shareLogs(zip, false); break;
                    case 2: saveLogsAs(zip); break;
                    default: openIssue(where, afterCrash); break;
                }
            })
            .setNegativeButton(afterCrash ? "Not now" : "Cancel", null)
            .show();
    }

    /** The zip and the device info go to Discord (its own app if installed) or to any app picked in the share sheet. */
    private void shareLogs(File zip, boolean discord) {
        Intent send = new Intent(Intent.ACTION_SEND);
        send.setType("application/zip");
        send.putExtra(Intent.EXTRA_STREAM, LogsProvider.uriFor(zip));
        send.putExtra(Intent.EXTRA_TEXT, "T5Jool " + versionName() + " - what happened:\n\n" + deviceInfo());
        send.putExtra(Intent.EXTRA_SUBJECT, "T5Jool logs");
        send.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        copyToClipboard(deviceInfo());
        if (discord) {
            send.setPackage("com.discord");
            try {
                startActivity(send);
                toast("Pick the T5Jool server's support channel, add what happened and send");
                return;
            } catch (Exception e) {
                send.setPackage(null);   // no Discord app: the share sheet, and the server in the browser
                toast("Discord app not found: share the zip from the list, or attach it on discord.com");
            }
        }
        try {
            startActivity(Intent.createChooser(send, "Send T5Jool logs"));
        } catch (Exception e) {
            toast("No app can share files: the zip is in Download");
        }
    }

    /** "Save to...": the system file picker, so the zip can go to any folder, SD card or Drive. */
    private void saveLogsAs(File zip) {
        Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("application/zip");
        i.putExtra(Intent.EXTRA_TITLE, zip.getName());
        try {
            startActivityForResult(i, REQ_SAVE_LOGS);
        } catch (Exception e) {
            toast("No file picker: the zip is in Download");
        }
    }

    private void openIssue(String logs, boolean crash) {
        String body = "**What happened?**\n\n\n**Steps to reproduce**\n1. \n\n**Map / mode**\n\n\n"
            + "**System**\n```\n" + deviceInfo() + "```\n\n"
            + "**Logs**\nPlease drag and drop `" + logs + "` here.\n";
        String title = crash ? "Crash: " : "Bug: ";
        try {
            Uri u = Uri.parse(ISSUES_URL).buildUpon()
                .appendQueryParameter("title", title)
                .appendQueryParameter("body", body)
                .appendQueryParameter("labels", crash ? "crash" : "bug")
                .build();
            startActivity(new Intent(Intent.ACTION_VIEW, u));
        } catch (Exception e) {
            copyToClipboard(body);
            toast("Report copied: open " + ISSUES_URL);
        }
    }

    private void copyToClipboard(String text) {
        try {
            ClipboardManager cm = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
            if (cm != null)
                cm.setPrimaryClip(ClipData.newPlainText("T5Jool report", text));
        } catch (Exception ignored) {
        }
    }

    // --------------------------------------------------------------------------------- driver Vulkan
    private List<String> driverNames() {
        List<String> names = new ArrayList<>();
        File[] dirs = T5Settings.driversDir(this).listFiles();
        if (dirs != null)
            for (File d : dirs)
                if (d.isDirectory())
                    names.add(d.getName());
        java.util.Collections.sort(names);
        return names;
    }

    private String[] driverLabels() {
        List<String> labels = new ArrayList<>();
        labels.add("System (Qualcomm)");
        labels.addAll(driverNames());
        return labels.toArray(new String[0]);
    }

    private int driverIndex() {
        int idx = driverNames().indexOf(mSettings.driver);
        return idx >= 0 ? idx + 1 : 0;
    }

    private void importDriver() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, REQ_DRIVER);
    }

    private void deleteDriver() {
        if (mSettings.driver.isEmpty())
            return;
        deleteTree(new File(T5Settings.driversDir(this), mSettings.driver));
        mSettings.driver = "";
        mSettings.save(this);
        showSettings();
    }

    private static void deleteTree(File f) {
        File[] children = f.listFiles();
        if (children != null)
            for (File c : children)
                deleteTree(c);
        f.delete();
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == REQ_MOD_FILES && result == RESULT_OK && data != null) {
            List<Uri> uris = new ArrayList<>();
            if (data.getClipData() != null)
                for (int i = 0; i < data.getClipData().getItemCount(); ++i)
                    uris.add(data.getClipData().getItemAt(i).getUri());
            else if (data.getData() != null)
                uris.add(data.getData());
            installModFiles(uris);
            return;
        }
        if (result != RESULT_OK || data == null || data.getData() == null)
            return;
        if (request == REQ_SAVE_LOGS) {
            if (mReportZip == null || !mReportZip.isFile())
                return;
            try (InputStream in = new FileInputStream(mReportZip);
                 OutputStream os = getContentResolver().openOutputStream(data.getData())) {
                copy(in, os);
                toast("Logs saved");
            } catch (Exception e) {
                toast("Could not save: " + e.getMessage());
            }
            return;
        }
        if (request == REQ_MOD_FOLDER) {
            String path = treeUriToPath(data.getData());
            runModInstall("Installing from " + new File(path).getName(),
                progress -> ModInstaller.installFolder(new File(path), modsDir(), progress));
            return;
        }
        if (request == REQ_LSFG_DLL) {
            // Lossless.dll dell'utente: copiata nella memoria privata dell'app, non esce mai da qui
            File dst = T5Settings.lsfgDll(this);
            dst.getParentFile().mkdirs();
            try (InputStream in = getContentResolver().openInputStream(data.getData());
                 OutputStream os = new FileOutputStream(dst)) {
                copy(in, os);
                if (dst.length() < 100000) {
                    dst.delete();
                    toast("That is not Lossless.dll");
                } else
                    toast("Lossless.dll imported");
            } catch (Exception e) {
                dst.delete();
                toast("Import failed: " + e.getMessage());
            }
            showSettings();
            return;
        }
        if (request == REQ_FOLDER) {
            mSettings.gameDir = treeUriToPath(data.getData());
            mSettings.save(this);
            showSettings();
            return;
        }
        if (request != REQ_DRIVER)
            return;
        try {
            installDriverZip(getContentResolver().openInputStream(data.getData()));
        } catch (Exception e) {
            toast("Import failed: " + e.getMessage());
        }
    }

    /** Installa uno zip di driver (libreria .so + meta.json) e lo seleziona; true se riuscito. */
    private boolean installDriverZip(InputStream in) {
        String name = "driver-" + stamp();
        File dir = new File(T5Settings.driversDir(this), name);
        dir.mkdirs();
        boolean hasLib = false;
        String metaName = null;
        try (ZipInputStream zis = new ZipInputStream(in)) {
            ZipEntry e;
            while ((e = zis.getNextEntry()) != null) {
                if (e.isDirectory())
                    continue;
                String file = new File(e.getName()).getName(); // niente sottocartelle
                File out = new File(dir, file);
                try (OutputStream os = new FileOutputStream(out)) {
                    copy(zis, os);
                }
                if (file.endsWith(".so"))
                    hasLib = true;
                if (file.equals("meta.json"))
                    metaName = readMetaName(out);
            }
        } catch (Exception e) {
            toast("Import failed: " + e.getMessage());
            deleteTree(dir);
            return false;
        }
        if (!hasLib) {
            toast("No .so driver library in that zip");
            deleteTree(dir);
            return false;
        }
        if (metaName != null) {
            String safe = metaName.replaceAll("[^A-Za-z0-9._ -]", "_").trim();
            File named = new File(T5Settings.driversDir(this), safe);
            if (!safe.isEmpty() && !named.exists() && dir.renameTo(named))
                name = safe;
        }
        mSettings.driver = name;
        mSettings.save(this);
        toast("Driver installed: " + name);
        if (mInSettings)
            showSettings();
        else
            showHome();
        return true;
    }

    // ------------------------------------------------------------------------------ aggiornamenti
    // All'avvio (al massimo ogni 12 ore) e da Settings > Check for updates: nuova versione di T5Jool sulle release
    // GitHub (anche le pre-release) e nuova versione del driver Turnip scaricato dal lanciatore (stessa fonte e stessa
    // variante: il nome del file senza numeri).
    static final String APP_REPO = "Joolace/T5-Jool---Black-Ops-Recomp";
    private static final long UPDATE_INTERVAL = 12L * 3600 * 1000;

    private SharedPreferences updatePrefs() {
        return getSharedPreferences("t5jool_updates", MODE_PRIVATE);
    }

    private static String httpGet(String url) throws Exception {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setRequestProperty("Accept", "application/vnd.github+json");
        c.setRequestProperty("User-Agent", "T5Jool-launcher");
        c.setConnectTimeout(10000);
        c.setReadTimeout(15000);
        if (c.getResponseCode() != 200)
            throw new Exception("GitHub " + c.getResponseCode());
        StringBuilder sb = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(c.getInputStream()))) {
            String line;
            while ((line = r.readLine()) != null)
                sb.append(line).append('\n');
        }
        return sb.toString();
    }

    /** confronto di versioni "0.1-alpha", "0.2-beta2", "1.0": numeri, poi alpha < beta < rc < finale */
    /** 0.20: compares "0.19-alpha" with GitHub tags in any form ("alpha-v0.20", "v0.20-alpha", "0.20"):
     *  the first dotted number is the version, alpha/beta/rc anywhere is the stage. The tags are "alpha-v0.20",
     *  which the old split on "-" read as version 0, so no update was ever found. */
    static int compareVersions(String a, String b) {
        int[] na = versionNumbers(a), nb = versionNumbers(b);
        for (int i = 0; i < Math.max(na.length, nb.length); ++i) {
            int x = i < na.length ? na[i] : 0, y = i < nb.length ? nb[i] : 0;
            if (x != y)
                return Integer.compare(x, y);
        }
        return Integer.compare(stageRank(a), stageRank(b));
    }

    private static int[] versionNumbers(String v) {
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("\\d+(?:\\.\\d+)*").matcher(v == null ? "" : v);
        if (!m.find())
            return new int[0];
        String[] parts = m.group().split("\\.");
        int[] n = new int[parts.length];
        for (int i = 0; i < parts.length; ++i)
            n[i] = parseIntSafe(parts[i]);
        return n;
    }

    private static int stageRank(String v) {
        String s = v == null ? "" : v.toLowerCase(Locale.US);
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("(alpha|beta|rc)[.\\-_]?(\\d*)").matcher(s);
        if (!m.find())
            return 3000;   // a plain release
        int n = m.group(2).isEmpty() ? 0 : parseIntSafe(m.group(2));
        return m.group(1).equals("rc") ? 2000 + n : m.group(1).equals("beta") ? 1000 + n : n;
    }

    private static int parseIntSafe(String s) {
        try {
            return Integer.parseInt(s.replaceAll("[^0-9]", ""));
        } catch (Exception e) {
            return 0;
        }
    }

    /** la CPU ha le istruzioni della variante "v8.2" (-march=armv8.2-a+fp16+dotprod+rcpc): atomics, asimdhp, asimddp, lrcpc */
    static boolean cpuHasArmV82() {
        try (BufferedReader r = new BufferedReader(new FileReader("/proc/cpuinfo"))) {
            String line;
            while ((line = r.readLine()) != null)
                if (line.startsWith("Features") && line.contains(" atomics") && line.contains(" asimddp")
                    && line.contains(" asimdhp") && line.contains(" lrcpc"))
                    return true;
        } catch (Exception e) {
            return true; // se non si legge, non si blocca nessuno
        }
        return false;
    }

    private static String driverFamily(String assetName) {
        return assetName.toLowerCase(Locale.US).replaceAll("[0-9]", "").replaceAll("[^a-z]", "");
    }

    private void checkUpdates(boolean manual) {
        SharedPreferences up = updatePrefs();
        long now = System.currentTimeMillis();
        // 0.14: once a newer release has been seen, it is offered at every start until it is installed
        boolean pending = compareVersions(up.getString("latestTag", "0"), versionName()) > 0;
        if (!manual && !pending && now - up.getLong("lastCheck", 0) < UPDATE_INTERVAL)
            return;
        if (manual)
            toast("Checking for updates...");
        new Thread(() -> {
            JSONObject appRelease = null;
            DriverAsset newDriver = null;
            String error = null;
            try {
                JSONArray rels = new JSONArray(httpGet("https://api.github.com/repos/" + APP_REPO + "/releases?per_page=5"));
                for (int i = 0; i < rels.length(); ++i) {
                    JSONObject r = rels.getJSONObject(i);
                    if (r.optBoolean("draft"))
                        continue;
                    if (compareVersions(r.optString("tag_name", "0"), versionName()) > 0
                        && (appRelease == null || compareVersions(r.optString("tag_name"), appRelease.optString("tag_name")) > 0))
                        appRelease = r;
                }
            } catch (Exception e) {
                error = e.getMessage();
            }
            // driver: solo se e' ancora selezionato quello scaricato dal lanciatore
            String repo = up.getString("drvRepo", null), name = up.getString("drvName", ""), pub = up.getString("drvPublished", "");
            if (repo != null && up.getString("drvDir", "").equals(mSettings.driver)) {
                String filter = "";
                for (String[] src : DRIVER_SOURCES)
                    if (src[0].equals(repo))
                        filter = src[1];
                for (String[] src : DRIVER_SOURCES_MALI)
                    if (src[0].equals(repo))
                        filter = src[1];
                try {
                    for (DriverAsset a : fetchDriverAssets(repo, filter))
                        if (driverFamily(a.name).equals(driverFamily(name)) && a.published.compareTo(pub) > 0
                            && (newDriver == null || a.published.compareTo(newDriver.published) > 0))
                            newDriver = a;
                } catch (Exception e) {
                    if (error == null)
                        error = e.getMessage();
                }
            }
            SharedPreferences.Editor ed = up.edit().putLong("lastCheck", now);
            if (appRelease != null)
                ed.putString("latestTag", appRelease.optString("tag_name"));
            else if (error == null)
                ed.remove("latestTag");
            ed.apply();
            final JSONObject rel = appRelease;
            final DriverAsset drv = newDriver;
            final String err = error;
            runOnUiThread(() -> {
                if (isFinishing())
                    return;
                if (rel != null)
                    offerAppUpdate(rel, drv);
                else if (drv != null)
                    offerDriverUpdate(drv);
                else if (manual)
                    toast(err != null ? "Could not check for updates: " + err : "You're up to date: T5Jool " + versionName());
            });
        }).start();
    }

    private void offerAppUpdate(JSONObject rel, DriverAsset drv) {
        String tag = rel.optString("tag_name");
        String notes = rel.optString("body", "").replace("\r", "").trim();
        if (notes.length() > 900)
            notes = notes.substring(0, 900) + "...";
        // due APK per release: "-arm64-v8.2.apk" (ARMv8.2-A) e "-arm64.apk" (generico): si prende quello della stessa
        // variante di questa installazione; se c'e' un solo APK, quello.
        String apkUrl = null, anyUrl = null;
        long apkSize = 0, anySize = 0;
        boolean wantV82 = "v8.2".equals(BuildConfig.CPU_VARIANT) && cpuHasArmV82();
        JSONArray assets = rel.optJSONArray("assets");
        if (assets != null)
            for (int i = 0; i < assets.length(); ++i) {
                JSONObject a = assets.optJSONObject(i);
                String n = a != null ? a.optString("name").toLowerCase(Locale.US) : "";
                if (!n.endsWith(".apk"))
                    continue;
                anyUrl = a.optString("browser_download_url");
                anySize = a.optLong("size");
                if (n.contains("v8.2") == wantV82) {
                    apkUrl = anyUrl;
                    apkSize = anySize;
                }
            }
        if (apkUrl == null) {
            apkUrl = anyUrl;
            apkSize = anySize;
        }
        final String url = apkUrl;
        final long size = apkSize;
        final String page = rel.optString("html_url", "https://github.com/" + APP_REPO + "/releases");
        AlertDialog.Builder b = new AlertDialog.Builder(this, dialogTheme())
            .setTitle("T5Jool " + tag + " is available")
            .setMessage("You have " + versionName() + ".\n\n" + (notes.isEmpty() ? "" : notes))
            .setPositiveButton(url != null ? "Update" : "Open page", (d, w) -> {
                if (url != null)
                    downloadAppUpdate(url, size, tag, page);
                else
                    openUrl(page);
            })
            .setNegativeButton("Later", (d, w) -> {
                if (drv != null)
                    offerDriverUpdate(drv);
            });
        b.show();
    }

    private void offerDriverUpdate(DriverAsset drv) {
        new AlertDialog.Builder(this, dialogTheme())
            .setTitle("New Turnip driver")
            .setMessage("A newer version of your GPU driver is available:\n\n" + drv.name.replace(".zip", "")
                + "\n" + drv.published.substring(0, Math.min(10, drv.published.length()))
                + "\n\nYour current driver stays installed: you can switch back in Settings.")
            .setPositiveButton("Update", (d, w) -> downloadDriver(drv, null))
            .setNegativeButton("Later", null)
            .show();
    }

    private void openUrl(String url) {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
        } catch (Exception e) {
            toast(url);
        }
    }

    private void downloadAppUpdate(String url, long size, String tag, String page) {
        // Android 8+: serve il permesso "installa app sconosciute" per questa app
        if (Build.VERSION.SDK_INT >= 26 && !getPackageManager().canRequestPackageInstalls()) {
            toast("Allow T5Jool to install updates, then press Update again");
            try {
                startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + getPackageName())));
            } catch (Exception e) {
                openUrl(page);
            }
            return;
        }
        android.widget.ProgressBar bar = new android.widget.ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(100);
        bar.setProgressTintList(android.content.res.ColorStateList.valueOf(ACCENT));
        FrameLayout box = new FrameLayout(this);
        box.setPadding(dp(24), dp(12), dp(24), dp(4));
        box.addView(bar);
        AlertDialog dlg = new AlertDialog.Builder(this, dialogTheme()).setTitle("Downloading T5Jool " + tag)
            .setView(box).setCancelable(false).show();
        new Thread(() -> {
            String error = null;
            try {
                PackageInstaller pi = getPackageManager().getPackageInstaller();
                PackageInstaller.SessionParams params = new PackageInstaller.SessionParams(PackageInstaller.SessionParams.MODE_FULL_INSTALL);
                params.setAppPackageName(getPackageName());
                int id = pi.createSession(params);
                try (PackageInstaller.Session session = pi.openSession(id)) {
                    HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
                    c.setRequestProperty("User-Agent", "T5Jool-launcher");
                    c.setConnectTimeout(10000);
                    c.setReadTimeout(30000);
                    long total = c.getContentLengthLong() > 0 ? c.getContentLengthLong() : size;
                    try (InputStream in = c.getInputStream(); OutputStream os = session.openWrite("t5jool.apk", 0, total > 0 ? total : -1)) {
                        byte[] buf = new byte[65536];
                        long done = 0;
                        int n, last = -1;
                        while ((n = in.read(buf)) > 0) {
                            os.write(buf, 0, n);
                            done += n;
                            int pct = total > 0 ? (int) (done * 100 / total) : 0;
                            if (pct != last) {
                                last = pct;
                                final int p = pct;
                                runOnUiThread(() -> bar.setProgress(p));
                            }
                        }
                        session.fsync(os);
                    }
                    Intent cb = new Intent(ACTION_INSTALL_STATUS).setPackage(getPackageName());
                    int flags = Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0;
                    PendingIntent sender = PendingIntent.getBroadcast(this, id, cb, flags | PendingIntent.FLAG_UPDATE_CURRENT);
                    runOnUiThread(this::registerInstallReceiver);
                    session.commit(sender.getIntentSender());
                }
            } catch (Exception e) {
                error = e.getMessage();
            }
            final String err = error;
            runOnUiThread(() -> {
                dlg.dismiss();
                if (err != null) {
                    toast("Update failed: " + err);
                    openUrl(page);
                }
            });
        }).start();
    }

    private static final String ACTION_INSTALL_STATUS = "com.joolace.t5jool.INSTALL_STATUS";
    private BroadcastReceiver mInstallReceiver;

    private void registerInstallReceiver() {
        if (mInstallReceiver != null)
            return;
        mInstallReceiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context ctx, Intent intent) {
                int status = intent.getIntExtra(PackageInstaller.EXTRA_STATUS, PackageInstaller.STATUS_FAILURE);
                if (status == PackageInstaller.STATUS_PENDING_USER_ACTION) {
                    Intent confirm = intent.getParcelableExtra(Intent.EXTRA_INTENT);
                    if (confirm != null) {
                        confirm.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                        startActivity(confirm); // conferma di Android "Aggiornare questa app?"
                    }
                } else if (status != PackageInstaller.STATUS_SUCCESS) {
                    String msg = intent.getStringExtra(PackageInstaller.EXTRA_STATUS_MESSAGE);
                    toast("Update not installed" + (msg != null ? ": " + msg : ""));
                }
            }
        };
        IntentFilter f = new IntentFilter(ACTION_INSTALL_STATUS);
        if (Build.VERSION.SDK_INT >= 33)
            registerReceiver(mInstallReceiver, f, Context.RECEIVER_NOT_EXPORTED);
        else
            registerReceiver(mInstallReceiver, f);
    }

    // ---------------------------------------------------------------- driver: download e installazione guidata
    // Driver Turnip provati con T5Jool (release GitHub): tutti quelli di purple-turnip, solo i Turnip di StevenMXZ.
    private static final String[][] DRIVER_SOURCES = {
        { "MrPurple666/purple-turnip", "" },
        { "StevenMXZ/Adreno-Tools-Drivers", "turnip" },
    };
    // GPU Mali (sperimentale, non provato): PanVK di FristOneRR (Valhall G57/G68/G77/G78, Bifrost G52/G71/G72/G76)
    private static final String[][] DRIVER_SOURCES_MALI = {
        { "FristOneRR/FristOneRR-Panvk-Driver", "panvk" },
    };

    private String[][] driverSources() {
        return isAdreno() ? DRIVER_SOURCES : DRIVER_SOURCES_MALI;
    }

    private static final class DriverAsset {
        String repo, release, name, url;
        long size;
        String published;
    }

    private boolean isAdreno() {
        String soc = (socName() + " " + Build.HARDWARE + " " + Build.BOARD).toLowerCase(Locale.US);
        if (Build.VERSION.SDK_INT >= 31 && Build.SOC_MANUFACTURER != null
            && Build.SOC_MANUFACTURER.toLowerCase(Locale.US).contains("qti"))
            return true;
        return soc.contains("qcom") || soc.contains("sm8") || soc.contains("sm7") || soc.contains("sm6")
            || soc.contains("cq8") || soc.contains("kona") || soc.contains("lahaina") || soc.contains("taro")
            || soc.contains("kalama") || soc.contains("pineapple") || soc.contains("sun");
    }

    /** Prima di giocare: su Adreno con il driver di sistema (che non funziona) si propone l'installazione guidata. */
    private boolean needsDriverSetup() {
        return isAdreno() && (mSettings.driver == null || mSettings.driver.isEmpty())
            && !updatePrefs().getBoolean("trySystemDriver", false);
    }

    private void driverSetup(Runnable afterInstall) {
        new AlertDialog.Builder(this, dialogTheme())
            .setTitle("Install a Turnip driver?")
            .setMessage("On Adreno GPUs T5Jool runs best with a Turnip Vulkan driver: more FPS and no stutter while shaders compile.\n\n"
                + "The stock Qualcomm driver also works, but it is slower and stutters for the first games (it gets better as "
                + "the shader cache fills).\n\nDownload Turnip now? It takes a few seconds (about 10-20 MB).")
            .setPositiveButton("Download", (d, w) -> chooseDriverDownload(afterInstall))
            .setNeutralButton("Import .zip", (d, w) -> importDriver())
            .setNegativeButton("Try system driver", (d, w) -> {
                // T5Jool 0.5: prova con il driver di Qualcomm (per capire cosa manca; la scelta resta)
                updatePrefs().edit().putBoolean("trySystemDriver", true).apply();
                toast("Using the system driver. If the game closes, send the logs (Settings > Help and about)");
                if (afterInstall != null)
                    afterInstall.run();
            })
            .show();
    }

    private void chooseDriverDownload(Runnable afterInstall) {
        AlertDialog wait = new AlertDialog.Builder(this, dialogTheme()).setTitle("Looking for drivers...")
            .setMessage("Checking the latest Turnip releases on GitHub").setCancelable(true).show();
        new Thread(() -> {
            List<DriverAsset> list = new ArrayList<>();
            String error = null;
            // per ogni fonte le 6 versioni piu' recenti, una fonte dopo l'altra (prima StevenMXZ, con molti file per
            // release, riempiva tutta la lista e quelli di Mr Purple non comparivano)
            for (String[] src : driverSources()) {
                try {
                    List<DriverAsset> part = fetchDriverAssets(src[0], src[1]);
                    java.util.Collections.sort(part, (a, b) -> b.published.compareTo(a.published));
                    list.addAll(part.subList(0, Math.min(6, part.size())));
                } catch (Exception e) {
                    error = src[0] + ": " + e.getMessage();
                }
            }
            final String err = error;
            runOnUiThread(() -> {
                wait.dismiss();
                if (list.isEmpty()) {
                    new AlertDialog.Builder(this, dialogTheme()).setTitle("No drivers found")
                        .setMessage("Could not reach GitHub" + (err != null ? " (" + err + ")" : "") + ". Check your connection, or download a Turnip .zip in the browser and use Import .zip.")
                        .setPositiveButton("OK", null).show();
                    return;
                }
                int n = list.size();
                String[] labels = new String[n];
                String prevRepo = "";
                for (int i = 0; i < n; ++i) {
                    DriverAsset a = list.get(i);
                    String who = a.repo.startsWith("MrPurple") ? "Mr Purple (purple-turnip)"
                        : a.repo.startsWith("FristOneRR") ? "FristOneRR (PanVK, experimental)" : "StevenMXZ";
                    boolean first = !a.repo.equals(prevRepo);
                    prevRepo = a.repo;
                    labels[i] = (first ? "[" + who + "]\n" : "") + a.name.replace(".zip", "")
                        + "\n" + a.published.substring(0, Math.min(10, a.published.length()))
                        + String.format(Locale.US, " - %.1f MB", a.size / 1048576.0) + (first ? "  (newest)" : "");
                }
                if (err != null)
                    toast("Some drivers could not be listed: " + err);
                new AlertDialog.Builder(this, dialogTheme()).setTitle("Choose a Turnip driver")
                    .setItems(labels, (d, which) -> downloadDriver(list.get(which), afterInstall))
                    .setNegativeButton("Cancel", null).show();
            });
        }).start();
    }

    private static List<DriverAsset> fetchDriverAssets(String repo, String mustContain) throws Exception {
        HttpURLConnection c = (HttpURLConnection) new URL("https://api.github.com/repos/" + repo + "/releases?per_page=8").openConnection();
        c.setRequestProperty("Accept", "application/vnd.github+json");
        c.setRequestProperty("User-Agent", "T5Jool-launcher");
        c.setConnectTimeout(10000);
        c.setReadTimeout(15000);
        if (c.getResponseCode() != 200)
            throw new Exception("GitHub " + c.getResponseCode());
        StringBuilder sb = new StringBuilder();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(c.getInputStream()))) {
            String line;
            while ((line = r.readLine()) != null)
                sb.append(line);
        }
        List<DriverAsset> out = new ArrayList<>();
        JSONArray releases = new JSONArray(sb.toString());
        for (int i = 0; i < releases.length(); ++i) {
            JSONObject rel = releases.getJSONObject(i);
            JSONArray assets = rel.optJSONArray("assets");
            if (assets == null)
                continue;
            for (int j = 0; j < assets.length(); ++j) {
                JSONObject as = assets.getJSONObject(j);
                String name = as.optString("name", "");
                String lower = name.toLowerCase(Locale.US);
                if (!(lower.endsWith(".zip") || lower.endsWith(".adpkg")) || (!mustContain.isEmpty() && !lower.contains(mustContain)))
                    continue;
                DriverAsset a = new DriverAsset();
                a.repo = repo;
                a.release = rel.optString("name", rel.optString("tag_name", ""));
                a.name = name;
                a.url = as.optString("browser_download_url", "");
                a.size = as.optLong("size", 0);
                a.published = rel.optString("published_at", "");
                if (!a.url.isEmpty())
                    out.add(a);
            }
        }
        return out;
    }

    private void downloadDriver(DriverAsset a, Runnable afterInstall) {
        android.widget.ProgressBar bar = new android.widget.ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(100);
        bar.setProgressTintList(android.content.res.ColorStateList.valueOf(ACCENT));
        FrameLayout box = new FrameLayout(this);
        box.setPadding(dp(24), dp(12), dp(24), dp(4));
        box.addView(bar);
        AlertDialog dlg = new AlertDialog.Builder(this, dialogTheme()).setTitle("Downloading " + a.name)
            .setView(box).setCancelable(false).show();
        new Thread(() -> {
            File tmp = new File(getCacheDir(), "driver-download.zip");
            String error = null;
            try {
                HttpURLConnection c = (HttpURLConnection) new URL(a.url).openConnection();
                c.setRequestProperty("User-Agent", "T5Jool-launcher");
                c.setConnectTimeout(10000);
                c.setReadTimeout(30000);
                c.setInstanceFollowRedirects(true);
                long total = c.getContentLengthLong() > 0 ? c.getContentLengthLong() : a.size;
                try (InputStream in = c.getInputStream(); OutputStream os = new FileOutputStream(tmp)) {
                    byte[] buf = new byte[65536];
                    long done = 0;
                    int n, last = -1;
                    while ((n = in.read(buf)) > 0) {
                        os.write(buf, 0, n);
                        done += n;
                        int pct = total > 0 ? (int) (done * 100 / total) : 0;
                        if (pct != last) {
                            last = pct;
                            final int p = pct;
                            runOnUiThread(() -> bar.setProgress(p));
                        }
                    }
                }
            } catch (Exception e) {
                error = e.getMessage();
            }
            final String err = error;
            runOnUiThread(() -> {
                dlg.dismiss();
                if (err != null) {
                    toast("Download failed: " + err);
                    return;
                }
                boolean ok;
                try {
                    ok = installDriverZip(new FileInputStream(tmp));
                    if (ok)
                        updatePrefs().edit().putString("drvRepo", a.repo).putString("drvName", a.name)
                            .putString("drvPublished", a.published).putString("drvDir", mSettings.driver).apply();
                } catch (Exception e) {
                    ok = false;
                    toast("Install failed: " + e.getMessage());
                }
                tmp.delete();
                if (ok && afterInstall != null)
                    afterInstall.run();
            });
        }).start();
    }

    private static String readMetaName(File meta) {
        try (BufferedReader r = new BufferedReader(new InputStreamReader(new FileInputStream(meta)))) {
            StringBuilder sb = new StringBuilder();
            String line;
            while ((line = r.readLine()) != null)
                sb.append(line);
            String s = sb.toString();
            int k = s.indexOf("\"name\"");
            if (k < 0)
                return null;
            int a = s.indexOf('"', s.indexOf(':', k) + 1);
            int b = a >= 0 ? s.indexOf('"', a + 1) : -1;
            return a >= 0 && b > a ? s.substring(a + 1, b) : null;
        } catch (Exception e) {
            return null;
        }
    }
}
