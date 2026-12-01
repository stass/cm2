// SPDX-License-Identifier: BSD-2-Clause
//
// The camera's placement: pure functions of the orbit's state and the
// model description's geometry, on plain arrays. The page's controls
// change the state; placeCamera() alone turns it into a position.
//
// The orbit's state is an azimuth (degrees, around the vertical axis from
// +z toward +x), an elevation (degrees above the horizontal) and a
// requested distance (metres). The camera always looks at T, the centre
// of the cabinet's enclosure, from a point on the ray that leaves T in
// the state's direction. It must stay at least the margin m from every
// surface of the room and never jump, and it does so by construction, in
// two ways, one for each kind of solid the model has:
//
// - Box solids, the walls, the floor and the ceiling are kept away by the
//   camera's bounds, a box in model.json that lies m inside the room and
//   that every box solid stays m outside. The camera never goes past the
//   point where its ray leaves the bounds.
// - Rings, the DataVault's body and base around the cabinet, are passed
//   over: the elevation is raised to a floor that keeps the ray from T
//   above each ring grown by m, ramping up over elevation_ramp_deg of
//   azimuth before the ring's arc and down after it.
//
// The cabinet itself is kept away by never placing the camera closer
// than where the ray leaves the enclosure grown by m. The viewer's layout
// conditions (scene.rb, check_room()) make that point nearer than the
// bounds' exit on every ray the controls reach, so the interval between
// them is never empty. Each step is continuous in the state, so the
// position is too: a small motion of the controls moves the camera a
// little, which tools/panel/test-orbit.js checks against a bound derived
// from these steps.

const RADIANS_PER_DEGREE = Math.PI / 180;

// The orbit's target: the centre of the cabinet's enclosure.
export function orbitTarget(model) {
	const { min, max } = model.cabinet.enclosure;
	return [0, 1, 2].map((k) => (min[k] + max[k]) / 2);
}

// The enclosure grown by the margin on every side: no camera stands
// inside it.
export function grownEnclosure(model) {
	const m = model.room.camera.margin_m;
	const { min, max } = model.cabinet.enclosure;
	return { min: min.map((v) => v - m), max: max.map((v) => v + m) };
}

// The arc of a ring from its start to its end, in degrees. Angles are
// taken modulo 360, so an arc may cross 0: 355 to 85 is 90 degrees.
export function arcDegrees(ring) {
	return positiveModulo(ring.end_deg - ring.start_deg, 360);
}

// The angle between two azimuths around the circle, 0 to 180 degrees.
export function angleBetween(aDeg, bDeg) {
	const difference = positiveModulo(aDeg - bDeg, 360);
	return difference > 180 ? 360 - difference : difference;
}

// What a ring asks of the elevation. thetaDeg is the lowest elevation at
// which the ray from T passes above the ring grown by m at every radius
// the grown ring covers: through its top's near edge, at radius r1 - m,
// when that top is above T, and through its far edge, at r2 + m, when it
// is below. The grown arc is the ring's arc widened at each end by the
// angle deltaDeg, which covers m at every radius from r1 - m out (the
// layout conditions keep r1 above 2m, so the angle is defined).
export function ringClearance(model, ring) {
	const m = model.room.camera.margin_m;
	const targetY = orbitTarget(model)[1];
	const r1 = ring.inner_radius_m;
	const r2 = ring.outer_radius_m;
	const top = ring.max_y + m;
	const deltaDeg = Math.asin(m / (r1 - m)) / RADIANS_PER_DEGREE;
	const rho = top >= targetY ? r1 - m : r2 + m;
	const thetaDeg = Math.atan((top - targetY) / rho) / RADIANS_PER_DEGREE;
	const arc = arcDegrees(ring);

	return {
		thetaDeg,
		deltaDeg,
		centreDeg: ring.start_deg + arc / 2,
		halfWidthDeg: arc / 2 + deltaDeg
	};
}

// The lowest elevation the camera may take at an azimuth: the greatest of
// the elevation range's lowest and every ring's floor. A ring's floor is
// its thetaDeg over its grown arc, and outside the arc falls linearly to
// the lowest elevation over elevation_ramp_deg of azimuth, so the floor is
// continuous and piecewise linear in the azimuth.
export function elevationFloor(model, azimuthDeg) {
	const camera = model.room.camera;
	const lowest = camera.elevation_deg[0];
	let floor = lowest;

	for (const ring of model.room.solids) {
		if (ring.kind !== "ring")
			continue;
		const clearance = ringClearance(model, ring);
		const beyondArc = Math.max(0, angleBetween(azimuthDeg,
		    clearance.centreDeg) - clearance.halfWidthDeg);
		const ramp = Math.min(1, beyondArc / camera.elevation_ramp_deg);
		const ringFloor = clearance.thetaDeg -
		    (clearance.thetaDeg - lowest) * ramp;
		floor = Math.max(floor, ringFloor);
	}
	return floor;
}

