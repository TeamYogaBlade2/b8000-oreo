// Decompile each caller-supplied function address.
// usage: -postScript Decomp.java 0x16124 0x127e8
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;
import java.util.*;

public class Decomp extends GhidraScript {
    @Override
    public void run() throws Exception {
        AddressSpace sp = currentProgram.getAddressFactory().getDefaultAddressSpace();
        FunctionManager fm = currentProgram.getFunctionManager();
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        Memory mem = currentProgram.getMemory();

        for (String a : getScriptArgs()) {
            long v = Long.decode(a);
            Address ep = sp.getAddress(v);
            Function f = fm.getFunctionAt(ep);
            if (f == null) f = fm.getFunctionContaining(ep);
            if (f == null) { println("no function at 0x" + Long.toHexString(v)); continue; }
            println("================================================================");
            println(String.format("FUNC %s  0x%x  size=%d", f.getName(), f.getEntryPoint().getOffset(), f.getBody().getNumAddresses()));
            Set<String> strs = new TreeSet<String>();
            InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
            while (it.hasNext()) {
                Instruction ins = it.next();
                for (Reference r : ins.getReferencesFrom()) {
                    Address to = r.getToAddress();
                    if (to == null) continue;
                    StringBuilder sb = new StringBuilder();
                    for (int k = 0; k < 96; k++) {
                        byte b;
                        try { b = mem.getByte(to.add(k)); } catch (Exception e) { break; }
                        if (b == 0) break;
                        if (b < 0x20 || b > 0x7e) { sb.setLength(0); break; }
                        sb.append((char) b);
                    }
                    if (sb.length() >= 6) strs.add(sb.toString());
                }
            }
            for (String s : strs) println("   STR  \"" + s + "\"");
            println("   CALLEES: " + f.getCalledFunctions(monitor));
            StringBuilder cbs = new StringBuilder();
            for (Function c : f.getCallingFunctions(monitor)) cbs.append(c.getName()).append(" ");
            println("   CALLERS: " + cbs);
            DecompileResults dr = di.decompileFunction(f, 180, monitor);
            if (dr != null && dr.decompileCompleted()) {
                println("   ---- pseudocode ----");
                int n = 0;
                for (String line : dr.getDecompiledFunction().getC().split("\n")) {
                    if (n++ > 400) { println("      ...(truncated)"); break; }
                    println("      " + line.replaceAll("\\s+$", ""));
                }
            } else println("   (decompile failed)");
        }
        di.dispose();
    }
}
