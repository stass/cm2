// SPDX-License-Identifier: BSD-2-Clause
//
// The camera's tests: the page's own placeCamera() and its helpers
// (web/orbit.js), run under JavaScriptCore's shell by test-panel.rb.
//
//     jsc -m tools/panel/test-orbit.js -- MODEL_JSON
//
// MODEL_JSON is the model.json of a machine, written by the viewer's
// layout. The driver places the camera over a grid of orbit states, and
// at both sides of every azimuth where the elevation floor changes slope,
// once with the room as built and once with its rings turned by -20
// degrees so that an arc and its ramps cross 0. For every placement it
// checks, against distances computed here without the clamp, that the
// camera stays inside the room brought in by the margin m and at least m
// from the enclosure, every box solid and every ring; and that a small
// step of the controls moves the camera by no more than a bound derived
// from the placement's steps. It then checks five placements worked out
// by hand, nearPlane(), and that the display's screen lies in the start
// view's frustum at five canvas aspects.
//
// It prints one line per failure, then "ok N" with N the placements
// checked; test-panel.rb passes it when the output is exactly
// "ok 12000".

import {
	angleBetween, arcDegrees, elevationFloor, nearPlane, orbitTarget,
	placeCamera, ringClearance, startState, verticalFov
} from "./web/orbit.js";

const RADIANS_PER_DEGREE = Math.PI / 180;
// Distances are compared with this much slack, far below a millimetre,
// for floating point: a camera held on a face of the bounds lies exactly
// m from the wall behind it.
const SLACK = 1e-9;

const AZIMUTHS = Array.from({ length: 72 }, (_, i) => i * 5);
const ELEVATIONS = Array.from({ length: 15 }, (_, i) => -10 + i * 5);
const DISTANCES = [0.5, 1, 2, 5.2, 9];
// The step of the controls whose motion is bounded, and how far below an
// azimuth where the floor changes slope the extra placements go, so that
// the step from there crosses it.
const STEP_DEG = 0.05;
const BELOW_SLOPE_CHANGE_DEG = 0.025;

function fail(text) {
	print("FAIL: " + text);
}

const model = JSON.parse(read(arguments[0]));
let placements = checkPlacements(model, "as built");
placements += checkPlacements(turnRings(model, -20), "rings turned -20");
checkWorkedExample(model);
checkNearPlane(model);
checkStartFrustum(model);
print("ok " + placements);

// ---- Placements ------------------------------------------------------

// Place the camera over the grid of states and at the floor's slope
// changes, and check each placement and the steps from it. Returns the
// number of placements checked.
function checkPlacements(model, label) {
	const bound = motionBound(model);
	const azimuths = AZIMUTHS.slice();
	for (const azimuth of slopeChanges(model))
		azimuths.push(azimuth - BELOW_SLOPE_CHANGE_DEG);

	let count = 0;
	for (const azimuth_deg of azimuths) {
		for (const elevation_deg of ELEVATIONS) {
			for (const distance_m of DISTANCES) {
				const state = { azimuth_deg, elevation_deg,
				    distance_m };
				const where = label + " at " +
				    JSON.stringify(state);
				checkClearance(model, state, where);
				checkSteps(model, state, bound, where);
				count += 1;
			}
		}
	}
	return count;
}

// The azimuths where a ring's floor changes slope: the start and end of
// its ramp before the grown arc, and of its ramp after it.
function slopeChanges(model) {
	const ramp = model.room.camera.elevation_ramp_deg;
	const azimuths = [];
	for (const ring of rings(model)) {
		const { deltaDeg } = ringClearance(model, ring);
		const start = ring.start_deg - deltaDeg;
		const end = ring.start_deg + arcDegrees(ring) + deltaDeg;
		azimuths.push(start - ramp, start, end, end + ramp);
	}
	return azimuths.map((a) => ((a % 360) + 360) % 360);
}

