import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;

public class Benchmark {
    private int field;

    private int step(int value) {
        return value * 31 + field;
    }

    private static long arithmetic() {
        int sum = 0;
        for (int i = 0; i < 3000000; i++) {
            sum += (i * 7) ^ (sum >>> 3);
        }
        return sum;
    }

    private static long calls() {
        Benchmark b = new Benchmark();
        int value = 1;
        for (int i = 0; i < 1000000; i++) {
            b.field = i;
            value = b.step(value);
        }
        return value;
    }

    private static long memory() {
        int[] data = new int[1 << 16];
        long sum = 0;
        for (int round = 0; round < 20; round++) {
            for (int i = 0; i < data.length; i++) {
                data[i] += i + round;
                sum += data[i];
            }
        }
        return sum;
    }

    private static long allocations() {
        long length = 0;
        for (int i = 0; i < 100000; i++) {
            StringBuilder text = new StringBuilder("item ");
            text.append(i);
            length += text.toString().length();
        }
        return length;
    }

    private static void report(String name, long start, long result) {
        System.out.println(name + " ms=" + (System.nanoTime() - start) / 1000000 + " (" + result + ")");
    }

    public static void main(String[] args) {
        long t = System.nanoTime();
        report("arithmetic", t, arithmetic());
        t = System.nanoTime();
        report("calls", t, calls());
        t = System.nanoTime();
        report("memory", t, memory());
        t = System.nanoTime();
        report("allocations", t, allocations());

        t = System.nanoTime();
        for (int i = 0; i < 50; i++) {
            try {
                Thread.sleep(1);
            } catch (InterruptedException e) {
                throw new RuntimeException(e);
            }
        }
        report("sleep1x50", t, 0);

        if (args.length > 0) {
            Bitmap screen = Bitmap.createBitmap(1280, 800, Bitmap.Config.ARGB_8888);
            Bitmap layer = Bitmap.createBitmap(640, 400, Bitmap.Config.ARGB_8888);
            layer.eraseColor(0x80336699);
            Canvas canvas = new Canvas(screen);
            Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
            t = System.nanoTime();
            for (int i = 0; i < 40; i++) {
                canvas.drawColor(0xff101010);
                canvas.drawBitmap(layer, null, new Rect(0, 0, 1280, 800), paint);
                canvas.drawBitmap(layer, i, i, paint);
                paint.setColor(0x80ffffff);
                canvas.drawRect(100, 100, 900, 600, paint);
                paint.setColor(0xffffffff);
                paint.setTextSize(24);
                for (int line = 0; line < 20; line++) {
                    canvas.drawText("The quick brown fox jumps over the lazy dog 0123456789", 40, 40 + line * 36, paint);
                }
            }
            report("draw40frames", t, screen.getPixel(200, 200));
        }
    }
}
