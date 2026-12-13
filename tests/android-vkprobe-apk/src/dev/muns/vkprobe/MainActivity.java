package dev.muns.vkprobe;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.concurrent.TimeUnit;

/**
 * Standalone Vulkan probe launcher. The only thing it does: run the packaged native executable (libsamplingprobe.so in the native library dir)
 * with fixed arguments, show the output, save it in the app's own external files dir and offer share / copy. No permissions, no network, no Henge access.
 * Everything that can fail is caught and printed: a missing binary, a failed exec, a missing libvulkan or no device is itself a result.
 */
public class MainActivity extends Activity {
    static final String TAG = "vkprobe";
    static final String EXE = "libsamplingprobe.so";
    static final int MAX_BYTES = 256 * 1024;       // hard cap for captured child output, the shown text and the saved/shared report
    static final int TIMEOUT_S = 120;

    private final Handler ui = new Handler(Looper.getMainLooper());
    private TextView view;
    private ScrollView scroll;
    private Button b1, b2, bShare, bCopy;
    private volatile boolean busy;
    private String listOut = "(not run)";     // result of mode 1
    private String cmpRaw = "(not run)";       // raw capped output of mode 2
    private String cmpSummary = "(not run)";
    private String shown = "";
    private File savedFile;

    @Override protected void onCreate(Bundle s) {
        super.onCreate(s);
        try {
            LinearLayout root = new LinearLayout(this); root.setOrientation(LinearLayout.VERTICAL); root.setPadding(16, 16, 16, 16);
            LinearLayout row1 = new LinearLayout(this), row2 = new LinearLayout(this);
            b1 = new Button(this); b1.setText("1. 장치 목록 (-V)"); b1.setOnClickListener(v -> start(1));
            b2 = new Button(this); b2.setText("2. 샘플링 비교 (-t)"); b2.setOnClickListener(v -> start(2));
            bShare = new Button(this); bShare.setText("공유"); bShare.setOnClickListener(v -> share());
            bCopy = new Button(this); bCopy.setText("복사"); bCopy.setOnClickListener(v -> copy());
            LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
            row1.addView(b1, lp); row1.addView(b2, lp); row2.addView(bShare, lp); row2.addView(bCopy, lp);
            root.addView(row1); root.addView(row2);
            view = new TextView(this); view.setTextIsSelectable(true); view.setTextSize(11f); view.setTypeface(android.graphics.Typeface.MONOSPACE);
            scroll = new ScrollView(this); scroll.addView(view);
            root.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
            setContentView(root);
            show("VK Probe (dev.muns.vkprobe) - 이 앱은 네트워크/저장소 권한이 없고 다른 앱 데이터를 건드리지 않습니다.\n장치 목록(-V)을 자동 실행합니다...\n");
            start(1);
        } catch (Throwable t) {
            Log.e(TAG, "onCreate", t);
            try { TextView tv = new TextView(this); tv.setText("VK Probe: UI 초기화 오류: " + t); setContentView(tv); } catch (Throwable ignored) {}
        }
    }

    private void show(String t) {
        if (t.length() > MAX_BYTES) t = t.substring(0, MAX_BYTES) + "\n[... screen text cut at 256 KiB]\n";
        shown = t; view.setText(t); scroll.post(() -> scroll.fullScroll(ScrollView.FOCUS_UP));
    }

    private void setButtons(boolean on) { b1.setEnabled(on); b2.setEnabled(on); }

    private void start(int mode) {
        if (busy) return;
        busy = true; setButtons(false);
        show(mode == 1 ? "장치 목록(-V) 실행 중...\n" : "샘플링 비교(-t) 실행 중... (최대 " + TIMEOUT_S + "초)\n");
        Thread th = new Thread(() -> {
            String res;
            try { res = mode == 1 ? runList() : runCompare(); }
            catch (Throwable t) { Log.e(TAG, "run", t); res = "내부 오류(앱은 종료되지 않음): " + t + "\n"; }
            final String r = res;
            ui.post(() -> { show(r); busy = false; setButtons(true); });
        }, "vkprobe-run");
        th.start();
    }

    private String header() {
        StringBuilder sb = new StringBuilder();
        sb.append("vkprobe-apk 1.0 | ").append(new SimpleDateFormat("yyyy-MM-dd HH:mm:ss", Locale.US).format(new Date())).append('\n');
        sb.append("device: ").append(Build.MANUFACTURER).append(' ').append(Build.MODEL).append(" (").append(Build.DEVICE).append(")\n");
        sb.append("android: ").append(Build.VERSION.RELEASE).append(" sdk ").append(Build.VERSION.SDK_INT).append(" | build ").append(Build.DISPLAY).append('\n');
        sb.append("fingerprint: ").append(Build.FINGERPRINT).append('\n');
        sb.append("abis: ").append(String.join(",", Build.SUPPORTED_ABIS)).append('\n');
        return sb.toString();
    }

