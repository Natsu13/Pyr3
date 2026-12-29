//Runs program built with --target=wasm. In Node it's: node web.js program.wasm
//The compiler places this file also to the page made by --build=program.html, there it's in a worker, so the program can wait and the page still works
Error.stackTraceLimit = Infinity;	//all calls are needed for errors
const FIRST_ADDRESS = 1024;			//memory starts at this address of the program

class Exit extends Error { constructor(code) { super(); this.code = code; } }
class Stay extends Error { }		//the program goes on, the browser calls it for every picture

const calls_of = (error) => Array.from(String(error.stack).matchAll(/wasm-function\[\d+\]:0x([0-9a-f]+)/g), (it) => parseInt(it[1], 16));

//Only shared memory can be used for waiting
let waiting = null;
function sleep(milliseconds) {
	try {
		if (!waiting) waiting = new Int32Array(new WebAssembly.Memory({ initial: 1, maximum: 1, shared: true }).buffer);
		Atomics.wait(waiting, 0, 0, milliseconds);
	}
	catch (error) {
		const end = performance.now() + milliseconds;
		while (performance.now() < end) { }
	}
}

//OpenGL for module gl. Objects are numbers in the program, text and data are pointers to its memory
function make_gl(bytes_of) {
	const objects = [null];
	const add = (object) => { const free = objects.indexOf(undefined); if (free < 0) return objects.push(object) - 1; objects[free] = object; return free; };
	const text_of = (data, count) => new TextDecoder().decode(bytes_of(data, count).slice());
	let gl = null;

	//Pixels in the type which WebGL wants, 0 is without data
	const pixels = (type, data) => {
		if (!data) return null;
		const bytes = bytes_of(data);
		const Type = { 0x1400: Int8Array, 0x1402: Int16Array, 0x1403: Uint16Array, 0x1404: Int32Array, 0x1405: Uint32Array, 0x1406: Float32Array, 0x140B: Uint16Array }[type];
		return Type ? new Type(bytes.buffer, bytes.byteOffset, Math.floor(bytes.length / Type.BYTES_PER_ELEMENT)) : bytes;
	};
	const floats = (data, count) => new Float32Array(bytes_of(data, count * 4).slice().buffer);

	const procedures = {
		glPixelStorei: (name, value) => gl.pixelStorei(name, value),
		glReadPixels: (x, y, width, height, format, type, data) => gl.readPixels(x, y, width, height, format, type, pixels(type, data)),
		glDrawElements: (mode, count, type, offset) => gl.drawElements(mode, count, type, Number(offset)),
		glDrawElementsInstanced: (mode, count, type, offset, instances) => gl.drawElementsInstanced(mode, count, type, Number(offset), instances),
		glBindTexture: (target, it) => gl.bindTexture(target, objects[it]),
		glTexImage2D: (target, level, kind, width, height, border, format, type, data) => gl.texImage2D(target, level, kind, width, height, border, format, type, pixels(type, data)),
		glTexSubImage2D: (target, level, x, y, width, height, format, type, data) => gl.texSubImage2D(target, level, x, y, width, height, format, type, pixels(type, data)),
		glBindBuffer: (target, it) => gl.bindBuffer(target, objects[it]),
		glBufferData: (target, size, data, usage) => gl.bufferData(target, data ? bytes_of(data, size) : Number(size), usage),
		glBufferSubData: (target, offset, size, data) => gl.bufferSubData(target, Number(offset), bytes_of(data, size)),
		glBindVertexArray: (it) => gl.bindVertexArray(objects[it]),
		glVertexAttribPointer: (index, count, type, is_normalized, stride, offset) => gl.vertexAttribPointer(index, count, type, !!is_normalized, stride, Number(offset)),
		glCreateShader: (kind) => add(gl.createShader(kind)),
		glCompileShader: (it) => gl.compileShader(objects[it]),
		glDeleteShader: (it) => { gl.deleteShader(objects[it]); if (it) objects[it] = undefined; },
		glCreateProgram: () => add(gl.createProgram()),
		glAttachShader: (program, it) => gl.attachShader(objects[program], objects[it]),
		glLinkProgram: (it) => gl.linkProgram(objects[it]),
		glUseProgram: (it) => gl.useProgram(objects[it]),
		glDeleteProgram: (it) => { gl.deleteProgram(objects[it]); if (it) objects[it] = undefined; },
		glUniform1i: (place, value) => gl.uniform1i(objects[place + 1], value),
		glUniform1f: (place, x) => gl.uniform1f(objects[place + 1], x),
		glUniform2f: (place, x, y) => gl.uniform2f(objects[place + 1], x, y),
		glUniform3f: (place, x, y, z) => gl.uniform3f(objects[place + 1], x, y, z),
		glUniform4f: (place, x, y, z, w) => gl.uniform4f(objects[place + 1], x, y, z, w),
		glUniformMatrix3fv: (place, count, is_transposed, data) => gl.uniformMatrix3fv(objects[place + 1], !!is_transposed, floats(data, count * 9)),
		glUniformMatrix4fv: (place, count, is_transposed, data) => gl.uniformMatrix4fv(objects[place + 1], !!is_transposed, floats(data, count * 16)),
		glBindFramebuffer: (target, it) => gl.bindFramebuffer(target, objects[it]),
		glFramebufferTexture2D: (target, place, kind, it, level) => gl.framebufferTexture2D(target, place, kind, objects[it], level),
		glBindRenderbuffer: (target, it) => gl.bindRenderbuffer(target, objects[it]),
		glFramebufferRenderbuffer: (target, place, kind, it) => gl.framebufferRenderbuffer(target, place, kind, objects[it]),

		web_gl_change(kind, it) {	//the same order as Maker in gl.pyr, creating and deleting take turns
			const name = ['Buffer', 'VertexArray', 'Texture', 'Framebuffer', 'Renderbuffer'][kind >> 1];
			if (kind % 2 == 0) return add(gl['create' + name]());
			gl['delete' + name](objects[it]);
			if (it) objects[it] = undefined;
			return 0;
		},
		set_source: (it, text, count) => gl.shaderSource(objects[it], text_of(text, count)),
		shader_status: (it) => gl.getShaderParameter(objects[it], gl.COMPILE_STATUS) ? 1 : 0,
		program_status: (it) => gl.getProgramParameter(objects[it], gl.LINK_STATUS) ? 1 : 0,
		web_gl_log(it, is_program, to, size) {
			const text = (is_program ? gl.getProgramInfoLog(objects[it]) : gl.getShaderInfoLog(objects[it])) || '';
			return new TextEncoder().encodeInto(text, bytes_of(to, size)).written;
		},
		//Its place is one bigger in objects, so -1 is the empty one. It can be asked in every picture, that's why it's remembered
		find_uniform(it, name, count) {
			const program = objects[it], text = text_of(name, count);
			if (!program.places) program.places = new Map();
			if (!program.places.has(text)) {
				const place = gl.getUniformLocation(program, text);
				program.places.set(text, place ? add(place) - 1 : -1);
			}
			return program.places.get(text);
		},
		find_attrib: (it, name, count) => gl.getAttribLocation(objects[it], text_of(name, count)),
	};

	//The others have only numbers, so glClear is directly clear
	const all = new Proxy(procedures, {
		get(target, name) {
			if (name.startsWith('gl') && !(name in target)) {
				const other = name[2].toLowerCase() + name.slice(3);
				target[name] = (...values) => gl[other](...values);
			}
			const procedure = target[name];
			return procedure && ((...values) => {
				if (!gl) throw new Error("OpenGL can be used only behind Window.open");
				return procedure(...values);
			});
		},
	});
	return { all, open: (canvas) => { gl = canvas.getContext('webgl2', { alpha: false }); return !!gl; } };
}

