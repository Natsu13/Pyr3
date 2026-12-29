//Clipboard for module clipboard. Only the page can use it, the program in its worker gives commands and gets the text by messages.
//The compiler places it to the page made by --build=name.html and to the module made by --build=name.js

//Procedures for the program, send gives the command to the page and receive takes the answer
function make_clipboard_calls(bytes_of, send) {
	let answer = null;
	return {
		web_clipboard_write(text, count) { send('write', new TextDecoder('utf-8', { ignoreBOM: true }).decode(bytes_of(text, count).slice())); },
		web_clipboard_ask() { answer = null; send('ask'); },
		web_clipboard_size() { return BigInt(answer ? answer.length : -1); },
		web_clipboard_read(to) { bytes_of(to, answer.length).set(answer); answer = null; },
		receive(text) { answer = new TextEncoder().encode(text); },
	};
}

//Returns procedure for the commands, answer gets the text. It's empty when the browser or the user doesn't allow it
function make_clipboard(answer) {
	const FRESH = 1000;			//milliseconds
	let pasted = '', pasted_time = -FRESH;
	//Text from Ctrl+V is here before the program asks, so the browser has no question for the user
	addEventListener('paste', (event) => {
		pasted = event.clipboardData ? event.clipboardData.getData('text/plain') : '';
		pasted_time = performance.now();
	});

	//Page which isn't from https has only this older way
	function write_older(text) {
		const area = document.createElement('textarea'), focused = document.activeElement;
		area.value = text;
		area.style.cssText = 'position:fixed;opacity:0';
		document.body.append(area);
		area.select();
		document.execCommand('copy');
		area.remove();
		if (focused) focused.focus();
	}
	const commands = {
		write(text) {
			if (navigator.clipboard) navigator.clipboard.writeText(text).catch(() => write_older(text));
			else write_older(text);
		},
		ask() {
			if (performance.now() - pasted_time < FRESH) {
				pasted_time = -FRESH;
				answer(pasted);
			}
			else if (navigator.clipboard && navigator.clipboard.readText) navigator.clipboard.readText().then(answer, () => answer(''));
			else answer('');
		},
	};
	return (name, ...values) => commands[name](...values);
}