    private static class Out { String text; int exit; boolean timedOut, truncated, execFailed; }

    private Out exec(String... args) {
        Out o = new Out();
        File dir = new File(getApplicationInfo().nativeLibraryDir);
        File exe = new File(dir, EXE);
        if (!exe.isFile()) { o.execFailed = true; o.exit = -1; o.text = "실행 파일이 없습니다: " + exe + " (APK에 네이티브 라이브러리가 풀리지 않음. 이 기기는 arm64-v8a가 아닐 수 있음)\n"; return o; }
        java.util.List<String> cmd = new java.util.ArrayList<>(); cmd.add(exe.getPath()); for (String a : args) cmd.add(a);
        Process p0;
        try { p0 = new ProcessBuilder(cmd).directory(getCacheDir()).redirectErrorStream(true).start(); }
        catch (IOException e) { o.execFailed = true; o.exit = -1; o.text = "실행 실패 (exec 거부 가능: SELinux/권한): " + e + "\n"; Log.e(TAG, "exec", e); return o; }
        final Process p = p0;
        final ByteArrayOutputStream b = new ByteArrayOutputStream();
        final boolean[] trunc = new boolean[1];
        Thread rd = new Thread(() -> {
            try (InputStream in = p.getInputStream()) {
                byte[] t = new byte[8192]; int n;
                while ((n = in.read(t)) > 0) { synchronized (b) { int room = MAX_BYTES - b.size(); if (n > room) trunc[0] = true; if (room > 0) b.write(t, 0, Math.min(n, room)); } }
            } catch (IOException ignored) {}
        }, "vkprobe-rd");
        rd.start();
        try {
            if (p.waitFor(TIMEOUT_S, TimeUnit.SECONDS)) o.exit = p.exitValue();
            else { o.timedOut = true; o.exit = -2; p.destroyForcibly(); p.waitFor(5, TimeUnit.SECONDS); }
            rd.join(2000);
        } catch (InterruptedException e) { p.destroyForcibly(); Thread.currentThread().interrupt(); o.exit = -3; }
        synchronized (b) { o.text = new String(b.toByteArray(), StandardCharsets.UTF_8); }
        o.truncated = trunc[0];
        return o;
    }

    private static String ending(Out o) {
        if (o.execFailed) return "결과: 실행 불가";
        if (o.timedOut) return "결과: 시간 초과로 종료";
        if (o.exit == 77) return "결과: Vulkan 없음/장치 없음 (종료 코드 77) - 이것도 결과입니다";
        if (o.exit < 0) return "결과: 비정상 종료 (" + o.exit + ")";
        if (o.exit > 128) return "결과: 신호로 종료됨 (코드 " + o.exit + ", 시그널 " + (o.exit - 128) + ")";
        return "결과: 종료 코드 " + o.exit;
    }

    private String runList() {
        Out o = exec("-V");
        StringBuilder sb = new StringBuilder(header());
        sb.append("\n== 1. 장치 목록 (-V) ==\n").append(ending(o)).append(o.truncated ? " [출력 256 KiB에서 잘림]" : "").append('\n');
        if (o.exit == 77 && !o.text.contains("SKIP")) sb.append("(libvulkan을 열 수 없거나 장치가 없음)\n");
        sb.append(o.text); if (!o.text.endsWith("\n")) sb.append('\n');
        String key = keyLines(o.text);
        listOut = sb.toString();
        Log.i(TAG, listOut.length() > 3000 ? listOut.substring(0, 3000) : listOut);
        save();
        return (key.isEmpty() ? "" : "[요약]\n" + key + "\n") + "\n" + listOut;
    }

    /** The lines a person wants to see first: dlopen result, driver identity, extension flags, SKIP messages. */
    private static String keyLines(String t) {
        StringBuilder sb = new StringBuilder();
        for (String ln : t.split("\n")) {
            if (ln.startsWith("vkprobe: dlopen") || ln.startsWith("SKIP") || ln.contains("driverName") || ln.contains(" name '") || ln.contains("VK_EXT_border_color_swizzle=") || ln.startsWith("vkprobe: instance") || ln.startsWith("physical device"))
                sb.append(ln).append('\n');
        }
        return sb.toString();
    }

