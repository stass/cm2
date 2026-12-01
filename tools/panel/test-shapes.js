// SPDX-License-Identifier: BSD-2-Clause
//
// The tests of the page's checks of a model's numbers (web/shapes.js),
// run under JavaScriptCore's shell by test-panel.rb:
//
//     jsc -m tools/panel/test-shapes.js
//
// It prints one line per failure, then "ok N" with N the cases checked;
// test-panel.rb passes it when the output is exactly that line alone.

import {
	COORDINATE_MAX, LENGTH_MIN, isCoordinateList, isLength, profileProblem
} from "./web/shapes.js";

const POINTS_MAX = 64;
const failures = [];
let cases = 0;

// A case: what the check returns for a value, accepted (null) or not.
function expect(name, problem, accepted) {
	cases++;
	if ((problem === null) !== accepted)
		failures.push(name + ": " + (problem ?? "accepted"));
}

const circle = Array.from({ length: 16 }, (_, i) =>
    [Math.cos(i * Math.PI / 8), Math.sin(i * Math.PI / 8)]);
const accepts = (value, test) => (test(value) ? null : "refused");

expect("a 16-gon", profileProblem(circle, POINTS_MAX), true);
expect("a clockwise square",
    profileProblem([[0, 0], [0, 1], [1, 1], [1, 0]], POINTS_MAX), true);
expect("a triangle", profileProblem([[0, 0], [1, 0], [0, 1]], POINTS_MAX),
    true);
expect("a bow tie, edges crossing",
    profileProblem([[0, 0], [1, 1], [1, 0], [0, 1]], POINTS_MAX), false);
expect("a bottom edge retraced",
    profileProblem([[0, 0], [2, 0], [1, 0], [1, 1], [0, 1]], POINTS_MAX),
    false);
expect("a vertex touching an edge",
    profileProblem([[0, 0], [4, 0], [4, 4], [2, 0], [0, 4]], POINTS_MAX),
    false);
expect("overlapping edges that are not neighbours",
    profileProblem([[0, 0], [3, 0], [3, 1], [2, 1], [2, 0], [1, 0],
    [1, 1], [0, 1]], POINTS_MAX), false);
expect("a repeated vertex, an edge of no length",
    profileProblem([[0, 0], [1, 0], [1, 0], [0, 1]], POINTS_MAX), false);
expect("the closing edge of no length",
    profileProblem([[0, 0], [1, 0], [0, 1], [0, 0]], POINTS_MAX), false);
expect("three points on a line",
    profileProblem([[0, 0], [1, 1], [2, 2]], POINTS_MAX), false);
expect("two points", profileProblem([[0, 0], [1, 1]], POINTS_MAX), false);
expect("too many points",
    profileProblem(Array.from({ length: 65 }, (_, i) =>
    [Math.cos(i), Math.sin(i)]), POINTS_MAX), false);
expect("a string coordinate",
    profileProblem([[0, 0], [1, "1"], [0, 1]], POINTS_MAX), false);
expect("a coordinate past the bound",
    profileProblem([[0, 0], [1e40, 0], [0, 1]], POINTS_MAX), false);
expect("not a list", profileProblem({ length: 3 }, POINTS_MAX), false);

expect("a step at the bound",
    accepts([COORDINATE_MAX, 0, -COORDINATE_MAX],
    (v) => isCoordinateList(v, 3)), true);
expect("a step past the bound",
    accepts([1e308, 0, 0], (v) => isCoordinateList(v, 3)), false);
expect("a step of two", accepts([1, 2], (v) => isCoordinateList(v, 3)),
    false);
expect("the least length", accepts(LENGTH_MIN, isLength), true);
expect("a length below the least", accepts(5e-324, isLength), false);
expect("a length as a list", accepts([0.0045, 0.0045], isLength), false);
expect("a length as a string", accepts("0.01", isLength), false);

for (const failure of failures)
	print(failure);
print("ok " + cases);
