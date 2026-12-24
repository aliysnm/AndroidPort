import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;

public class GcTest {
    public static void main(String[] args) {
        HashMap<Integer, String> retained = new HashMap<Integer, String>();
        for (int i = 0; i < 2000; i++) {
            retained.put(i, "value " + i);
        }
        for (int kind = 0; kind < 40; kind++) {
            List<byte[]> parcalar = new ArrayList<byte[]>();
            for (int i = 0; i < 24; i++) {
                parcalar.add(new byte[256 * 1024]);
            }
            for (int i = 0; i < 20000; i++) {
                new StringBuilder("tmpItem").append(i).toString();
            }
            if (kind % 8 == 0) {
                System.gc();
            }
        }
        for (int i = 0; i < 2000; i++) {
            if (!("value " + i).equals(retained.get(i))) {
                throw new IllegalStateException("corrupt " + i);
            }
        }
        System.out.println("gc complete");
    }
}
