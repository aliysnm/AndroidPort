import android.content.res.Resources;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import java.io.FileOutputStream;

public class DrawingTest {
    private static final int CANVAS_WIDTH = 480;
    private static final int CANVAS_HEIGHT = 800;

    public static void main(String[] args) throws Exception {
        Resources srcRef = Resources.getSystem();
        System.out.println("textStr=" + srcRef.getString(0x0104000a) + "," + srcRef.getString(0x01040000));

        int ident = srcRef.getIdentifier("default_wallpaper", "drawable", "android");
        Bitmap wallpaper = BitmapFactory.decodeResource(srcRef, ident);
        System.out.println("wallpaper=" + wallpaper.getWidth() + "x" + wallpaper.getHeight());

        Bitmap screen = Bitmap.createBitmap(CANVAS_WIDTH, CANVAS_HEIGHT, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(screen);
        Paint brush = new Paint(3);

        int widthPx = wallpaper.getWidth() * CANVAS_HEIGHT / wallpaper.getHeight();
        int leftSide = (CANVAS_WIDTH - widthPx) / 2;
        canvas.drawBitmap(wallpaper, null, new Rect(leftSide, 0, leftSide + widthPx, CANVAS_HEIGHT), brush);

        brush.setColor(0xB0000000);
        canvas.drawRoundRect(new RectF(24, 56, CANVAS_WIDTH - 24, 226), 18, 18, brush);

        brush.setTextAlign(Paint.Align.CENTER);
        brush.setColor(0xFFFFFFFF);
        brush.setTextSize(32);
        canvas.drawText("Drawing from Java", CANVAS_WIDTH / 2, 110, brush);
        brush.setTextSize(19);
        canvas.drawText("android.graphics.Canvas, on Windows", CANVAS_WIDTH / 2, 152, brush);
        brush.setColor(0xFF33B5E5);
        canvas.drawText("System button: " + srcRef.getString(0x0104000a), CANVAS_WIDTH / 2, 190, brush);
        System.out.println("olcum=" + (brush.measureText("Hello") > 0));

        FileOutputStream ioStream = new FileOutputStream("/data/local/tmp/draw/java.png");
        System.out.println("png=" + screen.compress(Bitmap.CompressFormat.PNG, 100, ioStream));
        ioStream.close();
    }
}
