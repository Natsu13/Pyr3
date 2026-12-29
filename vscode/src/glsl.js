// Help inside of #text glsl { }: completion, hover and parameters. It gets text of the block and position in it.
'use strict';

const TYPES = ['void', 'bool', 'int', 'uint', 'float', 'vec2', 'vec3', 'vec4', 'bvec2', 'bvec3', 'bvec4', 'ivec2', 'ivec3', 'ivec4', 'uvec2', 'uvec3', 'uvec4',
	'mat2', 'mat3', 'mat4', 'mat2x3', 'mat2x4', 'mat3x2', 'mat3x4', 'mat4x2', 'mat4x3',
	'sampler2D', 'sampler3D', 'samplerCube', 'sampler2DArray', 'sampler2DShadow', 'samplerCubeShadow', 'isampler2D', 'usampler2D'];

const KEYWORDS = {
	in: 'Value from the vertices or from the vertex shader', out: 'Result of the shader, the vertex one gives it to the fragment one', inout: 'Parameter which the function can change',
	uniform: 'Value from the program, it is the same for the whole drawing', const: 'Constant', layout: 'Place of the value, `layout(location = 0) in vec2 place;`',
	flat: 'Value is not interpolated between the vertices', smooth: 'Value is interpolated between the vertices', struct: 'Own type',
	if: '', else: '', for: '', while: '', do: '', switch: '', case: '', default: '', break: '', continue: '', return: '', true: '', false: '',
	discard: 'This pixel is not drawn, only in the fragment shader', precision: 'Precision of numbers, Pyr3 adds `precision highp float;` itself', highp: '', mediump: '', lowp: '',
};

const VARIABLES = {
	gl_Position: ['out vec4 gl_Position', 'Result of the vertex shader, from -1.0 to 1.0 is in the picture'],
	gl_PointSize: ['out float gl_PointSize', 'Size of the point in pixels, for GL.POINTS'],
	gl_VertexID: ['in int gl_VertexID', 'Number of the vertex'],
	gl_InstanceID: ['in int gl_InstanceID', 'Number of the instance in draw_arrays_instanced'],
	gl_FragCoord: ['in vec4 gl_FragCoord', 'Place of the pixel, 0.0, 0.0 is the left lower corner'],
	gl_FrontFacing: ['in bool gl_FrontFacing', 'If the front side is visible'],
	gl_PointCoord: ['in vec2 gl_PointCoord', 'Place in the point from 0.0 to 1.0'],
	gl_FragDepth: ['out float gl_FragDepth', 'Own depth of the pixel'],
};

