// SPDX-License-Identifier: BSD-2-Clause
//
// The front-panel page: the view of the cabinet fills the window, and
// over it lie a top bar with the machine and the effective clock, a strip
// of sequencer cards and a machine card along the bottom, a drawer of
// tabs and a popover of view settings, each opened on request.
//
// The page loads the viewer's model description once and follows the
// run's events: a frame's duties go to the view (scene.js), and every
// number derives from the statistics samples through stats.js. The page
// knows nothing of the CM-2 beyond model.json, which it accepts only in
// its format. Its elements are built once at the start; an update sets
// text through textContent and attributes, never markup, and visibility
// through the hidden attribute and classes, never a style.

import { createView, ViewError } from "./scene.js";
import * as stats from "./stats.js";

const MODEL_FORMAT = "cm2-panel-model 5";

// The sparkline's span, its most points, and its size in CSS pixels.
const SPARK_NS = 60_000_000_000n;
const SPARK_POINTS = 240;
const SPARK_WIDTH = 160;
const SPARK_HEIGHT = 32;

// The accent: the LEDs' red.
const ACCENT = "#ff3b2f";

const ORIGIN_TAGS = { counted: "counted by cm2", emulator: "emulator" };
const ORIGIN_WORDS = {
	machine: "the modeled machine's own state",
	counted: "counted by cm2: modeled work the real machine did not count",
	emulator: "about the emulator",
};
const SEP = " \u00b7 ";

main();

async function main() {
	let model;
	try {
		const response = await fetch("model.json", { cache: "no-store" });
		model = await response.json();
	} catch (error) {
		showBanner("The model description could not be loaded: " + error);
		return;
	}
	if (model.format !== MODEL_FORMAT) {
		showBanner("The model description is " + String(model.format) +
		    ", not " + MODEL_FORMAT + ".");
		return;
	}

	const page = buildPage(model);
	const view = startView(model, page);
	followSwitches(view);
	followRun(model, view, page);
}

// ---- Small helpers -----------------------------------------------------

function byId(id) {
	return document.getElementById(id);
}

function element(tag, className = "", text = "") {
	const node = document.createElement(tag);
	if (className !== "")
		node.className = className;
	if (text !== "")
		node.textContent = text;
	return node;
}

function showBanner(text) {
	const banner = byId("banner");
	banner.textContent = text;
	banner.hidden = false;
}

// A configuration value by key, or undefined.
function configValue(model, key) {
	const pair = model.machine.configuration.find(([k]) => k === key);
	return pair === undefined ? undefined : pair[1];
}

function formatBits(bits) {
	if (bits % 1048576 === 0)
		return bits / 1048576 + " Mbit";
	if (bits % 1024 === 0)
		return bits / 1024 + " Kbit";
	return bits + " bit";
}

// A description list's term and its text, appended to list; returns the
// text's element.
function addPair(list, term, text = "-") {
	list.append(element("dt", "", term));
	const value = element("dd", "", text);
	list.append(value);
	return value;
}

// ---- Building the page -------------------------------------------------

// Build every element the run updates, once, and return them.
function buildPage(model) {
	const page = {
		cards: [],
		figureRows: [],		// every table row a sample updates
		notClocked: [],		// the Activity tab's not-clocked rows
		glimpses: [],
		microcodeLines: [],
		diagnostics: {},
		activityLights: null,
		openTab: "machine",
	};
	buildTopBar(model);
	buildCards(model, page);
	buildMachineCard(model, page);
	buildMachineTab(model, page);
	buildActivityTab(model, page);
	buildMicrocodeTab(model, page);
	buildEvidence(model, page);
	buildDiagnostics(model, page);
	followControls(page);
	return page;
}

function buildTopBar(model) {
	const machine = model.machine;
	document.title = machine.title + " - cm2 front panel";
	byId("title").textContent = machine.title;
	const parts = [stats.formatCount(machine.processors) + " processors",
	    machine.sequencers + (machine.sequencers === 1 ? " sequencer" :
	    " sequencers"), formatBits(machine.memory_bits) + " each"];
	byId("identity").textContent = parts.join(SEP);
}

