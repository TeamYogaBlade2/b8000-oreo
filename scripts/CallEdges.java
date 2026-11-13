// Emit call edges as TSV so a cross-library graph can be built outside Ghidra:
//   EDGE <caller> -> <callee>\t<internal|external>
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import java.util.*;

public class CallEdges extends GhidraScript {
    @Override
    public void run() throws Exception {
        FunctionManager fm = currentProgram.getFunctionManager();
        println("LIB\t" + currentProgram.getName());
        Set<String> seen = new HashSet<String>();
        for (Function f : fm.getFunctions(true)) {
            for (Function c : f.getCalledFunctions(monitor)) {
                boolean ext = c.isExternal() || c.getEntryPoint().getAddressSpace().getType() == ghidra.program.model.address.AddressSpace.TYPE_EXTERNAL;
                String kind = ext ? "external" : "internal";
                String line = "EDGE\t" + f.getName() + "\t" + c.getName() + "\t" + kind;
                if (seen.add(line)) println(line);
            }
        }
    }
}
