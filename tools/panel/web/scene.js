// SPDX-License-Identifier: BSD-2-Clause
//
// The view: the renderer, the scene built once from model.json, the
// lights' layer, the glow and the camera's controls.
//
// The scene is data. Every object but the lights is built once from the
// model description, by one builder per kind (box, ring, prism, label,
// the room's box and the lamps), and never changes: no decoration shows
// anything of the machine, and a label's text is drawn by the page from
// the description, never taken from an image. The lights are one
// instanced mesh of small additive discs a few millimetres behind the
// doors' tinted window, and the Status panel's lamps a second one on the
// panel; setFrame() is the only way a frame reaches the scene, and the
// light layer alone writes their instance colors. The camera's placement
// is orbit.js's.
//
// What the screen shows passes through a camera's response: the scene is
// drawn in linear light into a multisampled half-float target; the glow,
// three.js's bloom pass, adds to it a blur of the lights alone, as seen
// through their window; and the final pass applies the exposure and a
// hue-preserving tone curve, then the sRGB encoding. A light's radiance
// is linear in its duty, the glow is linear in the lights' radiance, and
// the tone curve divides each colour by one plus its largest channel, so
// a lit core stays the LED's red however bright it is. The room adds
// nothing to the glow, so no veil of its light greys the black cabinet.
//
// Every constant below that model.json does not give is a display choice,
// tuned by eye against photographs of the machine.

import * as THREE from "./three.module.js";
import {
	UnrealBloomPass
} from "./examples/jsm/postprocessing/UnrealBloomPass.js";
import {
	arcDegrees, nearPlane, orbitTarget, placeCamera, startState, turnOrbit,
	verticalFov, zoomOrbit
} from "./orbit.js";
import {
	isCoordinateList, isLength, profileProblem
} from "./shapes.js";

// The look of a lit light and of the picture: display choices, tuned by
// eye against photographs of the machine.
const LED_RADIANCE = 200;        // a lit light's radiance seen through its
                                 // window, times its color
const LED_RIM = 0.35;            // the lens's rim against its centre
const LED_SEGMENTS = 16;
const SECTION_COLORS = [0xff2412, 0x2fd84a, 0x3a7cff, 0xffd21a];
const TINT_UNLIT = 0.05;         // an unlit light's radiance seen through
                                 // its window, tint on
const EXPOSURE = 0.85;
const GLOW_STRENGTH = 0.01;
const GLOW_RADIUS = 0.3;
const ENVIRONMENT_SIZE = 256;
const SHADOW_MAP_SIZE = 2048;
const SHADOW_RADIUS = 3;
const PIXEL_RATIO_MAX = 2;
const PIXEL_BUDGET = 3840 * 2160;
const ORBIT_RADIANS_PER_PIXEL = 0.006;
const ZOOM_PER_WHEEL_UNIT = 0.0015;

// The far plane lies past the room's diagonal; the lamps hang this far
// below the ceiling, so they draw over it.
const FAR_PLANE_M = 40;
const LAMP_DROP_M = 0.001;

// The least transmittance a tinted sheet may have. The lights behind the
// window are drawn at their radiance divided by its transmittance into
// half-float targets, whose largest value is 65,504; past it a colour
// becomes infinite and the tone curve turns it into NaN. At this bound a
// lit light draws LED_RADIANCE / 0.01 = 20,000, which leaves room for
// discs and reflections that add up in a pixel.
const TRANSMITTANCE_MIN = 0.01;

// The samples a pixel of the scene's target, which three.js's renderer
// creates with 4 when antialiasing is on (three.module.js, WebGLOutput);
// the glow's source target takes as many.
const SCENE_SAMPLES = 4;

// The camera layers the glow's source pass draws: every solid without a
// tinted sheet is on OCCLUDER_LAYER, and the lights' and the Status
// lamps' meshes on GLOW_LAYER, each as well as the default layer 0, which
// the scene's own pass draws.
const OCCLUDER_LAYER = 1;
const GLOW_LAYER = 2;

// The patterns' textures: a stripe is 64 texels along its axis and one
// across, a grid cell 256 by 256 texels, a cell of dots 64 texels across
// one pitch; all are filtered anisotropically at up to 8 times so fine
// slots, seams and holes do not shimmer.
const STRIPE_TEXELS = 64;
const GRID_TEXELS = 256;
const DOT_TEXELS = 64;
const ANISOTROPY_MAX = 8;

// A label's text is drawn into a canvas this many pixels tall, its width
// in proportion to the label's, up to LABEL_WIDTH_MAX.
const LABEL_HEIGHT_PX = 256;
const LABEL_WIDTH_MAX = 1024;
const LABEL_LINE_GAP = 0.3;      // the space between two lines, in lines
// A label's line names one of the browser's generic font families and a
// weight; no font is fetched.
const LABEL_FONTS = ["sans-serif", "serif"];
const LABEL_WEIGHTS = ["normal", "bold"];

// three.js's custom tone curve, a no-op as released, and the page's own:
// scale the colour by its largest channel's Reinhard curve, which keeps
// the ratio of the channels.
const RELEASED_TONE_CURVE =
    "vec3 CustomToneMapping( vec3 color ) { return color; }";
const HUE_PRESERVING_TONE_CURVE = [
	"vec3 CustomToneMapping( vec3 color ) {",
	"\tcolor *= toneMappingExposure;",
	"\treturn color / ( 1.0 + max( color.r, max( color.g, color.b ) ) );",
	"}"
].join("\n");

const RADIANS_PER_DEGREE = Math.PI / 180;

// A box's faces in three.js's order, which is BoxGeometry's group order.
const BOX_FACES = ["+x", "-x", "+y", "-y", "+z", "-z"];
// A prism's axis names the world axis it is extruded along; its profile's
// two coordinates are those of the other two axes, in the order of the
// texture axes u and v of a box face across that axis.
const PRISM_AXES = {
	x: { u: 2, v: 1, w: 0 },
	y: { u: 0, v: 2, w: 1 },
	z: { u: 0, v: 1, w: 2 }
};
// The faces a label may face, each with its outward normal and its
// rightward direction for a reader standing in front of it; its up is +y.
const LABEL_FACINGS = {
	"+z": { normal: [0, 0, 1], right: [1, 0, 0] },
	"-z": { normal: [0, 0, -1], right: [-1, 0, 0] },
	"+x": { normal: [1, 0, 0], right: [0, 0, -1] },
	"-x": { normal: [-1, 0, 0], right: [0, 0, 1] }
};
// Bounds on the parts' fields, checked before anything is built from
// them, so a mistaken document fails with a message rather than drawing
// garbage or growing the page: a prism's profile has at most this many
// points, a label at most this many lines of at most this many
// characters, and a label is at most this many metres on a side.
const PRISM_POINTS_MAX = 64;
const LABEL_LINES_MAX = 8;
const LABEL_TEXT_MAX = 64;
const LABEL_SIDE_MAX = 1;
// The scene's budget: at most this many parts and solids, at most this
// many of them labels, each label one canvas, and at most this many rows
// in a part's repeat, enough for a move and a mirror image on each axis.
const PARTS_MAX = 512;
const LABELS_MAX = 32;
const REPEAT_ROWS_MAX = 4;
// The Status panel has at most this many lamps of each kind, one per
// sequencer, and a lamp names a sequencer below it: a FRAME's running
// flags have a bit for each of at most 4 sequencers.
const STATUS_LAMPS_MAX = 4;
// A ring's faces in the order of its geometry's groups.
const RING_FACES = ["inner", "outer", "top", "bottom", "start", "end"];
// A ring has a segment per this many degrees of arc, or fewer.
const RING_SEGMENT_DEG = 2;

// A failure to create or draw the view, whose message the page shows.
export class ViewError extends Error {
}

