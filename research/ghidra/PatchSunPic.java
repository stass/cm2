// SPDX-License-Identifier: BSD-2-Clause
// Pre-analysis fixup for SunOS SPARC position-independent code.
//
// SunOS -pic and -PIC code computes its global offset table (GOT) pointer with
//	call .+8 ; sethi %hi(X), rd ; ... ; or rd, %lo(X), rd ; ... ; add rd, %o7, rd
// and switch statements compute the address of their jump table the same
// way. Ghidra treats "call .+8" as a call and splits the function. This
// script applies the fixups that "aout.rb pic" writes, in the program
// database only:
//   - each sequence becomes
//	sethi %hi(V), rd ; or rd, %lo(V), rd ; ... nop ... nop
//     with V the value it computes, so the decompiler sees a constant;
//   - the GOT becomes a read-only block named "got", so loads through it fold
//     to the symbols its entries point at.
// aout.rb alone decides what is a PIC sequence and where the GOT is. This
// script checks that the file was written for this program, and that each
// site still holds the instructions aout.rb matched; it skips any that does
// not.
//
// Argument: the file written by "aout.rb pic": "sha256 H", "got START END
// POINTER", then "prologue CALL OR ADD VALUE" lines (hex addresses, END
// exclusive).
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.mem.Memory;
import ghidra.program.model.mem.MemoryBlock;
import java.io.BufferedReader;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.List;

public class PatchSunPic extends GhidraScript {
	private static final int CALL_DOT_PLUS_8 = 0x40000002;
	private static final int NOP = 0x01000000;
	private static final int O7 = 15;
	private static final int OP_FORMAT2 = 0, OP_ARITH = 2;
	private static final int OP2_SETHI = 4, OP3_ADD = 0x00, OP3_OR = 0x02;
	/** Same bound as aout.rb's PROLOGUE_WINDOW, in bytes. */
	private static final long WINDOW = 4 * 32;

	private record Got(long start, long end, long pointer) {}
	private record Sequence(long call, long orAt, long addAt, long value) {}

	@Override
	public void run() throws Exception {
		String[] args = getScriptArgs();
		if (args.length != 1) {
			printerr("PatchSunPic: usage: PatchSunPic.java FIXUPS (from aout.rb pic)");
			return;
		}
		// Read the whole file first, so a malformed file changes nothing.
		String sha256 = null;
		Got got = null;
		List<Sequence> sequences = new ArrayList<>();
		int lineNo = 0;
		try (BufferedReader r = new BufferedReader(new FileReader(args[0]))) {
			String line;
			while ((line = r.readLine()) != null) {
				lineNo++;
				String[] f = line.trim().split("\\s+");
				long[] v = hexFields(f);
				if (f[0].equals("sha256") && f.length == 2 && sha256 == null)
					sha256 = f[1];
				else if (f[0].equals("got") && v != null && v.length == 3 && got == null)
					got = new Got(v[0], v[1], v[2]);
				else if (f[0].equals("prologue") && v != null && v.length == 4)
					sequences.add(new Sequence(v[0], v[1], v[2], v[3]));
				else {
					printerr("PatchSunPic: line " + lineNo + " not understood: " + line);
					return;
				}
			}
		}
		if (sha256 == null || got == null) {
			printerr("PatchSunPic: the file lacks its \"sha256\" or \"got\" line");
			return;
		}
		if (!sha256.equalsIgnoreCase(currentProgram.getExecutableSHA256())) {
			printerr("PatchSunPic: the fixups were written for another file");
			return;
		}

		Memory mem = currentProgram.getMemory();
		int gotPrologues = 0, switches = 0, skipped = 0;
		for (Sequence s : sequences) {
			if (!patch(mem, s))
				skipped++;
			else if (s.value() == got.pointer())
				gotPrologues++;
			else
				switches++;
		}
		println("PatchSunPic: patched " + gotPrologues + " GOT prologues and " +
		    switches + " switch-table sequences; skipped " + skipped);
		markGot(mem, got);
	}

	/** The fields after the first as 32-bit hex values, or null. */
	private static long[] hexFields(String[] f) {
		long[] v = new long[f.length - 1];
		try {
			for (int i = 1; i < f.length; i++) {
				v[i - 1] = Long.parseLong(f[i], 16);
				if (v[i - 1] < 0 || v[i - 1] > 0xffffffffL)
					return null;
			}
		} catch (NumberFormatException e) {
			return null;
		}
		return v;
	}

	/** Bits [lsb, lsb + width) of an instruction word. */
	private static int field(int word, int lsb, int width) {
		return (word >>> lsb) & ((1 << width) - 1);
	}

