import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

public class Hello {
    public static void main(String[] args) {
        List<Integer> nums = new ArrayList<Integer>();
        for (int i = 1; i <= 100; i++) {
            nums.add(i);
        }
        int total = 0;
        for (int itemCount : nums) {
            total += itemCount;
        }
        System.out.println("Hello Dalvik");
        System.out.println("total=" + total);
        System.out.println("root=" + Math.sqrt(2.0));
        System.out.println("grown=" + "android".toUpperCase(Locale.US));
        System.out.println("vm=" + System.getProperty("java.vm.name") + " " + System.getProperty("java.vm.version"));
    }
}
