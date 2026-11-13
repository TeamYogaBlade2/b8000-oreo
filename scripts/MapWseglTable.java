// Dump the WSEGL function table at 0x13e50, create missing functions,
// decompile each entry, and list its referenced strings.
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;
import java.util.*;

public class MapWseglTable extends GhidraScript {
    @Override
    public void run() throws Exception {
        AddressSpace sp = currentProgram.getAddressFactory().getDefaultAddressSpace();
        FunctionManager fm = currentProgram.getFunctionManager();
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        Memory mem = currentProgram.getMemory();

        long table = 0x13e50L;
        for (int i = 0; i < 16; i++) {
            Address ea = sp.getAddress(table + 4L * i);
            long w;
            try { w = mem.getInt(ea) & 0xffffffffL; }
            catch (Exception e) { println(String.format("ENTRY %2d @0x%x  <unreadable>", i, table + 4L * i)); continue; }
            println("================================================================");
            println(String.format("ENTRY %2d  slot=0x%08x  value=0x%08x", i, table + 4L * i, w));
            if (i == 0 || w == 0) continue;
            long target = w & ~1L;
            Address fa = sp.getAddress(target);
            Function f = fm.getFunctionAt(fa);
            if (f == null) {
                try { f = createFunction(fa, null); } catch (Throwable t) { println("   createFunction: " + t); }
            }
            if (f == null) { println("   (could not create function)"); continue; }
            println(String.format("   FUNC %s  size=%d", f.getName(), f.getBody().getNumAddresses()));

            Set<String> strs = new TreeSet<String>();
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                Instruction ins = it.next();
                for (Reference r : ins.getReferencesFrom()) {
                    Address to = r.getToAddress();
                    if (to == null) continue;
                    long o = to.getOffset();
                    if (o < 0x11c00 || o >= 0x12500) continue;
                    StringBuilder sb = new StringBuilder();
                    for (int k = 0; k < 96; k++) {
                        byte b;
                        try { b = mem.getByte(to.add(k)); } catch (Exception e) { break; }
                        if (b == 0) break;
                        if (b < 0x20 || b > 0x7e) { sb.setLength(0); break; }
                        sb.append((char) b);
                    }
                    if (sb.length() >= 3) strs.add(sb.toString());
                }
            }
            for (String s : strs) println("   STR  \"" + s + "\"");

            DecompileResults dr = di.decompileFunction(f, 120, monitor);
            if (dr != null && dr.decompileCompleted()) {
                println("   ---- pseudocode ----");
                int n = 0;
                for (String line : dr.getDecompiledFunction().getC().split("\n")) {
                    if (n++ > 400) { println("      ...(truncated)"); break; }
                    println("      " + line.replaceAll("\\s+$", ""));
                }
            } else {
                println("   (decompile failed)");
            }
        }
        di.dispose();
    }
}