// Create the view of model in container. report receives what the page
// shows about the view: drawingBuffer(width, height, ratio) after every
// resize, contextLost() when the graphics context is lost, and
// drawFailed(reason) when drawing a frame throws; after either, nothing
// more is drawn. Returns the view's interface: setFrame(duty, running)
// for each frame's duties and running sequencers, setTint(on) for the
// section tint and setGlow(on) for the glow. Throws ViewError when the
// browser lacks
// WebGL 2 or a colour-renderable floating-point format, or the model
// holds what the builders do not know.
export function createView(model, container, report) {
	const canvas = document.createElement("canvas");
	container.appendChild(canvas);
	const context = createContext(canvas);
	installToneCurve();

	const renderer = new THREE.WebGLRenderer({ canvas, context,
	    antialias: true, depth: true,
	    outputBufferType: THREE.HalfFloatType });
	renderer.toneMapping = THREE.CustomToneMapping;
	renderer.toneMappingExposure = EXPOSURE;
	renderer.outputColorSpace = THREE.SRGBColorSpace;
	renderer.shadowMap.enabled = true;
	renderer.shadowMap.type = THREE.PCFShadowMap;
	// Nothing in the scene moves, so the shadow map is drawn once.
	renderer.shadowMap.autoUpdate = false;
	renderer.shadowMap.needsUpdate = true;

	const scene = buildScene(model, renderer);
	const lights = createLightLayer(model);
	scene.add(lights.mesh, lights.lampMesh);

	const camera = new THREE.PerspectiveCamera(model.room.camera.fov_deg, 1,
	    0.01, FAR_PLANE_M);
	const glow = createLightsGlow(scene, camera, lights.glowMaterial);

	// Drawing stops for good when the context is lost or a frame throws:
	// a failed frame can leave the renderer mid-frame, and every later
	// frame would fail the same way.
	let stopped = false;
	let renderQueued = false;
	function requestRender() {
		if (stopped || renderQueued)
			return;
		renderQueued = true;
		requestAnimationFrame(() => {
			renderQueued = false;
			if (stopped)
				return;
			try {
				lights.writeRadiance();
				renderer.render(scene, camera);
			} catch (error) {
				stopped = true;
				report.drawFailed(error instanceof ViewError ?
				    error.message : String(error));
			}
		});
	}

	const orbit = createOrbitControls(model, canvas, camera, requestRender);
	watchSize(container, () => {
		resize(renderer, camera, container, model, report);
		orbit.place();
	});
	canvas.addEventListener("webglcontextlost", () => {
		stopped = true;
		report.contextLost();
	});

	return {
		setFrame(duty, running) {
			lights.setFrame(duty, running);
			requestRender();
		},
		setTint(on) {
			lights.setTint(on);
			requestRender();
		},
		setGlow(on) {
			renderer.setEffects(on ? glow : []);
			requestRender();
		}
	};
}

// ---- The renderer --------------------------------------------------------

// The canvas's WebGL 2 context, with a colour-renderable floating-point
// format enabled: the two extensions three.js itself enables and takes as
// support for half-float targets. The scene is drawn into the renderer's
// own multisampled target, so the canvas needs no antialiasing, depth,
// stencil or alpha of its own.
function createContext(canvas) {
	const context = canvas.getContext("webgl2", { antialias: false,
	    depth: false, stencil: false, alpha: false,
	    powerPreference: "high-performance" });
	if (context === null)
		throw new ViewError("This browser offers no WebGL 2 context, " +
		    "which the view needs.");
	const floatColor = context.getExtension("EXT_color_buffer_float") ??
	    context.getExtension("EXT_color_buffer_half_float");
	if (floatColor === null)
		throw new ViewError("This browser's WebGL 2 has neither " +
		    "EXT_color_buffer_float nor EXT_color_buffer_half_float, " +
		    "one of which the view needs.");
	return context;
}

// The glow: the effects that add a blur of the lights alone to the scene,
// in the order the renderer runs them. The first, the glow's source pass,
// draws the lights as seen through their window into glowTarget, hidden
// where an opaque solid hides them; the second, the lights' bloom, blurs
// glowTarget and adds the blur to the scene. The glow is linear in the
// lights' radiance and has nothing of the room in it.
//
// Each effect implements the interface of renderer.setEffects(): the
// renderer calls setSize(width, height) with the drawing buffer's size
// whenever it changes, then, once per frame after drawing the scene into
// its multisampled target, render(renderer, writeBuffer, readBuffer) on
// each effect in turn, readBuffer holding the picture so far. An effect
// whose needsSwap is false leaves readBuffer the next effect's input.
function createLightsGlow(scene, camera, glowMaterial) {
	// The scene's own target has SCENE_SAMPLES samples a pixel; the glow's
	// source has as many, so a disc smaller than a pixel covers the same
	// share of each pixel in both. The renderer resolves the samples into
	// glowTarget.texture at the end of every render into it, and the bloom
	// reads that texture. Nothing reads the depth after the pass, so it is
	// not resolved.
	const glowTarget = new THREE.WebGLRenderTarget(1, 1,
	    { type: THREE.HalfFloatType, depthBuffer: true,
	    samples: SCENE_SAMPLES, resolveDepthBuffer: false });
	return [
		createGlowSourcePass(scene, camera, glowMaterial, glowTarget),
		createLightsBloom(glowTarget)
	];
}

// The glow's source pass: into glowTarget, multisampled and of the
// drawing buffer's size, first the depth of every solid on
// OCCLUDER_LAYER, with a depth-only override material, then the lights'
// and the Status lamps' meshes, on GLOW_LAYER, drawn with glowMaterial:
// the lights as seen through their window, and the lamps as the scene
// draws them. The solids hide them in glowTarget wherever their depth
// lies in front, as in the scene; the windows, left out of the
// occluders, pass them.
//
// Its needsSwap is false because it writes glowTarget, never writeBuffer:
// a swap would hand the bloom the untouched writeBuffer as the picture
// and lose the scene. Calling renderer.render() inside an effect is safe:
// it draws into a render target, never the canvas, so the renderer
// neither starts its output pass nor applies the tone curve, and it keeps
// a render state and render list of its own, leaving the frame's intact.
// The pass restores every renderer, scene and camera setting it changes,
// even when a draw throws.
function createGlowSourcePass(scene, camera, glowMaterial, glowTarget) {
	const occluderDepth = new THREE.MeshBasicMaterial(
	    { colorWrite: false });

	return {
		needsSwap: false,
		setSize(width, height) {
			glowTarget.setSize(width, height);
		},
		// The two draws share the target's depth, so the renderer must
		// not clear between them.
		render(renderer) {
			const savedTarget = renderer.getRenderTarget();
			const savedAutoClear = renderer.autoClear;
			const savedOverride = scene.overrideMaterial;
			const savedLayers = camera.layers.mask;
			try {
				renderer.setRenderTarget(glowTarget);
				renderer.autoClear = false;
				renderer.clear(true, true, false);

				scene.overrideMaterial = occluderDepth;
				camera.layers.set(OCCLUDER_LAYER);
				renderer.render(scene, camera);

				scene.overrideMaterial = glowMaterial;
				camera.layers.set(GLOW_LAYER);
				renderer.render(scene, camera);
			} finally {
				camera.layers.mask = savedLayers;
				scene.overrideMaterial = savedOverride;
				renderer.autoClear = savedAutoClear;
				renderer.setRenderTarget(savedTarget);
			}
		}
	};
}

// The lights' bloom: three.js's bloom pass, its first step made to read
// glowTarget. As released, that step thresholds the picture in readBuffer
// through the pass's materialHighPassFilter; here it is replaced by a
// material that copies glowTarget unchanged, so the pass blurs the lights
// alone and adds the blur to readBuffer, the scene. materialHighPassFilter
// is an internal of the vendored pass, not its interface: render() sets
// the field as its quad's material for that step. The page checks that
// the field is a shader material before replacing it, and the tests that
// render() still uses it, so a release that renames it fails loudly
// instead of blurring the whole picture.
function createLightsBloom(glowTarget) {
	// The threshold, 0, is never read: the copying material ignores it.
	const bloom = new UnrealBloomPass(new THREE.Vector2(1, 1),
	    GLOW_STRENGTH, GLOW_RADIUS, 0);
	if (!bloom.materialHighPassFilter?.isShaderMaterial)
		throw new ViewError("three.js's bloom pass has no shader " +
		    "material materialHighPassFilter to replace");
	bloom.materialHighPassFilter = new THREE.ShaderMaterial({
		uniforms: { glowTexture: { value: glowTarget.texture } },
		vertexShader: [
			"varying vec2 vUv;",
			"void main() {",
			"\tvUv = uv;",
			"\tgl_Position = projectionMatrix * modelViewMatrix *",
			"\t    vec4( position, 1.0 );",
			"}"
		].join("\n"),
		fragmentShader: [
			"uniform sampler2D glowTexture;",
			"varying vec2 vUv;",
			"void main() {",
			"\tgl_FragColor = texture2D( glowTexture, vUv );",
			"}"
		].join("\n")
	});
	return bloom;
}

// Replace three.js's custom tone curve, a no-op as released, with the
// page's own, before any shader is compiled.
function installToneCurve() {
	const chunk = THREE.ShaderChunk.tonemapping_pars_fragment;
	if (!chunk.includes(RELEASED_TONE_CURVE))
		throw new ViewError("three.js's tone-curve chunk lacks the " +
		    "line " + RELEASED_TONE_CURVE);
	THREE.ShaderChunk.tonemapping_pars_fragment =
	    chunk.replace(RELEASED_TONE_CURVE, HUE_PRESERVING_TONE_CURVE);
}

