package android.content;
import android.content.pm.ApplicationInfo;
import android.content.res.AssetManager;
import android.content.res.Resources;
import java.io.File;
public class Context {
    public static final int MODE_PRIVATE = 0;
    public Resources getResources() { return null; }
    public File getFilesDir() { return null; }
    public AssetManager getAssets() { return null; }
    public ApplicationInfo getApplicationInfo() { return null; }
    public ContentResolver getContentResolver() { return null; }
    public String getPackageName() { return null; }
    public SharedPreferences getSharedPreferences(String name, int mode) { return null; }
    public void startActivity(Intent i) {}
}