//write gets bytes of the output and finish exit code. canvas is place for the window, it's only in the page, where tell says what the window wants.
//Returns procedure for events of the window
function run_program(bytes, is_console, write, finish, canvas, tell) {
	let exports;
	let calls = null;
	let is_ended = false;
	const events = [];
	//Pointers are BigInt, without size is it everything to the end of the memory
	const bytes_of = (data, size) => new Uint8Array(exports.memory.buffer, Number(data) - FIRST_ADDRESS, size === undefined ? undefined : Number(size));
	const text_of = (data, size) => new TextDecoder().decode(bytes_of(data, size));
	const gl = make_gl(bytes_of);
	let letter = null;

	const web = {
		web_write(data, size) { write(bytes_of(data, size)); },
		web_exit(code) { throw new Exit(code); },
		web_call(index) {
			if (index == 0 && !calls) calls = calls_of(new Error());
			return calls[index] || 0;
		},
		web_is_console() { return is_console ? 1 : 0; },
		web_time() { return BigInt(Date.now()) * 1000000n; },
		web_clock() { return performance.now() / 1000; },
		web_random() { return BigInt(Math.floor(Math.random() * 2 ** 53)); },
		web_sleep: sleep,
		web_offset(timestamp) { return -60 * new Date(Number(timestamp) * 1000).getTimezoneOffset() | 0; },

		web_window_open(title, size, width, height) {
			if (!canvas) return 0;
			canvas.width = width;
			canvas.height = height;
			if (!gl.open(canvas)) return 0;
			tell({ title: text_of(title, size), width, height });
			return 1;
		},
		//Letter for module draw, white with the same number in all four bytes
		web_draw_letter(text, count, size, x, y, side, to) {
			if (!letter || letter.canvas.width !== side) letter = new OffscreenCanvas(side, side).getContext('2d', { willReadFrequently: true });
			let value = text_of(text, count);
			if (/\p{Extended_Pictographic}/u.test(value)) value += '\uFE0E';	// smile without own colors, only its shape is used
			letter.clearRect(0, 0, side, side);
			letter.font = `${size}px "Segoe UI", system-ui, sans-serif`;
			letter.fillStyle = '#fff';
			letter.fillText(value, x, y);
			const from = letter.getImageData(0, 0, side, side).data, result = bytes_of(to, side * side * 4);
			for (let i = 0; i < from.length; i++) result[i] = from[i | 3];
			return Math.round(letter.measureText(value).width * 64);
		},
		web_window_title(title, size) { tell({ title: text_of(title, size) }); },
		web_window_run(step) {
			const procedure = exports.table.get(Number(step));		//value of procedure is its place in the table
			const next = () => {
				guard(procedure);
				if (!is_ended) requestAnimationFrame(next);
			};
			requestAnimationFrame(next);
			throw new Stay();
		},
		web_next_event(to) {
			if (!events.length) return 0;
			const place = bytes_of(to, 24);
			const view = new DataView(place.buffer, place.byteOffset);
			events.shift().forEach((value, i) => view.setBigInt64(i * 8, BigInt(Math.round(value)), true));
			return 1;
		},
	};
	const all = new Proxy(web, { get: (target, name) => target[name] || gl.all[name] });

	//Error of WebAssembly is reported by the program itself, it ends by web_exit
	function guard(action) {
		let code = 0;
		try {
			try { action(); return; }
			catch (error) {
				if (!(error instanceof WebAssembly.RuntimeError || error instanceof RangeError)) throw error;
				calls = calls_of(error);
				exports.trap(error instanceof RangeError ? 1 : 0);
			}
		}
		catch (error) {
			if (error instanceof Stay) return;
			if (error instanceof Exit) code = error.code;
			else {
				write(new TextEncoder().encode(String(error && error.stack) + '\n'));
				code = 2;
			}
		}
		is_ended = true;
		finish(code);
	}

	guard(() => {
		exports = new WebAssembly.Instance(new WebAssembly.Module(bytes), { web: all }).exports;
		exports.start();
		throw new Exit(0);
	});
	return (event) => events.push(event);
}

if (typeof require === 'function') {
	const fs = require('fs');
	run_program(fs.readFileSync(process.argv[2]), !!process.stdout.isTTY, (bytes) => {
		for (let i = 0; i < bytes.length;) i += fs.writeSync(1, bytes, i);
	}, (code) => process.exitCode = code);
}
else {
	//The first message is the program with canvas, the others are events of the window
	let add_event = null;
	self.onmessage = (event) => {
		if (add_event) return add_event(event.data);
		add_event = run_program(event.data.program, true, (bytes) => self.postMessage(bytes.slice()), (code) => self.postMessage(code), event.data.canvas, (window) => self.postMessage(window));
	};
}