// Size the drawing buffer to the container, within the pixel budget, and
// the camera's field and near plane to its aspect.
function resize(renderer, camera, container, model, report) {
	const width = Math.max(container.clientWidth, 1);
	const height = Math.max(container.clientHeight, 1);
	const ratio = Math.min(window.devicePixelRatio, PIXEL_RATIO_MAX,
	    Math.sqrt(PIXEL_BUDGET / (width * height)));
	// Each of the two calls resizes the drawing buffer, the first at the
	// other's old value; order them so that no buffer between exceeds the
	// budget.
	if (ratio < renderer.getPixelRatio()) {
		renderer.setPixelRatio(ratio);
		renderer.setSize(width, height);
	} else {
		renderer.setSize(width, height);
		renderer.setPixelRatio(ratio);
	}

	camera.aspect = width / height;
	camera.fov = verticalFov(model, camera.aspect);
	camera.near = nearPlane(model, camera.fov, camera.aspect);
	camera.updateProjectionMatrix();

	const buffer = renderer.getDrawingBufferSize(new THREE.Vector2());
	report.drawingBuffer(buffer.x, buffer.y, ratio);
}

// Call onChange now, whenever the container's size changes, and whenever
// the device's pixel ratio changes, as when the window moves to another
// display.
function watchSize(container, onChange) {
	new ResizeObserver(onChange).observe(container);
	function watchRatio() {
		const query = window.matchMedia("(resolution: " +
		    window.devicePixelRatio + "dppx)");
		query.addEventListener("change", () => {
			onChange();
			watchRatio();
		}, { once: true });
	}
	watchRatio();
	onChange();
}

// ---- The scene -----------------------------------------------------------

// Everything but the lights: the cabinet's parts, the room, its solids
// and lamps, the room's reflections and the shadow light.
function buildScene(model, renderer) {
	const scene = new THREE.Scene();
	const anisotropy = Math.min(ANISOTROPY_MAX,
	    renderer.capabilities.getMaxAnisotropy());

	checkSceneBudget(model);
	const cabinetMaterials = buildMaterials(model.cabinet.materials,
	    anisotropy);
	for (const part of model.cabinet.parts)
		scene.add(buildSolid(part, cabinetMaterials));

	const room = model.room;
	const roomMaterials = buildMaterials(room.materials, anisotropy);
	scene.add(buildRoomBox(room, roomMaterials));
	for (const solid of room.solids)
		scene.add(buildSolid(solid, roomMaterials));
	scene.add(buildLamps(room));

	scene.environment = buildEnvironment(model, renderer);
	addShadowLight(scene, room.shadow_light);
	return scene;
}

// Check the scene's budget before building anything: the cabinet's parts
// and the room's solids two lists, together at most PARTS_MAX, at most
// LABELS_MAX of them labels. Throws ViewError.
function checkSceneBudget(model) {
	const parts = model.cabinet.parts;
	const solids = model.room.solids;
	if (!Array.isArray(parts) || !Array.isArray(solids))
		throw new ViewError("the cabinet's parts and the room's solids " +
		    "are not lists");
	const all = parts.concat(solids);
	if (all.length > PARTS_MAX)
		throw new ViewError("more than " + PARTS_MAX + " parts and solids");
	const labels = all.filter((part) => part?.kind === "label").length;
	if (labels > LABELS_MAX)
		throw new ViewError("more than " + LABELS_MAX + " labels");
}

// A value from the document as text for a message: a string as it is,
// anything else as JSON, so no object's own toString runs.
function show(value) {
	return typeof value === "string" ? value : String(JSON.stringify(value));
}

// One material per entry of a materials table, from its color, roughness,
// metalness, clearcoat, base_specular, transmittance and pattern and
// nothing else: no material emits light. A material with a transmittance
// is a tinted sheet (makeTintedSheet()). A material with a pattern takes
// white as its color and the pattern as its map. Throws ViewError for a
// clear coat or transmittance that baseMaterial() or sheetTransmittance()
// refuses.
function buildMaterials(table, anisotropy) {
	const materials = new Map();
	for (const [name, entry] of Object.entries(table)) {
		const material = baseMaterial(name, entry);
		if (entry.transmittance !== undefined) {
			makeTintedSheet(material,
			    sheetTransmittance(name, entry));
		}
		if (entry.pattern !== undefined) {
			if (typeof entry.pattern !== "object" || entry.pattern === null)
				throw new ViewError("material " + name + ": the " +
				    "pattern is not an object");
			material.color.set(0xffffff);
			material.map = buildPattern(name, entry, anisotropy);
		}
		materials.set(name, material);
	}
	return materials;
}

// A MeshStandardMaterial of the entry's color, roughness and metalness, or
// for an entry with a clearcoat a MeshPhysicalMaterial that adds that
// glossy layer over the same base, as lacquer lies over paint, the base's
// own specular reflection scaled by base_specular when the entry gives it.
// The model format requires a clear coat's clearcoat_roughness: without
// it three.js would warn and draw a mirror-smooth coat, of roughness 0.
// base_specular belongs to a clear coat: a MeshStandardMaterial has no
// such scale and would ignore it. Throws ViewError for either mistake or
// a value outside 0 to 1.
function baseMaterial(name, entry) {
	const base = {
		color: new THREE.Color(entry.color),
		roughness: entry.roughness,
		metalness: entry.metalness
	};
	if (entry.clearcoat === undefined) {
		if (entry.clearcoat_roughness !== undefined ||
		    entry.base_specular !== undefined)
			throw new ViewError("material " + name + ": " +
			    "clearcoat_roughness and base_specular need a " +
			    "clearcoat");
		return new THREE.MeshStandardMaterial(base);
	}
	const lacquer = { ...base,
	    clearcoat: unitShare(name, entry, "clearcoat"),
	    clearcoatRoughness: unitShare(name, entry, "clearcoat_roughness") };
	if (entry.base_specular !== undefined) {
		lacquer.specularIntensity = unitShare(name, entry,
		    "base_specular");
	}
	return new THREE.MeshPhysicalMaterial(lacquer);
}

// A material entry's field that is a share, from 0 to 1. Throws ViewError
// for a missing field or another value.
function unitShare(name, entry, field) {
	const share = entry[field];
	if (!(typeof share === "number" && share >= 0 && share <= 1))
		throw new ViewError("material " + name + ": " + field + " " +
		    show(share) + " is not from 0 to 1");
	return share;
}

// A material's transmittance, the share of the light behind it that
// passes through it, from TRANSMITTANCE_MIN to 1. Throws ViewError
// otherwise.
function sheetTransmittance(name, entry) {
	const share = entry.transmittance;
	if (!(typeof share === "number" && share >= TRANSMITTANCE_MIN &&
	    share <= 1))
		throw new ViewError("material " + name + ": transmittance " +
		    show(share) + " is not from " + TRANSMITTANCE_MIN + " to 1");
	return share;
}

// Make material a tinted sheet, such as the doors' windows. Each
// pixel it covers becomes
//
//     sheet + transmittance * behind
//
// where sheet is the light the material reflects, computed as for any
// surface, and behind is what was drawn there before it. three.js's own
// transparency would scale the reflections by the opacity too, dimming
// the lamps' reflections on the window; so the material keeps its colour
// whole, writes 1 - transmittance as its alpha, and blends with the
// factors one for itself and one minus its alpha for what is behind. As a
// transparent material it draws after the opaque scene, and after the
// lights, which draw first among transparent objects, so the lights behind
// a window pass through it. Its cost is that of an ordinary surface: no
// second rendering of the scene, as three.js's physical transmission
// needs.
function makeTintedSheet(material, transmittance) {
	material.transparent = true;
	material.opacity = 1 - transmittance;
	material.blending = THREE.CustomBlending;
	material.blendEquation = THREE.AddEquation;
	material.blendSrc = THREE.OneFactor;
	material.blendDst = THREE.OneMinusSrcAlphaFactor;
}

