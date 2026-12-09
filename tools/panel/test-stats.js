// SPDX-License-Identifier: BSD-2-Clause
//
// The tests of the page's numbers (web/stats.js), run under
// JavaScriptCore's shell by test-panel.rb:
//
//     jsc -m tools/panel/test-stats.js
//
// It prints one line per failure, then "ok N" with N the cases checked;
// test-panel.rb passes it when the output is exactly that line alone.

import {
	admit, average, caption, decodeStats, derived, formatMhz, formatRatio,
	entryIndex, formatTime, groupEntries, mergeFeed, render, speed
} from "./web/stats.js";

const failures = [];
let cases = 0;

function expect(name, actual, wanted) {
	cases++;
	const a = JSON.stringify(actual, (_, v) =>
	    typeof v === "bigint" ? v.toString() + "n" : v);
	const w = JSON.stringify(wanted, (_, v) =>
	    typeof v === "bigint" ? v.toString() + "n" : v);
	if (a !== w)
		failures.push(name + ": " + a + ", not " + w);
}

function near(name, actual, wanted) {
	cases++;
	if (actual === null || actual === undefined ||
	    Math.abs(actual - wanted) > 1e-9 * Math.max(1, Math.abs(wanted)))
		failures.push(name + ": " + actual + ", not " + wanted);
}

// An entry of the catalogue, with model.json's words.
function entry(name, unit, kind, group, scope, fullScale = 0) {
	return { name, title: name, unit, kind, origin: "machine", group,
	    scope, full_scale: fullScale };
}

function modelOf(statistics, sequencers = 1, paced = false) {
	return { machine: { clock_hz: 7000000, sequencers, paced },
	    statistics, readings: [], knobs: {} };
}

// A sample at host and modeled time in ms, its cycle and values.
function sample(hostMs, timeMs, cycle, values = []) {
	return decodeStats({ seq: 0, host_ns: String(hostMs * 1e6),
	    time_ns: String(timeMs * 1e6), cycle: String(cycle), dropped: 0,
	    values: values.map(String) });
}

function windowOf(samples) {
	return samples.reduce((w, s) => admit(w, s), []);
}

// ---- The speed ---------------------------------------------------------

const plain = modelOf([]);
const nine = windowOf(Array.from({ length: 9 }, (_, i) =>
    sample(10000 + 250 * i, 5000 + 247 * i, 1000 * i)));
const clock = speed(plain, nine);
expect("nine samples 250 ms apart, 247 ms of modeled time each",
    clock === null ? null : formatMhz(clock.mhz), "6.92 MHz");
expect("and their ratio", clock === null ? null :
    formatRatio(clock.ratio), "0.99 x real time");
expect("one sample gives no speed", speed(plain, windowOf([sample(0, 0, 0)])),
    null);
expect("a sample whose cycle goes back empties the window",
    admit(nine, sample(12100, 7000, 0)).length, 1);
expect("a sample whose modeled time goes back empties the window",
    admit(nine, sample(12100, 10, 9000)).length, 1);
expect("a sample that does not advance host time empties the window",
    admit(nine, sample(12000, 7000, 9000)).length, 1);
expect("the window keeps 2 s of host time",
    windowOf(Array.from({ length: 20 }, (_, i) =>
    sample(250 * i, 250 * i, i))).length, 9);
const ended = average(plain, sample(0, 0, 0), sample(100000, 50000, 1));
expect("the average from host 0 to 100 s over 50 s of modeled time",
    ended === null ? null : formatMhz(ended.mhz), "3.50 MHz");

// ---- The caption -------------------------------------------------------

const states = modelOf([entry("run-state", "state", "level", "sequencer",
    "sequencer"), entry("cycles-skipped", "cycles", "total", "emulator",
    "machine")], 2);
const running = windowOf([sample(0, 0, 0, [2, 1, 0]),
    sample(1000, 1000, 1000, [2, 1, 100])]);
const runningState = { state: "running", reason: "" };
expect("caption: ended",
    caption(states, running, { state: "ended", reason: "exit" }, 0),
    "average since this page opened, ended: exit");
expect("caption: ended wins over staleness",
    caption(states, running, { state: "stopped", reason: "halt" }, 10),
    "average since this page opened, stopped: halt");
expect("caption: stale", caption(states, running, runningState, 4.5),
    "no news from cm2 for 4 s");
