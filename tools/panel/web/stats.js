// SPDX-License-Identifier: BSD-2-Clause
//
// The page's numbers: pure functions on model.json and the event stream's
// values. It imports nothing and touches no DOM, so test-stats.js runs it
// under JavaScriptCore's shell.
//
// A statistics sample keeps its 64-bit counts as BigInts; a rate or a
// share becomes a Number only after the subtraction, so a count above
// 2^53 still subtracts exactly. Every rate and share comes from the
// window, the samples of the last WINDOW_NS of host time: host time is
// the panel's clock at each sample, so the channel's and the browser's
// delays never enter a number.

// The catalogue entries the page names: the strip's cards, the speed's
// caption and the machine card's derived values. An entry missing from
// the catalogue leaves its line out; every other entry of a group the
// page shows is shown in its group's tab by its unit and kind alone.
export const NAMED = Object.freeze({
	runState: "run-state",
	inputLevel: "ififo-level",
	inputWords: "ififo-words",
	macroinstructions: "macroinstructions",
	flops: "flops",
	opNop: "op-nop",
	opPrefix: "op-",	// opcode rows: "op-" and the opcode's name
	skipped: "cycles-skipped",
});

// The catalogue's groups the page shows nowhere. The channel carries the
// evidence group (inferences exercised, warnings) like any other; the
// page skips it by its group, whatever entries it holds.
const HIDDEN_GROUPS = Object.freeze(["evidence"]);

// Whether the page may use entry. Every lookup of the catalogue below
// (groupEntries, entryIndex and derived's opcode rows) asks this first,
// so an entry of a hidden group reaches no table, card or derived value,
// whatever its name.
function visible(entry) {
	return !HIDDEN_GROUPS.includes(entry.group);
}

// The indices of the catalogue's entries of group, in catalogue order;
// none for a hidden group.
export function groupEntries(model, group) {
	const indices = [];
	model.statistics.forEach((entry, i) => {
		if (visible(entry) && entry.group === group)
			indices.push(i);
	});
	return indices;
}

// A run state's word, as cm2_seq_run_state_t numbers it.
const RUN_STATES = ["reset", "halted", "running", "held"];
const RUNNING = 2n;

export const WINDOW_NS = 2_000_000_000n;

// A feed keeps at most this many items, newest first.
export const FEED_ITEMS = 32;

// A stats event's fields, the 64-bit ones as BigInts, its values in
// catalogue order.
export function decodeStats(event) {
	return {
		seq: event.seq,
		host: BigInt(event.host_ns),
		time: BigInt(event.time_ns),
		cycle: BigInt(event.cycle),
		dropped: event.dropped,
		values: event.values.map((v) => BigInt(v)),
	};
}

// The window after sample arrives: the samples whose host time lies
// within WINDOW_NS of the newest, newest last. A sample that goes back in
// cycle or modeled time, or does not advance host time, as after a
// restore, empties the window before it enters.
export function admit(window, sample) {
	const last = window[window.length - 1];
	let kept = window;
	if (last !== undefined && (sample.cycle < last.cycle ||
	    sample.time < last.time || sample.host <= last.host))
		kept = [];
	return [...kept, sample].filter((s) =>
	    sample.host - s.host <= WINDOW_NS);
}

// Modeled time over host time between two samples, and the configured
// clock times it in MHz; null when host time does not advance or modeled
// time goes back.
function clockBetween(model, a, b) {
	if (a === null || b === null || b.host <= a.host || b.time < a.time)
		return null;
	const ratio = Number(b.time - a.time) / Number(b.host - a.host);
	return { ratio, mhz: model.machine.clock_hz * ratio / 1e6 };
}

// The effective clock over the window: { mhz, ratio }; null with fewer
// than two samples.
export function speed(model, window) {
	if (window.length < 2)
		return null;
	return clockBetween(model, window[0], window[window.length - 1]);
}

// The same figures from the first sample the page saw to the final one,
// for a run that has ended.
export function average(model, first, final) {
	return clockBetween(model, first, final);
}

// Where entry index's values start in a sample, and how many it has.
function valueSlot(model, index) {
	const sequencers = model.machine.sequencers;
	let start = 0;
	for (let i = 0; i < index; i++)
		start += model.statistics[i].scope === "sequencer" ? sequencers : 1;
	const count = model.statistics[index].scope === "sequencer" ?
	    sequencers : 1;
	return { start, count };
}

// The index of the visible entry named name, or -1.
export function entryIndex(model, name) {
	return model.statistics.findIndex((entry) => visible(entry) &&
	    entry.name === name);
}

// Entry index's value for sequencer s (0 for one of the machine) in
// sample.
function valueOf(model, sample, index, s) {
	const slot = valueSlot(model, index);
	return sample.values[slot.start + Math.min(s, slot.count - 1)];
}