// A pattern's texture, in the sRGB color space: the material's color with
// the pattern's color laid over it by patternLayout()'s coverage,
// repeating as the layout says.
function buildPattern(name, entry, anisotropy) {
	const base = srgbBytes(entry.color);
	const ink = srgbBytes(entry.pattern.color);
	const { width, height, coverage, repeat } =
	    patternLayout(name, entry.pattern);

	const data = new Uint8Array(width * height * 4);
	for (let y = 0; y < height; y++) {
		for (let x = 0; x < width; x++) {
			const share = coverage(x, y);
			const at = (y * width + x) * 4;
			for (let c = 0; c < 3; c++) {
				data[at + c] = Math.round(base[c] +
				    share * (ink[c] - base[c]));
			}
			data[at + 3] = 255;
		}
	}
	const texture = new THREE.DataTexture(data, width, height);
	texture.colorSpace = THREE.SRGBColorSpace;
	texture.wrapS = THREE.RepeatWrapping;
	texture.wrapT = THREE.RepeatWrapping;
	texture.magFilter = THREE.LinearFilter;
	texture.minFilter = THREE.LinearMipmapLinearFilter;
	texture.generateMipmaps = true;
	texture.anisotropy = anisotropy;
	texture.repeat.set(repeat[0], repeat[1]);
	texture.needsUpdate = true;
	return texture;
}

// A pattern's texel layout: the texture's width and height, the share of
// the pattern's color at each texel (coverage(x, y), 0 to 1), and the
// repeat that makes it come once per period or cell on UVs in metres. A
// stripes pattern covers the first fill of its 64 texels; a grid pattern
// covers a border on two adjacent sides, line_m wide, so each cell draws
// its lines once; a dots pattern covers round dots on a hexagonal
// lattice (dotsLayout()). A border's partly covered texel has its
// coverage. Throws ViewError for an unknown kind or axis.
function patternLayout(name, pattern) {
	const requireLengths = (...fields) => {
		for (const field of fields) {
			if (!isLength(pattern[field]))
				throw new ViewError("material " + name + ": pattern " +
				    field + " is not a length");
		}
	};
	if (pattern.kind === "stripes") {
		requireLengths("period_m");
		if (!(Number.isFinite(pattern.fill) && pattern.fill >= 0 &&
		    pattern.fill <= 1))
			throw new ViewError("material " + name + ": pattern fill " +
			    pattern.fill + " is not from 0 to 1");
		const along = (i) => clamp01(pattern.fill * STRIPE_TEXELS - i);
		if (pattern.axis === "u") {
			return { width: STRIPE_TEXELS, height: 1,
			    coverage: (x) => along(x),
			    repeat: [1 / pattern.period_m, 1] };
		}
		if (pattern.axis === "v") {
			return { width: 1, height: STRIPE_TEXELS,
			    coverage: (x, y) => along(y),
			    repeat: [1, 1 / pattern.period_m] };
		}
		throw new ViewError("material " + name + ": pattern axis " +
		    show(pattern.axis) + " is not u or v");
	}
	if (pattern.kind === "grid") {
		requireLengths("line_m");
		if (!(Array.isArray(pattern.cell_m) && pattern.cell_m.length === 2 &&
		    pattern.cell_m.every(isLength)))
			throw new ViewError("material " + name + ": pattern cell_m " +
			    "is not two lengths");
		const [cellU, cellV] = pattern.cell_m;
		const lineU = pattern.line_m / cellU * GRID_TEXELS;
		const lineV = pattern.line_m / cellV * GRID_TEXELS;
		return { width: GRID_TEXELS, height: GRID_TEXELS,
		    coverage: (x, y) => Math.max(clamp01(lineU - x),
		    clamp01(lineV - y)),
		    repeat: [1 / cellU, 1 / cellV] };
	}
	if (pattern.kind === "dots") {
		requireLengths("pitch_m", "diameter_m");
		if (pattern.diameter_m > pattern.pitch_m)
			throw new ViewError("material " + name + ": pattern's dots " +
			    "are wider than their pitch");
		return dotsLayout(pattern);
	}
	throw new ViewError("material " + name + ": pattern kind " +
	    show(pattern.kind) + " is unknown");
}

// A dots pattern, the holes of perforated metal: dots diameter_m across,
// pitch_m apart along u, in rows sqrt(3) / 2 pitches apart along v, each
// row shifted half a pitch from the next, so every dot has six nearest
// neighbours. The texture is one cell of that lattice, a pitch wide and
// sqrt(3) pitches tall: dots at its four corners and its centre. A texel
// is covered by the share of it inside its nearest dot, measured along
// the radius, so the dots' edges are smooth.
function dotsLayout(pattern) {
	const width = DOT_TEXELS;
	const height = Math.round(DOT_TEXELS * Math.sqrt(3));
	const radius = pattern.diameter_m / 2 / pattern.pitch_m * width;
	const centres = [[0, 0], [width, 0], [0, height], [width, height],
	    [width / 2, height / 2]];
	const coverage = (x, y) => {
		const nearest = Math.min(...centres.map(([cx, cy]) =>
		    Math.hypot(x + 0.5 - cx, y + 0.5 - cy)));
		return clamp01(radius - nearest + 0.5);
	};
	return { width, height, coverage,
	    repeat: [1 / pattern.pitch_m,
	    1 / (pattern.pitch_m * Math.sqrt(3))] };
}

// The builder of each kind of solid or cabinet part.
const SOLID_BUILDERS = {
	box: buildBox,
	ring: buildRing,
	prism: buildPrism,
	label: buildLabel
};

// The most copies a repeated part may have, a bound against a mistaken
// model hanging the page.
const REPEAT_COPIES_MAX = 4096;

// The entry of table, an object literal of the page's own, named key, or
// undefined when key is not one of its own names: a name such as
// "constructor" or "toString", which every object inherits, is not.
function ownEntry(table, key) {
	return typeof key === "string" && Object.hasOwn(table, key) ?
	    table[key] : undefined;
}

// A solid or a cabinet part: a box, a ring, a prism or a label. Every one
// receives shadows; every one but a label casts them, a label being a
// film on the surface it marks. A part with a repeat is drawn at every
// offset repeatOffsets() lists, as one instanced mesh, so a row of fins
// costs one draw call. Throws ViewError for another kind or a mistaken
// repeat.
function buildSolid(solid, materials) {
	if (typeof solid !== "object" || solid === null ||
	    typeof solid.name !== "string")
		throw new ViewError("a solid is not an object with a name");
	const builder = ownEntry(SOLID_BUILDERS, solid.kind);
	if (builder === undefined)
		throw new ViewError("solid " + solid.name + ": kind " +
		    show(solid.kind) + " is unknown");
	let mesh = builder(solid, materials);
	if (solid.repeat !== undefined)
		mesh = instancedCopies(mesh, repeatOffsets(solid));
	mesh.castShadow = solid.kind !== "label";
	mesh.receiveShadow = true;
	// A solid hides the lights from the glow's source pass unless it holds
	// a tinted sheet, which passes them, as a door's window does. The rule
	// is per mesh: a window's rim, though not a sheet, is left out with
	// its door face, which lets a light just behind the rim keep its halo
	// at grazing angles, where its disc is nearly edge-on.
	if ([mesh.material].flat().every((material) => !material.transparent))
		mesh.layers.enable(OCCLUDER_LAYER);
	return mesh;
}

// The offsets at which a repeated part is drawn. A repeat is a list of
// rows, each a count and a step, [dx, dy, dz] in metres; the part is drawn
// at every sum of one multiple k * step of each row, k from 0 to the row's
// count less one. So rows [{ count: 3, step: [s, 0, 0] }, { count: 2,
// step: [0, 0, t] }] draw six copies, three along x at each of two depths.
// Throws ViewError for a count that is not a positive integer, a step that
// is not three coordinates, a repeat that is not a list of at most
// REPEAT_ROWS_MAX rows, or more than REPEAT_COPIES_MAX copies.
function repeatOffsets(solid) {
	if (!Array.isArray(solid.repeat) ||
	    solid.repeat.length > REPEAT_ROWS_MAX)
		throw new ViewError("solid " + solid.name + ": a repeat is a " +
		    "list of at most " + REPEAT_ROWS_MAX + " rows");
	let offsets = [[0, 0, 0]];
	for (const row of solid.repeat) {
		const validRow = typeof row === "object" && row !== null &&
		    isCoordinateList(row.step, 3) &&
		    Number.isInteger(row.count) && row.count >= 1;
		if (!validRow)
			throw new ViewError("solid " + solid.name + ": a repeat " +
			    "row needs a positive integer count and a step of " +
			    "three coordinates");
		if (offsets.length * row.count > REPEAT_COPIES_MAX)
			throw new ViewError("solid " + solid.name + ": more than " +
			    REPEAT_COPIES_MAX + " copies");
		const grown = [];
		for (let k = 0; k < row.count; k++) {
			for (const offset of offsets)
				grown.push(offset.map((v, i) => v + k * row.step[i]));
		}
		offsets = grown;
	}
	return offsets;
}

