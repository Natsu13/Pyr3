//Created by Pyr3
//Module for the browser, Node and bundlers, every procedure with #export is function there. The compiler makes it from library.js by --build=name.js
const FIRST_ADDRESS = 1024;		//memory starts at this address of the program

// ---------------------------------------- program
class Exit extends Error { constructor(code) { super(); this.code = code; } }
class Stay extends Error { }		//the window is opened and the browser calls the program for every picture
const calls_of = (error) => Array.from(String(error.stack).matchAll(/wasm-function\[\d+\]:0x([0-9a-f]+)/g), (it) => parseInt(it[1], 16));

let wasm;
let view;				//of the whole memory, it must be new when the memory grows
let calls = null;		//opened when the error happened
let error_text = null;	//what is written since the error
let is_ended = false;	//after runtime error
let is_staying = false;	//the last call ended by Window.run, so its variables are still used
const errors = new TextDecoder();
const texts = new TextDecoder('utf-8', { ignoreBOM: true });

const memory = () => view && view.buffer === wasm.memory.buffer ? view : view = new DataView(wasm.memory.buffer);
//Without size is it everything to the end of the memory
const bytes_of = (address, size) => new Uint8Array(wasm.memory.buffer, Number(address) - FIRST_ADDRESS, size === undefined ? undefined : Number(size));

//Node writes it directly, console of the browser has only whole lines
const output = new TextDecoder();
let line = '';
function write(bytes) {
	if (typeof process === 'object' && process.stdout && process.stdout.write) { process.stdout.write(bytes.slice()); return; }
	const lines = (line + output.decode(bytes, { stream: true })).split('\n');
	line = lines.pop();
	for (const it of lines) console.log(it);
}
function end_line() {
	if (line) console.log(line);
	line = '';
}

function sleep(milliseconds) {
	try { Atomics.wait(new Int32Array(new WebAssembly.Memory({ initial: 1, maximum: 1, shared: true }).buffer), 0, 0, milliseconds); }
	catch (error) {		//it isn't allowed in the page
		const end = performance.now() + milliseconds;
		while (performance.now() < end) { }
	}
}

//Only one can be opened and it runs in the page itself. OpenGL and events are in the module only when the program needs them
const gl = typeof make_gl === 'function' ? make_gl(bytes_of) : null;
//Downloading is there also only when the program needs it, Node has other way for it than browser
const threads_name = 'node:worker_threads';
const threads = typeof make_http === 'function' && typeof XMLHttpRequest === 'undefined' && typeof process === 'object' ? await import(/* webpackIgnore: true */ /* @vite-ignore */ threads_name) : null;
let http = null;
const sound = typeof make_sound === 'function' && typeof AudioContext === 'function' ? make_sound() : null;		//without it (in Node) is only nothing heard
const sound_calls = typeof make_sound_calls === 'function' ? make_sound_calls(bytes_of, (...command) => { if (sound) sound(...command); }) : {};
const clipboard_calls = typeof make_clipboard_calls === 'function' ? make_clipboard_calls(bytes_of, (...command) => { if (clipboard) clipboard(...command); }) : {};
const clipboard = typeof make_clipboard === 'function' && typeof document === 'object' ? make_clipboard(clipboard_calls.receive) : null;
const gamepad = typeof make_gamepad === 'function' && typeof document === 'object' ? make_gamepad(() => { }, () => { }) : null;
const gamepad_calls = typeof make_gamepad_calls === 'function' ? make_gamepad_calls(bytes_of, (...command) => { if (gamepad) gamepad(...command); }, read_gamepads) : {};
const storage_calls = typeof make_storage_calls === 'function' ? make_storage_calls(bytes_of, get_stored, set_stored) : {};
const for_http = (name) => typeof make_http === 'function' && (http = http || make_http(bytes_of, threads))[name];
const events = [];
let canvas = null;
let stop_listening = null;		//when the window is opened
function close_window() {
	if (stop_listening) stop_listening();
	if (sound) sound('silence');
	if (gamepad) gamepad('close');
	stop_listening = null;
}