function fpuText(model) {
	const fpu = configValue(model, "fpu");
	if (fpu === undefined)
		return "";
	return fpu === "none" ? "no FPU" : "FPU " + fpu;
}

// One card per sequencer, numbered as the configuration numbers them.
function buildCards(model, page) {
	const cards = byId("cards");
	const level = stats.entryIndex(model, stats.NAMED.inputLevel);
	for (let s = 0; s < model.machine.sequencers; s++) {
		const card = element("div", "card");
		const head = element("p", "card-head");
		const dot = element("span", "dot");
		const name = element("span", "card-name", "sequencer " + s);
		const state = element("span", "card-state", "-");
		head.append(dot, name, state);
		card.append(head);

		const meterLine = element("p", "card-meter");
		const meter = element("meter");
		meter.min = 0;
		meter.max = level >= 0 ? model.statistics[level].full_scale : 1;
		const meterText = element("span", "card-level", "-");
		meterLine.append(element("span", "card-label", "in"), meter,
		    meterText);
		meterLine.hidden = level < 0;
		card.append(meterLine);

		const rates = element("p", "card-rates", "");
		card.append(rates);
		const macro = element("p", "card-macro", "-");
		card.append(macro);
		cards.append(card);
		page.cards.push({ dot, state, meter, meterText, meterLine, rates,
		    macro, card });
	}
}

function buildMachineCard(model, page) {
	const figures = byId("machine-figures");
	page.machineCard = {
		time: element("span", "mc-time", "machine time -"),
		cycles: element("span", "mc-cycles", ""),
		flops: element("span", "mc-flops", ""),
		busy: element("span", "mc-busy", ""),
	};
	figures.append(page.machineCard.time, page.machineCard.cycles,
	    page.machineCard.flops, page.machineCard.busy);
	const evidence = stats.evidence(model);
	const link = byId("evidence-link");
	link.append(element("span", "evidence-count", evidence.count +
	    " readings not established"), element("span", "evidence-go",
	    "Evidence \u203a"));
	link.hidden = evidence.count === 0;
}

// A row of figures for entry index and sequencer s, appended to table:
// its label with its origin's tag, its value (with a meter for a level
// with a full scale or a share), and its machine rate for a total.
function addFigureRow(model, page, table, index, s, label) {
	const entry = model.statistics[index];
	const row = element("tr");
	const labelCell = element("th", "", label);
	if (ORIGIN_TAGS[entry.origin] !== undefined)
		labelCell.append(" ", element("span", "tag",
		    ORIGIN_TAGS[entry.origin]));
	row.append(labelCell);
	const valueCell = element("td", "value");
	const meter = element("meter");
	meter.min = 0;
	meter.max = 1;
	meter.hidden = true;
	const text = element("span", "", "-");
	valueCell.append(meter, text);
	const machineCell = element("td", "value", "");
	row.append(valueCell, machineCell);
	row.title = entry.title + ": " + ORIGIN_WORDS[entry.origin];
	table.append(row);
	page.figureRows.push({ index, s, meter, text, machineCell });
}

// The table's head: the two rate columns, named once.
function addFigureHead(table) {
	const row = element("tr", "figures-head");
	row.append(element("th", ""), element("th", "value", "live /s"),
	    element("th", "value", "machine /s"));
	table.append(row);
}

// The rows of every entry of group, for each sequencer where an entry is
// scoped per sequencer, under a heading per sequencer.
function addGroupRows(model, page, table, group) {
	const indices = [];
	model.statistics.forEach((entry, i) => {
		if (entry.group === group)
			indices.push(i);
	});
	if (indices.length === 0)
		return false;
	addFigureHead(table);
	for (const i of indices) {
		if (model.statistics[i].scope === "machine")
			addFigureRow(model, page, table, i, 0,
			    model.statistics[i].title);
	}
	const scoped = indices.filter((i) =>
	    model.statistics[i].scope === "sequencer");
	if (scoped.length === 0)
		return true;
	for (let s = 0; s < model.machine.sequencers; s++) {
		const head = element("tr", "subhead");
		const cell = element("th", "", (group === "activity" ? "section " :
		    "sequencer ") + s);
		cell.colSpan = 3;
		head.append(cell);
		table.append(head);
		for (const i of scoped)
			addFigureRow(model, page, table, i, s,
			    model.statistics[i].title);
		if (group === "activity" && scoped.some((i) =>
		    model.statistics[i].name.startsWith(stats.NAMED.opPrefix)))
			addNotClockedRow(page, table, s);
	}
	return true;
}