// An instanced mesh of mesh's geometry and materials, one instance
// translated by each offset.
function instancedCopies(mesh, offsets) {
	const copies = new THREE.InstancedMesh(mesh.geometry, mesh.material,
	    offsets.length);
	const matrix = new THREE.Matrix4();
	offsets.forEach(([x, y, z], i) => {
		matrix.makeTranslation(x, y, z);
		copies.setMatrixAt(i, matrix);
	});
	return copies;
}

// The materials of a solid's faces, in faceNames' order: each face's entry
// of face_materials, or the solid's default. Throws ViewError for a face
// the kind lacks or a material the table does not define.
function faceMaterials(solid, faceNames, materials) {
	const overrides = solid.face_materials ?? {};
	for (const face of Object.keys(overrides)) {
		if (!faceNames.includes(face))
			throw new ViewError("solid " + solid.name + ": face " +
			    face + " is not a face of a " + solid.kind);
	}
	return faceNames.map((face) => {
		const name = overrides[face] ?? solid.material;
		const material = materials.get(name);
		if (material === undefined)
			throw new ViewError("solid " + solid.name +
			    ": material " + show(name) + " is not defined");
		return material;
	});
}

// An axis-aligned box, its UVs rewritten in world metres: on its +-x faces
// u is z and v is y, on its +-y faces u is x and v is z, on its +-z faces u
// is x and v is y. So patterns line up across adjacent parts, and two
// coplanar faces of one material draw the same texels.
function buildBox(box, materials) {
	return boxMesh(box.min, box.max,
	    faceMaterials(box, BOX_FACES, materials));
}

// The mesh of the box from min to max, with one material per face in
// BOX_FACES' order. A box whose faces share one material is given that
// material alone, so it draws in one call rather than one per face.
function boxMesh(min, max, materialList) {
	const size = [0, 1, 2].map((k) => max[k] - min[k]);
	const centre = [0, 1, 2].map((k) => (min[k] + max[k]) / 2);
	const geometry = new THREE.BoxGeometry(size[0], size[1], size[2]);
	geometry.translate(centre[0], centre[1], centre[2]);
	writeWorldUvs(geometry);
	const shared = materialList.every((m) => m === materialList[0]);
	return new THREE.Mesh(geometry, shared ? materialList[0] : materialList);
}

function writeWorldUvs(geometry) {
	const position = geometry.getAttribute("position");
	const normal = geometry.getAttribute("normal");
	const uv = geometry.getAttribute("uv");
	for (let i = 0; i < position.count; i++) {
		const x = position.getX(i);
		const y = position.getY(i);
		const z = position.getZ(i);
		if (normal.getX(i) !== 0)
			uv.setXY(i, z, y);
		else if (normal.getY(i) !== 0)
			uv.setXY(i, x, z);
		else
			uv.setXY(i, x, y);
	}
}

// A prism: its profile, a simple polygon in the coordinates u and v that
// PRISM_AXES gives for its axis, extruded along the axis from span[0] to
// span[1]. Its faces are the two caps, triangulated, and one quad for each
// edge of the profile, all of one material, so it draws in one call. UVs
// are world metres, taken by each face's normal as on a box (worldUv()).
// Throws ViewError for an unknown axis or material or a profile or span
// that checkPrismShape() refuses.
function buildPrism(prism, materials) {
	const axes = ownEntry(PRISM_AXES, prism.axis);
	if (axes === undefined)
		throw new ViewError("solid " + prism.name + ": axis " +
		    show(prism.axis) + " is not x, y or z");
	const material = materials.get(prism.material);
	if (material === undefined)
		throw new ViewError("solid " + prism.name + ": material " +
		    show(prism.material) + " is not defined");
	checkPrismShape(prism);

	// The profile counter-clockwise in (u, v), so the outward normal of
	// its edge from a to b is (b.v - a.v, a.u - b.u), the edge's direction
	// turned a quarter clockwise.
	let profile = prism.profile.map(([u, v]) => new THREE.Vector2(u, v));
	if (THREE.ShapeUtils.isClockWise(profile))
		profile = profile.reverse();
	const [start, end] = prism.span;
	const toWorld = (u, v, w) => {
		const point = [0, 0, 0];
		point[axes.u] = u;
		point[axes.v] = v;
		point[axes.w] = w;
		return point;
	};

	const builder = createQuadBuilder();
	const triangles = THREE.ShapeUtils.triangulateShape(profile, []);
	for (const [w, side] of [[start, -1], [end, 1]]) {
		const normal = toWorld(0, 0, side);
		for (const triangle of triangles) {
			const corners = triangle.map((i) =>
			    toWorld(profile[i].x, profile[i].y, w));
			builder.triangle(corners,
			    corners.map((p) => worldUv(p, normal)), normal);
		}
	}
	profile.forEach((a, i) => {
		const b = profile[(i + 1) % profile.length];
		const outward = new THREE.Vector2(b.y - a.y, a.x - b.x).normalize();
		const normal = toWorld(outward.x, outward.y, 0);
		const corners = [toWorld(a.x, a.y, start), toWorld(b.x, b.y, start),
		    toWorld(b.x, b.y, end), toWorld(a.x, a.y, end)];
		builder.quad(corners, corners.map((p) => worldUv(p, normal)),
		    normal);
	});
	builder.endGroup();
	return new THREE.Mesh(builder.geometry(), material);
}

// Check a prism's shape: its profile a simple polygon of 3 to
// PRISM_POINTS_MAX points (profileProblem()), and its span two
// coordinates, the first below the second, so its caps face outward.
// Throws ViewError.
function checkPrismShape(prism) {
	const problem = profileProblem(prism.profile, PRISM_POINTS_MAX);
	if (problem !== null)
		throw new ViewError("solid " + prism.name + ": " + problem);
	if (!isCoordinateList(prism.span, 2) || !(prism.span[0] < prism.span[1]))
		throw new ViewError("solid " + prism.name + ": the span is not " +
		    "two coordinates, the first below the second");
}

// A point's UV in world metres on a face of the given normal, by the
// normal's largest component as on a box: across x, (z, y); across y,
// (x, z); across z, (x, y).
function worldUv(point, normal) {
	const [nx, ny, nz] = normal.map(Math.abs);
	if (nx >= ny && nx >= nz)
		return [point[2], point[1]];
	if (ny >= nz)
		return [point[0], point[2]];
	return [point[0], point[1]];
}

// A label: text the page draws, on a rectangle size_m across centred at
// center and facing one of LABEL_FACINGS, upright. It is a film just in
// front of the surface it marks, so it casts no shadow. Its finish is its
// material's, an opaque material without a pattern, whose color fills the
// rectangle behind the text (drawLabelText()): on a surface of that
// material the label shows only its text. The rectangle is opaque, never
// cut out around the text, since a cut-out's coverage fades in the
// texture's smaller mipmaps until small text vanishes. Throws ViewError
// for an unknown facing, an unsuitable material or fields that
// checkLabelFields() refuses.
function buildLabel(label, materials) {
	const facing = ownEntry(LABEL_FACINGS, label.facing);
	if (facing === undefined)
		throw new ViewError("solid " + label.name + ": facing " +
		    show(label.facing) + " is not +x, -x, +z or -z");
	const finish = materials.get(label.material);
	if (finish === undefined || finish.map !== null || finish.transparent)
		throw new ViewError("solid " + label.name + ": material " +
		    show(label.material) + " is not an opaque material " +
		    "without a pattern");
	checkLabelFields(label);

	const [width, height] = label.size_m;
	const material = finish.clone();
	material.map = drawLabelText(label, finish.color, width, height);
	material.color.set(0xffffff);

	const geometry = new THREE.PlaneGeometry(width, height);
	const placement = new THREE.Matrix4().makeBasis(
	    new THREE.Vector3(...facing.right), new THREE.Vector3(0, 1, 0),
	    new THREE.Vector3(...facing.normal));
	placement.setPosition(...label.center);
	geometry.applyMatrix4(placement);
	return new THREE.Mesh(geometry, material);
}

