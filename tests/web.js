//Runs program built with --target=wasm in Node: node tests/web.js program.wasm
const fs = require('fs');

class Exit extends Error { constructor(code) { super(); this.code = code; } }
let memory;
const web = {
	web_write(data, size) { fs.writeSync(1, new Uint8Array(memory.buffer, Number(data), Number(size))); },
	web_exit(code) { throw new Exit(code); },
};

let code = 0;
try {
	const { exports } = new WebAssembly.Instance(new WebAssembly.Module(fs.readFileSync(process.argv[2])), { web });
	memory = exports.memory;
	exports.start();
}
catch (error) {
	if (error instanceof Exit) code = error.code;
	else {
		console.log(String(error && error.stack));
		code = 2;
	}
}
process.exitCode = code;