// Section s's share of the window's cycles in which it was not clocked,
// the remainder of its opcode rows.
function addNotClockedRow(page, table, s) {
	const row = element("tr");
	row.append(element("th", "", "not clocked"));
	const valueCell = element("td", "value");
	const meter = element("meter");
	meter.min = 0;
	meter.max = 1;
	const text = element("span", "", "-");
	valueCell.append(meter, text);
	row.append(valueCell, element("td", "value", ""));
	table.append(row);
	page.notClocked.push({ s, meter, text });
}

function buildMachineTab(model, page) {
	const machine = model.machine;
	byId("machine-heading").textContent = machine.title + ", configuration " +
	    machine.configuration_sha256.slice(0, 12) + "\u2026";
	byId("machine-heading").title = machine.configuration_sha256;
	const list = byId("configuration");
	for (const [key, value] of machine.configuration) {
		let text = value;
		if (key === "memory-bits") {
			const bytes = BigInt(machine.processors) *
			    BigInt(machine.memory_bits) / 8n;
			text += " (" + stats.formatBytes(bytes) + " in all)";
		}
		addPair(list, key, text);
	}
	const microcode = byId("machine-microcode");
	for (let s = 0; s < machine.sequencers; s++)
		page.microcodeLines.push(addPair(microcode, "sequencer " + s,
		    "no glimpse yet"));
	const symbols = machine.symbols;
	addPair(microcode, "symbol file", !symbols.given ?
	    "none given: give one with -y to see names" :
	    (symbols.known ? "known" : "not a known file") + ", " +
	    symbols.sha256.slice(0, 12) + "\u2026");
	if (!addGroupRows(model, page, byId("machine-sequencers"), "sequencer"))
		byId("machine-sequencers").hidden = true;
}

function buildActivityTab(model, page) {
	const has = addGroupRows(model, page, byId("activity"), "activity");
	byId("activity").hidden = !has;
	page.activityLights = addPair(byId("activity-lights"),
	    "lights' mean duty");
	byId("activity-note").textContent = has ?
	    "Counted by cm2 over the last 2 s. An FPU operation is one " +
	    "arithmetic operation on one processor's operands." :
	    "This build counts no array activity.";
}

// Per sequencer: the run state, the store's identity, the address and
// its routine, the word there, the names' caveat and the feed of 32
// items, built empty.
function buildMicrocodeTab(model, page) {
	const holder = byId("glimpses");
	for (let s = 0; s < model.machine.sequencers; s++) {
		const block = element("div", "glimpse");
		const head = element("h3", "", "sequencer " + s);
		const state = element("span", "glimpse-state", "");
		head.append(" ", state);
		const identity = element("p", "glimpse-identity",
		    "no glimpse yet");
		const where = element("p", "glimpse-where");
		const address = element("span", "glimpse-address", "");
		const routine = element("span", "glimpse-routine", "");
		where.append(address, routine);
		const caveat = element("p", "glimpse-caveat", "");
		caveat.hidden = true;
		const warning = element("p", "glimpse-warning", "");
		warning.hidden = true;
		const word = element("pre", "glimpse-word", "");
		word.hidden = true;
		const unknown = element("p", "note", "This microcode is not a " +
		    "known image. cm2 recognizes a macroinstruction by a mark " +
		    "TMC's microcode puts on its dispatch calls, which this " +
		    "microcode may not carry.");
		unknown.hidden = true;
		const feed = element("ol", "feed");
		const items = [];
		for (let i = 0; i < stats.FEED_ITEMS; i++) {
			const item = element("li", "", "");
			item.hidden = true;
			feed.append(item);
			items.push(item);
		}
		block.append(head, identity, warning, where, caveat, word, feed,
		    unknown);
		holder.append(block);
		page.glimpses.push({ state, identity, warning, address, routine,
		    caveat, word, unknown, items });
	}
}