//Default export of library with window
const page = {
	/** Where the window is, without it a new one is added to the end of the page @type {HTMLCanvasElement | null} */
	get canvas() { return canvas; },
	set canvas(value) {
		if (stop_listening) throw new Error("Canvas can't be changed when the window is opened");
		if (value !== null && typeof (value && value.getContext) !== 'function') throw new TypeError('canvas must be element <canvas>');
		canvas = value;
	},
	/** Asks the user for vibrations of DualSense, browsers don't know them. Call it from a click, others work without it @returns {Promise<boolean>} */
	allow_rumble() { return gamepad ? gamepad('allow') : Promise.resolve(false); },
	/** Closes the window as Window.close, it can be opened again */
	stop() { if (stop_listening) events.push([EVENT.Close, 0, 0]); },
};

const web = {
	web_write(data, size) { if (error_text === null) write(bytes_of(data, size)); else error_text += errors.decode(bytes_of(data, size), { stream: true }); },
	web_error() { if (error_text === null) error_text = ''; },
	web_exit(code) { throw new Exit(code); },
	web_call(index) {
		if (index == 0 && !calls) calls = calls_of(new Error());
		return calls[index] || 0;
	},
	web_is_console: () => 0,
	web_time: () => BigInt(Date.now()) * 1000000n,
	web_clock: () => performance.now() / 1000,
	web_random: () => BigInt(Math.floor(Math.random() * 2 ** 53)),
	web_sleep: sleep,
	web_offset: (timestamp) => -60 * new Date(Number(timestamp) * 1000).getTimezoneOffset() | 0,

	web_window_open(title, size, width, height) {
		if (!canvas && typeof document === 'object') document.body.append(canvas = document.createElement('canvas'));
		if (!gl || !canvas) return 0;
		canvas.width = width;
		canvas.height = height;
		canvas.style.cursor = CURSORS[0];
		if (!gl.open(canvas)) return 0;
		web.web_window_title(title, size);
		events.splice(0, events.length, [EVENT.FocusLost, 0, 0]);		//nothing is pressed from the last time
		stop_listening = listen(canvas, () => ({ width, height }), (...event) => events.push(event));
		return 1;
	},
	web_window_title(title, size) { canvas.setAttribute('aria-label', texts.decode(bytes_of(title, size))); },
	web_window_fullscreen(is_on) { set_fullscreen(canvas, is_on != 0); },
	web_window_cursor(number) { canvas.style.cursor = CURSORS[number]; },
	web_window_run(step) {
		const procedure = wasm.table.get(Number(step));		//value of procedure is its place in the table
		const next = () => {
			run(procedure);
			if (stop_listening) requestAnimationFrame(next);
		};
		requestAnimationFrame(next);
		throw new Stay();
	},
	web_sound_open: () => sound ? 1 : 0,
	web_window_end: close_window,
	web_next_event(to) {
		if (!events.length) return 0;
		const place = Number(to) - FIRST_ADDRESS;
		const event = events.shift();
		if (event[0] == EVENT.Size) { canvas.width = event[1]; canvas.height = event[2]; }
		event.forEach((value, i) => memory().setBigInt64(place + i * 8, BigInt(Math.round(value)), true));
		return 1;
	},
};
const imports = new Proxy(web, { get: (target, name) => target[name] || (gl && gl.all[name]) || for_http(name) || sound_calls[name] || clipboard_calls[name] || gamepad_calls[name] || storage_calls[name] || (() => { throw new Error(`'${name}' can't be used in library`); }) });

//Runtime error is error of JavaScript, the program can't go on after it
function run(action) {
	if (is_ended) throw new Error('The library already ended by an error');
	is_staying = false;
	const limit = Error.stackTraceLimit;
	Error.stackTraceLimit = Infinity;	//all calls are needed for errors
	let failed;
	try {
		try { return action(); }
		catch (error) {
			if (!(error instanceof WebAssembly.RuntimeError || error instanceof RangeError)) throw error;
			calls = calls_of(error);
			wasm.trap(error instanceof RangeError ? 1 : 0);
		}
	}
	catch (error) {
		if (error instanceof Stay) { is_staying = true; return; }
		failed = error;
	}
	finally {
		Error.stackTraceLimit = limit;
		end_line();
	}
	is_ended = true;
	close_window();
	throw failed instanceof Exit ? new Error(error_text === null ? `The library ended with code ${failed.code}` : error_text.trim()) : failed;
}

