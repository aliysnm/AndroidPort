package android.text.format;

public class Time {
    public int second;
    public int minute;
    public int hour;
    public int monthDay;
    public int month;
    public int year;
    public int weekDay;
    public int yearDay;
    public int isDst;
    public long gmtoff;
    public String timezone;

    public Time() {
    }

    public Time(String timezone) {
    }

    public native void set(long millis);
    public native long toMillis(boolean ignoreDst);
    public native long normalize(boolean ignoreDst);
    public native void setToNow();
    public native void set(int second, int minute, int hour);
    public native String format(String format);
}
