package android.os;

public final class Looper {
    public static void prepare() { throw new RuntimeException(); }
    public static void loop() { throw new RuntimeException(); }
    public static Looper myLooper() { throw new RuntimeException(); }
    public void quit() { throw new RuntimeException(); }
}
