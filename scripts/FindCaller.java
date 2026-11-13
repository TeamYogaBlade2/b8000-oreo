// Decompile every function and print those whose body mentions a given token.
// usage: -postScript FindCaller.java PVRSRVMapIonHandle
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;

public class FindCaller extends GhidraScript {
    public void run() throws Exception {
        String needle = getScriptArgs()[0];
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        int hits = 0;
        for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
            DecompileResults r = di.decompileFunction(f, 30, monitor);
            if (r == null || !r.decompileCompleted()) continue;
            String c = r.getDecompiledFunction().getC();
            if (c.contains(needle)) {
                hits++;
                println("==== " + f.getName() + " @0x" + f.getEntryPoint());
                println(c);
            }
        }
        println("hits=" + hits);
    }
}
