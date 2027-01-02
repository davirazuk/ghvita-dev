package org.ghvita.app;

import android.content.res.AssetManager;
import android.os.Bundle;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import org.libsdl.app.SDLActivity;

// SDL's activity, with the game's art unpacked first: the game reads its files by path (fopen), so the APK's "ghv"
// folder is copied into the app's own storage (files/assets) the first time each build starts.
public class GHVitaActivity extends SDLActivity {
    private static String game;             // (the one this process started: Strength)

    @Override
    protected String[] getLibraries() {
        if (game == null)                   // (asked for more than once a start)
            game = Strength.full(this) ? "main3" : "main";
        return new String[] { "SDL2", game };
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        try {
            unpack();
        } catch (Exception e) {
            android.util.Log.e("GHVita", "unpacking the art", e);
        }
        super.onCreate(savedInstanceState);
        showCover();
        dropOldUpdates(null);
        startUpdateCheck(true);
    }

    // the game's picture (tools/mkart.py) over its own surface, which is black till it has drawn something: gameShown, from the game (src/plat_sdl.c), or ten seconds in whatever happens
    private static android.widget.ImageView cover;

    private void showCover() {
        try {
            cover = new android.widget.ImageView(this);
            cover.setImageResource(R.drawable.start);
            cover.setScaleType(android.widget.ImageView.ScaleType.CENTER_CROP);
            mLayout.addView(cover, new android.view.ViewGroup.LayoutParams(-1, -1));
            cover.postDelayed(new Runnable() {
                @Override
                public void run() {
                    gameShown();
                }
            }, 10000);
        } catch (Exception e) {
            android.util.Log.w("GHVita", "the start's picture", e);
            cover = null;
        }
    }

    public static void gameShown() {
        final android.widget.ImageView c = cover;
        if (c == null)
            return;
        c.post(new Runnable() {
            @Override
            public void run() {
                if (cover != c)
                    return;
                cover = null;
                c.animate().alpha(0f).setDuration(250).withEndAction(new Runnable() {
                    @Override
                    public void run() {
                        if (c.getParent() instanceof android.view.ViewGroup)
                            ((android.view.ViewGroup) c.getParent()).removeView(c);
                        c.setImageDrawable(null);
                    }
                });
            }
        });
    }

    // the downloaded updates, once they're in (or another's coming): each is the whole game, 140 MB, and none was ever
    // deleted, so every update the phone took stayed in its storage
    private void dropOldUpdates(java.io.File keep) {
        try {
            int mine = getPackageManager().getPackageInfo(getPackageName(), 0).versionCode;
            java.io.File[] fs = new java.io.File(getExternalCacheDir(), "update").listFiles();
            if (fs == null)
                return;
            for (java.io.File f : fs) {
                if (keep != null && f.equals(keep))
                    continue;
                String n = f.getName();
                int b = -1;
                if (n.startsWith("GHVita-") && n.endsWith(".apk"))
                    try {
                        b = Integer.parseInt(n.substring(7, n.length() - 4));
                    } catch (NumberFormatException e) {
                        b = -1;
                    }
                boolean stale = n.equals("download.part") && f.lastModified() < System.currentTimeMillis() - 3600 * 1000L;
                if (keep != null || b <= mine || stale)
                    f.delete();
            }
        } catch (Exception e) {
            android.util.Log.w("GHVita", "old updates", e);
        }
    }

    // the phone's own updates: the "android" release on GitHub, checked in the background at each start and again when
    // the app comes back to the front (at most every ten minutes); what happened is said on the screen and kept in
    // update.log beside the songs, so a phone that doesn't update says why
    private static volatile boolean checking;
    private long lastCheck;
    private java.io.File pending;       // downloaded, waiting for the phone to allow installing it

    // PLAY TOGETHER finds the other device by a broadcast on the Wi-Fi each second, which most phones throw away to
    // save power unless an app holds this while it's in front
    private android.net.wifi.WifiManager.MulticastLock multicast;

