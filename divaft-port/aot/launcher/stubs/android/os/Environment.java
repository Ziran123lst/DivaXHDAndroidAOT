package android.os;
import java.io.File;
public class Environment {
    public static final String DIRECTORY_DOWNLOADS = "Download";
    public static final String DIRECTORY_PICTURES = "Pictures";
    public static File getExternalStoragePublicDirectory(String type) { return null; }
    public static File getExternalStorageDirectory() { return null; }
    public static boolean isExternalStorageManager() { return true; }
}
