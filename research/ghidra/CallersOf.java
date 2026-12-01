// SPDX-License-Identifier: BSD-2-Clause
// List the functions that call each named function, then decompile them.
// Arguments: <output file> <function name>...  (leading underscores are
// ignored when matching, as in DecompileNamed). The output file must not
// exist.
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Reference;
import java.io.PrintWriter;
import java.util.LinkedHashSet;
import java.util.Set;

public class CallersOf extends GhidraScript {
	@Override
	public void run() throws Exception {
		String[] args = getScriptArgs();
		if (args.length < 2) {
			printerr("CallersOf: usage: CallersOf.java OUT FUNC...");
			return;
		}
		DecompInterface di = new DecompInterface();
		try (PrintWriter pw = DecompileNamed.createNew(args[0])) {
			di.openProgram(currentProgram);
			for (int i = 1; i < args.length; i++) {
				String wanted = DecompileNamed.strip(args[i]);
				Set<Function> callers = new LinkedHashSet<>();
				for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
					if (!DecompileNamed.strip(f.getName()).equals(wanted))
						continue;
					for (Reference r : getReferencesTo(f.getEntryPoint())) {
						if (!r.getReferenceType().isCall())
							continue;
						Function c = getFunctionContaining(r.getFromAddress());
						if (c != null)
							callers.add(c);
					}
				}
				pw.println("// #### callers of " + args[i] + ": " + callers.size());
				for (Function c : callers)
					DecompileNamed.write(pw, di, c, monitor);
			}
		} finally {
			di.dispose();
		}
	}
}
