//Runs program built with --target=wasm. In Node it's: node web.js program.wasm
//The compiler places this file also to the page made by --build=program.html, there it's in a worker, so the program can wait and the page still works
Error.stackTraceLimit = Infinity;	//all calls are needed for errors
const FIRST_ADDRESS = 1024;			//memory starts at this address of the program

class Exit extends Error { constructor(code) { super(); this.code = code; } }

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

//write gets bytes of the output, returns exit code
function run_program(bytes, is_console, write) {
	let memory;
	let calls = null;
	const web = {
		web_write(data, size) { write(new Uint8Array(memory.buffer, Number(data) - FIRST_ADDRESS, Number(size))); },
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
	};

	try {
		const { exports } = new WebAssembly.Instance(new WebAssembly.Module(bytes), { web });
		memory = exports.memory;
		try { exports.start(); }
		catch (error) {
			if (!(error instanceof WebAssembly.RuntimeError || error instanceof RangeError)) throw error;
			calls = calls_of(error);
			exports.trap(error instanceof RangeError ? 1 : 0);
		}
	}
	catch (error) {
		if (error instanceof Exit) return error.code;
		write(new TextEncoder().encode(String(error && error.stack) + '\n'));
		return 2;
	}
	return 0;
}

if (typeof require === 'function') {
	const fs = require('fs');
	process.exitCode = run_program(fs.readFileSync(process.argv[2]), !!process.stdout.isTTY, (bytes) => {
		for (let i = 0; i < bytes.length;) i += fs.writeSync(1, bytes, i);
	});
}
else {
	self.onmessage = (event) => {
		const code = run_program(event.data, true, (bytes) => self.postMessage(bytes.slice()));
		self.postMessage(code);
	};
}
