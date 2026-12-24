import android.hardware.Camera;
import android.os.Looper;

public class CameraTest {
    static int continuous;
    static int buffered;

    public static void main(String[] args) {
        Looper.prepare();
        System.out.println("cameras=" + Camera.getNumberOfCameras());
        final Camera camera = Camera.open(0);
        camera.setPreviewCallback(new Camera.PreviewCallback() {
            public void onPreviewFrame(byte[] data, Camera source) {
                if (++continuous == 10) {
                    System.out.println("continuous=10 bytes=" + data.length);
                    withBuffers(camera);
                }
            }
        });
        camera.startPreview();
        Looper.loop();
        camera.release();
        System.out.println("released");
        System.exit(0);
    }

    static void withBuffers(final Camera camera) {
        camera.setPreviewCallbackWithBuffer(new Camera.PreviewCallback() {
            public void onPreviewFrame(byte[] data, Camera source) {
                camera.addCallbackBuffer(data);
                if (++buffered == 10) {
                    System.out.println("buffered=10");
                    camera.setPreviewCallbackWithBuffer(null);
                    picture(camera);
                }
            }
        });
        camera.addCallbackBuffer(new byte[640 * 480 * 3 / 2]);
    }

    static void picture(Camera camera) {
        camera.takePicture(null, null, new Camera.PictureCallback() {
            public void onPictureTaken(byte[] data, Camera source) {
                System.out.println("jpeg=" + (data.length > 1000 && (data[0] & 0xff) == 0xff && (data[1] & 0xff) == 0xd8));
                Looper.myLooper().quit();
            }
        });
    }
}