    private void hearNetwork(boolean on) {
        try {
            if (multicast == null) {
                android.net.wifi.WifiManager wm = (android.net.wifi.WifiManager) getApplicationContext()
                    .getSystemService(android.content.Context.WIFI_SERVICE);
                if (wm == null)
                    return;
                multicast = wm.createMulticastLock("ghvita-together");
                multicast.setReferenceCounted(false);
            }
            if (on)
                multicast.acquire();
            else if (multicast.isHeld())
                multicast.release();
        } catch (Exception e) {
            android.util.Log.w("GHVita", "multicast lock", e);
        }
    }

    @Override
    protected void onPause() {
        hearNetwork(false);
        super.onPause();
    }

    @Override
    protected void onResume() {
        super.onResume();
        hearNetwork(true);
        if (pending != null && pending.exists())
            install(pending);
        else if (System.currentTimeMillis() - lastCheck > 10 * 60 * 1000)
            startUpdateCheck(false);
    }

    private void startUpdateCheck(final boolean first) {
        if (checking)
            return;
        checking = true;
        lastCheck = System.currentTimeMillis();
        new Thread(new Runnable() {
            public void run() {
                try {
                    checkUpdate();
                } catch (Exception e) {
                    android.util.Log.w("GHVita", "update check", e);
                    note("Couldn't check for updates: " + e.getMessage(), said("Couldn't check for updates: ", "Não deu pra procurar atualizações: ", "No se pudo buscar actualizaciones: ",
                        "Impossible de chercher les mises à jour : ", "Update-Suche fehlgeschlagen: ", "Non riesco a cercare aggiornamenti: ") + e.getMessage());
                } finally {
                    checking = false;
                }
            }
        }).start();
    }

    // (what's said on the screen, in the phone's language, as the game is: English where it's one the game hasn't)
    private static String said(String en, String pt, String es, String fr, String de, String it) {
        String l = java.util.Locale.getDefault().getLanguage();
        return l.equals("pt") ? pt : l.equals("es") ? es : l.equals("fr") ? fr : l.equals("de") ? de : l.equals("it") ? it : en;
    }

    private void note(final String what, final boolean show) {
        note(what, show ? what : null);
    }

    // what: for the log and the game's main menu; shown: on the screen now (null: not)
    private void note(final String what, final String shown) {
        try {
            java.io.File ext = getExternalFilesDir(null);
            if (ext != null) {
                java.io.FileWriter w = new java.io.FileWriter(new java.io.File(ext, "update.log"), true);
                w.write(new java.util.Date() + "  " + what + "\n");
                w.close();
                // the game's main menu shows the last of them
                java.io.FileWriter st = new java.io.FileWriter(new java.io.File(ext, "update_state.txt"), false);
                st.write("Stage Dive update: " + what + "\n");
                st.close();
            }
        } catch (Exception e) {
            // nothing to do
        }
        if (shown != null)
            runOnUiThread(new Runnable() {
                public void run() {
                    android.widget.Toast.makeText(GHVitaActivity.this, shown, android.widget.Toast.LENGTH_LONG).show();
                }
            });
    }

