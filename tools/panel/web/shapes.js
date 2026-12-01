// SPDX-License-Identifier: BSD-2-Clause
//
// The checks of a model description's numbers that the scene builds
// geometry from: pure functions on plain values, run under
// JavaScriptCore's shell by test-shapes.js. Each returns null when its
// value is acceptable and otherwise a phrase saying what is wrong, which
// scene.js puts in its ViewError.
//
// The bounds keep every number the page derives from the document finite
// and meaningful in the GPU's 32-bit floats: a coordinate or a step is
// at most COORDINATE_MAX metres from 0, a length at least LENGTH_MIN.

// The largest coordinate, step or length the page accepts, in metres:
// ten times the room's size.
export const COORDINATE_MAX = 100;
// The smallest length a pattern may have, in metres.
export const LENGTH_MIN = 1e-4;

// Whether value is a list of length numbers, each finite and at most
// COORDINATE_MAX from 0.
export function isCoordinateList(value, length) {
	return Array.isArray(value) && value.length === length &&
	    value.every((v) => Number.isFinite(v) &&
	    Math.abs(v) <= COORDINATE_MAX);
}

// Whether value is a length: a number from LENGTH_MIN to COORDINATE_MAX.
export function isLength(value) {
	return typeof value === "number" && value >= LENGTH_MIN &&
	    value <= COORDINATE_MAX;
}

// What is wrong with a prism's profile as a simple polygon of 3 to
// pointsMax points, or null: each point two coordinates; no edge of zero
// length; no edge doubling back along the one before it; no two edges
// that are not neighbours sharing any point, touching or overlapping as
// much as crossing; and an enclosed area.
export function profileProblem(profile, pointsMax) {
	if (!Array.isArray(profile) || profile.length < 3 ||
	    profile.length > pointsMax ||
	    !profile.every((point) => isCoordinateList(point, 2)))
		return "the profile is not 3 to " + pointsMax +
		    " points of two coordinates";
	const n = profile.length;
	const point = (i) => profile[(i + n) % n];
	for (let i = 0; i < n; i++) {
		const [a, b, c] = [point(i - 1), point(i), point(i + 1)];
		if (b[0] === c[0] && b[1] === c[1])
			return "the profile has an edge of no length";
		if (turn(a, b, c) === 0 && dot(a, b, c) < 0)
			return "the profile doubles back on itself";
	}
	for (let i = 0; i < n; i++) {
		for (let j = i + 2; j < n; j++) {
			if (i === 0 && j === n - 1)
				continue;	// the closing edge neighbours the first
			if (segmentsMeet(point(i), point(i + 1), point(j),
			    point(j + 1)))
				return "two of the profile's edges meet";
		}
	}
	if (signedArea(profile) === 0)
		return "the profile encloses no area";
	return null;
}

// The sign of the turn from a to b to c: positive counter-clockwise,
// negative clockwise, 0 when the three lie on one line.
function turn(a, b, c) {
	return Math.sign((b[0] - a[0]) * (c[1] - a[1]) -
	    (b[1] - a[1]) * (c[0] - a[0]));
}

// The dot product of the edges a to b and b to c: negative when the
// second turns back along the first.
function dot(a, b, c) {
	return (b[0] - a[0]) * (c[0] - b[0]) + (b[1] - a[1]) * (c[1] - b[1]);
}

// Whether the closed segments ab and cd share a point: they cross, or an
// end of one lies on the other.
function segmentsMeet(a, b, c, d) {
	const onSegment = (p, q, r) =>
	    Math.min(p[0], q[0]) <= r[0] && r[0] <= Math.max(p[0], q[0]) &&
	    Math.min(p[1], q[1]) <= r[1] && r[1] <= Math.max(p[1], q[1]);
	const [abc, abd, cda, cdb] = [turn(a, b, c), turn(a, b, d),
	    turn(c, d, a), turn(c, d, b)];
	if (abc * abd < 0 && cda * cdb < 0)
		return true;
	return (abc === 0 && onSegment(a, b, c)) ||
	    (abd === 0 && onSegment(a, b, d)) ||
	    (cda === 0 && onSegment(c, d, a)) ||
	    (cdb === 0 && onSegment(c, d, b));
}

// Twice a polygon's signed area, by the shoelace formula.
function signedArea(profile) {
	let sum = 0;
	profile.forEach((p, i) => {
		const q = profile[(i + 1) % profile.length];
		sum += p[0] * q[1] - q[0] * p[1];
	});
	return sum;
}