// The growth of entry index's value for sequencer s over the window, or
// null with fewer than two samples or a count that went back between any
// two of them, so a rate never spans a reset.
function growth(model, window, index, s) {
	if (window.length < 2)
		return null;
	for (let i = 1; i < window.length; i++) {
		if (valueOf(model, window[i], index, s) <
		    valueOf(model, window[i - 1], index, s))
			return null;
	}
	return valueOf(model, window[window.length - 1], index, s) -
	    valueOf(model, window[0], index, s);
}

// The window's growth in host and modeled seconds and in cycles.
function spans(window) {
	if (window.length < 2)
		return null;
	const a = window[0];
	const b = window[window.length - 1];
	return {
		hostS: Number(b.host - a.host) / 1e9,
		timeS: Number(b.time - a.time) / 1e9,
		cycles: b.cycle - a.cycle,
	};
}

// A share of the window's cycles, or null without cycles.
function share(delta, cycles) {
	if (delta === null || cycles <= 0n)
		return null;
	return Number(delta) / Number(cycles);
}

// Rates a second of delta over host and modeled time, each null without
// the time it divides by.
function rates(delta, span) {
	if (delta === null || span === null)
		return { live: null, machine: null };
	return {
		live: span.hostS > 0 ? Number(delta) / span.hostS : null,
		machine: span.timeS > 0 ? Number(delta) / span.timeS : null,
	};
}

// The caption under the number: the first line that applies of ended or
// stopped, stale (staleSeconds of 3 or more while running), no sequencer
// running, a skipped share of half or more, paced, and the ratio alone.
export function caption(model, window, state, staleSeconds) {
	if (state !== null && state.state !== "running") {
		const end = state.reason === "" ? state.state :
		    state.state + ": " + state.reason;
		return "average since this page opened, " + end;
	}
	if (staleSeconds >= 3)
		return "no news from cm2 for " + Math.floor(staleSeconds) + " s";
	const newest = window[window.length - 1];
	const runState = entryIndex(model, NAMED.runState);
	if (newest !== undefined && runState >= 0) {
		let running = false;
		for (let s = 0; s < model.machine.sequencers; s++)
			running ||= valueOf(model, newest, runState, s) === RUNNING;
		if (!running)
			return "no sequencer is running";
	}
	const skipped = entryIndex(model, NAMED.skipped);
	const span = spans(window);
	if (skipped >= 0 && span !== null) {
		const part = share(growth(model, window, skipped, 0), span.cycles);
		if (part !== null && part >= 0.5)
			return "idle: cm2 skipped " + Math.round(part * 100) +
			    "% of the cycles";
	}
	const clock = speed(model, window);
	if (clock === null)
		return "waiting for the run's first figures";
	return formatRatio(clock.ratio) + (model.machine.paced ? ", paced" : "");
}

// One value of entry index over the window, for sequencer s when the
// entry is scoped per sequencer, as { kind, text } and:
// - "level": value and fraction (of the full scale, or null);
// - "state": the run state's word;
// - "share": share, of the window's cycles, or null;
// - "rate": live and machine, rates a second, each null without the time
//   it divides by.
// Before any sample every text is "-".
export function render(model, window, index, s) {
	const entry = model.statistics[index];
	const newest = window[window.length - 1];
	if (newest === undefined)
		return { kind: "none", text: "-" };
	const value = valueOf(model, newest, index, s);
	if (entry.kind === "level") {
		if (entry.unit === "state")
			return { kind: "state",
			    text: RUN_STATES[Number(value)] ?? String(value) };
		const fraction = entry.full_scale > 0 ?
		    Math.min(Number(value) / entry.full_scale, 1) : null;
		const text = entry.unit === "bytes" ? formatBytes(value) :
		    formatCount(value) + (entry.full_scale > 0 ?
		    " / " + formatCount(entry.full_scale) : "");
		return { kind: "level", value: Number(value), fraction, text };
	}
	const span = spans(window);
	const delta = growth(model, window, index, s);
	if (entry.unit === "cycles") {
		const part = share(delta, span === null ? 0n : span.cycles);
		return { kind: "share", share: part, text: formatShare(part) };
	}
	const both = rates(delta, span);
	return { kind: "rate", live: both.live, machine: both.machine,
	    text: formatRate(both.live) };
}

