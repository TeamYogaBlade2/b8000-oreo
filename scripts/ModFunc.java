// Decompile gralloc module vtable entries (handles Thumb bit).
// usage: -postScript ModFunc.java HMI
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;

public class ModFunc extends GhidraScript {
    public void run() throws Exception {
        Symbol s = getSymbols(getScriptArgs()[0], null).iterator().next();
        Address base = s.getAddress();
        Memory mem = currentProgram.getMemory();
        FunctionManager fm = currentProgram.getFunctionManager();
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        int[] slots = {0x80, 0x84, 0x88, 0x8c, 0x94};
        for (int off : slots) {
            int v = mem.getInt(base.add(off));
            if (v == 0) { println("slot " + Integer.toHexString(off) + " = 0"); continue; }
            Address a = toAddr(Integer.toUnsignedLong(v & ~1) & 0xffffffffL);
            disassemble(a);
            Function f = fm.getFunctionAt(a);
            if (f == null) f = fm.getFunctionContaining(a);
            if (f == null) f = createFunction(a, "slot_" + Integer.toHexString(off));
            println("==== SLOT +0x" + Integer.toHexString(off) + " -> 0x" + a +
                    " func=" + (f == null ? "null" : f.getName()));
            if (f == null) continue;
            DecompileResults r = di.decompileFunction(f, 90, monitor);
            if (r != null && r.decompileCompleted()) println(r.getDecompiledFunction().getC());
            else println("decompile failed");
        }
    }
}