// ---------------------------------------- values
//Type is name of number, { members, size } for struct or { of, count } for array inside of it
const KINDS = {
	s8: { size: 1, bits: 8, is_signed: true, List: Int8Array }, s16: { size: 2, bits: 16, is_signed: true, List: Int16Array }, s32: { size: 4, bits: 32, is_signed: true, List: Int32Array },
	u8: { size: 1, bits: 8, List: Uint8Array }, u16: { size: 2, bits: 16, List: Uint16Array }, u32: { size: 4, bits: 32, List: Uint32Array },
	s64: { size: 8, bits: 64, is_signed: true }, u64: { size: 8, bits: 64 }, ptr: { size: 8, bits: 64 },
	f32: { size: 4, List: Float32Array }, f64: { size: 8, List: Float64Array }, bool: { size: 1 }, char: { size: 1 }, rune: { size: 4 },
};
const size_of = (type) => type.members ? type.size : type.of ? type.count * size_of(type.of) : KINDS[type].size;
const number = new DataView(new ArrayBuffer(8));	//for bits of floats

//All parameters are 64 bits
function to_bits(type, value, place) {
	if (type === 'f64' || type === 'f32') {
		if (typeof value !== 'number') throw new TypeError(`${place} must be number`);
		if (type === 'f64') { number.setFloat64(0, value); return number.getBigInt64(0); }
		number.setFloat32(0, value);
		return BigInt(number.getUint32(0));
	}
	if (type === 'bool') {
		if (typeof value !== 'boolean') throw new TypeError(`${place} must be true or false`);
		return value ? 1n : 0n;
	}
	if (type === 'char') {
		const code = typeof value === 'string' && value.length === 1 ? value.charCodeAt(0) : value;
		if (!Number.isInteger(code) || code < 0 || code > 255) throw new TypeError(`${place} must be one letter with code to 255`);
		return BigInt(code);
	}
	if (type === 'rune') {
		const code = typeof value === 'string' && [...value].length === 1 ? value.codePointAt(0) : value;
		if (!Number.isInteger(code) || code < 0 || code > 0x10FFFF) throw new TypeError(`${place} must be one letter`);
		return BigInt(code);
	}
	if (type === 'ptr' && (value === null || value === undefined)) return 0n;
	if (typeof value !== 'bigint' && !Number.isInteger(value)) throw new TypeError(`${place} must be whole number`);
	const { bits, is_signed } = KINDS[type];
	const bigger = BigInt(value);
	if ((is_signed ? BigInt.asIntN(bits, bigger) : BigInt.asUintN(bits, bigger)) !== bigger) throw new RangeError(`${place} is too big or too small for ${type}`);
	return bigger;
}

//Whole number which doesn't fit to number exactly is BigInt
function from_bits(type, value) {
	if (type === 'f64') { number.setBigInt64(0, value); return number.getFloat64(0); }
	if (type === 'f32') { number.setUint32(0, Number(BigInt.asUintN(32, value))); return number.getFloat32(0); }
	if (type === 'bool') return (value & 255n) !== 0n;
	if (type === 'char') return String.fromCharCode(Number(value & 255n));
	if (type === 'rune') return String.fromCodePoint(Math.min(Number(value & 0xFFFFFFFFn), 0x10FFFF));
	const { bits, is_signed } = KINDS[type];
	const right = is_signed ? BigInt.asIntN(bits, value) : BigInt.asUintN(bits, value);
	const result = Number(right);
	return Number.isSafeInteger(result) ? result : right;
}

function write_value(type, address, value, place) {
	if (type.members) {
		if (value === null || typeof value !== 'object') throw new TypeError(`${place} must be object`);
		for (const [name, member, offset] of type.members) write_value(member, address + offset, value[name], `${place}.${name}`);
	}
	else if (type.of) {
		if (value === null || typeof value !== 'object' || value.length !== type.count) throw new TypeError(`${place} must be array with ${type.count} elements`);
		for (let i = 0; i < type.count; i++) write_value(type.of, address + i * size_of(type.of), value[i], `${place}[${i}]`);
	}
	else {
		const bits = to_bits(type, value, place), size = KINDS[type].size, to = memory();
		if (size === 8) to.setBigUint64(address - FIRST_ADDRESS, BigInt.asUintN(64, bits), true);
		else for (let i = 0; i < size; i++) to.setUint8(address - FIRST_ADDRESS + i, Number(bits >> BigInt(i * 8) & 255n));
	}
}

function read_value(type, address) {
	if (type.members) return Object.fromEntries(type.members.map(([name, member, offset]) => [name, read_value(member, address + offset)]));
	if (type.of) return Array.from({ length: type.count }, (_, i) => read_value(type.of, address + i * size_of(type.of)));
	const size = KINDS[type].size, from = memory();
	if (size === 8) return from_bits(type, from.getBigInt64(address - FIRST_ADDRESS, true));
	let bits = 0n;
	for (let i = 0; i < size; i++) bits |= BigInt(from.getUint8(address - FIRST_ADDRESS + i)) << BigInt(i * 8);
	return from_bits(type, bits);
}