    // the installer, once the phone lets this app install (Android 8 asks once, in its settings)
    private void install(final java.io.File apk) {
        runOnUiThread(new Runnable() {
            public void run() {
                if (android.os.Build.VERSION.SDK_INT >= 26 && !getPackageManager().canRequestPackageInstalls()) {
                    pending = apk;
                    android.widget.Toast.makeText(GHVitaActivity.this,
                        said("Stage Dive update ready: allow \"Install unknown apps\" for Stage Dive, then come back",
                            "Atualização do Stage Dive pronta: permita \"Instalar apps desconhecidos\" pro Stage Dive e volte",
                            "Actualización de Stage Dive lista: permite \"Instalar apps desconocidas\" para Stage Dive y vuelve",
                            "Mise à jour de Stage Dive prête : autorise \"Installer des applis inconnues\" pour Stage Dive, puis reviens",
                            "Stage-Dive-Update bereit: erlaube \"Unbekannte Apps installieren\" für Stage Dive und komm zurück",
                            "Aggiornamento di Stage Dive pronto: consenti \"Installa app sconosciute\" per Stage Dive, poi torna"), android.widget.Toast.LENGTH_LONG).show();
                    try {
                        startActivity(new android.content.Intent(android.provider.Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES,
                            android.net.Uri.parse("package:" + getPackageName())));
                    } catch (Exception e) {
                        android.util.Log.w("GHVita", "unknown sources settings", e);
                    }
                    return;
                }
                pending = null;
                android.net.Uri uri = androidx.core.content.FileProvider.getUriForFile(GHVitaActivity.this, getPackageName() + ".files", apk);
                android.content.Intent i = new android.content.Intent(android.content.Intent.ACTION_VIEW);
                i.setDataAndType(uri, "application/vnd.android.package-archive");
                i.addFlags(android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION | android.content.Intent.FLAG_ACTIVITY_NEW_TASK);
                android.widget.Toast.makeText(GHVitaActivity.this, said("Guitar Hero: Stage Dive is ready: install it", "Guitar Hero: Stage Dive está pronto: instale",
                    "Guitar Hero: Stage Dive está listo: instálalo", "Guitar Hero: Stage Dive est prêt : installe-le", "Guitar Hero: Stage Dive ist bereit: installier es",
                    "Guitar Hero: Stage Dive è pronto: installalo"), android.widget.Toast.LENGTH_LONG).show();
                startActivity(i);
            }
        });
    }

    // The repository is private: as on the Vita, a read-only token in update.txt (here in Android/data/org.ghvita.app/
    // files). The release carries version.txt (its build number); a newer one than this app's is downloaded and handed
    // to Android's installer, which asks before it installs
    private static final String API = "https://api.github.com/repos/davirazuk/ghvita/releases/tags/android";