function buildEvidence(model, page) {
	const evidence = stats.evidence(model);
	const list = byId("readings");
	for (const reading of evidence.readings) {
		const item = element("li");
		item.append(element("span", "reading-name", reading.name), " ",
		    element("span", "reading-label", reading.label), " ",
		    element("span", "", reading.statement));
		list.append(item);
	}
	const knobs = byId("knobs");
	addPair(knobs, "strip order", evidence.knobs.strip_order);
	addPair(knobs, "rear faces mirrored", evidence.knobs.rear_mirrored ?
	    "yes" : "no");
	evidence.knobs.subcube_position.forEach((where, subcube) => {
		addPair(knobs, "subcube " + subcube, where.side + ", " +
		    (where.level === 0 ? "lower" : "upper") + " level, " +
		    (where.column === 0 ? "left" : "right") +
		    " column seen from the front");
	});
	if (!addGroupRows(model, page, byId("evidence-figures"), "evidence"))
		byId("evidence-figures").hidden = true;
}

function buildDiagnostics(model, page) {
	const list = byId("diagnostics");
	const d = page.diagnostics;
	d.seq = addPair(list, "last message");
	d.framesDropped = addPair(list, "frames dropped");
	d.samplesDropped = addPair(list, "samples and glimpses dropped");
	d.ignored = addPair(list, "frame events ignored", "0");
	d.held = addPair(list, "last frame held");
	d.cycle = addPair(list, "cycle");
	d.time = addPair(list, "modeled time");
	d.buffer = addPair(list, "drawing buffer");
	d.ratio = addPair(list, "pixel ratio");
	if (!addGroupRows(model, page, byId("emulator-figures"), "emulator"))
		byId("emulator-figures").hidden = true;
}

// ---- Controls ----------------------------------------------------------

function followControls(page) {
	const drawer = byId("drawer");
	const drawerButton = byId("drawer-button");
	const popover = byId("viewpop");
	const viewButton = byId("view-button");

	const setDrawer = (open) => {
		drawer.hidden = !open;
		drawerButton.setAttribute("aria-expanded", String(open));
		page.onDrawer?.();
	};
	const setPopover = (open) => {
		popover.hidden = !open;
		viewButton.setAttribute("aria-expanded", String(open));
	};
	page.openTab = "machine";
	const selectTab = (name) => {
		page.openTab = name;
		for (const tab of document.querySelectorAll("[role=tab]")) {
			const selected = tab.id === "tab-" + name;
			tab.setAttribute("aria-selected", String(selected));
			byId(tab.getAttribute("aria-controls")).hidden = !selected;
		}
		page.onDrawer?.();
	};

	drawerButton.addEventListener("click", () => setDrawer(drawer.hidden));
	byId("drawer-close").addEventListener("click", () => setDrawer(false));
	viewButton.addEventListener("click", () => setPopover(popover.hidden));
	for (const tab of document.querySelectorAll("[role=tab]"))
		tab.addEventListener("click", () =>
		    selectTab(tab.id.slice("tab-".length)));
	byId("evidence-link").addEventListener("click", () => {
		selectTab("evidence");
		setDrawer(true);
	});
	// Escape closes the topmost of the popover and the drawer.
	document.addEventListener("keydown", (event) => {
		if (event.key !== "Escape")
			return;
		if (!popover.hidden)
			setPopover(false);
		else if (!drawer.hidden)
			setDrawer(false);
	});
	page.drawerOpen = () => !drawer.hidden;
}

// ---- The view ----------------------------------------------------------

// Create the view, or show why it cannot be created and return null.
function startView(model, page) {
	const report = {
		drawingBuffer(width, height, ratio) {
			page.diagnostics.buffer.textContent = width + " x " + height;
			page.diagnostics.ratio.textContent = ratio.toFixed(2);
		},
		contextLost() {
			showBanner("The graphics context was lost, so the cabinet " +
			    "is no longer drawn; reload the page to draw it again.");
		},
		drawFailed(reason) {
			showBanner("Drawing the cabinet failed, so it is no longer " +
			    "drawn: " + reason);
		}
	};
	try {
		return createView(model, byId("scene"), report);
	} catch (error) {
		const reason = error instanceof ViewError ? error.message :
		    String(error);
		showBanner("The cabinet cannot be drawn: " + reason);
		return null;
	}
}

