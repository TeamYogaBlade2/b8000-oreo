// Search for a byte pattern in memory, print addresses and code references,
// then decompile the containing functions.
// usage: -postScript FindStr.java "Cannot map buffer ID"
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;
import java.util.*;

public class FindStr extends GhidraScript {
    public void run() throws Exception {
        String needle = getScriptArgs()[0];
        byte[] pat = needle.getBytes("US-ASCII");
        Memory mem = currentProgram.getMemory();
        Address found = mem.findBytes(mem.getMinAddress(), pat, null, true, monitor);
        Set<Function> funcs = new LinkedHashSet<>();
        while (found != null) {
            println("PATTERN @ 0x" + found.toString());
            ReferenceIterator it = currentProgram.getReferenceManager().getReferencesTo(found);
            while (it.hasNext()) {
                Reference r = it.next();
                Function f = getFunctionContaining(r.getFromAddress());
                println("   ref from 0x" + r.getFromAddress() + " func=" +
                        (f != null ? f.getName() + " @0x" + f.getEntryPoint() : "?"));
                if (f != null) funcs.add(f);
            }
            found = mem.findBytes(found.add(1), pat, null, true, monitor);
        }
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        for (Function f : funcs) {
            println("==== DECOMP " + f.getName() + " @0x" + f.getEntryPoint());
            DecompileResults res = di.decompileFunction(f, 60, monitor);
            if (res != null && res.decompileCompleted()) println(res.getDecompiledFunction().getC());
        }
    }
}