// T is float or any vector, all with the same size
const FUNCTIONS = `
T radians(T degrees)|Degrees to radians
T degrees(T radians)|Radians to degrees
T sin(T angle)|Sine, the angle is in radians
T cos(T angle)|Cosine, the angle is in radians
T tan(T angle)|Tangent, the angle is in radians
T asin(T x)|Angle with this sine
T acos(T x)|Angle with this cosine
T atan(T y, T x)|Angle of the point x, y
T atan(T y_over_x)|Angle with this tangent
T pow(T x, T y)|x to the power of y
T exp(T x)|e to the power of x
T log(T x)|Natural logarithm
T exp2(T x)|2 to the power of x
T log2(T x)|Logarithm with base 2
T sqrt(T x)|Square root
T inversesqrt(T x)|1.0 / sqrt(x)
T abs(T x)|Without the sign
T sign(T x)|-1.0, 0.0 or 1.0
T floor(T x)|The nearest smaller whole number
T ceil(T x)|The nearest bigger whole number
T trunc(T x)|Without the part behind the dot
T round(T x)|The nearest whole number
T fract(T x)|Only the part behind the dot, x - floor(x)
T mod(T x, T y)|Rest after division, also y can be only float
T min(T x, T y)|The smaller one, also y can be only float
T max(T x, T y)|The bigger one, also y can be only float
T clamp(T x, T low, T high)|x which isn't out of low and high
T mix(T x, T y, T a)|From x for 0.0 to y for 1.0, x * (1.0 - a) + y * a
T step(T edge, T x)|0.0 when x is smaller than edge, otherwise 1.0
T smoothstep(T low, T high, T x)|Smoothly from 0.0 to 1.0 between low and high
bool isnan(T x)|If it isn't a number
bool isinf(T x)|If it is infinity
float length(T x)|Length of the vector
float distance(T a, T b)|Distance of two points
float dot(T x, T y)|Dot product
vec3 cross(vec3 x, vec3 y)|Cross product, vector perpendicular to both
T normalize(T x)|The same direction with length 1.0
T reflect(T I, T N)|Reflected direction, N is normal of the surface with length 1.0
T refract(T I, T N, float eta)|Direction behind the surface, eta is ratio of the refraction
T faceforward(T N, T I, T Nref)|N turned against I
mat matrixCompMult(mat x, mat y)|Every element multiplied alone, x * y is the matrix one
mat transpose(mat m)|Columns instead of rows
float determinant(mat m)|Determinant
mat inverse(mat m)|Inverse matrix
bvec lessThan(vec x, vec y)|Every element compared alone
bvec greaterThan(vec x, vec y)|Every element compared alone
bvec equal(vec x, vec y)|Every element compared alone
bool any(bvec x)|If at least one is true
bool all(bvec x)|If all are true
bvec not(bvec x)|Every element negated
vec4 texture(sampler2D image, vec2 place)|Color of the texture, the place is from 0.0 to 1.0
vec4 textureLod(sampler2D image, vec2 place, float level)|Color from the given level of the mipmap
vec4 textureOffset(sampler2D image, vec2 place, ivec2 offset)|Color moved by pixels of the texture
vec4 texelFetch(sampler2D image, ivec2 place, int level)|Pixel of the texture without filter, the place is in pixels
ivec2 textureSize(sampler2D image, int level)|Size of the texture in pixels
T dFdx(T x)|How it changes to the next pixel in x, only in the fragment shader
T dFdy(T x)|How it changes to the next pixel in y, only in the fragment shader
T fwidth(T x)|abs(dFdx(x)) + abs(dFdy(x)), only in the fragment shader`.trim().split('\n').map((line) => {
	const [code, doc] = line.split('|');
	return { name: /(\w+)\(/.exec(code)[1], code, doc };
});

const TYPE = '(?:(?:const|in|out|inout|uniform|flat|smooth|highp|mediump|lowp)\\s+)*[A-Za-z_]\\w*';
const NOT_TYPES = new Set(['return', 'else', 'case', 'precision', 'discard', 'do', 'struct', 'layout', 'uniform', 'in', 'out', 'const', 'if', 'for', 'while', 'switch']);

// The same length, so all positions stay
const without_comments = (text) => text.replace(/\/\/[^\n]*|\/\*[^]*?(?:\*\/|$)/g, (it) => it.replace(/[^\n]/g, ' '));
const in_comment = (text, position) => [...text.matchAll(/\/\/[^\n]*|\/\*[^]*?(?:\*\/|$)/g)].some((it) => it.index < position && position <= it.index + it[0].length && !(it[0].endsWith('*/') && position === it.index + it[0].length));

// Variables, functions and structs written in the shader. Local ones are visible only in their block
function declared(text, position) {
	const code = without_comments(text), result = [];
	const depths = [];
	let depth = 0;
	for (const c of code) { if (c === '}') depth--; depths.push(depth); if (c === '{') depth++; }
	const is_visible = (at) => {
		if (at >= position) return depths[at] === 0;
		for (let i = at; i < position; i++) if (depths[i] < depths[at]) return false;
		return true;
	};
	for (const it of code.matchAll(/\bstruct\s+([A-Za-z_]\w*)\s*\{([^}]*)\}/g)) {
		const members = [...it[2].matchAll(/([A-Za-z_]\w*)\s+([A-Za-z_]\w*)\s*(?:\[[^\]]*\])?\s*;/g)].map((member) => ({ type: member[1], name: member[2] }));
		result.push({ kind: 'type', name: it[1], code: `struct ${it[1]}`, members });
	}
	const names = new RegExp(`(?:layout\\s*\\([^)]*\\)\\s*)?\\b(${TYPE})\\s+([A-Za-z_]\\w*)\\s*(\\[[^\\]]*\\])?\\s*(?=([;=,()]))`, 'g');
	for (const it of code.matchAll(names)) {
		const type = it[1].split(/\s+/).pop();
		if (NOT_TYPES.has(type)) continue;
		const at = it.index + it[0].lastIndexOf(it[2]);
		if (it[4] === '(') {
			if (depths[at] !== 0) continue;
			const close = code.indexOf(')', at);
			result.push({ kind: 'procedure', name: it[2], code: `${it[1]} ${it[2]}${code.slice(code.indexOf('(', at), close === -1 ? undefined : close + 1).replace(/\s+/g, ' ')}` });
			continue;
		}
		// parameters are before '{' of their function
		const line = /^[^;{}]*\)\s*\{/.exec(code.slice(at));
		const is_parameter = depths[at] === 0 && it[4] !== ';' && it[4] !== '=' && line;
		if (is_parameter) {
			const start = at + line[0].length;
			let end = start;
			while (end < depths.length && depths[end] > 0) end++;
			if (position < start || position > end) continue;
		}
		else if (depths[at] !== 0 && code.slice(0, at).match(/struct\s+\w+\s*\{[^}]*$/)) continue;	// member
		else if (!is_visible(at)) continue;
		result.push({ kind: 'variable', name: it[2], type, code: it[0].trim() });
	}
	return result;
}

