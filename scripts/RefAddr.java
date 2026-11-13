// List references to an address, print the containing function and decompile it.
// @category B8000
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.ReferenceIterator;
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;

public class RefAddr extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            println("usage: RefAddr.java <addr>");
            return;
        }
        long v = Long.decode(args[0]);
        Address target = currentProgram.getAddressFactory().getDefaultAddressSpace().getAddress(v);
        println("target = " + target);
        ReferenceIterator it = currentProgram.getReferenceManager().getReferencesTo(target);
        DecompInterface di = new DecompInterface();
        di.openProgram(currentProgram);
        int n = 0;
        while (it.hasNext() && n < 8) {
            Reference r = it.next();
            Address from = r.getFromAddress();
            Function f = getFunctionContaining(from);
            println("ref from " + from + " kind=" + r.getReferenceType() + " in " +
                    (f == null ? "<none>" : (f.getName() + " @0x" + Long.toHexString(f.getEntryPoint().getOffset()))));
            if (f != null) {
                DecompileResults res = di.decompileFunction(f, 60, monitor);
                if (res != null && res.decompileCompleted()) {
                    println("---- decompile " + f.getName() + " ----");
                    println(res.getDecompiledFunction().getC());
                }
                n++;
            }
        }
        println("refs = " + n);
    }
}
