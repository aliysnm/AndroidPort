package android.view;

public abstract class ViewGroup extends View {
    public ViewGroup(android.content.Context ctx) { super(ctx); }
    public void addView(View child) { throw new RuntimeException(); }

    public static class LayoutParams {
        public LayoutParams(int breadth, int span) { throw new RuntimeException(); }
    }

    public void addView(View child, LayoutParams layoutParams) { throw new RuntimeException(); }
}