const type_of = (name, names) => {
	const found = names.filter((it) => it.name === name && it.kind === 'variable').pop();
	return found ? found.type : VARIABLES[name] && VARIABLES[name][0].split(' ')[1];
};

function members(chain, names) {
	let type = type_of(chain[0], names);
	for (const name of chain.slice(1)) {
		const struct = names.find((it) => it.kind === 'type' && it.name === type);
		const member = struct && struct.members.find((it) => it.name === name);
		type = member ? member.type : /^[iub]?vec/.test(type || '') && name.length > 1 ? type.replace(/\d$/, name.length) : undefined;
	}
	const struct = names.find((it) => it.kind === 'type' && it.name === type);
	if (struct) return struct.members.map((it) => ({ name: it.name, detail: it.type }));
	const vector = /^([iub]?)vec([234])$/.exec(type || '');
	if (!vector) return [];
	const one = { '': 'float', i: 'int', u: 'uint', b: 'bool' }[vector[1]], count = Number(vector[2]), result = [];
	for (const letters of ['xyzw', 'rgba']) {
		for (let i = 0; i < count; i++) result.push({ name: letters[i], detail: one });
		for (let i = 2; i <= count; i++) result.push({ name: letters.slice(0, i), detail: `${vector[1]}vec${i}` });
	}
	return result;
}

