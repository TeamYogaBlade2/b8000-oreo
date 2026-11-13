// For each caller-supplied data address, find code references, resolve the
// containing function, and decompile it.
// usage: -postScript XrefFunc.java 0x21cf0 0x21d54
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;
import java.util.*;

public class XrefFunc extends GhidraScript {
    @Override
    public void run() throws Exception {
        AddressSpace sp = currentProgram.getAddressFactory().getDefaultAddressSpace();
        FunctionManager fm = currentProgram.getFunctionManager();
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        Memory mem = currentProgram.getMemory();

        Set<Address> funcs = new LinkedHashSet<Address>();
        for (String a : getScriptArgs()) {
            long v = Long.decode(a);
            Address target = sp.getAddress(v);
            println("### references to 0x" + Long.toHexString(v));
            for (Reference r : currentProgram.getReferenceManager().getReferencesTo(target)) {
                Address from = r.getFromAddress();
                Function f = fm.getFunctionContaining(from);
                println("    from 0x" + from + " kind=" + r.getReferenceType() + " in " + (f == null ? "<none>" : f.getName()));
                if (f != null) funcs.add(f.getEntryPoint());
            }
        }
        for (Address ep : funcs) {
            Function f = fm.getFunctionAt(ep);
            println("================================================================");
            println(String.format("FUNC %s  0x%x  size=%d", f.getName(), ep.getOffset(), f.getBody().getNumAddresses()));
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
            DecompileResults dr = di.decompileFunction(f, 180, monitor);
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
