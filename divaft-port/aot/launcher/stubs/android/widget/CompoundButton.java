package android.widget;
import android.content.Context;
public class CompoundButton extends Button {
    public interface OnCheckedChangeListener {
        void onCheckedChanged(CompoundButton buttonView, boolean isChecked);
    }
    public CompoundButton(Context c) { super(c); }
    public void setChecked(boolean checked) {}
    public boolean isChecked() { return false; }
    public void setOnCheckedChangeListener(OnCheckedChangeListener l) {}
}
