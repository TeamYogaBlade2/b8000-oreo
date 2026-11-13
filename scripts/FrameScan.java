// Report every function whose stack frame is exactly N bytes (default 40) and
// whose prologue pushes exactly M registers (default 2). A stack overflow that
// faults at sp-8 must come from a prologue like push {r4,lr} + sub sp,#32.
// usage: -postScript FrameScan.java [frameBytes] [pushCount]
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import java.util.*;
import java.util.regex.*;

public class FrameScan extends GhidraScript {
    static final Pattern RANGE = Pattern.compile("r(\\d+)-r(\\d+)");

    static int pushCount(String ops) {
        int i = ops.indexOf('{'), j = ops.indexOf('}', i + 1);
        if (i < 0 || j < 0) return -1;
        String inner = ops.substring(i + 1, j);
        if (inner.trim().isEmpty()) return 0;
        int n = 0;
        for (String p : inner.split(",")) {
            p = p.trim();
            Matcher m = RANGE.matcher(p);
            if (m.matches()) n += Integer.parseInt(m.group(2)) - Integer.parseInt(m.group(1)) + 1;
            else n++;
        }
        return n;
    }

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        int wantFrame = args.length > 0 ? Integer.decode(args[0]) : 40;
        int wantPush = args.length > 1 ? Integer.decode(args[1]) : 2;

        FunctionManager fm = currentProgram.getFunctionManager();
        Listing lst = currentProgram.getListing();
        int hits = 0, funcs = 0;
        for (Function f : fm.getFunctions(true)) {
            funcs++;
            Instruction ins = lst.getInstructionAt(f.getEntryPoint());
            int push = -1, sub = 0, seen = 0;
            boolean isPush = false;
            while (ins != null && seen < 10 && f.getBody().contains(ins.getAddress())) {
                String mn = ins.getMnemonicString().toLowerCase();
                String tx = ins.toString().toLowerCase();
                if (mn.startsWith("stmdb") && tx.contains("sp!")) { push = pushCount(tx); isPush = true; }
                else if (mn.equals("push")) { push = pushCount(tx); isPush = true; }
                else if (mn.equals("sub") && tx.startsWith("sub sp") && seen <= 3) {
                    int k = tx.indexOf("#");
                    if (k > 0) {
                        String v = tx.substring(k + 1).replaceAll("[^0-9a-fx]", "");
                        sub = Integer.decode(v);
                    }
                }
                seen++;
                ins = ins.getNext();
            }
            if (push < 0) continue;
            int frame = push * 4 + sub;
            if (frame == wantFrame && (wantPush < 0 || push == wantPush)) {
                hits++;
                StringBuilder cb = new StringBuilder();
                int c = 0;
                for (Function c2 : f.getCallingFunctions(monitor)) { cb.append(c2.getName()).append(" "); if (++c > 6) break; }
                boolean self = f.getCalledFunctions(monitor).contains(f);
                println(String.format("HIT 0x%05x %-24s frame=%d push=%d%s callers[%s]",
                        f.getEntryPoint().getOffset(), f.getName(), frame, push, self ? " SELF-RECURSIVE" : "", cb));
            }
        }
        println("scanned=" + funcs + " hits=" + hits);
    }
}