// The View popover's switches: the glow, checked by default, and the
// section tint. A browser may restore a switch's state on a reload, so
// the view takes the state it finds.
function followSwitches(view) {
	if (view === null)
		return;
	const glow = byId("glow");
	const tint = byId("tint");
	const apply = () => {
		view.setGlow(glow.checked);
		view.setTint(tint.checked);
	};
	glow.addEventListener("change", apply);
	tint.addEventListener("change", apply);
	apply();
}

// ---- The run -----------------------------------------------------------

// Open the event stream and follow the run. A frame whose duties are not
// one per light, or whose running names a sequencer the machine lacks, is
// ignored and counted, so the view never draws one. The final state
// closes the stream, so a tab left open never requests events from a
// later run on the same port.
function followRun(model, view, page) {
	const machine = model.machine;
	const run = {
		window: [],
		first: null,
		final: null,
		spark: [],
		frame: null,
		state: null,
		glimpse: [],
		feed: [],
		ignored: 0,
		duty: null,
		lastStatsAt: 0,
		connection: "connecting",
	};
	const update = () => showRun(model, page, run);
	page.onDrawer = update;
	update();

	const events = new EventSource("events");
	events.addEventListener("frame", (event) => {
		const frame = JSON.parse(event.data);
		const duty = decodeBase64(frame.duty);
		if (duty.length !== machine.lights ||
		    !Number.isInteger(frame.running) || frame.running < 0 ||
		    frame.running >= 2 ** machine.sequencers) {
			run.ignored += 1;
			return;
		}
		if (view !== null)
			view.setFrame(duty, frame.running);
		run.frame = frame;
		if (!frame.held)
			run.duty = stats.meanDuty(duty);
		showFrame(page, run);
		showBadge(model, run);
	});

	events.addEventListener("stats", (event) => {
		const sample = stats.decodeStats(JSON.parse(event.data));
		run.window = stats.admit(run.window, sample);
		run.first ??= sample;
		run.lastStatsAt = performance.now();
		const clock = stats.speed(model, run.window);
		if (clock !== null) {
			run.spark.push({ host: sample.host, mhz: clock.mhz });
			run.spark = run.spark.filter((p) =>
			    sample.host - p.host <= SPARK_NS).slice(-SPARK_POINTS);
		}
		update();
	});

	events.addEventListener("microcode", (event) => {
		const glimpse = JSON.parse(event.data);
		const s = glimpse.sequencer;
		if (!Number.isInteger(s) || s < 0 || s >= machine.sequencers)
			return;
		run.glimpse[s] = glimpse;
		run.feed[s] = stats.mergeFeed(run.feed[s] ?? null, glimpse);
		update();
	});

	events.addEventListener("state", (event) => {
		run.state = JSON.parse(event.data);
		if (run.state.state !== "running") {
			run.final = run.window[run.window.length - 1] ?? null;
			events.close();
		}
		update();
	});

	events.addEventListener("error", () => {
		if (run.state !== null && run.state.state !== "running")
			return;
		run.connection = events.readyState === EventSource.CLOSED ?
		    "disconnected" : "reconnecting";
		update();
	});
	events.addEventListener("open", () => {
		run.connection = "connected";
	});

	// Staleness is the one thing timed by the page's own clock.
	setInterval(() => showSpeed(model, run), 1000);
}

function decodeBase64(text) {
	const bytes = atob(text);
	const duty = new Uint8Array(bytes.length);
	for (let i = 0; i < bytes.length; i++)
		duty[i] = bytes.charCodeAt(i);
	return duty;
}

// Whether a sequencer runs, from the newer of the latest frame's mask and
// the newest sample's run states, by their cycles; true before either.
function anyRunning(model, run) {
	const index = stats.entryIndex(model, stats.NAMED.runState);
	const newest = run.window[run.window.length - 1];
	const sampleNewer = index >= 0 && newest !== undefined &&
	    (run.frame === null || newest.cycle > BigInt(run.frame.cycle));
	if (!sampleNewer)
		return run.frame === null || run.frame.running !== 0;
	for (let s = 0; s < model.machine.sequencers; s++) {
		if (stats.render(model, run.window, index, s).text === "running")
			return true;
	}
	return false;
}

