import android.text.format.Time;

public class TimeTest {
    static void writeOut(String itemName, Time t, long retVal) {
        System.out.println(itemName + " " + t.year + "-" + (t.month + 1) + "-" + t.monthDay + " " + t.hour + ":" + t.minute
                + " wd=" + t.weekDay + " yd=" + t.yearDay + " tz=" + t.timezone + " off=" + t.gmtoff + " r=" + retVal);
    }

    public static void main(String[] args) {
        for (String region : new String[] {"Europe/Istanbul", "UTC", "America/New_York"}) {
            Time t = new Time(region);
            t.set(1798000000000L);
            writeOut("set", t, 0);
            t.monthDay += 40;
            long m = t.normalize(true);
            writeOut("norm", t, m);
            writeOut("millis", t, t.toMillis(false));
        }
        Time t = new Time();
        t.setToNow();
        writeOut("now", t, System.currentTimeMillis());
        t.set(0, 0, 0);
        System.out.println("tz " + java.util.TimeZone.getDefault().getID() + " fmt " + t.format("%Y-%m-%d"));
    }
}
