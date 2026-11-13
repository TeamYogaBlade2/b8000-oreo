// Find the function that references a given string address, then decompile it.
// Usage: -postScript StrXref.java <stringAddrHex> [decompileDepth]
//@category B8000
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.util.*;

public class StrXref extends GhidraScript {
    public void run() throws Exception {
        String[] args = getScriptArgs();
        long addrVal = Long.parseLong(args[0].replace("0x", ""), 16);
        Address a = toAddr(addrVal);
        println("STRING @ " + a);
        ReferenceIterator it = currentProgram.getReferenceManager().getReferencesTo(a);
        Set<Function> funcs = new LinkedHashSet<>();
        while (it.hasNext()) {
            Reference r = it.next();
            Address from = r.getFromAddress();
            Function f = getFunctionContaining(from);
            println("  xref from " + from + "  func=" + (f == null ? "?" : f.getName()));
            if (f != null) funcs.add(f);
        }
        DecompInterface dec = new DecompInterface();
        dec.openProgram(currentProgram);
        for (Function f : funcs) {
            println("==== FUNC " + f.getName() + " " + f.getEntryPoint());
            DecompileResults res = dec.decompileFunction(f, 60, monitor);
            if (res != null && res.decompileCompleted()) {
                println(res.getDecompiledFunction().getC());
            }
        }
    }
}