// The machine card's derived values: MFLOPS live and at the machine's
// speed, the array's busy share, each section's not-clocked share, and
// microcycles a second live and at the machine's speed. A value whose
// rows the catalogue lacks is absent.
export function derived(model, window) {
	const result = {};
	const span = spans(window);
	if (span === null)
		return result;
	const sections = model.machine.sequencers;
	const live = span.hostS > 0 ? Number(span.cycles) / span.hostS : null;
	const machine = span.timeS > 0 ? Number(span.cycles) / span.timeS :
	    null;
	result.cycles = { live, machine };

	const flops = entryIndex(model, NAMED.flops);
	if (flops >= 0) {
		let sum = 0n;
		let complete = true;
		for (let s = 0; s < sections; s++) {
			const delta = growth(model, window, flops, s);
			if (delta === null)
				complete = false;
			else
				sum += delta;
		}
		if (complete) {
			const r = rates(sum, span);
			result.mflops = {
				live: r.live === null ? null : r.live / 1e6,
				machine: r.machine === null ? null : r.machine / 1e6,
			};
		}
	}

	const nop = entryIndex(model, NAMED.opNop);
	const opRows = [];
	model.statistics.forEach((entry, i) => {
		if (visible(entry) && entry.name.startsWith(NAMED.opPrefix))
			opRows.push(i);
	});
	if (nop < 0 || span.cycles <= 0n)
		return result;
	let busy = 0n;
	const notClocked = [];
	for (let s = 0; s < sections; s++) {
		let clocked = 0n;
		for (const i of opRows) {
			const delta = growth(model, window, i, s);
			if (delta === null)
				return result;	// a count went back
			clocked += delta;
		}
		busy += clocked - growth(model, window, nop, s);
		notClocked.push(1 - Number(clocked) / Number(span.cycles));
	}
	result.busy = Number(busy) / (sections * Number(span.cycles));
	result.notClocked = notClocked;
	return result;
}

// One sequencer's feed after a glimpse: the new { last, items }, items
// newest first, at most FEED_ITEMS, each { name }, { code } or { gap }, a
// gap's count a BigInt. A count below last clears the items; more new
// macroinstructions than the glimpse's entries leave a gap of the ones it
// did not bring.
export function mergeFeed(feed, glimpse) {
	const count = BigInt(glimpse.macros);
	const entries = glimpse.feed.map((e) =>
	    e.name !== undefined ? { name: e.name } : { code: e.code });
	if (feed === null || count < feed.last)
		return { last: count, items: entries.slice(0, FEED_ITEMS) };
	const fresh = count - feed.last;
	if (fresh === 0n)
		return feed;
	let front;
	if (fresh <= BigInt(entries.length))
		front = entries.slice(0, Number(fresh));
	else
		front = [...entries, { gap: fresh - BigInt(entries.length) }];
	return { last: count,
	    items: [...front, ...feed.items].slice(0, FEED_ITEMS) };
}

// The lights' mean duty of a frame of duties, 0 to 1.
export function meanDuty(duties) {
	if (duties.length === 0)
		return 0;
	let sum = 0;
	for (const d of duties)
		sum += d;
	return sum / (255 * duties.length);
}

// ---- Formats -----------------------------------------------------------

// Digits grouped by threes with commas, for a Number or a BigInt.
function grouped(digits) {
	return digits.replace(/\B(?=(\d{3})+(?!\d))/g, ",");
}

// Megahertz, keeping three or four significant figures.
export function formatMhz(mhz) {
	if (mhz >= 100)
		return grouped(String(Math.round(mhz))) + " MHz";
	if (mhz >= 10)
		return mhz.toFixed(1) + " MHz";
	if (mhz >= 1)
		return mhz.toFixed(2) + " MHz";
	if (mhz >= 0.001)
		return mhz.toFixed(3) + " MHz";
	return "< 0.001 MHz";
}

// Two significant figures of a Number, without exponent notation.
function twoFigures(x) {
	if (x >= 100)
		return grouped(String(Number(x.toPrecision(2))));
	return x.toPrecision(2);
}

// The ratio to real time, to two significant figures.
export function formatRatio(ratio) {
	return twoFigures(ratio) + " x real time";
}

export function formatCount(n) {
	return grouped(String(n));
}

// A rate a second with a decimal prefix, k, M or G; "-" for null.
export function formatRate(perSecond) {
	if (perSecond === null)
		return "-";
	const prefixes = ["", " k", " M", " G", " T"];
	let value = perSecond;
	let p = 0;
	while (value >= 1000 && p < prefixes.length - 1) {
		value /= 1000;
		p++;
	}
	const digits = value >= 100 || value === 0 ? String(Math.round(value)) :
	    String(Number(value.toPrecision(2)));
	return digits + prefixes[p];
}

// A share as a whole percentage; "-" for null.
export function formatShare(part) {
	return part === null ? "-" : Math.round(part * 100) + "%";
}

// Bytes in binary units, to three significant figures.
export function formatBytes(n) {
	const units = ["bytes", "KiB", "MiB", "GiB", "TiB"];
	let value = Number(n);
	let u = 0;
	while (value >= 1024 && u < units.length - 1) {
		value /= 1024;
		u++;
	}
	const digits = u === 0 ? String(value) :
	    String(Number(value.toPrecision(3)));
	return digits + " " + units[u];
}

// Modeled time as h:mm:ss.mmm.
export function formatTime(timeNs) {
	const ms = BigInt(timeNs) / 1_000_000n;
	const pad = (n, width) => String(n).padStart(width, "0");
	return String(ms / 3_600_000n) + ":" + pad(ms / 60_000n % 60n, 2) +
	    ":" + pad(ms / 1000n % 60n, 2) + "." + pad(ms % 1000n, 3);
}
