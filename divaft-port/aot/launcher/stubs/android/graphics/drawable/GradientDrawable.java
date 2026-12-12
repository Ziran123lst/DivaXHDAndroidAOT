package android.graphics.drawable;
public class GradientDrawable extends Drawable {
    public enum Orientation { LEFT_RIGHT, TOP_BOTTOM }
    public GradientDrawable() {}
    public GradientDrawable(Orientation orientation, int[] colors) {}
    public void setColor(int argb) {}
    public void setCornerRadius(float radius) {}
    public void setStroke(int width, int color) {}
}