	private static int op(int w) { return field(w, 30, 2); }
	private static int rd(int w) { return field(w, 25, 5); }
	private static int op2(int w) { return field(w, 22, 3); }
	private static int op3(int w) { return field(w, 19, 6); }
	private static int rs1(int w) { return field(w, 14, 5); }
	private static int iBit(int w) { return field(w, 13, 1); }
	private static int rs2(int w) { return field(w, 0, 5); }

	/** "sethi %hi(X), rd" with rd not %g0 (aout.rb's delay-slot check). */
	private static boolean isSethi(int w) {
		return op(w) == OP_FORMAT2 && op2(w) == OP2_SETHI && rd(w) != 0;
	}

	/** "or reg, %lo(X), reg" (aout.rb lo_or?). */
	private static boolean isLoOr(int w, int reg) {
		return op(w) == OP_ARITH && op3(w) == OP3_OR && rd(w) == reg &&
		    rs1(w) == reg && iBit(w) == 1 && field(w, 0, 13) <= 0x3ff;
	}

	/** "add reg, %o7, reg", operands in either order (aout.rb closing_add?). */
	private static boolean isClosingAdd(int w, int reg) {
		return op(w) == OP_ARITH && op3(w) == OP3_ADD && rd(w) == reg && iBit(w) == 0 &&
		    ((rs1(w) == reg && rs2(w) == O7) || (rs1(w) == O7 && rs2(w) == reg));
	}

	/** The word at an address in initialized executable memory, or null. */
	private Integer codeWord(Memory mem, long address) throws Exception {
		if ((address & 3) != 0 || address > 0xffffffffL - 3)
			return null;
		Address a = toAddr(address);
		MemoryBlock b = mem.getBlock(a);
		if (b == null || !b.isInitialized() || !b.isExecute() || !b.contains(a.add(3)))
			return null;
		return mem.getInt(a);
	}

	/**
	 * Rewrite one sequence after checking that the call, sethi, or and add
	 * are where aout.rb found them, in order within its window, and that
	 * they compute the recorded value.
	 */
	private boolean patch(Memory mem, Sequence s) throws Exception {
		String at = Long.toHexString(s.call());
		// aout.rb may place the add in the delay slot of a branch at the
		// window's last instruction, so the add may sit at call + WINDOW.
		if (!(s.call() + 8 <= s.orAt() && s.orAt() < s.addAt() &&
		    s.addAt() <= s.call() + WINDOW)) {
			printerr("PatchSunPic: sequence at " + at + " is out of order; skipped");
			return false;
		}
		Integer callWord = codeWord(mem, s.call());
		Integer sethiWord = codeWord(mem, s.call() + 4);
		Integer orWord = codeWord(mem, s.orAt());
		Integer addWord = codeWord(mem, s.addAt());
		if (callWord == null || sethiWord == null || orWord == null || addWord == null) {
			printerr("PatchSunPic: sequence at " + at + " is not in code; skipped");
			return false;
		}
		int reg = rd(sethiWord);
		long computed = (((long)field(sethiWord, 0, 22) << 10) + field(orWord, 0, 13) +
		    s.call()) & 0xffffffffL;
		if (callWord != CALL_DOT_PLUS_8 || !isSethi(sethiWord) || !isLoOr(orWord, reg) ||
		    !isClosingAdd(addWord, reg) || computed != s.value()) {
			printerr("PatchSunPic: sequence at " + at + " does not match the program; skipped");
			return false;
		}
		long v = s.value();
		int sethi = (reg << 25) | (OP2_SETHI << 22) | (int)(v >>> 10);
		int or = (OP_ARITH << 30) | (reg << 25) | (OP3_OR << 19) | (reg << 14) | (1 << 13) |
		    (int)(v & 0x3ff);
		mem.setInt(toAddr(s.call()), sethi);
		mem.setInt(toAddr(s.call() + 4), or);
		mem.setInt(toAddr(s.orAt()), NOP);
		mem.setInt(toAddr(s.addAt()), NOP);
		return true;
	}

	/** Split the GOT into its own read-only block named "got". */
	private void markGot(Memory mem, Got got) throws Exception {
		if (got.end() <= got.start()) {
			printerr("PatchSunPic: empty GOT range; left writable");
			return;
		}
		Address s = toAddr(got.start()), last = toAddr(got.end() - 1);
		MemoryBlock blk = mem.getBlock(s);
		if (blk == null || !blk.contains(last)) {
			printerr("PatchSunPic: GOT " + s + "-" + last +
			    " is not inside one memory block; left writable");
			return;
		}
		if (!blk.getStart().equals(s)) {
			mem.split(blk, s);
			blk = mem.getBlock(s);
		}
		if (!blk.getEnd().equals(last))
			mem.split(blk, last.add(1));
		blk = mem.getBlock(s);
		blk.setName("got");
		blk.setWrite(false);
		println("PatchSunPic: GOT block " + blk.getStart() + "-" + blk.getEnd() + " read-only");
	}
}
