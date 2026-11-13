// Print image base and functions whose address is near a target.
// @category B8000
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.FunctionIterator;

public class ListFuncs extends GhidraScript {
    @Override
    public void run() throws Exception {
        println("imageBase = " + currentProgram.getImageBase());
        println("minAddr   = " + currentProgram.getMinAddress());
        long want = getScriptArgs().length > 0 ? Long.decode(getScriptArgs()[0]) : -1;
        FunctionIterator it = currentProgram.getFunctionManager().getFunctions(true);
        int n = 0;
        while (it.hasNext() && n < 200) {
            Function f = it.next();
            long a = f.getEntryPoint().getOffset();
            if (want < 0 || Math.abs(a - want) < 0x4000) {
                println(String.format("%08x %s", a, f.getName()));
                n++;
            }
        }
        println("total functions = " + currentProgram.getFunctionManager().getFunctionCount());
    }
}