// Check a label's fields: its center three coordinates; its size two
// lengths above 0 and at most LABEL_SIDE_MAX; its lines a list of 1 to
// LABEL_LINES_MAX, each a text of 1 to LABEL_TEXT_MAX characters, a
// colour #rrggbb, a height above 0 and at most the label's, and one of
// LABEL_FONTS and LABEL_WEIGHTS. Throws ViewError.
function checkLabelFields(label) {
	const refuse = (what) => {
		throw new ViewError("solid " + label.name + ": " + what);
	};
	if (!isCoordinateList(label.center, 3))
		refuse("the center is not three coordinates");
	if (!isCoordinateList(label.size_m, 2) ||
	    !label.size_m.every((v) => v > 0 && v <= LABEL_SIDE_MAX))
		refuse("the size is not two lengths above 0 and at most " +
		    LABEL_SIDE_MAX + " m");
	const lines = label.lines;
	if (!Array.isArray(lines) || lines.length < 1 ||
	    lines.length > LABEL_LINES_MAX)
		refuse("the lines are not a list of 1 to " + LABEL_LINES_MAX);
	for (const line of lines) {
		if (typeof line !== "object" || line === null)
			refuse("a line is not an object");
		if (typeof line.text !== "string" || line.text.length < 1 ||
		    line.text.length > LABEL_TEXT_MAX)
			refuse("a line's text is not 1 to " + LABEL_TEXT_MAX +
			    " characters");
		if (typeof line.color !== "string" ||
		    !/^#[0-9a-fA-F]{6}$/.test(line.color))
			refuse("a line's colour is not #rrggbb");
		if (!(Number.isFinite(line.height_m) && line.height_m > 0 &&
		    line.height_m <= label.size_m[1]))
			refuse("a line's height is not above 0 and within the " +
			    "label");
		if (!LABEL_FONTS.includes(line.font) ||
		    !LABEL_WEIGHTS.includes(line.weight))
			refuse("font " + show(line.weight) + " " + show(line.font) +
			    " is not one of " + LABEL_WEIGHTS.join(", ") +
			    " and one of " + LABEL_FONTS.join(", "));
	}
}

// A label's text as a texture: a canvas of the label's proportions,
// LABEL_HEIGHT_PX tall or LABEL_WIDTH_MAX wide, filled with background.
// Each line is drawn in its color and font, height_m being the font's
// size, centred across the label; the lines are stacked LABEL_LINE_GAP of
// a line apart and centred as a block. A line wider than the label is
// condensed to fit.
function drawLabelText(label, background, width, height) {
	const pixelsPerMetre = Math.min(LABEL_HEIGHT_PX / height,
	    LABEL_WIDTH_MAX / width);
	const canvas = document.createElement("canvas");
	canvas.width = Math.max(1, Math.round(width * pixelsPerMetre));
	canvas.height = Math.max(1, Math.round(height * pixelsPerMetre));
	const context = canvas.getContext("2d");
	context.fillStyle = "#" + background.getHexString();
	context.fillRect(0, 0, canvas.width, canvas.height);

	const sizes = label.lines.map((line) => line.height_m * pixelsPerMetre);
	const block = sizes.reduce((sum, size) => sum + size, 0) +
	    LABEL_LINE_GAP * sizes.slice(1).reduce((sum, size) => sum + size, 0);
	let top = (canvas.height - block) / 2;
	context.textAlign = "center";
	context.textBaseline = "middle";
	label.lines.forEach((line, i) => {
		if (i > 0)
			top += LABEL_LINE_GAP * sizes[i];
		context.font = line.weight + " " + sizes[i] + "px " + line.font;
		context.fillStyle = line.color;
		const textWidth = context.measureText(line.text).width;
		const condense = Math.min(1, canvas.width / textWidth);
		context.save();
		context.translate(canvas.width / 2, top + sizes[i] / 2);
		context.scale(condense, 1);
		context.fillText(line.text, 0, 0);
		context.restore();
		top += sizes[i];
	});

	const texture = new THREE.CanvasTexture(canvas);
	texture.colorSpace = THREE.SRGBColorSpace;
	return texture;
}

// A ring: a sector of an annulus around the vertical axis, from start_deg
// to end_deg, a point at angle phi and radius r at (r sin phi, y,
// r cos phi). Its faces are groups in RING_FACES' order, with a segment
// per RING_SEGMENT_DEG of arc or less. On the curved faces u is the arc
// length from the start and v the height above min_y; on the top and
// bottom u is x and v is z; on the end faces u is the radius and v the
// height.
function buildRing(ring, materials) {
	const arc = arcDegrees(ring);
	const segments = Math.max(1, Math.ceil(arc / RING_SEGMENT_DEG));
	const shape = {
		r1: ring.inner_radius_m, r2: ring.outer_radius_m,
		y0: ring.min_y, y1: ring.max_y, startDeg: ring.start_deg,
		angles: Array.from({ length: segments + 1 },
		    (_, i) => ring.start_deg + arc * i / segments)
	};
	const builder = createQuadBuilder();
	const addFace = {
		inner: () => addCurvedFace(builder, shape, shape.r1, -1),
		outer: () => addCurvedFace(builder, shape, shape.r2, 1),
		top: () => addFlatFace(builder, shape, shape.y1, 1),
		bottom: () => addFlatFace(builder, shape, shape.y0, -1),
		start: () => addEndFace(builder, shape, ring.start_deg, -1),
		end: () => addEndFace(builder, shape, ring.start_deg + arc, 1)
	};

	for (const face of RING_FACES) {
		addFace[face]();
		builder.endGroup();
	}

	return new THREE.Mesh(builder.geometry(),
	    faceMaterials(ring, RING_FACES, materials));
}

// The point of a ring at radius r, angle deg and height y.
function ringPoint(r, deg, y) {
	const phi = deg * RADIANS_PER_DEGREE;
	return [r * Math.sin(phi), y, r * Math.cos(phi)];
}

// A ring's curved face at radius r, one quad per segment, its normals
// pointing away from the axis for side 1 and toward it for side -1.
function addCurvedFace(builder, shape, r, side) {
	const { y0, y1 } = shape;
	for (let i = 0; i + 1 < shape.angles.length; i++) {
		const a = shape.angles[i];
		const b = shape.angles[i + 1];
		const middle = (a + b) / 2 * RADIANS_PER_DEGREE;
		const normal = [side * Math.sin(middle), 0,
		    side * Math.cos(middle)];
		const ua = r * (a - shape.startDeg) * RADIANS_PER_DEGREE;
		const ub = r * (b - shape.startDeg) * RADIANS_PER_DEGREE;
		builder.quad([ringPoint(r, a, y0), ringPoint(r, b, y0),
		    ringPoint(r, b, y1), ringPoint(r, a, y1)],
		    [[ua, 0], [ub, 0], [ub, y1 - y0], [ua, y1 - y0]], normal);
	}
}

// A ring's top (side 1) or bottom (side -1) at height y, one quad per
// segment.
function addFlatFace(builder, shape, y, side) {
	const { r1, r2 } = shape;
	for (let i = 0; i + 1 < shape.angles.length; i++) {
		const a = shape.angles[i];
		const b = shape.angles[i + 1];
		const corners = [ringPoint(r1, a, y), ringPoint(r1, b, y),
		    ringPoint(r2, b, y), ringPoint(r2, a, y)];
		builder.quad(corners, corners.map((p) => [p[0], p[2]]),
		    [0, side, 0]);
	}
}

// A ring's end face at angle deg, its normal along the arc's tangent,
// toward growing angles for side 1 (the end) and against them for side
// -1 (the start), so it faces away from the ring.
function addEndFace(builder, shape, deg, side) {
	const { r1, r2, y0, y1 } = shape;
	const phi = deg * RADIANS_PER_DEGREE;
	const normal = [side * Math.cos(phi), 0, -side * Math.sin(phi)];
	builder.quad([ringPoint(r1, deg, y0), ringPoint(r2, deg, y0),
	    ringPoint(r2, deg, y1), ringPoint(r1, deg, y1)],
	    [[r1, 0], [r2, 0], [r2, y1 - y0], [r1, y1 - y0]], normal);
}

// Collects quads and triangles into a BufferGeometry with one group per
// call of endGroup(). Each quad's or triangle's corners are given in order
// around it, and are wound so that its front faces its normal.
function createQuadBuilder() {
	const positions = [];
	const normals = [];
	const uvs = [];
	const groups = [];
	let groupStart = 0;

	// Whether corners 0, 1, 2 run counter-clockwise seen from the side the
	// normal points to.
	function facesNormal(corners, normal) {
		const e1 = corners[1].map((v, k) => v - corners[0][k]);
		const e2 = corners[2].map((v, k) => v - corners[0][k]);
		const facing = (e1[1] * e2[2] - e1[2] * e2[1]) * normal[0] +
		    (e1[2] * e2[0] - e1[0] * e2[2]) * normal[1] +
		    (e1[0] * e2[1] - e1[1] * e2[0]) * normal[2];
		return facing > 0;
	}

	function triangle(corners, cornerUvs, normal) {
		const order = facesNormal(corners, normal) ? [0, 1, 2] : [0, 2, 1];
		for (const i of order) {
			positions.push(...corners[i]);
			normals.push(...normal);
			uvs.push(...cornerUvs[i]);
		}
	}

	function quad(corners, cornerUvs, normal) {
		const order = facesNormal(corners, normal) ? [0, 1, 2, 0, 2, 3] :
		    [0, 2, 1, 0, 3, 2];
		for (const i of order) {
			positions.push(...corners[i]);
			normals.push(...normal);
			uvs.push(...cornerUvs[i]);
		}
	}

	function endGroup() {
		const vertexCount = positions.length / 3;
		groups.push({ start: groupStart,
		    count: vertexCount - groupStart });
		groupStart = vertexCount;
	}

	function geometry() {
		const result = new THREE.BufferGeometry();
		result.setAttribute("position",
		    new THREE.Float32BufferAttribute(positions, 3));
		result.setAttribute("normal",
		    new THREE.Float32BufferAttribute(normals, 3));
		result.setAttribute("uv",
		    new THREE.Float32BufferAttribute(uvs, 2));
		groups.forEach((group, i) => result.addGroup(group.start,
		    group.count, i));
		return result;
	}

	return { quad, triangle, endGroup, geometry };
}

// The room's box seen from inside: the floor's, the walls' and the
// ceiling's materials cloned to draw their back faces. It receives
// shadows and casts none.
function buildRoomBox(room, materials) {
	const box = room.box;
	const inside = (name) => {
		const material = materials.get(name);
		if (material === undefined)
			throw new ViewError("room: material " + name +
			    " is not defined");
		const clone = material.clone();
		clone.side = THREE.BackSide;
		return clone;
	};
	const walls = inside(box.walls);
	const mesh = boxMesh(box.min, box.max, roomFaces(walls,
	    inside(box.ceiling), inside(box.floor)));
	mesh.receiveShadow = true;
	return mesh;
}

// A room's face materials in BOX_FACES' order: its +y face is the ceiling,
// its -y face the floor and the other four the walls.
function roomFaces(walls, ceiling, floor) {
	return [walls, walls, ceiling, floor, walls, walls];
}

// The ceiling's lamps: one instance of a rectangle size_m across for each
// centre, just below the ceiling and facing down, at the lamps' constant
// radiance.
function buildLamps(room) {
	const [sizeX, sizeZ] = room.lamps.size_m;
	const geometry = new THREE.PlaneGeometry(sizeX, sizeZ);
	geometry.rotateX(Math.PI / 2);
	const color = new THREE.Color(room.lamps.color)
	    .multiplyScalar(room.lamps.radiance);
	const material = new THREE.MeshBasicMaterial({ color });
	const centers = room.lamps.centers;
	const lamps = new THREE.InstancedMesh(geometry, material,
	    centers.length);
	const y = room.box.max[1] - LAMP_DROP_M;
	const matrix = new THREE.Matrix4();
	centers.forEach(([x, z], i) => {
		matrix.makeTranslation(x, y, z);
		lamps.setMatrixAt(i, matrix);
	});
	return lamps;
}

// The room's reflections: a small scene of the room's box seen from
// inside, each face its material's color times ambient, and the lamps as
// drawn, rendered from the orbit's target into a prefiltered environment
// map. Every material takes its diffuse and specular light from it, a
// clearcoat its own reflection too.
function buildEnvironment(model, renderer) {
	const room = model.room;
	const faceColor = (name) => new THREE.MeshBasicMaterial({
		color: new THREE.Color(room.materials[name].color)
		    .multiplyScalar(room.ambient),
		side: THREE.BackSide
	});
	const box = boxMesh(room.box.min, room.box.max,
	    roomFaces(faceColor(room.box.walls), faceColor(room.box.ceiling),
	    faceColor(room.box.floor)));
	const lamps = buildLamps(room);
	const small = new THREE.Scene();
	small.add(box, lamps);

	const target = new THREE.Vector3(...orbitTarget(model));
	const generator = new THREE.PMREMGenerator(renderer);
	const environment = generator.fromScene(small, 0, 0.01, FAR_PLANE_M,
	    { size: ENVIRONMENT_SIZE, position: target });
	generator.dispose();
	for (const mesh of [box, lamps]) {
		mesh.geometry.dispose();
		for (const material of [mesh.material].flat())
			material.dispose();
	}
	return environment.texture;
}

// The one source of shadows: a spot at the lamp above the cabinet, its
// angle measured from its axis as three.js's SpotLight.angle is.
function addShadowLight(scene, table) {
	const spot = new THREE.SpotLight(new THREE.Color(table.color),
	    table.intensity_cd, 0, table.half_angle_deg * RADIANS_PER_DEGREE,
	    table.penumbra);
	spot.position.set(...table.position);
	spot.target.position.set(...table.target);
	spot.castShadow = true;
	spot.shadow.mapSize.set(SHADOW_MAP_SIZE, SHADOW_MAP_SIZE);
	spot.shadow.radius = SHADOW_RADIUS;
	scene.add(spot, spot.target);
}

// ---- The lights ----------------------------------------------------------

// The lights' layer: one instanced mesh of discs, one instance per light
// of the machine, in chip order, at its face's centre plus its column's
// and row's offsets from the grid's middle, facing along the face's
// normal. Each disc is brighter at its centre than at its rim, for the
// dome, and adds its light to the dark interior behind it. The layer
// draws first among transparent objects, so the doors' window, a tinted
// sheet in front of the discs, draws after it: the window lets through
// its transmittance times the discs' light and lays its reflections over
// it. The mesh is on GLOW_LAYER as well as layer 0, so the glow's source
// pass draws it too, with glowMaterial (lightsThroughWindow()).
//
// Instance i's color is its radiance in linear RGB:
//
//     (LED_RADIANCE * (duty_i / 255) * lit_i + unlit_i) / transmittance
//
// lit_i being the LED's color, or with the tint on its section's color,
// unlit_i 0, or with the tint on TINT_UNLIT times its section's color,
// and transmittance that of the material model.led.seen_through names.
// Through the window a light therefore shows the radiance the constants
// give, whatever the tint. A radiance of 0 adds nothing, so an unlit
// light is invisible.
//
// The Status panel's lamps (statusLamps()) are a second instanced mesh,
// lampMesh, of the same discs on the panel's face, each facing +z. No
// window lies in front of them, so the mesh is drawn with glowMaterial,
// whose color is the transmittance, in the scene and in the glow alike:
// with the instance colors on the same scale as the lights', a lit lamp
// shows the radiance a fully lit light shows through its window. Lamp
// i's color is
//
//     (on_i ? LED_RADIANCE : 0) * lit_i / transmittance
//
// lit_i being the LED's color, or with the tint on its sequencer's
// section's color, and on_i whether the lamp is lit (lampIsLit()). An
// unlit lamp adds nothing; the tint lights no unlit lamp.
//
// setFrame() and setTint() record a change; writeRadiance() writes both
// meshes' instance colors from the recorded state, once per drawn frame,
// and is the only writer of them. Throws ViewError when seen_through
// names no material with a transmittance in range, or a lamp is
// malformed.
function createLightLayer(model) {
	const transmittance = windowTransmittance(model);
	const litRadiance = LED_RADIANCE / transmittance;
	const unlitRadiance = TINT_UNLIT / transmittance;

	const geometry = new THREE.CircleGeometry(model.led.diameter_m / 2,
	    LED_SEGMENTS);
	const shade = new Float32Array(geometry.getAttribute("position").count *
	    3).fill(LED_RIM);
	shade.fill(1, 0, 3);    // the disc's centre vertex
	geometry.setAttribute("color",
	    new THREE.Float32BufferAttribute(shade, 3));
	const material = new THREE.MeshBasicMaterial({ vertexColors: true,
	    blending: THREE.AdditiveBlending, transparent: true,
	    depthWrite: false });

	const count = model.lights.length;
	const mesh = new THREE.InstancedMesh(geometry, material, count);
	mesh.renderOrder = -1;
	mesh.layers.enable(GLOW_LAYER);
	placeLights(model, mesh);
	mesh.instanceColor = new THREE.InstancedBufferAttribute(
	    new Float32Array(count * 3), 3);

	const glowMaterial = lightsThroughWindow(material, transmittance);
	const lamps = statusLamps(model);
	const lampMesh = new THREE.InstancedMesh(geometry, glowMaterial,
	    lamps.length);
	lampMesh.renderOrder = -1;
	lampMesh.layers.enable(GLOW_LAYER);
	placeLamps(lamps, model.led.diameter_m, lampMesh);
	lampMesh.instanceColor = new THREE.InstancedBufferAttribute(
	    new Float32Array(lamps.length * 3), 3);

	const ledColor = new THREE.Color(model.led.color);
	const sectionColors = SECTION_COLORS.map((hex) => new THREE.Color(hex));
	let duty = new Uint8Array(count);
	let running = 0;
	let tint = false;
	let changed = true;

	function writeRadiance() {
		if (!changed)
			return;
		const colors = mesh.instanceColor.array;
		for (let i = 0; i < count; i++) {
			const section = sectionColors[model.lights[i].section %
			    sectionColors.length];
			const lit = tint ? section : ledColor;
			const unlit = tint ? unlitRadiance : 0;
			const radiance = litRadiance * duty[i] / 255;
			const at = i * 3;
			colors[at] = radiance * lit.r + unlit * section.r;
			colors[at + 1] = radiance * lit.g + unlit * section.g;
			colors[at + 2] = radiance * lit.b + unlit * section.b;
		}
		mesh.instanceColor.needsUpdate = true;

		const lampColors = lampMesh.instanceColor.array;
		lamps.forEach((lamp, i) => {
			const lit = tint ? sectionColors[lamp.sequencer %
			    sectionColors.length] : ledColor;
			const radiance = lampIsLit(lamp, running) ?
			    litRadiance : 0;
			const at = i * 3;
			lampColors[at] = radiance * lit.r;
			lampColors[at + 1] = radiance * lit.g;
			lampColors[at + 2] = radiance * lit.b;
		});
		lampMesh.instanceColor.needsUpdate = true;
		changed = false;
	}

	return {
		mesh,
		lampMesh,
		glowMaterial,
		writeRadiance,
		setFrame(frameDuty, frameRunning) {
			duty = frameDuty;
			running = frameRunning;
			changed = true;
		},
		setTint(on) {
			tint = on;
			changed = true;
		}
	};
}

// The Status panel's lamps of model.status_lamps, checked, as one list:
// the switches' and then the tiles', each { kind, sequencer, center,
// diameter_m } and a switch's lit. kind is "switch" or "tile". A
// switch's lamp is lit or dark for the whole run, as model.json's lit
// says; a tile's has no lit, since frames decide it, and model.json
// gives it none. Throws ViewError when a list is missing or longer than
// STATUS_LAMPS_MAX or a lamp is malformed.
function statusLamps(model) {
	const lists = [["switch", model.status_lamps?.switches],
	    ["tile", model.status_lamps?.tiles]];
	const lamps = [];
	for (const [kind, list] of lists) {
		if (!Array.isArray(list) || list.length > STATUS_LAMPS_MAX)
			throw new ViewError("status_lamps: the " + kind +
			    " lamps are not a list of at most " +
			    STATUS_LAMPS_MAX);
		for (const lamp of list) {
			if (!Number.isInteger(lamp?.sequencer) ||
			    lamp.sequencer < 0 ||
			    lamp.sequencer >= STATUS_LAMPS_MAX ||
			    !isCoordinateList(lamp.center, 3) ||
			    !isLength(lamp.diameter_m) ||
			    (kind === "switch" && typeof lamp.lit !== "boolean") ||
			    (kind === "tile" && lamp.lit !== undefined))
				throw new ViewError("status_lamps: a " + kind +
				    " lamp is malformed");
			const checked = { kind, sequencer: lamp.sequencer,
			    center: lamp.center, diameter_m: lamp.diameter_m };
			if (kind === "switch")
				checked.lit = lamp.lit;
			lamps.push(checked);
		}
	}
	return lamps;
}

// Whether a Status lamp is lit: a switch's as model.json fixes it, a
// tile's while bit sequencer of the last frame's running is set.
function lampIsLit(lamp, running) {
	if (lamp.kind === "switch")
		return lamp.lit;
	return ((running >> lamp.sequencer) & 1) === 1;
}

// Each Status lamp's matrix: the light's disc, ledDiameter across,
// scaled to the lamp's diameter, at its centre, facing +z.
function placeLamps(lamps, ledDiameter, mesh) {
	const matrix = new THREE.Matrix4();
	lamps.forEach((lamp, i) => {
		const scale = lamp.diameter_m / ledDiameter;
		matrix.makeScale(scale, scale, 1);
		matrix.setPosition(...lamp.center);
		mesh.setMatrixAt(i, matrix);
	});
}

// The transmittance of the window the lights are seen through, the
// cabinet material model.led.seen_through names. Throws ViewError when
// that names no material with a transmittance, or one out of range.
function windowTransmittance(model) {
	const windowName = model.led.seen_through;
	const windowEntry = model.cabinet.materials[windowName];
	if (windowEntry?.transmittance === undefined)
		throw new ViewError("led: seen_through " + windowName +
		    " names no cabinet material with a transmittance");
	return sheetTransmittance(windowName, windowEntry);
}

// The lights' material with its color the window's transmittance, so each
// instance carries the radiance that passes the window, as the scene
// shows it. The glow's source pass draws both meshes with it, and the
// scene draws the Status lamps' mesh with it, there being no window in
// front of the lamps.
function lightsThroughWindow(lightsMaterial, transmittance) {
	const throughWindow = lightsMaterial.clone();
	throughWindow.color.setScalar(transmittance);
	return throughWindow;
}

// Each light's matrix: a light at column c and row r of its face sits at
// the face's centre + (columns_m[c] - mean(columns_m)) * right -
// (rows_m[r] - mean(rows_m)) * up, its disc in the plane of right and up.
function placeLights(model, mesh) {
	const columnMean = mean(model.columns_m);
	const rowMean = mean(model.rows_m);
	const faces = model.faces.map((face) => {
		const right = new THREE.Vector3(...face.right);
		const up = new THREE.Vector3(...face.up);
		return { centre: new THREE.Vector3(...face.center), right, up,
		    normal: new THREE.Vector3().crossVectors(right, up) };
	});
	const matrix = new THREE.Matrix4();
	const position = new THREE.Vector3();
	model.lights.forEach((light, i) => {
		const face = faces[light.face];
		const across = model.columns_m[light.column] - columnMean;
		const down = model.rows_m[light.row] - rowMean;
		position.copy(face.centre).addScaledVector(face.right, across)
		    .addScaledVector(face.up, -down);
		matrix.makeBasis(face.right, face.up, face.normal);
		matrix.setPosition(position);
		mesh.setMatrixAt(i, matrix);
	});
}

// ---- The camera's controls -----------------------------------------------

// Drag to orbit, wheel to zoom, double-click to return to the start. The
// state changes through orbit.js's pure functions and the camera is
// placed only by placeCamera(). Returns place(), which places the camera
// for the present state, as after a resize.
function createOrbitControls(model, canvas, camera, onMove) {
	let state = startState(model);
	let presentDistance = state.distance_m;
	let drag = null;	// the one pointer that orbits: { id, x, y }
	const degreesPerPixel = ORBIT_RADIANS_PER_PIXEL / RADIANS_PER_DEGREE;

	function place() {
		const placed = placeCamera(model, state);
		camera.position.set(...placed.position);
		camera.lookAt(...placed.target);
		presentDistance = placed.distance;
		onMove();
	}

	// A second pointer pressed during a drag is ignored, so its position
	// never stands in for the first one's.
	canvas.addEventListener("pointerdown", (event) => {
		if (drag !== null)
			return;
		drag = { id: event.pointerId, x: event.clientX, y: event.clientY };
		canvas.setPointerCapture(event.pointerId);
	});
	canvas.addEventListener("pointermove", (event) => {
		if (drag === null || event.pointerId !== drag.id)
			return;
		state = turnOrbit(model, state,
		    -(event.clientX - drag.x) * degreesPerPixel,
		    (event.clientY - drag.y) * degreesPerPixel);
		drag.x = event.clientX;
		drag.y = event.clientY;
		place();
	});
	const endDrag = (event) => {
		if (drag !== null && event.pointerId === drag.id)
			drag = null;
	};
	canvas.addEventListener("pointerup", endDrag);
	canvas.addEventListener("pointercancel", endDrag);
	canvas.addEventListener("wheel", (event) => {
		event.preventDefault();
		state = zoomOrbit(model, state, presentDistance,
		    Math.exp(ZOOM_PER_WHEEL_UNIT * event.deltaY));
		place();
	}, { passive: false });
	canvas.addEventListener("dblclick", () => {
		state = startState(model);
		place();
	});

	place();
	return { place };
}

// ---- Small helpers -------------------------------------------------------

function mean(values) {
	return values.reduce((sum, value) => sum + value, 0) / values.length;
}

function clamp01(value) {
	return Math.min(Math.max(value, 0), 1);
}

// The bytes of an sRGB color written #rrggbb.
function srgbBytes(hex) {
	return [1, 3, 5].map((at) => parseInt(hex.slice(at, at + 2), 16));
}
