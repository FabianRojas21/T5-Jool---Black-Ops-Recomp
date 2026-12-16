package com.joolace.t5jool;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.BitmapDrawable;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.EditText;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.Arrays;
import java.util.Locale;
import java.util.Random;

/**
 * Camo editor: makes a 256x256 PNG in T5Jool/home/camos/, which the game lists in
 * Jool Menu > Weapons > Camo. Patterns are drawn here by code; an image from the gallery
 * can be cropped to a square instead.
 */
public class CamoEditorActivity extends Activity {
    private static final int BG = Color.rgb(7, 8, 10);
    private static final int CARD = Color.rgb(13, 15, 17);
    private static final int ACCENT = Color.rgb(226, 36, 30);
    private static final int TEXT = Color.rgb(233, 230, 226);
    private static final int TEXT_DIM = Color.rgb(169, 162, 156);
    private static final int SIZE = 256;
    private static final int REQ_IMAGE = 1;

    private static final String[] PATTERNS = {
        "Woodland (blotches)", "Digital (pixels)", "Tiger (stripes)", "Carbon fibre", "Hexagons", "Gradient", "Metallic",
        "Polished metal (bands)", "Gem facets",
    };
    private static final int[] PALETTE = {
        0xFF1B1B1B, 0xFF3A3A3A, 0xFF7A7A7A, 0xFFE8E8E8, 0xFF2F3B23, 0xFF4E5B31, 0xFF7C7148, 0xFFB9A57A,
        0xFF5A3A22, 0xFF8B5A2B, 0xFF1E2A44, 0xFF2D5D9F, 0xFF6FB3E0, 0xFF0E6B5C, 0xFF8E1B1B, 0xFFE2241E,
        0xFFF08A24, 0xFFF2C94C, 0xFFD4AF37, 0xFF6B2D8B, 0xFFC24F9E, 0xFF20C997, 0xFFB0BEC5, 0xFFFFFFFF,
    };

    private int mPattern = 0;
    private final int[] mColors = { 0xFF2F3B23, 0xFF4E5B31, 0xFF7C7148, 0xFF1B1B1B };
    private int mScale = 50, mContrast = 50, mNoise = 30, mMetal = 0;
    private long mSeed = 1234;
    private boolean mMetalCamo;   // "metal" in the .shine file: built like Gold (dark base, whole weapon)
    private boolean mShine;   // saved as <name>.shine: the game gives the camo a metal reflection in colour 1
    private Bitmap mImported;   // a gallery image, when chosen

    private ImageView mPreview;
    private TextView mPatternLabel;
    private final View[] mSwatches = new View[4];
    private LinearLayout mSaved;
    private Bitmap mBitmap;
    private SeekBar mScaleBar, mContrastBar, mNoiseBar, mMetalBar;

    private int dp(float v) { return Math.round(v * getResources().getDisplayMetrics().density); }

