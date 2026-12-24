package android.media;

public class MediaPlayer {
    public interface OnCompletionListener {
        void onCompletion(MediaPlayer mp);
    }

    public void setDataSource(String file_path) throws java.io.IOException { throw new RuntimeException(); }
    public void prepare() throws java.io.IOException { throw new RuntimeException(); }
    public void start() { throw new RuntimeException(); }
    public void stop() { throw new RuntimeException(); }
    public void release() { throw new RuntimeException(); }
    public int getDuration() { throw new RuntimeException(); }
    public int getCurrentPosition() { throw new RuntimeException(); }
    public boolean isPlaying() { throw new RuntimeException(); }
    public void setVolume(float leftSide, float rightSide) { throw new RuntimeException(); }
    public void setOnCompletionListener(OnCompletionListener d) { throw new RuntimeException(); }
}
