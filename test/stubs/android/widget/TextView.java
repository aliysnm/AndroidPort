package android.widget;

public class TextView extends android.view.View {
    public TextView(android.content.Context ctx) { super(ctx); }
    public final void setText(CharSequence textStr) { throw new RuntimeException(); }
    public void setTextSize(float span) { throw new RuntimeException(); }
    public void setGravity(int gravity) { throw new RuntimeException(); }
    public void setTextColor(int color) { throw new RuntimeException(); }
}
