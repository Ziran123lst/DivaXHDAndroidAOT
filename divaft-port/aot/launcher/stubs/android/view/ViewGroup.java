package android.view;
import android.content.Context;
public class ViewGroup extends View {
    public static class LayoutParams {
        public static final int MATCH_PARENT = -1;
        public static final int WRAP_CONTENT = -2;
        public int width, height;
        public LayoutParams(int w, int h) { width = w; height = h; }
    }
    public static class MarginLayoutParams extends LayoutParams {
        public int leftMargin, topMargin, rightMargin, bottomMargin;
        public MarginLayoutParams(int w, int h) { super(w, h); }
    }
    public ViewGroup(Context c) { super(c); }
    public void addView(View v) {}
    public void addView(View v, int index) {}
    public void addView(View v, LayoutParams lp) {}
    public int getChildCount() { return 0; }
    public View getChildAt(int index) { return null; }
}
