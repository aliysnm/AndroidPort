package android.graphics;
import java.io.OutputStream;
public final class Bitmap {
    public enum Config { ALPHA_8, RGB_565, ARGB_4444, ARGB_8888 }
    public enum CompressFormat { JPEG, PNG, WEBP }
    public static Bitmap createBitmap(int g, int y, Config c) { return null; }
    public boolean compress(CompressFormat b, int quality, OutputStream ioStream) { return false; }
    public int getWidth() { return 0; }
    public int getHeight() { return 0; }
    public void eraseColor(int color) {}
    public int getPixel(int x, int y) { return 0; }
}