    static File camoDir() { return new File(new File(T5Settings.root(), "home"), "camos"); }

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(BG);
        // 0.24 (target 37): Android draws apps under the status and navigation bars (edge to edge, no opt-out
        // from target 36); the editor keeps its content clear of them
        scroll.setFitsSystemWindows(true);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(20), dp(20), dp(20), dp(28));
        scroll.addView(root);

        TextView title = text("CAMO EDITOR", 22, TEXT, true);
        title.setLetterSpacing(0.16f);
        root.addView(title);
        root.addView(text("Camos are saved to T5Jool/home/camos and show up in Jool Menu > Weapons > Camo after the game restarts.",
            12, TEXT_DIM, false));

        mPreview = new ImageView(this);
        mPreview.setScaleType(ImageView.ScaleType.FIT_CENTER);
        LinearLayout.LayoutParams plp = new LinearLayout.LayoutParams(-1, dp(240));
        plp.topMargin = dp(14);
        plp.bottomMargin = dp(10);
        root.addView(mPreview, plp);

        mPatternLabel = text("", 14, TEXT, true);
        root.addView(row("Pattern", mPatternLabel, v -> pickPattern()));

        LinearLayout colours = new LinearLayout(this);
        colours.setPadding(0, dp(8), 0, dp(8));
        colours.addView(text("Colours  ", 13, TEXT_DIM, false));
        for (int i = 0; i < 4; ++i) {
            final int index = i;
            View s = new View(this);
            LinearLayout.LayoutParams slp = new LinearLayout.LayoutParams(dp(42), dp(42));
            slp.rightMargin = dp(10);
            s.setOnClickListener(v -> pickColour(index));
            colours.addView(s, slp);
            mSwatches[i] = s;
        }
        root.addView(colours);

        mScaleBar = slider(root, "Scale", mScale, v -> mScale = v);
        mContrastBar = slider(root, "Contrast", mContrast, v -> mContrast = v);
        mNoiseBar = slider(root, "Noise and grain", mNoise, v -> mNoise = v);
        mMetalBar = slider(root, "Metallic", mMetal, v -> mMetal = v);
        android.widget.Switch shine = new android.widget.Switch(this);
        shine.setText("Shine in game (metal reflections, tinted by colour 1)");
        shine.setTextColor(TEXT);
        shine.setPadding(0, dp(10), 0, dp(4));
        shine.setChecked(mShine);
        android.widget.Switch metal = new android.widget.Switch(this);
        metal.setText("Metal (like Gold: darker base, the colour comes from the reflection, covers the whole weapon)");
        metal.setTextColor(TEXT);
        metal.setPadding(0, dp(4), 0, dp(4));
        metal.setChecked(mMetalCamo);
        shine.setOnCheckedChangeListener((b2, on) -> { mShine = on; if (!on) metal.setChecked(false); });
        metal.setOnCheckedChangeListener((b2, on) -> { mMetalCamo = on; if (on) shine.setChecked(true); });
        root.addView(shine);
        root.addView(metal);

        LinearLayout buttons = new LinearLayout(this);
        buttons.setPadding(0, dp(12), 0, dp(4));
        buttons.addView(button("Random", v -> randomize()), new LinearLayout.LayoutParams(0, -2, 1));
        buttons.addView(button("Import image", v -> importImage()), new LinearLayout.LayoutParams(0, -2, 1));
        buttons.addView(button("Save", v -> save()), new LinearLayout.LayoutParams(0, -2, 1));
        root.addView(buttons);

        TextView savedTitle = text("SAVED CAMOS", 13, TEXT_DIM, true);
        savedTitle.setPadding(0, dp(18), 0, dp(6));
        root.addView(savedTitle);
        mSaved = new LinearLayout(this);
        mSaved.setOrientation(LinearLayout.VERTICAL);
        root.addView(mSaved);

        setContentView(scroll);
        refresh();
        listSaved();
    }

    // --- UI helpers ------------------------------------------------------------------------------
    private TextView text(String s, float size, int color, boolean bold) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(size);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        return t;
    }

    private View row(String label, TextView value, View.OnClickListener click) {
        LinearLayout r = new LinearLayout(this);
        r.setGravity(Gravity.CENTER_VERTICAL);
        r.setBackgroundColor(CARD);
        r.setPadding(dp(14), dp(12), dp(14), dp(12));
        r.addView(text(label, 13, TEXT_DIM, false), new LinearLayout.LayoutParams(0, -2, 1));
        r.addView(value);
        r.setOnClickListener(click);
        return r;
    }

    private interface IntSet { void set(int v); }

    private SeekBar slider(LinearLayout parent, String label, int value, IntSet set) {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.VERTICAL);
        r.setPadding(0, dp(6), 0, 0);
        r.addView(text(label, 12, TEXT_DIM, false));
        SeekBar bar = new SeekBar(this);
        bar.setMax(100);
        bar.setProgress(value);
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean user) { if (user) { set.set(p); mImported = null; refresh(); } }
            @Override public void onStartTrackingTouch(SeekBar s) { }
            @Override public void onStopTrackingTouch(SeekBar s) { }
        });
        r.addView(bar);
        parent.addView(r);
        return bar;
    }

    private Button button(String label, View.OnClickListener click) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextColor(TEXT);
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(CARD);
        bg.setStroke(dp(1), ACCENT);
        b.setBackground(bg);
        b.setOnClickListener(click);
        return b;
    }

    private void toast(String s) { Toast.makeText(this, s, Toast.LENGTH_SHORT).show(); }

    // --- editing ---------------------------------------------------------------------------------
    private void pickPattern() {
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Pattern")
            .setSingleChoiceItems(PATTERNS, mPattern, (d, w) -> { mPattern = w; mImported = null; refresh(); d.dismiss(); })
            .show();
    }

    private void pickColour(int index) {
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(16), dp(8), dp(16), dp(8));
        final AlertDialog[] dialog = new AlertDialog[1];
        for (int row = 0; row < PALETTE.length / 8; ++row) {
            LinearLayout line = new LinearLayout(this);
            for (int c = 0; c < 8; ++c) {
                final int colour = PALETTE[row * 8 + c];
                View s = new View(this);
                s.setBackgroundColor(colour);
                LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, dp(34), 1);
                lp.setMargins(dp(2), dp(2), dp(2), dp(2));
                s.setOnClickListener(v -> { mColors[index] = colour; mImported = null; refresh(); dialog[0].dismiss(); });
                line.addView(s, lp);
            }
            box.addView(line);
        }
        EditText hex = new EditText(this);
        hex.setHint("#RRGGBB");
        hex.setText(String.format(Locale.US, "#%06X", mColors[index] & 0xFFFFFF));
        hex.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        box.addView(hex);
        dialog[0] = new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Colour " + (index + 1))
            .setView(box)
            .setPositiveButton("Use hex", (d, w) -> {
                try {
                    mColors[index] = 0xFF000000 | Integer.parseInt(hex.getText().toString().replace("#", "").trim(), 16);
                    mImported = null;
                    refresh();
                } catch (Exception e) {
                    toast("Not a colour: use #RRGGBB");
                }
            })
            .setNegativeButton("Cancel", null)
            .show();
    }

    private void randomize() {
        Random r = new Random();
        mPattern = r.nextInt(PATTERNS.length);
        for (int i = 0; i < 4; ++i) mColors[i] = PALETTE[r.nextInt(PALETTE.length)];
        mScale = 20 + r.nextInt(70);
        mContrast = 30 + r.nextInt(60);
        mNoise = r.nextInt(60);
        mMetal = r.nextInt(100) < 30 ? 40 + r.nextInt(60) : 0;
        mSeed = r.nextLong();
        mImported = null;
        mScaleBar.setProgress(mScale);
        mContrastBar.setProgress(mContrast);
        mNoiseBar.setProgress(mNoise);
        mMetalBar.setProgress(mMetal);
        refresh();
    }

    private void importImage() {
        Intent i = new Intent(Intent.ACTION_GET_CONTENT);
        i.setType("image/*");
        i.addCategory(Intent.CATEGORY_OPENABLE);
        try {
            startActivityForResult(Intent.createChooser(i, "Pick an image"), REQ_IMAGE);
        } catch (Exception e) {
            toast("No app to pick images");
        }
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        super.onActivityResult(req, res, data);
        if (req != REQ_IMAGE || res != RESULT_OK || data == null || data.getData() == null) return;
        try (InputStream in = getContentResolver().openInputStream(data.getData())) {
            Bitmap src = BitmapFactory.decodeStream(in);
            if (src == null) { toast("Can't read that image"); return; }
            int side = Math.min(src.getWidth(), src.getHeight());   // centre square crop
            Bitmap square = Bitmap.createBitmap(src, (src.getWidth() - side) / 2, (src.getHeight() - side) / 2, side, side);
            mImported = Bitmap.createScaledBitmap(square, SIZE, SIZE, true);
            refresh();
        } catch (Exception e) {
            toast("Can't read that image: " + e.getMessage());
        }
    }

    private void refresh() {
        mPatternLabel.setText(mImported != null ? "Imported image" : PATTERNS[mPattern]);
        for (int i = 0; i < 4; ++i) {
            GradientDrawable d = new GradientDrawable();
            d.setColor(mColors[i]);
            d.setStroke(dp(1), Color.rgb(60, 60, 60));
            mSwatches[i].setBackground(d);
        }
        mBitmap = mImported != null ? mImported.copy(Bitmap.Config.ARGB_8888, false) : render();
        BitmapDrawable bd = new BitmapDrawable(getResources(), mBitmap);
        bd.setFilterBitmap(false);
        mPreview.setImageDrawable(bd);
    }

    // --- patterns --------------------------------------------------------------------------------
    private static float hash(int x, int y, long seed) {
        long h = x * 374761393L + y * 668265263L + seed * 1274126177L;
        h = (h ^ (h >>> 13)) * 1274126177L;
        return ((h ^ (h >>> 16)) & 0xFFFFFF) / 16777216f;
    }

    // smooth value noise, tiling every `period` cells
    private static float noise(float x, float y, int period, long seed) {
        int xi = (int) Math.floor(x), yi = (int) Math.floor(y);
        float fx = x - xi, fy = y - yi;
        fx = fx * fx * (3 - 2 * fx);
        fy = fy * fy * (3 - 2 * fy);
        int x0 = Math.floorMod(xi, period), x1 = Math.floorMod(xi + 1, period);
        int y0 = Math.floorMod(yi, period), y1 = Math.floorMod(yi + 1, period);
        float a = hash(x0, y0, seed), b = hash(x1, y0, seed), c = hash(x0, y1, seed), d = hash(x1, y1, seed);
        return (a + (b - a) * fx) + ((c + (d - c) * fx) - (a + (b - a) * fx)) * fy;
    }

    private static int mix(int a, int b, float t) {
        t = Math.max(0, Math.min(1, t));
        return Color.rgb(Math.round(Color.red(a) + (Color.red(b) - Color.red(a)) * t),
                         Math.round(Color.green(a) + (Color.green(b) - Color.green(a)) * t),
                         Math.round(Color.blue(a) + (Color.blue(b) - Color.blue(a)) * t));
    }

    private static int shade(int c, float k) {
        return Color.rgb(Math.max(0, Math.min(255, Math.round(Color.red(c) * k))),
                         Math.max(0, Math.min(255, Math.round(Color.green(c) * k))),
                         Math.max(0, Math.min(255, Math.round(Color.blue(c) * k))));
    }

    private Bitmap render() {
        int[] px = new int[SIZE * SIZE];
        // scale 0-100 -> 2-16 cells across the tile (always tiling)
        int cells = 16 - Math.round(mScale / 100f * 14);
        float contrast = 0.5f + mContrast / 100f * 1.5f, grain = mNoise / 100f * 0.35f, metal = mMetal / 100f;
        Random rnd = new Random(mSeed);
        for (int y = 0; y < SIZE; ++y) {
            float brushed = (rnd.nextFloat() - 0.5f) * metal * 0.35f;
            for (int x = 0; x < SIZE; ++x) {
                float u = x / (float) SIZE * cells, v = y / (float) SIZE * cells;
                int c;
                switch (mPattern) {
                    case 0: { // woodland blotches: layered noise thresholds
                        float n = noise(u, v, cells, mSeed) * 0.6f + noise(u * 2, v * 2, cells * 2, mSeed + 7) * 0.4f;
                        n = (n - 0.5f) * contrast + 0.5f;
                        c = n < 0.3f ? mColors[3] : n < 0.48f ? mColors[0] : n < 0.66f ? mColors[1] : mColors[2];
                        break;
                    }
                    case 1: { // digital: noise sampled on a pixel grid
                        int g = Math.max(4, cells * 4);
                        float gu = (float) Math.floor(x / (float) SIZE * g) / g * cells, gv = (float) Math.floor(y / (float) SIZE * g) / g * cells;
                        float n = (noise(gu, gv, cells, mSeed) - 0.5f) * contrast + 0.5f;
                        c = n < 0.3f ? mColors[3] : n < 0.48f ? mColors[0] : n < 0.66f ? mColors[1] : mColors[2];
                        break;
                    }
                    case 2: { // tiger: wavy stripes
                        float w = (float) Math.sin((u + noise(u * 0.5f, v * 0.5f, Math.max(1, cells / 2), mSeed) * 1.6f) * Math.PI * 1.0f);
                        c = w * contrast > 0.35f ? mColors[3] : mix(mColors[0], mColors[1], noise(u, v, cells, mSeed + 3));
                        break;
                    }
                    case 3: { // carbon twill
                        int tile = Math.max(4, SIZE / (cells * 2));
                        boolean along = (((x / tile) + (y / tile)) & 1) != 0;
                        float t = along ? (x % tile) / (float) tile : (y % tile) / (float) tile;
                        c = mix(mColors[3], mColors[1], (float) Math.sin(t * Math.PI) * contrast * 0.6f);
                        break;
                    }
                    case 4: { // hexagons
                        float s = SIZE / (float) cells, hy = y / (s * 0.866f);
                        int r = (int) Math.floor(hy);
                        float hx = x / s + ((r & 1) != 0 ? 0.5f : 0);
                        int q = (int) Math.floor(hx);
                        float fx = hx - q - 0.5f, fy = hy - r - 0.5f;
                        float edge = Math.max(Math.abs(fx), Math.abs(fy) * 1.1f);
                        int cell = mColors[Math.floorMod((int) (hash(q, r, mSeed) * 3), 3)];
                        c = edge > 0.44f ? mColors[3] : shade(cell, 1 - (edge * 0.4f * contrast));
                        break;
                    }
                    case 5: { // gradient, diagonal, with a soft wave
                        float t = (x + y) / (2f * SIZE) + (float) Math.sin(u * 0.6f) * 0.05f;
                        t = (t - 0.5f) * contrast + 0.5f;
                        c = t < 0.33f ? mix(mColors[0], mColors[1], t * 3) : t < 0.66f ? mix(mColors[1], mColors[2], (t - 0.33f) * 3) : mix(mColors[2], mColors[3], (t - 0.66f) * 3);
                        break;
                    }
                    case 7: { // polished metal: colour 1 with bright bands, like a polished surface
                        float band = (float) Math.pow(0.5 + 0.5 * Math.sin((y / (float) SIZE) * Math.PI * 2 * Math.max(1, cells / 3f) + x / (float) SIZE * 1.3), 6);
                        float v2 = 0.62f + 0.10f * noise(u * 0.5f, v * 4, cells * 4, mSeed) + 0.45f * band * contrast;
                        c = shade(mix(mColors[0], mColors[1], band), v2 * 1.25f);
                        break;
                    }
                    case 8: { // gem facets: diagonal facets with bright edges
                        float a = (float) Math.abs(Math.sin((u + v) * 1.4f)), d = (float) Math.abs(Math.sin((u - v) * 1.4f));
                        float edge = (float) Math.pow(Math.max(a, d), 12);
                        c = shade(mix(mColors[0], mColors[1], Math.max(a, d)), 0.8f + 0.7f * edge * contrast);
                        break;
                    }
                    default: { // metallic: one colour, brushed
                        c = shade(mColors[0], 0.85f + noise(u * 4, v * 0.3f, cells * 4, mSeed) * 0.3f * contrast);
                        break;
                    }
                }
                float k = 1 + (hash(x, y, mSeed + 99) - 0.5f) * grain + brushed;
                px[y * SIZE + x] = shade(c, k);
            }
        }
        Bitmap b = Bitmap.createBitmap(SIZE, SIZE, Bitmap.Config.ARGB_8888);
        b.setPixels(px, 0, SIZE, 0, 0, SIZE, SIZE);
        return b;
    }

    // --- saving ----------------------------------------------------------------------------------
    private void save() {
        EditText name = new EditText(this);
        name.setHint("My camo");
        name.setInputType(InputType.TYPE_CLASS_TEXT);
        new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
            .setTitle("Save camo")
            .setView(name)
            .setPositiveButton("Save", (d, w) -> {
                String n = name.getText().toString().trim().replaceAll("[^A-Za-z0-9 _-]", "");
                if (n.isEmpty()) n = "Camo " + (System.currentTimeMillis() / 1000 % 100000);
                File dir = camoDir();
                dir.mkdirs();
                File out = new File(dir, n + ".png");
                File shine = new File(dir, n + ".shine");
                try (FileOutputStream os = new FileOutputStream(out)) {
                    mBitmap.compress(Bitmap.CompressFormat.PNG, 100, os);
                    if (mShine) {
                        try (FileOutputStream ss = new FileOutputStream(shine)) {
                            ss.write(String.format(Locale.US, mMetalCamo ? "%06X metal\n" : "%06X\n",
                                mColors[0] & 0xFFFFFF).getBytes());
                        }
                    } else {
                        shine.delete();
                    }
                    toast("Saved: " + n + " (restart the game to see it)");
                    listSaved();
                } catch (Exception e) {
                    toast("Could not save: " + e.getMessage());
                }
            })
            .setNegativeButton("Cancel", null)
            .show();
    }

    private void listSaved() {
        mSaved.removeAllViews();
        File[] files = camoDir().listFiles((dir, n) -> {
            String l = n.toLowerCase(Locale.US);
            return l.endsWith(".png") || l.endsWith(".jpg") || l.endsWith(".jpeg");
        });
        if (files == null || files.length == 0) {
            mSaved.addView(text("None yet", 12, TEXT_DIM, false));
            return;
        }
        Arrays.sort(files);
        for (File f : files) {
            LinearLayout r = new LinearLayout(this);
            r.setGravity(Gravity.CENTER_VERTICAL);
            r.setBackgroundColor(CARD);
            r.setPadding(dp(10), dp(8), dp(10), dp(8));
            ImageView thumb = new ImageView(this);
            Bitmap t = BitmapFactory.decodeFile(f.getPath());
            if (t != null) thumb.setImageBitmap(t);
            r.addView(thumb, new LinearLayout.LayoutParams(dp(40), dp(40)));
            TextView label = text("  " + f.getName().replaceAll("\\.[^.]*$", ""), 13, TEXT, false);
            r.addView(label, new LinearLayout.LayoutParams(0, -2, 1));
            TextView del = text("DELETE", 11, ACCENT, true);
            del.setPadding(dp(10), dp(6), dp(4), dp(6));
            del.setOnClickListener(v -> new AlertDialog.Builder(this, android.R.style.Theme_DeviceDefault_Dialog_Alert)
                .setTitle("Delete " + f.getName() + "?")
                .setPositiveButton("Delete", (d, w) -> {
                    f.delete();
                    new File(f.getParentFile(), f.getName().replaceAll("\\.[^.]*$", "") + ".shine").delete();
                    listSaved();
                })
                .setNegativeButton("Cancel", null)
                .show());
            r.addView(del);
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
            lp.bottomMargin = dp(4);
            mSaved.addView(r, lp);
        }
    }
}
