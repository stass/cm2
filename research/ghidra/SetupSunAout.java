// SPDX-License-Identifier: BSD-2-Clause
// Rebuild the memory map and symbols of a SunOS ZMAGIC a.out imported as a
// raw binary at 0x2000. In ZMAGIC files the 32-byte header is part of the
// text segment, so file offset 0 is address 0x2000 and the data segment
// follows the text contiguously. Argument: symbol list written by
// "aout.rb symbols" ("sha256 H", "text T data D bss B", then "hexaddr kind
// name" lines); the hash must match the imported file.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.address.AddressOutOfBoundsException;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.mem.MemoryBlock;
import ghidra.program.model.symbol.SourceType;
import java.io.BufferedReader;
import java.io.FileReader;

public class SetupSunAout extends GhidraScript {
	private static final long TEXT_BASE = 0x2000;
	private static final int N_TEXT = 4;

	@Override
	public void run() throws Exception {
		String[] args = getScriptArgs();
		if (args.length != 1) {
			printerr("SetupSunAout: usage: SetupSunAout.java SYMBOLS (from aout.rb symbols)");
			return;
		}
		try (BufferedReader r = new BufferedReader(new FileReader(args[0]))) {
			String[] hash = String.valueOf(r.readLine()).split(" ");
			if (hash.length != 2 || !hash[0].equals("sha256") ||
			    !hash[1].equalsIgnoreCase(currentProgram.getExecutableSHA256())) {
				printerr("SetupSunAout: the symbol list was written for another file");
				return;
			}
			long[] sizes = parseHeader(r.readLine());
			if (sizes == null) {
				printerr("SetupSunAout: second line is not \"text T data D bss B\"");
				return;
			}
			MemoryBlock text = buildSegments(sizes[0], sizes[1], sizes[2]);
			if (text != null)
				addSymbols(r, text);
		}
	}

	/** {text, data, bss} from "text T data D bss B", or null. */
	private static long[] parseHeader(String line) {
		String[] f = line == null ? new String[0] : line.split(" ");
		if (f.length != 6 || !f[0].equals("text") || !f[2].equals("data") ||
		    !f[4].equals("bss"))
			return null;
		try {
			long[] v = { Long.parseLong(f[1]), Long.parseLong(f[3]), Long.parseLong(f[5]) };
			for (long x : v)
				if (x < 0 || x > 0xffffffffL)
					return null;
			return v;
		} catch (NumberFormatException e) {
			return null;
		}
	}

	/**
	 * Split the raw block into text and data, drop the symbol table that
	 * follows the data in the file, and add bss. Returns the text block, or
	 * null if the import does not match the sizes.
	 */
	private MemoryBlock buildSegments(long textSize, long dataSize, long bssSize)
	    throws Exception {
		Memory mem = currentProgram.getMemory();
		Address textAt = toAddr(TEXT_BASE);
		Address dataAt = toAddr(TEXT_BASE + textSize);
		Address tailAt = toAddr(TEXT_BASE + textSize + dataSize);
		MemoryBlock raw = mem.getBlock(textAt);
		if (raw == null || !raw.getStart().equals(textAt) || textSize == 0 ||
		    dataSize == 0 || !raw.contains(tailAt.subtract(1))) {
			printerr("SetupSunAout: the program is not a raw import at 0x2000 " +
			    "holding the text and data segments");
			return null;
		}
		mem.split(raw, dataAt);
		MemoryBlock data = mem.getBlock(dataAt);
		if (data.contains(tailAt)) {
			mem.split(data, tailAt);
			mem.removeBlock(mem.getBlock(tailAt), monitor);
			data = mem.getBlock(dataAt);
		}
		MemoryBlock text = mem.getBlock(textAt);
		text.setName("text");
		text.setPermissions(true, false, true);
		data.setName("data");
		data.setPermissions(true, true, false);
		if (bssSize > 0) {
			MemoryBlock bss = mem.createUninitializedBlock("bss", tailAt, bssSize, false);
			bss.setPermissions(true, true, false);
		}
		return text;
	}

	/** Create a function for each text symbol and a label for the rest. */
	private void addSymbols(BufferedReader r, MemoryBlock text) throws Exception {
		Memory mem = currentProgram.getMemory();
		int functions = 0, labels = 0, bad = 0;
		String line;
		while ((line = r.readLine()) != null) {
			String[] f = line.split(" ", 3);
			Address a;
			int kind;
			try {
				if (f.length < 3)
					throw new NumberFormatException();
				a = toAddr(Long.parseLong(f[0], 16));
				kind = Integer.parseInt(f[1], 16);
			} catch (NumberFormatException | AddressOutOfBoundsException e) {
				bad++;
				continue;
			}
			if (!mem.contains(a))
				continue;
			if (kind == N_TEXT && text.contains(a)) {
				if (getFunctionAt(a) == null && createFunction(a, f[2]) != null)
					functions++;
			} else {
				createLabel(a, f[2], true, SourceType.IMPORTED);
				labels++;
			}
		}
		println("SunOS a.out: " + functions + " functions, " + labels + " labels" +
		    (bad > 0 ? ", " + bad + " malformed lines skipped" : ""));
	}
}
