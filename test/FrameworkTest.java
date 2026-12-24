public class FrameworkTest {
    public static void main(String[] args) throws Exception {
        ClassLoader loaderClass = FrameworkTest.class.getClassLoader();
        String[] names = { "android.os.Looper", "android.app.Activity", "android.view.View", "com.android.server.SystemServer" };
        for (String itemName : names) {
            try {
                Class<?> clsRef = Class.forName(itemName, false, loaderClass);
                System.out.println(itemName + " methods=" + clsRef.getDeclaredMethods().length);
            } catch (ClassNotFoundException err) {
                System.out.println(itemName + " missing");
            }
        }
    }
}
