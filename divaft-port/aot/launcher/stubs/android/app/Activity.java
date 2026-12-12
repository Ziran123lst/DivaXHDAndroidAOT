package android.app;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.view.View;
import android.view.Window;
public class Activity extends Context {
    public static final int RESULT_OK = -1;
    protected void onCreate(Bundle savedInstanceState) {}
    protected void onResume() {}
    protected void onActivityResult(int req, int res, Intent data) {}
    public void setContentView(View v) {}
    public View findViewById(int id) { return null; }
    public Window getWindow() { return null; }
    public boolean requestWindowFeature(int featureId) { return true; }
    public void runOnUiThread(Runnable r) {}
    public SharedPreferences getPreferences(int mode) { return null; }
    public void requestPermissions(String[] perms, int reqCode) {}
    public void startActivityForResult(Intent i, int reqCode) {}
}
