package android.hardware;

public class Camera {
    public interface PreviewCallback { void onPreviewFrame(byte[] data, Camera camera); }
    public interface ShutterCallback { void onShutter(); }
    public interface PictureCallback { void onPictureTaken(byte[] data, Camera camera); }
    public static int getNumberOfCameras() { throw new RuntimeException(); }
    public static Camera open(int id) { throw new RuntimeException(); }
    public void addCallbackBuffer(byte[] buffer) { throw new RuntimeException(); }
    public void setPreviewCallbackWithBuffer(PreviewCallback callback) { throw new RuntimeException(); }
    public void setPreviewCallback(PreviewCallback callback) { throw new RuntimeException(); }
    public void startPreview() { throw new RuntimeException(); }
    public void takePicture(ShutterCallback shutter, PictureCallback raw, PictureCallback jpeg) { throw new RuntimeException(); }
    public void release() { throw new RuntimeException(); }
}
