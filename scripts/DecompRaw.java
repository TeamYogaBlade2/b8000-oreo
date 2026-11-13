// Create functions at raw (possibly Thumb) addresses and decompile them.
// usage: -postScript DecompRaw.java 0x1617d 0x15b81
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.program.model.address.*;
import ghidra.program.model.listing.*;

public class DecompRaw extends GhidraScript {
    public void run() throws Exception {
        FunctionManager fm = currentProgram.getFunctionManager();
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        for (String a : getScriptArgs()) {
            long v = Long.decode(a);
            Address addr = toAddr(v & ~1L);
            clearListing(addr, addr.add(64));
            if ((v & 1L) != 0) {
                ghidra.program.model.lang.Register tmode =
                        currentProgram.getProgramContext().getRegister("TMode");
                if (tmode != null) {
                    currentProgram.getProgramContext().setValue(tmode, addr, addr,
                            java.math.BigInteger.ONE);
                }
            }
            disassemble(addr);
            Function f = fm.getFunctionAt(addr);
            if (f == null) f = createFunction(addr, "sub_" + Long.toHexString(v & ~1L));
            if (f == null) { println("no function at 0x" + addr); continue; }
            println("==== " + f.getName() + " @0x" + addr);
            DecompileResults r = di.decompileFunction(f, 90, monitor);
            if (r != null && r.decompileCompleted()) println(r.getDecompiledFunction().getC());
            else println("decompile failed");
        }
    }
}
