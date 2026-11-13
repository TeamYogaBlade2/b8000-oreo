// Dump a HAL module struct and decompile its function pointers.
// usage: -postScript ModTable.java HAL_MODULE_INFO_SYM 0x90
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;
import ghidra.program.model.mem.*;
import ghidra.program.model.symbol.*;

public class ModTable extends GhidraScript {
    public void run() throws Exception {
        Symbol s = getSymbols(getScriptArgs()[0], null).iterator().next();
        Address base = s.getAddress();
        println("MODULE @ 0x" + base);
        Memory mem = currentProgram.getMemory();
        for (int off = 0; off < 0x110; off += 4) {
            int v = mem.getInt(base.add(off));
            println(String.format("  +0x%02x = %08x", off, v));
        }
        FunctionManager fm = currentProgram.getFunctionManager();
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        for (int off = 0x78; off < 0x98; off += 4) {
            int v = mem.getInt(base.add(off));
            Address a = toAddr(Integer.toUnsignedLong(v));
            Function f = fm.getFunctionAt(a);
            if (f == null) { println("  slot +0x" + Integer.toHexString(off) + " -> 0x" + a + " (no func)"); continue; }
            println("==== SLOT +0x" + Integer.toHexString(off) + " -> " + f.getName() + " @0x" + a);
            DecompileResults r = di.decompileFunction(f, 60, monitor);
            if (r != null && r.decompileCompleted()) println(r.getDecompiledFunction().getC());
        }
    }
}
