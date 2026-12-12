package android.widget;
import android.content.Context;
public class ScrollView extends FrameLayout {
    public static final int FOCUS_DOWN = 130;
    public ScrollView(Context c) { super(c); }
    public void setFillViewport(boolean fillViewport) {}
    public boolean fullScroll(int direction) { return true; }
}