//Changes only what the program changed, before are the bytes from the start of the call
function update_value(type, address, value, before, offset) {
	if (type.members) for (const [name, member, inside] of type.members) update_part(member, address + inside, value, name, before, offset + inside);
	else if (type.of) for (let i = 0; i < type.count; i++) update_part(type.of, address + i * size_of(type.of), value, i, before, offset + i * size_of(type.of));
}
function update_part(type, address, parent, name, before, offset) {
	const now = bytes_of(address, size_of(type));
	if (now.every((it, i) => it === before[offset + i])) return;
	if (typeof type === 'string') parent[name] = read_value(type, address);
	else update_value(type, address, parent[name], before, offset);
}

// ---------------------------------------- procedures
//Parameter is type, 'string', { list, is_changed } for array or { pointer } to struct. Everything is copied to the memory of the program and freed after the call
function procedure(name, parameters, result) {
	const call = (...values) => {
		const blocks = [], changed = [], numbers = [];
		const allocate = (size) => {
			const block = Number(run(() => wasm.allocate(BigInt(size))));
			blocks.push(block);
			return block;
		};
		try {
			parameters.forEach(([parameter, type], i) => {
				const value = values[i], place = `${name}: ${parameter}`;
				if (type === 'string') {
					if (typeof value !== 'string') throw new TypeError(`${place} must be string`);
					const bytes = new TextEncoder().encode(value), block = allocate(bytes.length + 1);		//there is also zero at the end
					bytes_of(block, bytes.length).set(bytes);
					numbers.push(BigInt(block), BigInt(bytes.length));
				}
				else if (type.list) {
					if (value === null || typeof value !== 'object' || !Number.isInteger(value.length)) throw new TypeError(`${place} must be array`);
					const list = { of: type.list, count: value.length }, size = size_of(list), block = allocate(size + 1);
					const { List } = KINDS[type.list] || {};
					const is_same = List && value instanceof List;
					if (is_same) new List(wasm.memory.buffer, block - FIRST_ADDRESS, value.length).set(value);
					else write_value(list, block, value, place);
					if (type.is_changed) {
						if (is_same) changed.push(() => value.set(new List(wasm.memory.buffer, block - FIRST_ADDRESS, value.length)));
						else { const before = bytes_of(block, size).slice(); changed.push(() => update_value(list, block, value, before, 0)); }
					}
					numbers.push(BigInt(block), BigInt(value.length));
				}
				else if (type.pointer && value !== null && typeof value === 'object') {
					const block = allocate(type.pointer.size);
					write_value(type.pointer, block, value, place);
					const before = bytes_of(block, type.pointer.size).slice();
					changed.push(() => update_value(type.pointer, block, value, before, 0));
					numbers.push(BigInt(block));
				}
				else numbers.push(to_bits(type.pointer ? 'ptr' : type, value, place));
			});

			const has_count = result === 'string' || (result && result.list);
			const count_place = has_count ? allocate(8) : 0;
			if (has_count) numbers.push(BigInt(count_place));
			const returned = run(() => wasm['$' + name](...numbers));
			if (is_staying) { blocks.length = 0; return; }
			for (const it of changed) it();
			if (!result) return;
			if (!has_count) return from_bits(result, returned);

			const block = Number(returned), count = Number(memory().getBigInt64(count_place - FIRST_ADDRESS, true));
			blocks.push(block);
			if (result === 'string') return texts.decode(bytes_of(block, count));
			const { List } = KINDS[result.list] || {};
			return List ? new List(wasm.memory.buffer.slice(block - FIRST_ADDRESS, block - FIRST_ADDRESS + count * size_of(result.list))) : read_value({ of: result.list, count }, block);
		}
		finally { if (!is_ended) for (const it of blocks) run(() => wasm.release(BigInt(it))); }
	};
	return Object.defineProperty(call, 'name', { value: name });
}

{{modules}}const program = Uint8Array.from(atob('{{program}}'), (it) => it.charCodeAt(0));
wasm = (await WebAssembly.instantiate(program, { web: imports })).instance.exports;
run(() => wasm.start());

{{procedures}}
