package android.view;
import android.content.Context;
import android.graphics.drawable.Drawable;
public class View {
    public interface OnClickListener { void onClick(View v); }
    public interface OnLongClickListener { boolean onLongClick(View v); }
    public View(Context c) {}
    public void setBackgroundColor(int color) {}
    public void setBackground(Drawable background) {}
    public void setPadding(int l, int t, int r, int b) {}
    public void setOnClickListener(OnClickListener l) {}
    public void setOnLongClickListener(OnLongClickListener l) {}
    public void setLayoutParams(ViewGroup.LayoutParams p) {}
    public ViewGroup.LayoutParams getLayoutParams() { return null; }
    public boolean post(Runnable r) { return true; }
}
