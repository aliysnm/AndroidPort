import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.Arrays;

public class Bridge {
    private static Class<?> clsRef(String itemName) throws Exception {
        return Class.forName(itemName);
    }

    public static void main(String[] args) throws Exception {
        Class<?> properties = clsRef("android.os.SystemProperties");
        System.out.println("version=" + properties.getMethod("get", String.class).invoke(null, "ro.build.version.release"));

        clsRef("android.util.Log").getMethod("i", String.class, String.class).invoke(null, "Bridge", "logs working");

        Class<?> manager = clsRef("android.os.ServiceManager");
        String[] names = (String[]) manager.getMethod("listServices").invoke(null);
        System.out.println("services_list=" + Arrays.toString(names));

        Object svc = manager.getMethod("getService", String.class).invoke(null, "compat.test");
        Class<?> pkg = clsRef("android.os.Parcel");
        Object req = pkg.getMethod("obtain").invoke(null);
        Object response = pkg.getMethod("obtain").invoke(null);
        pkg.getMethod("writeInt", int.class).invoke(req, 19);
        pkg.getMethod("writeInt", int.class).invoke(req, 23);
        clsRef("android.os.IBinder").getMethod("transact", int.class, pkg, pkg, int.class)
                .invoke(svc, 1, req, response, 0);
        System.out.println("total=" + pkg.getMethod("readInt").invoke(response));

        final Class<?> loop = clsRef("android.os.Looper");
        loop.getMethod("prepare").invoke(null);
        final Object myLooper = loop.getMethod("myLooper").invoke(null);
        Class<?> handlerClass = clsRef("android.os.Handler");
        Object handlerObj = handlerClass.getConstructor().newInstance();
        final Method quitMethod = loop.getMethod("quit");
        final Class<?> clock = clsRef("android.os.SystemClock");
        final long head = (Long) clock.getMethod("uptimeMillis").invoke(null);
        handlerClass.getMethod("postDelayed", Runnable.class, long.class).invoke(handlerObj, new Runnable() {
            public void run() {
                try {
                    long elapsed = (Long) clock.getMethod("uptimeMillis").invoke(null) - head;
                    System.out.println("delayed message arrived: " + (elapsed >= 200 && elapsed < 2000 ? "zamaninda" : elapsed + " ms"));
                    quitMethod.invoke(myLooper);
                } catch (IllegalAccessException err) {
                    throw new RuntimeException(err);
                } catch (InvocationTargetException err) {
                    throw new RuntimeException(err);
                } catch (NoSuchMethodException err) {
                    throw new RuntimeException(err);
                }
            }
        }, 200L);
        loop.getMethod("loop").invoke(null);
        System.out.println("loop finished");
    }
}