// The camera inside the room brought in by m, and at least m from the
// enclosure, every box solid and every ring.
function checkClearance(model, state, where) {
	const camera = model.room.camera;
	const m = camera.margin_m;
	const p = placeCamera(model, state).position;
	const room = model.room.box;

	for (let k = 0; k < 3; k++) {
		const inside = p[k] >= room.min[k] + m - SLACK &&
		    p[k] <= room.max[k] - m + SLACK;
		if (!inside)
			fail(where + ": camera " + p + " within m of the room");
	}
	const toEnclosure = distanceToBox(p, model.cabinet.enclosure);
	if (toEnclosure < m - SLACK)
		fail(where + ": camera " + toEnclosure + " m from the enclosure");
	for (const solid of model.room.solids) {
		const clearance = solid.kind === "ring" ?
		    distanceToRing(p, solid) : distanceToBox(p, solid);
		if (clearance < m - SLACK)
			fail(where + ": camera " + clearance + " m from " +
			    solid.name);
	}
}

// A step of STEP_DEG in elevation moves the camera at most K times the
// step, and one in azimuth at most K (1 + s) times it, in radians.
function checkSteps(model, state, bound, where) {
	const [, highest] = model.room.camera.elevation_deg;
	const stepRadians = STEP_DEG * RADIANS_PER_DEGREE;
	const before = placeCamera(model, state).position;

	const up = state.elevation_deg + STEP_DEG <= highest ? STEP_DEG :
	    -STEP_DEG;
	const raised = placeCamera(model, { ...state,
	    elevation_deg: state.elevation_deg + up }).position;
	const raisedBy = distance(before, raised);
	if (raisedBy > bound.k * stepRadians + SLACK)
		fail(where + ": an elevation step moved the camera " + raisedBy +
		    " m, past " + bound.k * stepRadians);

	const turned = placeCamera(model, { ...state,
	    azimuth_deg: state.azimuth_deg + STEP_DEG }).position;
	const turnedBy = distance(before, turned);
	const turnBound = bound.k * (1 + bound.slope) * stepRadians;
	if (turnedBy > turnBound + SLACK)
		fail(where + ": an azimuth step moved the camera " + turnedBy +
		    " m, past " + turnBound);
}

// K = D (1 + D / h) and the floor's steepest slope s, from the
// placement's steps. A camera at its requested distance d moves d |du|
// for a change du of its ray; one held on a face at distance t from T,
// whose plane lies h_f from T, moves along the face by at most
// t (1 + t / h_f) |du|, which is at most K |du|, with D the greatest
// distance from T to a corner of the bounds and h the least distance from
// T to the plane of a face of the bounds or of the grown enclosure. An
// elevation step moves the ray by at most the step, since the floor only
// raises the elevation; an azimuth step by at most (1 + s) times it, the
// floor rising by at most s times the step.
function motionBound(model) {
	const camera = model.room.camera;
	const m = camera.margin_m;
	const target = orbitTarget(model);
	const bounds = camera.bounds;
	const enclosure = model.cabinet.enclosure;

	let farthest = 0;
	for (const x of [bounds.min[0], bounds.max[0]]) {
		for (const y of [bounds.min[1], bounds.max[1]]) {
			for (const z of [bounds.min[2], bounds.max[2]]) {
				farthest = Math.max(farthest,
				    distance(target, [x, y, z]));
			}
		}
	}
	let nearest = Infinity;
	for (let k = 0; k < 3; k++) {
		nearest = Math.min(nearest, target[k] - bounds.min[k],
		    bounds.max[k] - target[k], target[k] - (enclosure.min[k] - m),
		    enclosure.max[k] + m - target[k]);
	}
	let slope = 0;
	const lowest = camera.elevation_deg[0];
	for (const ring of rings(model)) {
		const { thetaDeg } = ringClearance(model, ring);
		slope = Math.max(slope, (thetaDeg - lowest) /
		    camera.elevation_ramp_deg);
	}
	return { k: farthest * (1 + farthest / nearest), slope };
}

// ---- Distances, computed without the clamp ---------------------------

function distance(a, b) {
	return Math.hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
}

function clamp(value, low, high) {
	return Math.min(Math.max(value, low), high);
}

