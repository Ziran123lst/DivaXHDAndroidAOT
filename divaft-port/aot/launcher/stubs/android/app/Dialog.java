package android.app;
import android.content.Context;
import android.content.DialogInterface;
import android.view.View;
public class Dialog {
    public Dialog(Context ctx, int themeResId) {}
    public void setContentView(View view) {}
    public void setCancelable(boolean flag) {}
    public void setOnDismissListener(DialogInterface.OnDismissListener l) {}
    public void show() {}
    public boolean isShowing() { return false; }
    public void dismiss() {}
}
