package android.widget;
import android.content.Context;
import android.graphics.Typeface;
import android.text.TextUtils;
import android.view.View;
public class TextView extends View {
    public TextView(Context c) { super(c); }
    public void setText(CharSequence text) {}
    public CharSequence getText() { return ""; }
    public int length() { return 0; }
    public void append(CharSequence text) {}
    public void setTextColor(int color) {}
    public void setTextSize(float size) {}
    public void setTextSize(int unit, float size) {}
    public void setTypeface(Typeface tf) {}
    public void setSingleLine(boolean singleLine) {}
    public void setEllipsize(TextUtils.TruncateAt where) {}
    public void setTextIsSelectable(boolean selectable) {}
    public void setAllCaps(boolean allCaps) {}
}
