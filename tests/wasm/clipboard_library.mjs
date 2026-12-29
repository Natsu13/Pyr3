//Uses clipboard_library.js made from clipboard_library.pyr, the page and its clipboard are only pretended
let next = null;
globalThis.requestAnimationFrame = (action) => { next = action; };
const picture = async () => { const action = next; next = null; action(); await new Promise((done) => setTimeout(done)); };

const page_events = new EventTarget();
globalThis.addEventListener = (name, action) => page_events.addEventListener(name, action);
globalThis.document = { activeElement: null, createElement: () => ({ style: {}, select() { }, remove() { } }), body: { append: (area) => console.log('older way', area.value) }, execCommand() { } };
const set_clipboard = (value) => Object.defineProperty(globalThis, 'navigator', { configurable: true, value: { clipboard: value } });
let held = '';
set_clipboard({ writeText: async (text) => { held = text; }, readText: async () => { console.log('the browser asks'); return held; } });

const { default: page, start } = await import('./clipboard_library.js');
const canvas = new EventTarget();
Object.assign(canvas, { style: {}, focus() { }, setAttribute() { }, getContext: () => ({}), getBoundingClientRect: () => ({ left: 0, top: 0, width: 100, height: 100 }), ownerDocument: document });
page.canvas = canvas;
const press = async (key) => {
	for (const name of ['keydown', 'keyup']) canvas.dispatchEvent(Object.assign(new Event(name, { cancelable: true }), { key: key.toLowerCase(), keyCode: key.charCodeAt(0), ctrlKey: true, getModifierState: () => false }));
	await picture();
	await picture();
};
const paste = (text) => page_events.dispatchEvent(Object.assign(new Event('paste'), { clipboardData: { getData: () => text } }));

start();
await press('C');
console.log(held);
await press('V');
paste('from Ctrl+V');		//the browser isn't asked, but only once
await press('V');
await press('V');
set_clipboard({ writeText: async () => { throw new Error(); }, readText: async () => { throw new Error(); } });
await press('C');
await press('V');
set_clipboard(undefined);
await press('C');
await press('V');