function complete(text, position) {
	if (in_comment(text, position)) return [];
	const before = without_comments(text).slice(0, position);
	if (/^[ \t]*#[ \t]*\w*$/m.test(before.slice(before.lastIndexOf('\n') + 1)))
		return ['define', 'undef', 'if', 'ifdef', 'ifndef', 'else', 'elif', 'endif', 'extension', 'line', 'error'].map((name) => ({ name, kind: 'keyword', detail: '#' + name, doc: '', order: 0 }));
	if (/(?:^|[^\w.])\d[\w.]*$/.test(before)) return [];
	const names = declared(text, position);
	const chain = /([A-Za-z_]\w*(?:\.\w+)*)\.\w*$/.exec(before);
	if (chain) return members(chain[1].split('.'), names).map((it, i) => ({ ...it, kind: 'member', doc: '', order: String(i).padStart(2, '0') }));
	if (/\.\w*$/.test(before)) return [];

	const result = new Map();
	const add = (name, item) => { if (!result.has(name)) result.set(name, { name, doc: '', detail: '', ...item }); };
	for (const it of names.reverse()) add(it.name, { kind: it.kind, detail: it.kind === 'variable' ? it.type : it.code, full: it.code, order: 1, has_params: !/\(\s*(?:void)?\s*\)$/.test(it.code) });
	for (const name of Object.keys(VARIABLES)) add(name, { kind: 'variable', detail: VARIABLES[name][0].split(' ')[1], full: VARIABLES[name][0], doc: VARIABLES[name][1], order: 2 });
	for (const it of FUNCTIONS) add(it.name, { kind: 'procedure', detail: it.code, full: it.code, doc: it.doc, order: 3, has_params: true });
	for (const name of TYPES) add(name, { kind: 'basic_type', detail: 'type', order: 4 });
	for (const name of Object.keys(KEYWORDS)) add(name, { kind: 'keyword', doc: KEYWORDS[name], order: 5 });
	return [...result.values()];
}

// { start, end, parts } or null
function hover(text, position) {
	if (in_comment(text, position + 1)) return null;
	const start = position - /\w*$/.exec(text.slice(0, position))[0].length;
	const name = /^\w*/.exec(text.slice(start))[0], end = start + name.length;
	if (!name || /^\d/.test(name)) return null;
	const code = without_comments(text), language = 'c';
	const chain = /([A-Za-z_]\w*(?:\.\w+)*)\.$/.exec(code.slice(0, start));
	if (chain) {
		const member = members(chain[1].split('.'), declared(text, position)).find((it) => it.name === name);
		return member ? { start, end, parts: [{ code: `${member.detail} ${name}`, doc: '', language }] } : null;
	}
	let parts = declared(text, position).filter((it) => it.name === name).slice(-1).map((it) => ({ code: it.code, doc: '', language }));
	if (parts.length === 0 && Object.hasOwn(VARIABLES, name)) parts = [{ code: VARIABLES[name][0], doc: VARIABLES[name][1], language }];
	if (parts.length === 0) parts = FUNCTIONS.filter((it) => it.name === name).map((it) => ({ code: it.code, doc: it.doc, language }));
	if (parts.length === 0 && Object.hasOwn(KEYWORDS, name) && KEYWORDS[name]) parts = [{ code: name, doc: KEYWORDS[name], language }];
	return parts.length > 0 ? { start, end, parts } : null;
}

function signature(text, position) {
	if (in_comment(text, position)) return null;
	const code = without_comments(text);
	let depth = 0, argument = 0;
	for (let i = position - 1; i >= 0; i--) {
		const c = code[i];
		if (c === ';' || c === '{' || c === '}') return null;
		if (c === ')') depth++;
		else if (c === ',' && depth === 0) argument++;
		else if (c === '(' && depth-- === 0) {
			depth = 0;
			const name = (/([A-Za-z_]\w*)\s*$/.exec(code.slice(0, i)) || [])[1];
			const found = [...declared(text, position).filter((it) => it.kind === 'procedure'), ...FUNCTIONS].filter((it) => it.name === name);
			if (found.length === 0) { argument = 0; continue; }
			const signatures = found.map((it) => {
				const inside = it.code.slice(it.code.indexOf('(') + 1, it.code.lastIndexOf(')')).trim();
				return { label: it.code, params: inside ? inside.split(/\s*,\s*/) : [], doc: it.doc || '' };
			});
			return { signatures, active: Math.max(signatures.findIndex((it) => it.params.length > argument), 0), argument };
		}
	}
	return null;
}

module.exports = { complete, hover, signature, TYPES, FUNCTIONS, KEYWORDS, VARIABLES };