// ---- Showing the run ---------------------------------------------------

function showRun(model, page, run) {
	showBadge(model, run);
	showSpeed(model, run);
	showCards(model, page, run);
	showMachineCard(model, page, run);
	showIdentity(model, run);
	showFrame(page, run);
	if (page.drawerOpen?.()) {
		showFigures(model, page, run);
		showMicrocode(model, page, run);
	}
}

function showBadge(model, run) {
	const badge = byId("badge");
	let word;
	let kind;
	if (run.state === null) {
		word = run.connection === "connecting" ? "connecting" :
		    run.connection;
		kind = "badge-idle";
	} else if (run.state.state === "running") {
		const running = anyRunning(model, run);
		word = running ? "running" : "idle";
		kind = running ? "badge-running" : "badge-idle";
	} else {
		word = run.state.state + (run.state.reason === "" ? "" :
		    SEP + run.state.reason);
		kind = "badge-ended";
	}
	badge.textContent = word;
	badge.className = "badge " + kind;
}

function showSpeed(model, run) {
	const ended = run.state !== null && run.state.state !== "running";
	const staleSeconds = ended || run.lastStatsAt === 0 ? 0 :
	    (performance.now() - run.lastStatsAt) / 1000;
	const clock = ended ? stats.average(model, run.first, run.final) :
	    stats.speed(model, run.window);
	const text = stats.caption(model, run.window, run.state, staleSeconds);
	const mhz = byId("mhz");
	mhz.textContent = clock === null ? "- MHz" : stats.formatMhz(clock.mhz);
	const dim = ended || staleSeconds >= 3 ||
	    text === "no sequencer is running";
	mhz.className = dim ? "mhz dim" : "mhz";
	mhz.title = "The effective clock: the rate the emulated machine's " +
	    "clock ticks at in host time, over the last 2 s; the machine's " +
	    "own clock is " + model.machine.clock_hz / 1e6 + " MHz.";
	byId("caption").textContent = text;
	drawSpark(model, run);
}

// The sparkline: the windowed MHz at each sample of the last minute, and
// a faint line at the configured clock.
function drawSpark(model, run) {
	const canvas = byId("spark");
	const ratio = window.devicePixelRatio || 1;
	const width = Math.round(SPARK_WIDTH * ratio);
	const height = Math.round(SPARK_HEIGHT * ratio);
	if (canvas.width !== width || canvas.height !== height) {
		canvas.width = width;
		canvas.height = height;
	}
	const context = canvas.getContext("2d");
	if (context === null)
		return;
	context.clearRect(0, 0, width, height);
	const configured = model.machine.clock_hz / 1e6;
	let top = configured * 1.25;
	for (const point of run.spark)
		top = Math.max(top, point.mhz);
	const y = (mhz) => height - 1 - (height - 2) * mhz / top;

	context.strokeStyle = "rgba(255, 255, 255, 0.25)";
	context.lineWidth = ratio;
	context.setLineDash([3 * ratio, 3 * ratio]);
	context.beginPath();
	context.moveTo(0, y(configured));
	context.lineTo(width, y(configured));
	context.stroke();
	context.setLineDash([]);

	if (run.spark.length < 2)
		return;
	const newest = run.spark[run.spark.length - 1].host;
	const x = (host) => width - 1 -
	    (width - 2) * Number(newest - host) / Number(SPARK_NS);
	context.strokeStyle = ACCENT;
	context.lineWidth = 1.5 * ratio;
	context.beginPath();
	run.spark.forEach((point, i) => {
		if (i === 0)
			context.moveTo(x(point.host), y(point.mhz));
		else
			context.lineTo(x(point.host), y(point.mhz));
	});
	context.stroke();
}

