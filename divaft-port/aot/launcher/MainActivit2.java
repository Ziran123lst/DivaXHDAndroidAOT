package com.divaft.launcher;

import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Toast;

import java.io.File;
import java.io.FileOutputStream;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;

/**
 * Thin subclass of the original MainActivity that preserves 100% of the original UI,
 * PerfOption resolution/upscaler controls, and launch flow while adding folder pickers
 * for external Shader Cache (shader_cache_dir) and custom Loading Screen Screenshots
 * (screenshot_dir), persisted into diva-paths.ini inside dataDir.
 */
public class MainActivit2 extends MainActivity {
    private static final int REQ_SHADER_DIR = 144;
    private static final int REQ_SHOT_DIR = 145;

    private Button btnShaderDir;
    private Button btnShotDir;
    private String shaderDir;
    private String shotDir;

    @Override
    public SharedPreferences getPreferences(int mode) {
        // Share the exact same preferences file as the original MainActivity so upgrading
        // preserves the user's game folder, data folder, and all PerfOption settings.
        return getSharedPreferences("MainActivity", mode);
    }

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        SharedPreferences prefs = getPreferences(MODE_PRIVATE);
        shaderDir = prefs.getString("shader_cache_dir", null);
        shotDir = prefs.getString("screenshot_dir", null);

        LinearLayout target = findButtonColumn(findViewById(android.R.id.content));
        if (target != null) {
            btnShaderDir = new Button(this);
            btnShaderDir.setAllCaps(false);
            btnShaderDir.setOnClickListener(v -> pickTree(REQ_SHADER_DIR));
            btnShaderDir.setOnLongClickListener(v -> {
                shaderDir = null;
                getPreferences(MODE_PRIVATE).edit().remove("shader_cache_dir").apply();
                syncPathsIni();
                updateLabels();
                Toast.makeText(this, "着色器缓存目录已恢复默认", Toast.LENGTH_SHORT).show();
                return true;
            });

            btnShotDir = new Button(this);
            btnShotDir.setAllCaps(false);
            btnShotDir.setOnClickListener(v -> pickTree(REQ_SHOT_DIR));
            btnShotDir.setOnLongClickListener(v -> {
                shotDir = null;
                getPreferences(MODE_PRIVATE).edit().remove("screenshot_dir").apply();
                syncPathsIni();
                updateLabels();
                Toast.makeText(this, "加载界面截图目录已恢复默认", Toast.LENGTH_SHORT).show();
                return true;
            });

            int insertAt = Math.min(3, target.getChildCount());
            target.addView(btnShaderDir, insertAt);
            target.addView(btnShotDir, insertAt + 1);
            updateLabels();
        }
        syncPathsIni();
    }

    @Override
    protected void onResume() {
        super.onResume();
        syncPathsIni();
    }

    private LinearLayout findButtonColumn(View v) {
        if (v instanceof LinearLayout) {
            LinearLayout ll = (LinearLayout) v;
            if (ll.getChildCount() >= 3) {
                return ll;
            }
        }
        if (v instanceof ViewGroup) {
            ViewGroup vg = (ViewGroup) v;
            for (int i = 0; i < vg.getChildCount(); i++) {
                LinearLayout found = findButtonColumn(vg.getChildAt(i));
                if (found != null) return found;
            }
        }
        return null;
    }

    private void pickTree(int req) {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION
                | Intent.FLAG_GRANT_PERSISTABLE_URI_PERMISSION);
        startActivityForResult(i, req);
    }

    private String treeUriToPath(Uri uri) {
        if (uri == null || !"com.android.externalstorage.documents".equals(uri.getAuthority())) {
            return null;
        }
        String doc = DocumentsContract.getTreeDocumentId(uri);
        if (doc == null || !doc.contains(":")) return null;
        String base = Environment.getExternalStorageDirectory().getPath();
        String rel = doc.substring(doc.indexOf(':') + 1);
        String vol = doc.substring(0, doc.indexOf(':'));
        if (!"primary".equals(vol)) base = "/storage/" + vol;
        return rel.isEmpty() ? base : (base + "/" + rel);
    }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        if (req == REQ_SHADER_DIR || req == REQ_SHOT_DIR) {
            if (res != RESULT_OK || data == null) return;
            Uri uri = data.getData();
            try {
                getContentResolver().takePersistableUriPermission(uri,
                        Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (Exception ignored) {}
            String path = treeUriToPath(uri);
            if (path == null) {
                Toast.makeText(this, "请选择本机存储中的文件夹", Toast.LENGTH_SHORT).show();
                return;
            }
            if (req == REQ_SHADER_DIR) {
                shaderDir = path;
                getPreferences(MODE_PRIVATE).edit().putString("shader_cache_dir", path).apply();
                Toast.makeText(this, "着色器缓存目录: " + path, Toast.LENGTH_SHORT).show();
            } else {
                shotDir = path;
                getPreferences(MODE_PRIVATE).edit().putString("screenshot_dir", path).apply();
                Toast.makeText(this, "加载界面截图目录: " + path, Toast.LENGTH_SHORT).show();
            }
            syncPathsIni();
            updateLabels();
            return;
        }
        super.onActivityResult(req, res, data);
        syncPathsIni();
    }

    private File resolveDataDir() {
        try {
            Field f = MainActivity.class.getDeclaredField("dataDir");
            f.setAccessible(true);
            Object val = f.get(this);
            if (val instanceof File) return (File) val;
        } catch (Throwable ignored) {}
        return new File(Environment.getExternalStoragePublicDirectory(
                Environment.DIRECTORY_DOWNLOADS), "diva-data");
    }

    private void syncPathsIni() {
        try {
            File dir = resolveDataDir();
            if (dir == null) return;
            if (!dir.isDirectory()) dir.mkdirs();
            File ini = new File(dir, "diva-paths.ini");
            StringBuilder sb = new StringBuilder();
            if (shaderDir != null && !shaderDir.isEmpty()) {
                sb.append("shader_cache_dir=").append(shaderDir).append('\n');
            }
            if (shotDir != null && !shotDir.isEmpty()) {
                sb.append("screenshot_dir=").append(shotDir).append('\n');
            }
            try (FileOutputStream fos = new FileOutputStream(ini)) {
                fos.write(sb.toString().getBytes(StandardCharsets.UTF_8));
            }
        } catch (Throwable ignored) {}
    }

    private void updateLabels() {
        if (btnShaderDir != null) {
            btnShaderDir.setText("着色器缓存目录: "
                    + (shaderDir == null ? "默认(数据目录)" : shaderDir)
                    + "  [长按重置]");
        }
        if (btnShotDir != null) {
            btnShotDir.setText("加载界面截图目录: "
                    + (shotDir == null ? "默认(Pictures/DIVA)" : shotDir)
                    + "  [长按重置]");
        }
    }
}
