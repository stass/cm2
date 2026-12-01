// SPDX-License-Identifier: BSD-2-Clause
// Decompile the named functions of the current program into a new text file.
// Arguments: <output file> [<function name>...]  (all functions when no name
// is given; leading underscores are ignored when matching). The output file
// must not exist, so a mistyped path cannot overwrite anything.
import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.Function;
import java.io.IOException;
import java.io.PrintWriter;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.HashSet;
import java.util.Set;

public class DecompileNamed extends GhidraScript {
	static String strip(String s) {
		while (s.startsWith("_"))
			s = s.substring(1);
		return s;
	}

	/** A writer on a newly created file; fails if the file exists. */
	static PrintWriter createNew(String path) throws IOException {
		return new PrintWriter(Files.newBufferedWriter(Path.of(path),
		    StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE));
	}

	/** Write one function's decompilation, or why it failed. */
	static void write(PrintWriter pw, DecompInterface di, Function f,
	    ghidra.util.task.TaskMonitor monitor) {
		DecompileResults r = di.decompileFunction(f, 180, monitor);
		pw.println("// ==== " + f.getName() + " @ " + f.getEntryPoint());
		if (r.decompileCompleted())
			pw.println(r.getDecompiledFunction().getC());
		else
			pw.println("// decompile failed: " + r.getErrorMessage());
	}

	@Override
	public void run() throws Exception {
		String[] args = getScriptArgs();
		if (args.length < 1) {
			printerr("DecompileNamed: usage: DecompileNamed.java OUT [FUNC...]");
			return;
		}
		Set<String> wanted = new HashSet<>();
		for (int i = 1; i < args.length; i++)
			wanted.add(strip(args[i]));
		DecompInterface di = new DecompInterface();
		try (PrintWriter pw = createNew(args[0])) {
			di.openProgram(currentProgram);
			for (Function f : currentProgram.getFunctionManager().getFunctions(true))
				if (wanted.isEmpty() || wanted.contains(strip(f.getName())))
					write(pw, di, f, monitor);
		} finally {
			di.dispose();
		}
	}
}