// The distance from a point to a box: to the box's point nearest it,
// found by clamping the point into the box.
function distanceToBox(p, box) {
	const nearest = [0, 1, 2].map((k) => clamp(p[k], box.min[k],
	    box.max[k]));
	return distance(p, nearest);
}

// The distance from a point to a ring: its nearest point has the point's
// angle clamped to the arc, measured around the circle from the arc's
// centre, the point's radius along that angle clamped to the ring's
// radii, and the point's height clamped to the ring's heights. That is
// exact for an arc under 180 degrees, where the sector is convex.
function distanceToRing(p, ring) {
	const arc = arcDegrees(ring);
	const centre = ring.start_deg + arc / 2;
	const angle = Math.atan2(p[0], p[2]) / RADIANS_PER_DEGREE;
	const offset = clamp(signedAngle(angle, centre), -arc / 2, arc / 2);
	const nearestAngle = (centre + offset) * RADIANS_PER_DEGREE;
	const along = p[0] * Math.sin(nearestAngle) +
	    p[2] * Math.cos(nearestAngle);
	const radius = clamp(along, ring.inner_radius_m, ring.outer_radius_m);
	const nearest = [radius * Math.sin(nearestAngle),
	    clamp(p[1], ring.min_y, ring.max_y), radius * Math.cos(nearestAngle)];
	return distance(p, nearest);
}

// The angle from b to a, -180 to 180 degrees.
function signedAngle(aDeg, bDeg) {
	const difference = (((aDeg - bDeg) % 360) + 360) % 360;
	return difference > 180 ? difference - 360 : difference;
}

function rings(model) {
	return model.room.solids.filter((solid) => solid.kind === "ring");
}

// A copy of the model whose rings are turned about the vertical axis.
function turnRings(model, byDeg) {
	const turned = JSON.parse(JSON.stringify(model));
	for (const ring of rings(turned)) {
		ring.start_deg = (((ring.start_deg + byDeg) % 360) + 360) % 360;
		ring.end_deg = (((ring.end_deg + byDeg) % 360) + 360) % 360;
	}
	return turned;
}

// ---- The worked example ----------------------------------------------

// Five placements worked out by hand, to three decimals: the floor, the
// elevation used, where the ray leaves the grown enclosure and the
// bounds, the distance and the position.
function checkWorkedExample(model) {
	const rows = [
		{ state: [-38, 10, 5.2], floor: -10, elevation: 10, leave: 1.045,
		  stop: 8.118, distance: 5.2, position: [-3.153, 1.690, 4.035] },
		{ state: [-38, 10, 9], floor: -10, elevation: 10, leave: 1.045,
		  stop: 8.118, distance: 8.118, position: [-4.922, 2.197, 6.300] },
		{ state: [8, 0, 5], floor: 4.168, elevation: 4.168, leave: 0.821,
		  stop: 6.379, distance: 5, position: [0.694, 1.151, 4.938] },
		{ state: [60, 0, 5], floor: 12.907, elevation: 12.907,
		  leave: 0.961, stop: 4.383, distance: 4.383,
		  position: [3.700, 1.767, 2.136] },
		{ state: [60, 30, 5], floor: 12.907, elevation: 30, leave: 1.081,
		  stop: 3.725, distance: 3.725, position: [2.794, 2.650, 1.613] }
	];
	for (const row of rows) {
		const [azimuth_deg, elevation_deg, distance_m] = row.state;
		const placed = placeCamera(model, { azimuth_deg, elevation_deg,
		    distance_m });
		const got = [placed.floorDeg, placed.elevationDeg, placed.leave,
		    placed.stop, placed.distance, ...placed.position];
		const expected = [row.floor, row.elevation, row.leave, row.stop,
		    row.distance, ...row.position];
		if (got.some((value, i) => Math.abs(value - expected[i]) > 1e-3))
			fail("worked example " + row.state + ": got " +
			    got.map((v) => v.toFixed(3)) + ", expected " +
			    expected);
	}

	const body = rings(model).find((ring) => ring.name === "DataVault");
	const { thetaDeg, deltaDeg } = ringClearance(model, body);
	if (Math.abs(thetaDeg - 12.907) > 1e-3 ||
	    Math.abs(deltaDeg - 3.185) > 1e-3)
		fail("worked example: the DataVault's floor " + thetaDeg +
		    " and grown angle " + deltaDeg + ", not 12.907 and 3.185");
	// The azimuth is printed to three decimals and the ramp's slope is
	// 2.291, so the floor there is 0 within 0.002.
	if (Math.abs(elevationFloor(model, 6.180)) > 0.002)
		fail("worked example: the ramp does not reach 0 at 6.180 degrees");
	if (angleBetween(350, 10) !== 20)
		fail("angleBetween(350, 10) is not 20");
}

