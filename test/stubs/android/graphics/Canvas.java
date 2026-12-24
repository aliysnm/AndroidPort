package android.graphics;
public class Canvas {
    public Canvas(Bitmap b) {}
    public void drawColor(int color) {}
    public void drawRect(float left, float top, float right, float bottom, Paint paint) {}
    public void drawBitmap(Bitmap bitmap, float left, float top, Paint paint) {}
    public void drawBitmap(Bitmap b, Rect srcRef, Rect dest, Paint brush) {}
    public void drawRoundRect(RectF field, float rx, float ry, Paint brush) {}
    public void drawText(String textStr, float x, float y, Paint brush) {}
}
