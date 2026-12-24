package android.media;

public class AudioTrack {
    public AudioTrack(int kind, int sampleRate, int channelCount, int fmt, int span, int opMode) { throw new RuntimeException(); }
    public static int getMinBufferSize(int sampleRate, int channelCount, int fmt) { throw new RuntimeException(); }
    public void play() { throw new RuntimeException(); }
    public int write(short[] payload, int head, int span) { throw new RuntimeException(); }
    public int getPlaybackHeadPosition() { throw new RuntimeException(); }
    public void stop() { throw new RuntimeException(); }
    public void release() { throw new RuntimeException(); }
}