    private String runCompare() {
        File od = new File(getCacheDir(), "sbp"); od.mkdirs();
        Out o = exec("-t", "-o", od.getPath());
        StringBuilder sb = new StringBuilder(header());
        sb.append("\n== 2. 샘플링 비교 (-t) ==\n").append(ending(o)).append(o.truncated ? " [출력 256 KiB에서 잘림: 뒤쪽 변형은 누락됐을 수 있음]" : "").append('\n');
        sb.append(o.text); if (!o.text.endsWith("\n")) sb.append('\n');
        cmpRaw = sb.toString();
        cmpSummary = summarize(o);
        Log.i(TAG, cmpSummary);
        save();
        return cmpSummary + "\n(전체 출력은 저장/공유 대상에 포함됨)\n";
    }

    /** One line per variant: ok count vs other count of the per-case table, SKIPPED lines, plus the driver/support lines. */
    private String summarize(Out o) {
        StringBuilder sb = new StringBuilder(ending(o)).append(o.truncated ? " [출력 잘림]" : "").append('\n');
        String cur = null; int ok = 0, bad = 0; java.util.LinkedHashMap<String, String> sums = new java.util.LinkedHashMap<>();
        for (String ln : o.text.split("\n")) {
            if (ln.startsWith("sampling_probe:") || ln.startsWith("SKIP") || ln.startsWith("probe:")) sb.append(ln).append('\n');
            if (ln.startsWith("variant ")) {
                if (cur != null && !sums.containsKey(cur)) sums.put(cur, "ok=" + ok + " not-ok=" + bad);
                int c = ln.indexOf(':'); String nm = c > 8 ? ln.substring(8, c).trim() : "?";
                if (ln.contains("SKIPPED") || ln.contains("aborted")) { sums.put(nm, ln.substring(c + 1).trim()); cur = null; }
                else { cur = nm; ok = 0; bad = 0; }
            } else if (cur != null && !ln.startsWith("sbp-") && !ln.startsWith("format ") && ln.trim().length() > 0) {
                String[] w = ln.trim().split("\\s+"); if (w.length >= 6) { if (w[w.length - 1].startsWith("ok")) ok++; else bad++; }
            }
        }
        if (cur != null && !sums.containsKey(cur)) sums.put(cur, "ok=" + ok + " not-ok=" + bad);
        if (sums.isEmpty()) sb.append("변형 결과 없음 (장치/Vulkan 문제 가능)\n");
        for (java.util.Map.Entry<String, String> e : sums.entrySet()) sb.append("변형 ").append(e.getKey()).append(": ").append(e.getValue()).append('\n');
        return sb.toString();
    }

    private String fullReport() {
        String r = listOut + "\n" + cmpRaw;
        if (r.length() > MAX_BYTES) r = r.substring(0, MAX_BYTES) + "\n[... report cut at 256 KiB]\n";
        return r;
    }

    private void save() {
        try {
            File dir = getExternalFilesDir(null); if (dir == null) dir = getFilesDir();
            File f = new File(dir, "vkprobe-result.txt");
            try (FileOutputStream fo = new FileOutputStream(f)) { fo.write(fullReport().getBytes(StandardCharsets.UTF_8)); }
            savedFile = f; Log.i(TAG, "saved " + f);
        } catch (Throwable t) { Log.e(TAG, "save", t); savedFile = null; }
    }

    private void share() {
        try {
            String r = fullReport();
            Intent i = new Intent(Intent.ACTION_SEND); i.setType("text/plain");
            i.putExtra(Intent.EXTRA_SUBJECT, "vkprobe result " + Build.MODEL); i.putExtra(Intent.EXTRA_TEXT, r);
            startActivity(Intent.createChooser(i, "결과 보내기"));
            if (savedFile != null) Toast.makeText(this, "파일: " + savedFile, Toast.LENGTH_LONG).show();
        } catch (Throwable t) { Log.e(TAG, "share", t); Toast.makeText(this, "공유 실패: " + t, Toast.LENGTH_LONG).show(); }
    }

    private void copy() {
        try {
            ClipboardManager cm = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            cm.setPrimaryClip(ClipData.newPlainText("vkprobe", fullReport()));
            Toast.makeText(this, "클립보드에 복사됨 (" + fullReport().length() + " 자)", Toast.LENGTH_SHORT).show();
        } catch (Throwable t) { Log.e(TAG, "copy", t); Toast.makeText(this, "복사 실패: " + t, Toast.LENGTH_LONG).show(); }
    }
}
