//Storage of the browser for module storage. Only the page can use it, the program in its worker has a copy and sends changes.
//The compiler places it to the page made by --build=name.html and to the module made by --build=name.js
const STORED = 'pyr3:';		//start of all keys, the page can have also its own

//Procedures for the program. get returns text or null, set with null removes it and returns false when it can't be stored
function make_storage_calls(bytes_of, get, set) {
	const text_of = (text, count) => new TextDecoder('utf-8', { ignoreBOM: true }).decode(bytes_of(text, count).slice());
	let found = null;
	return {
		web_storage_size(name, count) {
			const text = get(STORED + text_of(name, count));
			found = typeof text === 'string' ? new TextEncoder().encode(text) : null;
			return BigInt(found ? found.length : -1);
		},
		web_storage_read(to) { bytes_of(to, found.length).set(found); found = null; },
		web_storage_write(name, count, text, size) { return set(STORED + text_of(name, count), text_of(text, size)) ? 1 : 0; },
		web_storage_remove(name, count) { return set(STORED + text_of(name, count), null) ? 1 : 0; },
	};
}

//The browser can forbid it or it can be full
function get_stored(key) {
	try { return localStorage.getItem(key); } catch (error) { return null; }
}
function set_stored(key, text) {
	try {
		if (text === null) localStorage.removeItem(key); else localStorage.setItem(key, text);
		return true;
	}
	catch (error) { return false; }
}

//Everything for the copy in the worker, null when it's forbidden
function all_stored() {
	try { return Object.entries(localStorage).filter(([key]) => key.startsWith(STORED)); } catch (error) { return null; }
}