    private String readToken() throws Exception {
        java.io.File f = new java.io.File(getExternalFilesDir(null), "update.txt");
        if (!f.exists()) {
            return null;                // (asked as anyone)
        }
        java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f));
        String t = r.readLine();
        r.close();
        return t == null ? null : t.trim();
    }

    private java.net.HttpURLConnection open(String url, String token, String accept) throws Exception {
        java.net.HttpURLConnection c = (java.net.HttpURLConnection) new java.net.URL(url).openConnection();
        // (no token sent: the builds are public, and the baked-in one expired - every request got a 401)
        c.setRequestProperty("Accept", accept);
        c.setRequestProperty("User-Agent", "GHVita-Android");
        c.setInstanceFollowRedirects(true);
        c.setConnectTimeout(15000);
        c.setReadTimeout(60000);
        return c;
    }

    // a release asset: the API answers with a redirect to the file's storage, which is fetched without the token
    private InputStream asset(String url, String token) throws Exception {
        java.net.HttpURLConnection c = open(url, token, "application/octet-stream");
        c.setInstanceFollowRedirects(false);
        int code = c.getResponseCode();
        if (code >= 300 && code < 400) {
            String to = c.getHeaderField("Location");
            c.disconnect();
            java.net.HttpURLConnection d = (java.net.HttpURLConnection) new java.net.URL(to).openConnection();
            d.setRequestProperty("User-Agent", "GHVita-Android");
            d.setConnectTimeout(15000);
            d.setReadTimeout(60000);
            if (d.getResponseCode() != 200)
                throw new java.io.IOException("asset: HTTP " + d.getResponseCode());
            return d.getInputStream();
        }
        if (code != 200)
            throw new java.io.IOException("asset: HTTP " + code);
        return c.getInputStream();
    }

    private String readAll(InputStream in) throws Exception {
        java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream();
        byte[] buf = new byte[1 << 14];
        int n;
        while ((n = in.read(buf)) > 0)
            b.write(buf, 0, n);
        in.close();
        return b.toString("UTF-8");
    }

    // The second way builds arrive: the repository's "builds" branch, pushed straight from a build machine (no release and
    // no GitHub Actions needed). android/version.txt is the build, android/parts.txt the pieces (each under GitHub's
    // 100 MB a file) that joined make the APK. The newer of the release and the branch is taken.
    private static final String CONTENTS = "https://api.github.com/repos/davirazuk/ghvita/contents/android/";
    private String rawToken;            // the token the release check got through with (the repository is private)

    // GitHub's plain web addresses: no token and none of the API's 60 requests an hour a network (every device in one
    // house shared those, and a dead token spent three a check: the phone then said it was up to date when it hadn't
    // been able to look)
    private static final String WEB = "https://github.com/davirazuk/ghvita/releases/download/android/";
    private static final String RAW = "https://raw.githubusercontent.com/davirazuk/ghvita/builds/android/";
    private boolean webRaw;             // the builds branch read the web's way

    private InputStream web(String url) throws Exception {
        java.net.HttpURLConnection c = open(url, null, "application/octet-stream");
        if (c.getResponseCode() != 200)
            throw new java.io.IOException(url + ": HTTP " + c.getResponseCode());
        return c.getInputStream();
    }

    // the art is already unpacked on this phone, so an update APK (code and only the art that changed) is enough
    private boolean haveContent() {
        return new java.io.File(getFilesDir(), "assets/.build").exists();
    }

    // a release has this file (a HEAD: no download, no token on GitHub's plain web addresses)
    private boolean webExists(String url) {
        try {
            java.net.HttpURLConnection c = open(url, null, "application/octet-stream");
            c.setRequestMethod("HEAD");
            return c.getResponseCode() == 200;
        } catch (Exception e) {
            return false;
        }
    }

    private InputStream raw(String name) throws Exception {
        if (webRaw)
            return web(RAW + name);
        java.net.HttpURLConnection c = open(CONTENTS + name + "?ref=builds", rawToken, "application/vnd.github.raw");
        if (c.getResponseCode() != 200)
            throw new java.io.IOException(name + ": HTTP " + c.getResponseCode());
        return c.getInputStream();
    }

    // The small update APK was installed for this version once already and the phone still isn't on it (an old
    // small APK left on the release: it installed an older build, and the phone updated again, round and round):
    // the whole APK this time. Remembers the version it's trying the small one for
    // The small update APK has only what changed since the builds it was compared with (update-min.txt: the oldest).
    // A phone older than that would get an update missing some of what changed, and its art stay old: the whole APK
    private boolean smallCovers(int mine) {
        try {
            int min = Integer.parseInt(readAll(web(WEB + "update-min.txt")).trim());
            return mine >= min;
        } catch (Exception e) {
            return true;                // (a release from before the list: as before)
        }
    }

    private boolean smallTriedFor(int latest, int mine) {
        android.content.SharedPreferences p = getSharedPreferences("ghv_update", MODE_PRIVATE);
        if (latest <= 0 || mine >= latest)
            return false;
        if (p.getInt("small_for", 0) == latest)
            return true;
        p.edit().putInt("small_for", latest).apply();
        return false;
    }

    private void checkUpdate() throws Exception {
        int mine = getPackageManager().getPackageInfo(getPackageName(), 0).versionCode;
        String token = readToken(), apk = null;
        int latest = 0;
        boolean looked = false;         // a check got an answer (else "up to date" would be a guess)
        boolean viaWeb = false;
        try {
            latest = Integer.parseInt(readAll(web(WEB + "version.txt")).trim());
            apk = WEB + "GHVita-android.apk";
            // the small one first: the whole APK is hundreds of MB of art this phone already has
            if (haveContent() && webExists(WEB + "GHVita-android-update.apk") && smallCovers(mine) && !smallTriedFor(latest, mine))
                apk = WEB + "GHVita-android-update.apk";
            viaWeb = looked = true;
        } catch (Exception e) {
            android.util.Log.w("GHVita", "release check (web)", e);
            latest = 0;
            apk = null;
        }
        if (!viaWeb) try {
            // (no token: asked as anyone, which a public repository answers)
            java.net.HttpURLConnection rc = open(API, token, "application/vnd.github+json");
            int code = rc.getResponseCode();
            if ((code == 401 || code == 403 || code == 404) && token != null) {
                token = null;                   // refused: asked without one (a public repository answers)
                rc = open(API, token, "application/vnd.github+json");
                code = rc.getResponseCode();
            }
            if (code == 200) {
                org.json.JSONObject rel = new org.json.JSONObject(readAll(rc.getInputStream()));
                org.json.JSONArray assets = rel.getJSONArray("assets");
                String ver = null, small = null;
                for (int i = 0; i < assets.length(); i++) {
                    org.json.JSONObject a = assets.getJSONObject(i);
                    if (a.getString("name").equals("GHVita-android.apk"))
                        apk = a.getString("url");
                    if (a.getString("name").equals("GHVita-android-update.apk"))
                        small = a.getString("url");
                    if (a.getString("name").equals("version.txt"))
                        ver = a.getString("url");
                }
                if (small != null && haveContent())
                    apk = small;
                if (apk != null && ver != null) {
                    latest = Integer.parseInt(readAll(asset(ver, token)).trim());
                    looked = true;
                }
                if (small != null && apk == small && (!smallCovers(mine) || smallTriedFor(latest, mine))) {
                    for (int i = 0; i < assets.length(); i++)
                        if (assets.getJSONObject(i).getString("name").equals("GHVita-android.apk"))
                            apk = assets.getJSONObject(i).getString("url");
                }
            } else
                note("GitHub answered " + code + " to the update check", false);
        } catch (Exception e) {
            android.util.Log.w("GHVita", "release check", e);
        }
        // the builds branch
        rawToken = token;
        webRaw = true;
        java.util.List<String> parts = new java.util.ArrayList<>();
        java.util.List<Long> sizes = new java.util.ArrayList<>();
        int branch = 0;
        try {
            try {
                branch = Integer.parseInt(readAll(raw("version.txt")).trim());
            } catch (Exception e) {
                webRaw = false;         // (a private repository: through the API with the token)
                branch = Integer.parseInt(readAll(raw("version.txt")).trim());
            }
            looked = true;
            if (branch > Math.max(latest, mine)) {
                for (String line : readAll(raw("parts.txt")).split("\\r?\\n")) {
                    String[] f = line.trim().split("\\s+");
                    if (f.length == 2 && !f[0].contains("/") && !f[0].contains(".."))  {
                        parts.add(f[0]);
                        sizes.add(Long.parseLong(f[1]));
                    }
                }
            }
        } catch (Exception e) {
            android.util.Log.w("GHVita", "builds branch check", e);
        }
        boolean fromBranch = !parts.isEmpty() && branch > Math.max(latest, mine);
        if (fromBranch)
            latest = branch;
        if (!looked) {
            note("couldn't check for updates (GitHub didn't answer): trying again later", false);
            return;
        }
        if (latest <= mine) {
            note("Stage Dive is up to date (build " + mine + ")", said("Stage Dive is up to date (build ", "Stage Dive está em dia (versão ", "Stage Dive está al día (versión ",
                "Stage Dive est à jour (version ", "Stage Dive ist aktuell (Version ", "Stage Dive è aggiornato (versione ") + mine + ")");
            return;
        }
        note("downloading Stage Dive build " + latest + " (this is " + mine + ")", true);
        java.io.File dir = new java.io.File(getExternalCacheDir(), "update");
        dir.mkdirs();
        java.io.File out = new java.io.File(dir, "GHVita-" + latest + ".apk");
        dropOldUpdates(out);                // (any other build's download: only this one's kept)
        if (!out.exists() || out.length() < 1000000) {
            java.io.File part = new java.io.File(dir, "download.part");
            OutputStream o = new FileOutputStream(part);
            byte[] buf = new byte[1 << 16];
            int n;
            if (fromBranch) {
                for (int i = 0; i < parts.size(); i++) {
                    InputStream in = raw(parts.get(i));
                    long have = 0;
                    while ((n = in.read(buf)) > 0) {
                        o.write(buf, 0, n);
                        have += n;
                    }
                    in.close();
                    if (have != sizes.get(i)) {
                        o.close();
                        part.delete();
                        note("piece " + (i + 1) + " of the download came out the wrong size", true);
                        return;
                    }
                }
            } else {
                InputStream in = viaWeb ? web(apk) : asset(apk, token);
                while ((n = in.read(buf)) > 0)
                    o.write(buf, 0, n);
                in.close();
            }
            o.close();
            part.renameTo(out);
        }
        if (out.length() < 1000000) {
            note("the download came out too small (" + out.length() + " bytes)", true);
            out.delete();
            return;
        }
        note("Stage Dive build " + latest + " downloaded, installing", said("Stage Dive build " + latest + " downloaded, installing", "Stage Dive versão " + latest + " baixado, instalando",
            "Stage Dive versión " + latest + " descargada, instalando", "Stage Dive version " + latest + " téléchargée, installation", "Stage Dive Version " + latest + " geladen, wird installiert",
            "Stage Dive versione " + latest + " scaricata, installo"));
        install(out);
    }

    // A tick under the finger: kind 0 a light tick (a fret, a button), 1 a click (a fret on Strong), 2 a heavy click (Star
    // Power). The phone's own tuned effects where it has them (crisp, the same feel on every phone); else a short pulse
    // at a set strength. On a thread of its own: a vibration is a call into the system, never the game's frame's time
    private static android.os.Vibrator vib;
    private static final java.util.concurrent.ExecutorService buzz = java.util.concurrent.Executors.newSingleThreadExecutor();
    private static int effectsOk = -1;  // the phone does the predefined effects: -1 not asked yet

    public static void haptic(final int kind) {
        buzz.execute(new Runnable() {
            public void run() {
                try {
                    if (vib == null) {
                        android.content.Context ctx = SDLActivity.getContext();
                        if (ctx == null)
                            return;
                        if (android.os.Build.VERSION.SDK_INT >= 31) {
                            android.os.VibratorManager vm = (android.os.VibratorManager) ctx.getSystemService(android.content.Context.VIBRATOR_MANAGER_SERVICE);
                            vib = vm != null ? vm.getDefaultVibrator() : null;
                        } else
                            vib = (android.os.Vibrator) ctx.getSystemService(android.content.Context.VIBRATOR_SERVICE);
                    }
                    if (vib == null || !vib.hasVibrator())
                        return;
                    int effect = kind == 2 ? android.os.VibrationEffect.EFFECT_HEAVY_CLICK
                               : kind == 1 ? android.os.VibrationEffect.EFFECT_CLICK : android.os.VibrationEffect.EFFECT_TICK;
                    if (effectsOk < 0) {
                        effectsOk = 0;
                        if (android.os.Build.VERSION.SDK_INT >= 30) {
                            int[] s = vib.areEffectsSupported(android.os.VibrationEffect.EFFECT_TICK, android.os.VibrationEffect.EFFECT_CLICK,
                                                              android.os.VibrationEffect.EFFECT_HEAVY_CLICK);
                            effectsOk = s[0] == android.os.Vibrator.VIBRATION_EFFECT_SUPPORT_YES && s[1] == android.os.Vibrator.VIBRATION_EFFECT_SUPPORT_YES ? 1 : 0;
                        } else if (android.os.Build.VERSION.SDK_INT == 29)
                            effectsOk = 1;      // (Android 10 has them, and can't say whether they're tuned)
                    }
                    if (effectsOk == 1 && android.os.Build.VERSION.SDK_INT >= 29) {
                        vib.vibrate(android.os.VibrationEffect.createPredefined(effect));
                        return;
                    }
                    // a pulse: long enough for the motor to be felt, strong where the phone can set the strength
                    long ms = kind == 2 ? 45 : kind == 1 ? 25 : 18;
                    int amp = kind == 2 ? 255 : kind == 1 ? 210 : 150;
                    vib.vibrate(android.os.VibrationEffect.createOneShot(ms, vib.hasAmplitudeControl() ? amp : android.os.VibrationEffect.DEFAULT_AMPLITUDE));
                } catch (Throwable e) {
                    android.util.Log.w("GHVita", "haptic", e);
                }
            }
        });
    }

    // The sound's own delay as the phone reports it: its mixer, its speaker, the Bluetooth headphones on it (Clone
    // Hero's "hardware latency"). The game adds it to the audio offset when "Apply hardware latency" is on. -1: the
    // phone won't say
    // The player's World Tour disc image, picked once in the system's file picker (Android 11+ lets an app read a
    // download only that way). The game reads it where it is, through its file descriptor (/proc/self/fd/N): nothing
    // is copied. When the import is done, it's deleted through the same grant (disc.c, plat_disc_remove).
    private static final int PICK_DISC = 4711;
    private static volatile String discPath = "";   // "": still picking, "-": none picked, else the path to read
    private static android.os.ParcelFileDescriptor discFd;
    private static android.net.Uri discUri;

    public static void pickDisc() {
        discPath = "";
        final android.content.Context ctx = SDLActivity.getContext();
        if (!(ctx instanceof android.app.Activity)) {
            discPath = "-";
            return;
        }
        final android.app.Activity a = (android.app.Activity) ctx;
        a.runOnUiThread(new Runnable() {
            public void run() {
                try {
                    android.content.Intent i = new android.content.Intent(android.content.Intent.ACTION_OPEN_DOCUMENT);
                    i.addCategory(android.content.Intent.CATEGORY_OPENABLE);
                    i.setType("*/*");
                    i.addFlags(android.content.Intent.FLAG_GRANT_READ_URI_PERMISSION | android.content.Intent.FLAG_GRANT_WRITE_URI_PERMISSION);
                    a.startActivityForResult(i, PICK_DISC);
                } catch (Throwable e) {
                    android.util.Log.w("GHVita", "disc picker", e);
                    discPath = "-";
                }
            }
        });
    }

    public static String discPicked() {
        return discPath;
    }

    public static boolean discDelete() {
        try {
            if (discFd != null) {
                discFd.close();
                discFd = null;
            }
            android.content.Context ctx = SDLActivity.getContext();
            return discUri != null && ctx != null &&
                   android.provider.DocumentsContract.deleteDocument(ctx.getContentResolver(), discUri);
        } catch (Throwable e) {
            android.util.Log.w("GHVita", "disc delete", e);
            return false;
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, android.content.Intent data) {
        if (requestCode == PICK_DISC) {
            try {
                if (resultCode == RESULT_OK && data != null && data.getData() != null) {
                    if (discFd != null)
                        discFd.close();
                    discUri = data.getData();
                    discFd = getContentResolver().openFileDescriptor(discUri, "r");
                    discPath = discFd != null ? "/proc/self/fd/" + discFd.getFd() : "-";
                } else
                    discPath = "-";
            } catch (Throwable e) {
                android.util.Log.w("GHVita", "disc picked", e);
                discPath = "-";
            }
            return;
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    public static int audioLatencyMs() {
        try {
            Class<?> c = Class.forName("org.libsdl.app.SDLAudioManager");
            java.lang.reflect.Field f = c.getDeclaredField("mAudioTrack");
            f.setAccessible(true);
            android.media.AudioTrack t = (android.media.AudioTrack) f.get(null);
            if (t == null)
                return -1;
            try {
                // the track's whole latency (its buffer, the mixer, the output): what media players use
                java.lang.reflect.Method g = android.media.AudioTrack.class.getMethod("getLatency");
                int v = (Integer) g.invoke(t);
                if (v > 0 && v < 2000)
                    return v;
            } catch (Throwable e) {
                // not on this phone: the public way below
            }
            // the track's buffer, and how far behind the frames the mixer has taken the speaker is
            android.media.AudioTimestamp ts = new android.media.AudioTimestamp();
            if (t.getTimestamp(ts)) {
                int rate = t.getSampleRate();
                long head = t.getPlaybackHeadPosition() & 0xffffffffL;
                double heard = ts.framePosition + (System.nanoTime() - ts.nanoTime) * (double) rate / 1e9;
                double pipe = (head - heard) * 1000.0 / rate, buf = t.getBufferSizeInFrames() * 1000.0 / rate;
                int v = (int) Math.round(pipe + buf);
                if (v > 0 && v < 2000)
                    return v;
            }
        } catch (Throwable e) {
            android.util.Log.w("GHVita", "audio latency", e);
        }
        return -1;
    }

    private void unpack() throws Exception {
        File root = new File(getFilesDir(), "assets");
        File stamp = new File(root, ".build");
        String want = String.valueOf(getPackageManager().getPackageInfo(getPackageName(), 0).lastUpdateTime);
        if (stamp.exists()) {
            byte[] b = new byte[64];
            InputStream in = new java.io.FileInputStream(stamp);
            int n = in.read(b);
            in.close();
            if (n > 0 && new String(b, 0, n).equals(want))
                return;
        }
        // A full APK has every file: the last build's art out first, so what it no longer has doesn't stay behind.
        // An update APK carries only the files that changed (no full_pack marker): those go over what's already
        // here, and the phone's art doesn't get wiped and re-copied every update.
        boolean full = assetExists("ghv/full_pack");
        if (full)
            wipe(root);
        copy(getAssets(), "ghv", root);
        if (!full)
            removeStale(root);
        OutputStream out = new FileOutputStream(stamp);
        out.write(want.getBytes());
        out.close();
        // songs and saves: a folder a file manager reaches (Android/data/org.ghvita.app/files)
        File ext = getExternalFilesDir(null);
        if (ext != null)
            new File(ext, "songs").mkdirs();
    }

    private boolean assetExists(String name) {
        try {
            InputStream in = getAssets().open(name);
            in.close();
            return true;
        } catch (Exception e) {
            return false;
        }
    }

    // an update APK's list of files this build no longer has (paths inside the art folder)
    private void removeStale(File root) {
        try {
            for (String rel : readAll(getAssets().open("ghv/removed.txt")).split("\n")) {
                rel = rel.trim();
                if (rel.isEmpty() || rel.startsWith("/") || rel.contains(".."))
                    continue;
                wipe(new File(root, rel));
            }
        } catch (Exception e) {
            // no list: nothing to remove
        }
    }

    private static void wipe(File f) {
        File[] in = f.listFiles();
        if (in != null)
            for (File c : in)
                wipe(c);
        f.delete();
    }

    private void copy(AssetManager am, String from, File to) throws Exception {
        String[] names = am.list(from);
        if (names == null || names.length == 0) {
            // a file
            File dir = to.getParentFile();
            if (dir != null)
                dir.mkdirs();
            InputStream in = am.open(from);
            OutputStream out = new FileOutputStream(to);
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0)
                out.write(buf, 0, n);
            out.close();
            in.close();
            return;
        }
        to.mkdirs();
        for (String name : names)
            copy(am, from + "/" + name, new File(to, name));
    }
}
