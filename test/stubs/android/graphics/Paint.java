package android.graphics;
public class Paint {
    public enum Align { LEFT, CENTER, RIGHT }
    public static final int ANTI_ALIAS_FLAG = 1;
    public static final int FILTER_BITMAP_FLAG = 2;
    public Paint(int flagSet) {}
    public void setTextSize(float allocSize) {}
    public void setColor(int color) {}
    public void setTextAlign(Align align) {}
    public float measureText(String textStr) { return 0; }
}
