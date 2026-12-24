package android.view;

public class View {
    public interface OnClickListener {
        void onClick(View v);
    }

    public View(android.content.Context ctx) { throw new RuntimeException(); }
    public void setOnClickListener(OnClickListener d) { throw new RuntimeException(); }
    public void setBackgroundColor(int color) { throw new RuntimeException(); }
}