// How far the unit ray from origin, a point inside the box, goes before
// it leaves the box: the nearest of the planes it heads toward.
export function rayExit(origin, ray, box) {
	let exit = Infinity;

	for (let k = 0; k < 3; k++) {
		if (ray[k] === 0)
			continue;
		const plane = ray[k] > 0 ? box.max[k] : box.min[k];
		exit = Math.min(exit, (plane - origin[k]) / ray[k]);
	}
	return exit;
}

// The camera's position for an orbit state { azimuth_deg, elevation_deg,
// distance_m }, and the values that decided it: the elevation floor and
// the elevation used, the ray, where the ray leaves the grown enclosure
// and the bounds, and the distance used.
export function placeCamera(model, state) {
	const camera = model.room.camera;
	const target = orbitTarget(model);

	const floorDeg = elevationFloor(model, state.azimuth_deg);
	const elevationDeg = Math.max(state.elevation_deg, floorDeg);
	const azimuth = state.azimuth_deg * RADIANS_PER_DEGREE;
	const elevation = elevationDeg * RADIANS_PER_DEGREE;
	const ray = [
		Math.cos(elevation) * Math.sin(azimuth),
		Math.sin(elevation),
		Math.cos(elevation) * Math.cos(azimuth)
	];

	const leave = rayExit(target, ray, grownEnclosure(model));
	const stop = rayExit(target, ray, camera.bounds);
	const distance = Math.min(Math.max(state.distance_m, leave), stop);

	return {
		position: target.map((t, k) => t + distance * ray[k]),
		target, floorDeg, elevationDeg, ray, leave, stop, distance
	};
}

// The vertical field of view for a canvas of an aspect (width over
// height): fov_deg, or more on a canvas so narrow that the horizontal
// field would fall below min_hfov_deg.
export function verticalFov(model, aspect) {
	const camera = model.room.camera;
	const halfWidth = Math.tan(camera.min_hfov_deg * RADIANS_PER_DEGREE /
	    2);
	const fromWidth = 2 * Math.atan(halfWidth / aspect) /
	    RADIANS_PER_DEGREE;
	return Math.max(camera.fov_deg, fromWidth);
}

// The near plane's distance, so that its corners, its farthest points
// from the camera, stay within 0.9 times the margin m of the camera: the
// camera is m from every surface, so the near plane crosses none.
export function nearPlane(model, verticalFovDeg, aspect) {
	const m = model.room.camera.margin_m;
	const halfHeight = Math.tan(verticalFovDeg * RADIANS_PER_DEGREE / 2);
	return 0.9 * m /
	    Math.sqrt(1 + halfHeight * halfHeight * (1 + aspect * aspect));
}

// The orbit's start state, a copy of model.json's.
export function startState(model) {
	return { ...model.room.camera.start };
}

// The state after a turn of the orbit, the elevation clamped to its
// range. The requested elevation persists while the floor holds the
// camera higher, so the camera comes back down past a ring.
export function turnOrbit(model, state, azimuthDeg, elevationDeg) {
	const [lowest, highest] = model.room.camera.elevation_deg;
	return {
		azimuth_deg: positiveModulo(state.azimuth_deg + azimuthDeg,
		    360),
		elevation_deg: clamp(state.elevation_deg + elevationDeg, lowest,
		    highest),
		distance_m: state.distance_m
	};
}

// The state after a zoom: the requested distance becomes the camera's
// present distance times factor, clamped to its range, so a zoom always
// moves the camera from where it is.
export function zoomOrbit(model, state, presentDistance, factor) {
	const [nearest, farthest] = model.room.camera.distance_m;
	return {
		azimuth_deg: state.azimuth_deg,
		elevation_deg: state.elevation_deg,
		distance_m: clamp(presentDistance * factor, nearest, farthest)
	};
}

function clamp(value, low, high) {
	return Math.min(Math.max(value, low), high);
}

function positiveModulo(value, modulus) {
	return ((value % modulus) + modulus) % modulus;
}
