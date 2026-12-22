// A heap for tools/mobile/hprof_paths.py's test (tests/mobile/hprof/test_hprof_paths.py): three
// instances of LeakFixture$Activity, one held through a static list and a holder object, one only
// through a WeakReference, one by a local variable of main. Dumps its own heap (HotSpot's
// HotSpotDiagnosticMXBean, live=false so the weakly held one stays in the dump) to args[0].
import com.sun.management.HotSpotDiagnosticMXBean;

import java.lang.management.ManagementFactory;
import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.List;

public class LeakFixture {
    static class Activity {
        final String tag;

        Activity(String tag) {
            this.tag = tag;
        }
    }

    static class Holder {
        Object held;
    }

    static final List<Object> STATIC_LIST = new ArrayList<>();
    static WeakReference<Activity> weak;

    public static void main(String[] args) throws Exception {
        Holder holder = new Holder();
        holder.held = new Activity("static");
        STATIC_LIST.add(holder);
        holder = null;
        weak = new WeakReference<>(new Activity("weak"));
        Activity onStack = new Activity("stack");
        HotSpotDiagnosticMXBean bean = ManagementFactory.getPlatformMXBean(HotSpotDiagnosticMXBean.class);
        bean.dumpHeap(args[0], false);
        System.out.println("dumped " + onStack.tag);
    }
}