function showCards(model, page, run) {
	const runState = stats.entryIndex(model, stats.NAMED.runState);
	const level = stats.entryIndex(model, stats.NAMED.inputLevel);
	const words = stats.entryIndex(model, stats.NAMED.inputWords);
	const macros = stats.entryIndex(model, stats.NAMED.macroinstructions);
	page.cards.forEach((card, s) => {
		const state = runState >= 0 ?
		    stats.render(model, run.window, runState, s).text : "-";
		card.state.textContent = state;
		card.dot.className = "dot dot-" + (state === "-" ? "none" : state);
		if (level >= 0) {
			const shown = stats.render(model, run.window, level, s);
			card.meter.value = shown.kind === "level" ? shown.value : 0;
			card.meterText.textContent = shown.kind === "level" ?
			    String(shown.value) : "-";
			card.meterLine.title = "words waiting in the input FIFO, " +
			    "of " + model.statistics[level].full_scale +
			    "; the modeled machine's own state";
		}
		const rates = [];
		const tips = [];
		for (const [index, unit] of [[words, "words/s"],
		    [macros, "macroinstructions/s"]]) {
			if (index < 0)
				continue;
			const r = stats.render(model, run.window, index, s);
			rates.push(stats.formatRate(r.live ?? null) + " " + unit);
			tips.push(model.statistics[index].title + ": " +
			    stats.formatRate(r.machine ?? null) + " " + unit +
			    " at the machine's speed; " +
			    ORIGIN_WORDS[model.statistics[index].origin]);
		}
		card.rates.textContent = rates.join(SEP);
		card.rates.title = tips.join("\n");
		card.rates.hidden = rates.length === 0;
		card.macro.textContent = macroText(run.glimpse[s]);
	});
}

// A card's last line: the newest macroinstruction of the latest glimpse.
function macroText(glimpse) {
	if (glimpse === undefined)
		return "-";
	const newest = glimpse.feed[0];
	if (newest === undefined)
		return "no macroinstruction yet";
	return newest.name !== undefined ? newest.name : "code " + newest.code;
}

function showMachineCard(model, page, run) {
	const card = page.machineCard;
	const newest = run.window[run.window.length - 1];
	card.time.textContent = "machine time " + (newest === undefined ? "-" :
	    stats.formatTime(newest.time));
	const d = stats.derived(model, run.window);
	if (d.cycles !== undefined) {
		card.cycles.textContent = stats.formatRate(d.cycles.live) +
		    " microcycles/s";
		card.cycles.title = stats.formatRate(d.cycles.machine) +
		    " microcycles/s at the machine's speed";
	} else {
		card.cycles.textContent = "- microcycles/s";
	}
	card.flops.hidden = d.mflops === undefined;
	if (d.mflops !== undefined) {
		card.flops.textContent = formatMflops(d.mflops.live) +
		    " MFLOPS" + SEP + formatMflops(d.mflops.machine) +
		    " at machine speed";
		card.flops.title = "Counted by cm2: one FPU operation is one " +
		    "arithmetic operation on one processor's operands.";
	}
	card.busy.hidden = d.busy === undefined;
	if (d.busy !== undefined) {
		card.busy.textContent = "array busy " +
		    stats.formatShare(d.busy);
		card.busy.title = "Counted by cm2: the share of possible " +
		    "section-cycles whose opcode is not nop.";
	}
}

function formatMflops(value) {
	return value === null ? "-" : stats.formatRate(value);
}

// What a frame changes besides the view: the Diagnostics tab's lines and
// the lights' mean duty.
function showFrame(page, run) {
	const d = page.diagnostics;
	d.ignored.textContent = String(run.ignored);
	if (run.frame === null)
		return;
	d.seq.textContent = String(run.frame.seq);
	d.framesDropped.textContent = String(run.frame.dropped);
	d.held.textContent = run.frame.held ? "yes" : "no";
	d.cycle.textContent = stats.formatCount(run.frame.cycle);
	d.time.textContent = stats.formatTime(run.frame.time_ns);
	const newest = run.window[run.window.length - 1];
	if (newest !== undefined)
		d.samplesDropped.textContent = String(newest.dropped);
	page.activityLights.textContent = run.duty === null ? "-" :
	    stats.formatShare(run.duty);
}