expect("caption: no sequencer running", caption(states,
    windowOf([sample(0, 0, 0, [1, 3, 0]), sample(1000, 1000, 1000,
    [1, 3, 10])]), runningState, 0), "no sequencer is running");
expect("caption: idle", caption(states, windowOf([sample(0, 0, 0,
    [2, 2, 0]), sample(1000, 26000, 1000, [2, 2, 990])]), runningState, 0),
    "idle: cm2 skipped 99% of the cycles");
expect("caption: paced", caption(modelOf(states.statistics, 2, true),
    running, runningState, 0), "1.0 x real time, paced");
expect("caption: the ratio alone", caption(states, running, runningState,
    0), "1.0 x real time");

// ---- Rates and shares --------------------------------------------------

const every = modelOf([
	entry("ififo-level", "words", "level", "sequencer", "sequencer", 512),
	entry("run-state", "state", "level", "sequencer", "sequencer"),
	entry("ififo-words", "words", "total", "sequencer", "sequencer"),
	entry("cycles-skipped", "cycles", "total", "emulator", "machine"),
	entry("host-memory", "bytes", "level", "emulator", "machine"),
	entry("warnings", "count", "total", "evidence", "machine"),
	entry("op-nop", "cycles", "total", "activity", "sequencer"),
	entry("op-lls", "cycles", "total", "activity", "sequencer"),
	entry("flops", "count", "total", "activity", "sequencer"),
], 2);
const big = 2n ** 60n;
// Values: ififo-level x2, run-state x2, ififo-words x2, cycles-skipped,
// host-memory, warnings, op-nop x2, op-lls x2, flops x2.
const rateWindow = windowOf([
	sample(0, 0, 0, [0, 0, 2, 1, big, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0]),
	sample(2000, 500, 1000, [128, 512, 2, 3, big + 2000n, 10, 500,
	    1048576, 9, 300, 100, 200, 0, 164000000, 0]),
]);
expect("a level with its full scale", render(every, rateWindow, 0, 0),
    { kind: "level", value: 128, fraction: 0.25, text: "128 / 512" });
expect("a state's word", render(every, rateWindow, 1, 1),
    { kind: "state", text: "held" });
const rate = render(every, rateWindow, 2, 0);
near("a total's live rate over 2 s of host time, above 2^53",
    rate.live, 1000);
near("and its machine rate over 0.5 s of modeled time", rate.machine,
    4000);
near("a total in cycles as its share of the window's cycles",
    render(every, rateWindow, 3, 0).share, 0.5);
expect("bytes in binary units", render(every, rateWindow, 4, 0).text,
    "1 MiB");
const opNop = render(every, rateWindow, 6, 0).share;
const opLls = render(every, rateWindow, 7, 0).share;
const shown = derived(every, rateWindow);
near("a section's opcode shares and not clocked sum to 1",
    opNop + opLls + shown.notClocked[0], 1);
expect("nothing before a sample", render(every, [], 0, 0).text, "-");

// ---- Groups ------------------------------------------------------------

expect("a group's entries in catalogue order",
    groupEntries(every, "emulator"), [3, 4]);
expect("the evidence group shows nowhere", groupEntries(every, "evidence"),
    []);
// Names swapped across groups: the group decides, never the name.
const swappedNames = modelOf([
	entry("inferences", "count", "total", "emulator", "machine"),
	entry("host-memory", "bytes", "level", "evidence", "machine"),
]);
expect("an evidence name in a shown group is shown",
    groupEntries(swappedNames, "emulator"), [0]);
expect("any name in the evidence group is skipped",
    groupEntries(swappedNames, "evidence"), []);
// An evidence-group entry under a name the page looks up, or under an
// opcode row's prefix, reaches no lookup and no derived value.
const evidenceNamed = modelOf([
	entry("op-nop", "cycles", "total", "activity", "sequencer"),
	entry("op-lls", "cycles", "total", "activity", "sequencer"),
	entry("flops", "count", "total", "evidence", "machine"),
	entry("op-route", "cycles", "total", "evidence", "machine"),
]);
expect("a looked-up name in the evidence group is not found",
    entryIndex(evidenceNamed, "flops"), -1);
