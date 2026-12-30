//Uses fullscreen_library.js made from fullscreen_library.pyr, canvas and the page are only pretended
let next = null;
globalThis.requestAnimationFrame = (action) => { next = action; };
const picture = async () => { const action = next; next = null; if (action) action(); await null; await null; await null; };
globalThis.devicePixelRatio = 2;
Object.defineProperty(globalThis, 'navigator', { configurable: true, value: { keyboard: { lock: async (keys) => console.log('locked', ...keys) } } });

const { default: page, start } = await import('./fullscreen_library.js');
const canvas = new EventTarget();
let is_allowed = false;
const change = (element) => { canvas.ownerDocument.fullscreenElement = element; canvas.dispatchEvent(new Event('fullscreenchange')); };
Object.assign(canvas, {
	style: {}, focus() { }, setAttribute() { }, getContext: () => ({ viewport: (...place) => console.log('viewport', ...place) }),
	getBoundingClientRect: () => canvas.ownerDocument.fullscreenElement ? { left: 0, top: 0, width: 960, height: 540 } : { left: 10, top: 20, width: 100, height: 50 },
	requestFullscreen: async () => { console.log('asked'); if (!is_allowed) throw new Error('not allowed'); change(canvas); },
	ownerDocument: { activeElement: canvas, fullscreenElement: null, exitFullscreen: async () => { console.log('ended'); change(null); } },
});
const press = async (key, keyCode) => {
	for (const name of ['keydown', 'keyup']) canvas.dispatchEvent(Object.assign(new Event(name, { cancelable: true }), { key, keyCode, getModifierState: () => false }));
	await picture();
	await picture();
	canvas.dispatchEvent(Object.assign(new Event('pointermove'), { clientX: 60, clientY: 45 }));
	await picture();
	console.log('canvas', canvas.width, canvas.height);
};
page.canvas = canvas;
start();
await press('f', 70);		//the browser doesn't allow it
is_allowed = true;
await press('f', 70);
await press('f', 70);
await press('f', 70);
change(null);				//the user ended it
await picture();
await press('f', 70);
await press('Escape', 27);	//window is closed, so also the screen is back