// The drawer's tables: every row of every entry, by its kind.
function showFigures(model, page, run) {
	for (const row of page.figureRows) {
		const shown = stats.render(model, run.window, row.index, row.s);
		row.meter.hidden = true;
		row.machineCell.textContent = "";
		if (shown.kind === "level" && shown.fraction !== null) {
			row.meter.value = shown.fraction;
			row.meter.hidden = false;
		} else if (shown.kind === "share" && shown.share !== null) {
			row.meter.value = Math.min(shown.share, 1);
			row.meter.hidden = false;
		} else if (shown.kind === "rate") {
			row.machineCell.textContent =
			    stats.formatRate(shown.machine);
		}
		row.text.textContent = shown.text;
	}
	const notClocked = stats.derived(model, run.window).notClocked;
	for (const row of page.notClocked) {
		const part = notClocked === undefined ? null : notClocked[row.s];
		row.meter.value = part === null ? 0 : Math.max(0, part);
		row.text.textContent = stats.formatShare(part);
	}
}

// The store's identity as one line.
function identityText(glimpse) {
	if (!glimpse.identified)
		return "control store not identified";
	if (!glimpse.known)
		return "unknown control store, digest " +
		    glimpse.digest.slice(0, 12) + "\u2026";
	return "microcode " + glimpse.version + ", " + glimpse.release + ", " +
	    glimpse.layout + " layout, dispatch cycle " + glimpse.dispatch_cycle;
}

// Why the names may not match the store, or "" when they do.
function caveatText(model, glimpse) {
	if (!model.machine.symbols.given)
		return "no symbol file: give one with -y to see names";
	if (glimpse.other_build)
		return "names may not match: the symbol file is of another build";
	if (!glimpse.identified)
		return "names may not match: the store is not identified";
	if (!glimpse.known)
		return "names may not match: the store is not a known image";
	if (!model.machine.symbols.known)
		return "names may not match: the symbol file is not a known file";
	return "";
}

// The image's own warnings: built for another model than the machine's,
// or a layout the configured FPUs contradict; "" when neither applies.
function warningText(model, glimpse) {
	const warnings = [];
	if (glimpse.known && glimpse.model !== configValue(model, "model"))
		warnings.push("this image is built for " + glimpse.model);
	if (glimpse.other_layout)
		warnings.push("the configured FPUs contradict this image's " +
		    glimpse.layout + " layout");
	return warnings.length === 0 ? "" : "\u26a0 " + warnings.join("; ");
}

// The top bar's second line: the FPU and sequencer 0's microcode, or
// "sequencers differ" when the glimpses' identities differ.
function showIdentity(model, run) {
	const first = run.glimpse[0];
	let microcode = "no microcode started";
	if (run.glimpse.some((g) => g !== undefined && first !== undefined &&
	    identityText(g) !== identityText(first)))
		microcode = "sequencers differ";
	else if (first !== undefined && first.identified)
		microcode = identityText(first);
	byId("identity-more").textContent = [fpuText(model), microcode]
	    .filter((t) => t !== "").join(SEP);
}

function showMicrocode(model, page, run) {
	page.glimpses.forEach((view, s) => {
		const glimpse = run.glimpse[s];
		if (glimpse === undefined)
			return;
		page.microcodeLines[s].textContent = identityText(glimpse);
		view.state.textContent = glimpse.state;
		view.identity.textContent = identityText(glimpse);
		view.address.textContent = glimpse.address.toString(16)
		    .padStart(4, "0");
		view.routine.textContent = glimpse.routine;
		const caveat = caveatText(model, glimpse);
		view.caveat.textContent = caveat;
		view.caveat.hidden = caveat === "";
		const warning = warningText(model, glimpse);
		view.warning.textContent = warning;
		view.warning.hidden = warning === "";
		view.word.textContent = glimpse.word;
		view.word.hidden = glimpse.word === "";
		view.unknown.hidden = !glimpse.identified || glimpse.known;
		const feed = run.feed[s] ?? { items: [] };
		view.items.forEach((item, i) => {
			const entry = feed.items[i];
			item.hidden = entry === undefined;
			if (entry === undefined)
				return;
			if (entry.gap !== undefined) {
				item.className = "feed-gap";
				item.textContent = stats.formatCount(entry.gap) +
				    " macroinstructions not shown";
			} else if (entry.name !== undefined) {
				item.className = "";
				item.textContent = entry.name;
			} else {
				item.className = "feed-code";
				item.textContent = "code " + entry.code;
			}
		});
	});
}
