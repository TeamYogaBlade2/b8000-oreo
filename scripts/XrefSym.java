// Decompile every function that references an external symbol.
// usage: -postScript XrefSym.java PVRSRVMapIonHandle
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.util.*;

public class XrefSym extends GhidraScript {
    public void run() throws Exception {
        String name = getScriptArgs()[0];
        SymbolIterator it = currentProgram.getSymbolTable().getSymbols(name);
        Set<Function> funcs = new LinkedHashSet<>();
        while (it.hasNext()) {
            Symbol s = it.next();
            ReferenceIterator refs = currentProgram.getReferenceManager().getReferencesTo(s.getAddress());
            while (refs.hasNext()) {
                Reference r = refs.next();
                Function f = getFunctionContaining(r.getFromAddress());
                println("ref " + name + " from 0x" + r.getFromAddress() +
                        " in " + (f == null ? "?" : f.getName()));
                if (f != null) funcs.add(f);
            }
        }
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        for (Function f : funcs) {
            println("==== " + f.getName() + " @0x" + f.getEntryPoint());
            DecompileResults r = di.decompileFunction(f, 90, monitor);
            if (r != null && r.decompileCompleted()) println(r.getDecompiledFunction().getC());
        }
    }
}