const evidenceDerived = derived(evidenceNamed, windowOf([
	sample(0, 0, 0, [0, 0, 0, 0]),
	sample(2000, 500, 1000, [600, 400, 5000000, 1000]),
]));
expect("and adds neither MFLOPS nor busy cycles",
    [evidenceDerived.mflops, evidenceDerived.busy], [undefined, 0.4]);

// ---- Derived values ----------------------------------------------------

near("MFLOPS live, the worked example's later window",
    derived(every, windowOf([sample(0, 0, 0, Array(15).fill(0)),
    sample(2000, 400, 1000, [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    82000000, 82000000])])).mflops.live, 82);
near("and at the machine's speed",
    derived(every, windowOf([sample(0, 0, 0, Array(15).fill(0)),
    sample(2000, 400, 1000, [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    82000000, 82000000])])).mflops.machine, 410);
near("the array's busy share", shown.busy, (200 + 0) / (2 * 1000));
const backWindow = windowOf([
	sample(0, 0, 0, [0, 0, 2, 1, 0, 0, 0, 0, 0, 0, 0, 50, 0, 0, 0]),
	sample(2000, 500, 1000, [0, 0, 2, 1, 0, 0, 0, 0, 0, 300, 100, 20, 0,
	    0, 0]),
]);
expect("a count that went back is shown as \"-\"",
    render(every, backWindow, 7, 0).text, "-");
expect("and leaves the busy share out",
    derived(every, backWindow).busy, undefined);
const resetValues = (words) => [0, 0, 2, 1, words, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0];
expect("a total reset inside the window (100, 20, 140) has no rate",
    render(every, windowOf([sample(0, 0, 0, resetValues(100)),
    sample(250, 250, 250, resetValues(20)),
    sample(1000, 1000, 1000, resetValues(140))]), 2, 0).text, "-");
const bare = modelOf([entry("ififo-level", "words", "level", "sequencer",
    "sequencer", 512)]);
const bareWindow = windowOf([sample(0, 0, 0, [1]), sample(1000, 1000,
    1000, [2])]);
const bareDerived = derived(bare, bareWindow);
expect("without the activity rows and flops, those lines are left out",
    [bareDerived.mflops, bareDerived.busy, bareDerived.notClocked],
    [undefined, undefined, undefined]);
expect("and every other entry still renders",
    render(bare, bareWindow, 0, 0).text, "2 / 512");

// ---- The feed ----------------------------------------------------------

const codes = (from, n) => Array.from({ length: n }, (_, i) =>
    ({ code: from - i }));
let feed = mergeFeed(null, { macros: "1000", feed: codes(1000, 8) });
feed = mergeFeed(feed, { macros: "1003", feed: codes(1003, 8) });
expect("three new macroinstructions go in front",
    feed.items.slice(0, 4), codes(1003, 4));
feed = mergeFeed(feed, { macros: "1500", feed: codes(1500, 8) });
expect("497 new: eight entries, then a gap of 489",
    [feed.items.length, feed.items[7], feed.items[8], feed.items[9]],
    [20, { code: 1493 }, { gap: 489n }, { code: 1003 }]);
expect("items beyond the 32nd are dropped",
    mergeFeed({ last: 30n, items: codes(30, 30) }, { macros: "38",
    feed: codes(38, 8) }).items, codes(38, 32));
expect("a count below the last clears the items",
    mergeFeed(feed, { macros: "5", feed: [{ name: "EXECUTE-IMP" }] }),
    { last: 5n, items: [{ name: "EXECUTE-IMP" }] });
expect("fewer entries than new macroinstructions leave a gap",
    mergeFeed({ last: 10n, items: [] }, { macros: "13",
    feed: [{ code: 1 }] }).items, [{ code: 1 }, { gap: 2n }]);

// ---- Formats -----------------------------------------------------------

expect("formatMhz in its five ranges",
    [formatMhz(1250.4), formatMhz(18.34), formatMhz(6.93),
    formatMhz(0.4567), formatMhz(0.0004)],
    ["1,250 MHz", "18.3 MHz", "6.93 MHz", "0.457 MHz", "< 0.001 MHz"]);
expect("formatRatio to two figures", [formatRatio(0.988), formatRatio(183)],
    ["0.99 x real time", "180 x real time"]);
expect("formatTime", formatTime("754567000000"), "0:12:34.567");

for (const failure of failures)
	print(failure);
print("ok " + cases);
