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

//write gets bytes of the output and finish exit code. canvas is place for the window, it's only in the page, where tell says what the window wants.
//load_http gives module for downloading when the program needs it. Returns procedure for events of the window
function run_program(bytes, is_console, write, finish, load_http, canvas, tell, stored) {
	let exports;
	let calls = null;
	let is_ended = false;
	const events = [];
	//Pointers are BigInt, without size is it everything to the end of the memory
	const bytes_of = (data, size) => new Uint8Array(exports.memory.buffer, Number(data) - FIRST_ADDRESS, size === undefined ? undefined : Number(size));
	const text_of = (data, size) => new TextDecoder().decode(bytes_of(data, size));
	const gl = typeof make_gl === 'function' ? make_gl(bytes_of) : null;		//it's in graphics.js, which is only in the page
	const sound = tell && typeof make_sound_calls === 'function' ? make_sound_calls(bytes_of, (...command) => tell({ sound: command })) : null;		//also only in the page
	const clipboard = tell && typeof make_clipboard_calls === 'function' ? make_clipboard_calls(bytes_of, (...command) => tell({ clipboard: command })) : null;
	const gamepad = tell && typeof make_gamepad_calls === 'function' ? make_gamepad_calls(bytes_of, (...command) => tell({ gamepad: command })) : null;
	const storage = stored && typeof make_storage_calls === 'function' ? copied_storage(new Map(stored)) : null;
	let http = null;

	//The page has the real one and says when it's full
	let is_full = false;
	function copied_storage(values) {
		return make_storage_calls(bytes_of, (key) => values.get(key), (key, text) => {
			if (text === null) values.delete(key); else values.set(key, text);
			tell({ storage: [key, text] });
			return !is_full;
		});
	}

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
		web_window_title(title, size) { tell({ title: text_of(title, size) }); },
		web_window_fullscreen(is_on) { tell({ is_fullscreen: is_on != 0 }); },
		web_window_cursor(number) { tell({ cursor: number }); },
		web_window_run(step) {
			const procedure = exports.table.get(Number(step));		//value of procedure is its place in the table
			const next = () => {
				guard(procedure);
				if (!is_ended) requestAnimationFrame(next);
			};
			requestAnimationFrame(next);
			throw new Stay();
		},
		web_sound_open() { return sound ? 1 : 0; },
		web_next_event(to) {
			if (!events.length) return 0;
			const place = bytes_of(to, 24);
			const view = new DataView(place.buffer, place.byteOffset);
			const event = events.shift();
			if (event[0] == 11) { canvas.width = event[1]; canvas.height = event[2]; }		//Size, the page itself can't change it
			event.forEach((value, i) => view.setBigInt64(i * 8, BigInt(Math.round(value)), true));
			return 1;
		},
	};
	const for_http = (name) => name.startsWith('web_http_') && (http = http || load_http(bytes_of))[name];
	const for_sound = (name) => name.startsWith('web_sound_') && (sound ? sound[name] : () => { });
	const for_clipboard = (name) => name.startsWith('web_clipboard_') && (clipboard ? clipboard[name] : () => -1n);
	const for_gamepad = (name) => name.startsWith('web_gamepad_') && (gamepad ? gamepad[name] : () => 0);
	const for_storage = (name) => name.startsWith('web_storage_') && (storage ? storage[name] : () => name == 'web_storage_size' ? -1n : 0);
	const all = new Proxy(web, { get: (target, name) => target[name] || for_http(name) || for_sound(name) || for_clipboard(name) || for_gamepad(name) || for_storage(name) || (gl ? gl.all[name] : () => { throw new Error('There is no window'); }) });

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
	return (event) => {
		if (event.pasted !== undefined) clipboard.receive(event.pasted);
		else if (event.gamepads) gamepad.receive(event.gamepads);
		else if (event.is_storage_full) is_full = true;
		else events.push(event);
	};
}

if (typeof require === 'function') {
	const fs = require('fs');
	const load_http = (bytes_of) => new Function(fs.readFileSync(require('path').join(__dirname, 'http.js'), 'utf8') + '\nreturn make_http;')()(bytes_of, require('worker_threads'));
	run_program(fs.readFileSync(process.argv[2]), !!process.stdout.isTTY, (bytes) => {
		for (let i = 0; i < bytes.length;) i += fs.writeSync(1, bytes, i);
	}, (code) => process.exitCode = code, load_http);
}
else {
	//The first message is the program with canvas, the others are events of the window
	let add_event = null;
	self.onmessage = (event) => {
		if (add_event) return add_event(event.data);
		add_event = run_program(event.data.program, true, (bytes) => self.postMessage(bytes.slice()), (code) => self.postMessage(code), make_http, event.data.canvas, (window) => self.postMessage(window), event.data.stored);
	};
}
