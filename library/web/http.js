//Downloading for module http. In the page it's also inside of the page made by --build=program.html and in library.js, only when the library uses it. In Node web.js loads it
//The program waits for the answer, so in the browser it's XMLHttpRequest which waits too, and Node asks from other thread
const NO_ANSWER = -1, TOO_LATE = -2, TOO_BIG = -3, NOT_SAFE = -4;		//the same numbers are in http.pyr

function make_http(bytes_of, threads) {
	let answer = null;
	const parts = () => [answer.headers, answer.bytes];
	const ask = typeof XMLHttpRequest === 'function' ? ask_browser : threads ? ask_node(threads) : () => ({ status: NO_ANSWER });

	return {
		//question has lines: method, address and headers. Returns status or one of the numbers above
		web_http_send(question, size, text, count, timeout, limit) {
			const [method, url, ...lines] = letters_of(bytes_of(question, size)).split('\r\n');
			const headers = lines.filter((it) => it).map((it) => [it.slice(0, it.indexOf(':')), it.slice(it.indexOf(':') + 2)]);
			const body = method === 'GET' || method === 'HEAD' ? null : bytes_of(text, count).slice();
			answer = null;
			const result = ask({ method, url, headers, body, timeout: Math.max(Number(timeout), 1) });
			if (result.status <= 0) return BigInt(result.status);
			if (url.startsWith('https:') && result.url.startsWith('http:')) return BigInt(NOT_SAFE);
			if (result.bytes.length > Number(limit)) return BigInt(TOO_BIG);
			answer = { headers: Uint8Array.from(result.headers + '\r\n', (it) => it.charCodeAt(0)), bytes: result.bytes };
			return BigInt(result.status);
		},
		//Part 0 are headers with empty line at the end, 1 is text
		web_http_size(part) { return BigInt(parts()[part].length); },
		web_http_read(part, to) {
			const bytes = parts()[part];
			bytes_of(to, bytes.length).set(bytes);
			if (part === 1) answer = null;
		},
	};
}

//In headers is every byte one letter, so UTF-8 stays as it is
function letters_of(bytes) {
	let result = '';
	for (const it of bytes) result += String.fromCharCode(it);
	return result;
}

function ask_browser({ method, url, headers, body, timeout }) {
	const request = new XMLHttpRequest();
	const is_page = typeof document === 'object';		//there it can't have timeout and gives only text
	const start = performance.now();
	try {
		request.open(method, url, false);
		if (is_page) request.overrideMimeType('text/plain; charset=x-user-defined');
		else {
			request.responseType = 'arraybuffer';
			request.timeout = timeout;
		}
		for (const [name, value] of headers) request.setRequestHeader(name, value);
		request.send(body);
	}
	catch (error) { return { status: error.name === 'TimeoutError' || (!is_page && performance.now() - start >= timeout) ? TOO_LATE : NO_ANSWER }; }
	if (!request.status) return { status: NO_ANSWER };
	return { status: request.status, url: request.responseURL, headers: request.getAllResponseHeaders(), bytes: is_page ? bytes_of_text(request.responseText) : new Uint8Array(request.response || 0) };
}

//Bytes from 128 are letters from 0xF780. Only text with mark of UTF-8 at the start is decoded anyway and the mark isn't there
function bytes_of_text(text) {
	const result = new Uint8Array(text.length);
	for (let i = 0; i < text.length; i++) {
		const code = text.charCodeAt(i);
		if (code >= 128 && (code < 0xF780 || code > 0xF7FF)) return new TextEncoder().encode('\uFEFF' + text);
		result[i] = code;
	}
	return result;
}

//Thread is started with the first question and it doesn't hold the program
function ask_node({ Worker, MessageChannel, receiveMessageOnPort }) {
	const source = `require('worker_threads').parentPort.on('message', async ({ question, port, signal }) => {
		const { method, url, headers, body, timeout } = question;
		let result;
		try {
			const answer = await fetch(url, { method, headers, body, signal: AbortSignal.timeout(timeout) });
			const bytes = new Uint8Array(await answer.arrayBuffer());
			result = { status: answer.status, url: answer.url, headers: Array.from(answer.headers, ([name, value]) => name + ': ' + value + '\\r\\n').join(''), bytes };
		}
		catch (error) { result = { status: error.name === 'TimeoutError' ? ${TOO_LATE} : ${NO_ANSWER} }; }
		port.postMessage(result);
		Atomics.store(signal, 0, 1);
		Atomics.notify(signal, 0);
	});`;
	let worker = null;
	return (question) => {
		if (!worker) {
			worker = new Worker(source, { eval: true });
			worker.unref();
		}
		const { port1, port2 } = new MessageChannel();
		const signal = new Int32Array(new SharedArrayBuffer(4));
		worker.postMessage({ question, port: port2, signal }, [port2]);
		Atomics.wait(signal, 0, 0);
		const { message } = receiveMessageOnPort(port1);
		port1.close();
		return message;
	};
}
