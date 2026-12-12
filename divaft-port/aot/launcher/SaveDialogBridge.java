package com.divaft.launcher;

import android.app.Activity;
import android.graphics.Color;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.FileWriter;
import java.util.ArrayList;

/**
 * In-window overlay SaveDataDialog UI attached directly to DisplayActivity's
 * android.R.id.content ViewGroup (no separate Dialog window, so it never steals
 * focus, never triggers DisplayActivity.onPause(), and always renders above
 * SurfaceView + VirtualPad).
 *
 * Wire format (plain text):
 *   request  : "<SEQ> <MODE> <DISPTYPE> [SLOT;SLOT;...]\n"   MODE 1=LIST, DISP 1=SAVE 2=LOAD 3=DELETE
 *   response : "<SEQ> SLOTNAME" | "<SEQ> NEW" | "<SEQ> CANCEL"
 */
final class SaveDialogBridge {
    private static final String TAG = "DivaSaveDlg";
    static File bridgeDir;
    private static volatile boolean running = false;
    private static Thread worker;
    private static Activity activity;
    private static final Handler ui = new Handler(Looper.getMainLooper());
    private static View overlayView;
    private static volatile long lastSeq = -1;

    static File initDir(Activity ctx) {
        bridgeDir = new File(ctx.getFilesDir(), "savedlg");
        if (!bridgeDir.isDirectory() && !bridgeDir.mkdirs()) Log.w(TAG, "cannot create " + bridgeDir);
        File req = new File(bridgeDir, "request");
        File resp = new File(bridgeDir, "response");
        if (req.exists()) req.delete();
        if (resp.exists()) resp.delete();
        lastSeq = -1;
        return bridgeDir;
    }

    static void start(Activity ctx) {
        activity = ctx;
        if (running) return;
        running = true;
        worker = new Thread(new Runnable() {
            @Override public void run() {
                while (running) {
                    try {
                        if (bridgeDir != null) {
                            File req = new File(bridgeDir, "request");
                            if (req.exists() && req.length() > 0) {
                                String raw = readAll(req);
                                req.delete();
                                if (raw != null && raw.trim().length() > 0) {
                                    Log.i(TAG, "request: " + raw.trim());
                                    final String line = raw.trim();
                                    ui.post(new Runnable() { @Override public void run() { showManager(line); } });
                                }
                            }
                        }
                    } catch (Throwable t) {
                        Log.w(TAG, "poll: " + t);
                    }
                    try { Thread.sleep(150); } catch (InterruptedException e) { break; }
                }
            }
        }, "save-dlg-bridge");
        worker.setDaemon(true);
        worker.start();
    }

    static void stop() {
        running = false;
        if (worker != null) worker.interrupt();
        dismiss();
    }

    private static String readAll(File f) {
        StringBuilder sb = new StringBuilder();
        BufferedReader r = null;
        try {
            r = new BufferedReader(new FileReader(f));
            String line;
            while ((line = r.readLine()) != null) sb.append(line).append('\n');
            return sb.toString();
        } catch (Exception e) { Log.w(TAG, "readAll: " + e); return null; }
        finally { if (r != null) try { r.close(); } catch (Exception ignore) {} }
    }

    private static void writeResponse(long seq, String value) {
        if (bridgeDir == null) return;
        File resp = new File(bridgeDir, "response");
        try {
            FileWriter w = new FileWriter(resp, false);
            w.write(seq + " " + value);
            w.flush();
            w.close();
            Log.i(TAG, "response=" + seq + " " + value);
        } catch (Exception e) {
            Log.w(TAG, "writeResponse: " + e);
            if (activity != null) {
                Toast.makeText(activity, "存档响应写入失败: " + e.getMessage(), Toast.LENGTH_LONG).show();
            }
        }
    }

    private static int dp(int v) {
        return Math.round(v * (activity != null ? activity.getResources().getDisplayMetrics().density : 1f));
    }

    /** Synchronously remove any existing overlay on the UI thread. */
    private static void dismissNow() {
        if (overlayView != null) {
            try {
                if (overlayView.getParent() instanceof ViewGroup) {
                    ((ViewGroup) overlayView.getParent()).removeView(overlayView);
                }
            } catch (Exception ignore) {}
            overlayView = null;
        }
    }

    private static void dismiss() {
        if (Looper.myLooper() == Looper.getMainLooper()) {
            dismissNow();
        } else {
            ui.post(new Runnable() {
                @Override public void run() { dismissNow(); }
            });
        }
    }

