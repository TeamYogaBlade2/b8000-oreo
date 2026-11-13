// Census of indirect call/jump sites with a short backward context so the
// source of the target register is visible.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import java.util.*;

public class CallInd extends GhidraScript {
    @Override
    public void run() throws Exception {
        FunctionManager fm = currentProgram.getFunctionManager();
        Listing lst = currentProgram.getListing();
        int total = 0;
        for (Function f : fm.getFunctions(true)) {
            InstructionIterator it = lst.getInstructions(f.getBody(), true);
            List<Instruction> window = new ArrayList<Instruction>();
            while (it.hasNext()) {
                Instruction ins = it.next();
                FlowType ft = ins.getFlowType();
                if (ft.isComputed() && (ft.isCall() || ft.isJump())) {
                    total++;
                    println(String.format("---- %s @0x%x  [%s]  in %s", ins.getMnemonicString(), ins.getAddress().getOffset(), ft, f.getName()));
                    int from = Math.max(0, window.size() - 4);
                    for (int i = from; i < window.size(); i++) {
                        Instruction p = window.get(i);
                        println(String.format("       ctx 0x%x  %s", p.getAddress().getOffset(), p.toString()));
                    }
                    println(String.format("       >>> 0x%x  %s", ins.getAddress().getOffset(), ins.toString()));
                }
                window.add(ins);
                if (window.size() > 6) window.remove(0);
            }
        }
        println("total indirect sites: " + total);
    }
}