// ---- The near plane and the start view -------------------------------

// nearPlane() against its formula, and its corners within m of the
// camera, at the fields verticalFov() gives.
function checkNearPlane(model) {
	const m = model.room.camera.margin_m;
	for (const aspect of [0.5, 0.75, 1, 16 / 9, 3]) {
		const fov = verticalFov(model, aspect);
		const t = Math.tan(fov * RADIANS_PER_DEGREE / 2);
		const near = nearPlane(model, fov, aspect);
		const formula = 0.9 * m /
		    Math.sqrt(1 + t * t * (1 + aspect * aspect));
		const corner = near * Math.hypot(1, t, t * aspect);
		if (Math.abs(near - formula) > 1e-12 || corner > m)
			fail("near plane at aspect " + aspect + ": " + near +
			    ", formula " + formula + ", corner at " + corner);
		const horizontal = 2 * Math.atan(t * aspect) / RADIANS_PER_DEGREE;
		if (horizontal < model.room.camera.min_hfov_deg - 1e-9)
			fail("aspect " + aspect + ": horizontal field " +
			    horizontal);
	}
}

// At the start view, 121 points spread over the display's screen lie
// inside the camera's frustum at canvas aspects 0.5 to 3.
function checkStartFrustum(model) {
	const display = model.room.solids.find((s) => s.name === "display");
	if (display === undefined || display.face_materials["-x"] !== "screen") {
		fail("no display solid with its screen on its -x face");
		return;
	}
	const placed = placeCamera(model, startState(model));
	const forward = unit(subtract(placed.target, placed.position));
	const right = unit(cross(forward, [0, 1, 0]));
	const up = cross(right, forward);

	for (const aspect of [0.5, 0.75, 1, 16 / 9, 3]) {
		const halfHeight = Math.tan(verticalFov(model, aspect) *
		    RADIANS_PER_DEGREE / 2);
		const near = nearPlane(model, verticalFov(model, aspect), aspect);
		let outside = 0;
		for (const point of screenPoints(display)) {
			const v = subtract(point, placed.position);
			const depth = dot(v, forward);
			const halfWidth = halfHeight * aspect;
			if (depth <= near ||
			    Math.abs(dot(v, up)) > halfHeight * depth ||
			    Math.abs(dot(v, right)) > halfWidth * depth)
				outside += 1;
		}
		if (outside > 0)
			fail("start view at aspect " + aspect + ": " + outside +
			    " of 121 points of the display's screen outside " +
			    "the frustum");
	}
}

// 11 by 11 points spread over the display's -x face, its screen.
function screenPoints(display) {
	const points = [];
	const [, y0, z0] = display.min;
	const [, y1, z1] = display.max;
	for (let i = 0; i <= 10; i++) {
		for (let j = 0; j <= 10; j++) {
			points.push([display.min[0], y0 + (y1 - y0) * i / 10,
			    z0 + (z1 - z0) * j / 10]);
		}
	}
	return points;
}

function subtract(a, b) {
	return [a[0] - b[0], a[1] - b[1], a[2] - b[2]];
}

function dot(a, b) {
	return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

function cross(a, b) {
	return [a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
	    a[0] * b[1] - a[1] * b[0]];
}

function unit(a) {
	const length = Math.hypot(a[0], a[1], a[2]);
	return [a[0] / length, a[1] / length, a[2] / length];
}