    /** Build and attach a centered Miku-themed SaveData manager card directly onto DisplayActivity. */
    private static void showManager(String request) {
        if (activity == null || activity.isFinishing()) return;
        dismissNow(); // Synchronous! Never queue an async dismiss that would kill the new view.

        String[] p = request.split("\\s+");
        long seq = -1;
        int mode = 1, disp = 1;
        try { if (p.length > 0) seq = Long.parseLong(p[0]); } catch (Exception ignore) {}
        try { if (p.length > 1) mode = Integer.parseInt(p[1]); } catch (Exception ignore) {}
        try { if (p.length > 2) disp = Integer.parseInt(p[2]); } catch (Exception ignore) {}
        String slots = p.length > 3 ? p[3] : "";
        if (seq < 0 || seq == lastSeq) { Log.w(TAG, "stale/duplicate request seq=" + seq); return; }
        lastSeq = seq;

        final long fseq = seq;
        final ArrayList<String> existing = new ArrayList<String>();
        if (slots.length() > 0) {
            for (String s : slots.split(";")) {
                if (s.length() > 0) existing.add(s);
            }
        }

        String action = disp == 2 ? "读取存档" : (disp == 3 ? "删除存档" : "保存存档");
        String title = "Project DIVA · " + action;
        String subtitle = disp == 2
                ? "请选择要读取的存档槽位"
                : (disp == 3 ? "请选择要删除的存档槽位" : "选择已有存档覆盖，或新建一个存档槽位");

        // Fullscreen dimmed backdrop that absorbs touches so VirtualPad underneath isn't pressed.
        FrameLayout backdrop = new FrameLayout(activity);
        backdrop.setBackgroundColor(0xCC070D14);
        backdrop.setClickable(true);
        backdrop.setFocusable(true);

        // Centered card container.
        LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackgroundColor(0xFF131D29);
        card.setPadding(dp(22), dp(18), dp(22), dp(18));

        // Top Miku-teal accent bar.
        View accent = new View(activity);
        accent.setBackgroundColor(0xFF39C5BB);
        LinearLayout.LayoutParams ap = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, dp(4));
        ap.bottomMargin = dp(14);
        card.addView(accent, ap);

        TextView head = new TextView(activity);
        head.setText(title);
        head.setTextColor(Color.WHITE);
        head.setTextSize(20);
        head.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        head.setGravity(Gravity.CENTER);
        head.setPadding(0, 0, 0, dp(6));
        card.addView(head);

        TextView hint = new TextView(activity);
        hint.setText(subtitle);
        hint.setTextColor(0xFF9FB6C8);
        hint.setTextSize(13);
        hint.setGravity(Gravity.CENTER);
        hint.setPadding(0, 0, 0, dp(14));
        card.addView(hint);

        // Scrollable slot list.
        ScrollView scroll = new ScrollView(activity);
        LinearLayout list = new LinearLayout(activity);
        list.setOrientation(LinearLayout.VERTICAL);

        if (disp == 1) {
            addSlotButton(list, "＋ 新建存档（自动分配槽位）", fseq, "NEW", true);
        }
        for (String s : existing) {
            addSlotButton(list, "存档槽位 · " + s, fseq, s, false);
        }
        if (existing.isEmpty()) {
            TextView empty = new TextView(activity);
            empty.setText("（当前目录下还没有已有存档）");
            empty.setTextColor(0xFF758B9E);
            empty.setTextSize(13);
            empty.setGravity(Gravity.CENTER);
            empty.setPadding(0, dp(18), 0, dp(18));
            list.addView(empty);
        }

        scroll.addView(list, new FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        LinearLayout.LayoutParams sp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f);
        card.addView(scroll, sp);

        // Cancel button.
        Button cancel = new Button(activity);
        cancel.setText("取消");
        cancel.setTextColor(Color.WHITE);
        cancel.setTextSize(15);
        cancel.setBackgroundColor(0xFF7A2E38);
        cancel.setAllCaps(false);
        cancel.setPadding(dp(12), dp(12), dp(12), dp(12));
        cancel.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                writeResponse(fseq, "CANCEL");
                Toast.makeText(activity, "已取消存档操作", Toast.LENGTH_SHORT).show();
                dismissNow();
            }
        });
        LinearLayout.LayoutParams bp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        bp.topMargin = dp(12);
        card.addView(cancel, bp);

        // Constrain card width nicely on landscape phones (~460dp wide, max height with margins).
        FrameLayout.LayoutParams cardLp = new FrameLayout.LayoutParams(
                dp(460), ViewGroup.LayoutParams.MATCH_PARENT);
        cardLp.gravity = Gravity.CENTER;
        cardLp.topMargin = dp(20);
        cardLp.bottomMargin = dp(20);
        backdrop.addView(card, cardLp);

        View content = activity.findViewById(android.R.id.content);
        if (content instanceof ViewGroup) {
            ((ViewGroup) content).addView(backdrop, new ViewGroup.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
            backdrop.bringToFront();
            overlayView = backdrop;
            Log.i(TAG, "overlay shown seq=" + fseq + " mode=" + mode + " disp=" + disp + " slots=" + existing.size());
        } else {
            Log.w(TAG, "android.R.id.content is not a ViewGroup: " + content);
        }
    }

    private static void addSlotButton(LinearLayout list, String label, final long seq,
                                      final String value, boolean isNew) {
        Button b = new Button(activity);
        b.setText(label);
        b.setTextColor(Color.WHITE);
        b.setTextSize(16);
        b.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        b.setBackgroundColor(isNew ? 0xFF1F7A72 : 0xFF24435C);
        b.setAllCaps(false);
        b.setPadding(dp(14), dp(14), dp(14), dp(14));
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.bottomMargin = dp(10);
        b.setLayoutParams(lp);
        b.setOnClickListener(new View.OnClickListener() {
            @Override public void onClick(View v) {
                writeResponse(seq, value);
                Toast.makeText(activity, "已选择: " + labelOf(value), Toast.LENGTH_SHORT).show();
                dismissNow();
            }
        });
        list.addView(b);
    }

    private static String labelOf(String v) { return "NEW".equals(v) ? "新建存档" : v; }
}
