// Decompile functions by name.
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.listing.*;
import java.util.*;
public class DecompName extends GhidraScript {
    public void run() throws Exception {
        DecompInterface di = new DecompInterface(); di.openProgram(currentProgram);
        for (String n : getScriptArgs()) {
            Function f = null;
            for (Function x : currentProgram.getFunctionManager().getFunctions(true)) {
                if (x.getName().equals(n)) { f = x; break; }
            }
            if (f == null) { println("no function " + n); continue; }
            println("==== " + f.getName() + " @0x" + Long.toHexString(f.getEntryPoint().getOffset()));
            DecompileResults r = di.decompileFunction(f, 120, monitor);
            if (r != null && r.decompileCompleted()) println(r.getDecompiledFunction().getC());
            else println("decompile failed");
        }
        di.dispose();
    }
}
