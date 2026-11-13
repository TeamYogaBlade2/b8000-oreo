// Report every strongly-connected component of the direct call graph with
// more than one member, plus direct self-recursion. Those are the only places
// an unbounded stack recursion can come from.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import java.util.*;

public class FindRecursion extends GhidraScript {
    Map<Long, List<Long>> g = new HashMap<Long, List<Long>>();
    Map<Long, String> names = new HashMap<Long, String>();
    Map<Long, Integer> idx = new HashMap<Long, Integer>();
    Map<Long, Integer> low = new HashMap<Long, Integer>();
    Map<Long, Boolean> onstack = new HashMap<Long, Boolean>();
    Deque<Long> stack = new ArrayDeque<Long>();
    int counter = 0;
    List<List<Long>> sccs = new ArrayList<List<Long>>();

    @Override
    public void run() throws Exception {
        FunctionManager fm = currentProgram.getFunctionManager();
        int n = 0;
        for (Function f : fm.getFunctions(true)) {
            long a = f.getEntryPoint().getOffset();
            names.put(a, f.getName());
            List<Long> outs = new ArrayList<Long>();
            for (Function c : f.getCalledFunctions(monitor)) {
                outs.add(c.getEntryPoint().getOffset());
            }
            g.put(a, outs);
            n++;
        }
        println("functions=" + n);

        for (Long v : g.keySet()) if (!idx.containsKey(v)) strongconnect(v);

        int shown = 0;
        for (List<Long> c : sccs) {
            boolean self = c.size() == 1 && g.getOrDefault(c.get(0), Collections.emptyList()).contains(c.get(0));
            if (c.size() > 1 || self) {
                shown++;
                println("---- SCC " + shown + " size=" + c.size() + (self ? " (direct self-recursion)" : ""));
                for (Long a : c) println(String.format("     0x%05x  %s", a, names.get(a)));
            }
        }
        println("total SCCs with recursion: " + shown);
    }

    void strongconnect(Long v) {
        idx.put(v, counter); low.put(v, counter); counter++;
        stack.push(v); onstack.put(v, true);
        for (Long w : g.getOrDefault(v, Collections.emptyList())) {
            if (!g.containsKey(w)) continue;
            if (!idx.containsKey(w)) {
                strongconnect(w);
                low.put(v, Math.min(low.get(v), low.get(w)));
            } else if (Boolean.TRUE.equals(onstack.get(w))) {
                low.put(v, Math.min(low.get(v), idx.get(w)));
            }
        }
        if (low.get(v).equals(idx.get(v))) {
            List<Long> comp = new ArrayList<Long>();
            Long w;
            do { w = stack.pop(); onstack.put(w, false); comp.add(w); } while (!w.equals(v));
            sccs.add(comp);
        }
    }
}
