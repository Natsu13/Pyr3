//Uses window_library.js made from window_library.pyr, canvas and pictures of the browser are only pretended
let next = null;
globalThis.requestAnimationFrame = (action) => { next = action; };
const picture = () => { const action = next; next = null; action(); return next !== null; };

const { default: page, start, set_speed, count } = await import('./window_library.js');
const canvas = new EventTarget();
Object.assign(canvas, {
	style: {}, focus() { }, setPointerCapture() { }, setAttribute: (name, value) => console.log(name, value),
	getContext: (kind) => ({ clearColor: (...color) => console.log(kind, ...color) }),
	getBoundingClientRect: () => ({ left: 10, top: 20, width: 100, height: 50 }),		//shown twice smaller
});
canvas.ownerDocument = { activeElement: canvas };
const send = (name, values) => canvas.dispatchEvent(Object.assign(new Event(name, { cancelable: true }), values));

try { page.canvas = 'game'; } catch (error) { console.log(String(error)); }
page.canvas = canvas;
console.log(start('Hra s oknem', 4), canvas.width, canvas.height);
try { page.canvas = null; } catch (error) { console.log(String(error)); }
send('keydown', { key: ' ', keyCode: 32 });
send('mousedown', { button: 0, clientX: 60, clientY: 45 });
console.log(picture());
set_speed(0.5);
send('keydown', { key: 'ArrowLeft', keyCode: 37 });
console.log(picture());
send('blur', {});
console.log(picture());
send('keydown', { key: ' ', keyCode: 32 });
console.log(picture(), count());

//It can be opened again and closed from outside
send('keydown', { key: ' ', keyCode: 32 });
start('Podruhé', 100);
console.log(picture());
page.stop();
console.log(picture(), count());
page.stop();

start('Chyba', 100);
set_speed(-1);
try { picture(); } catch (error) { console.log(error.message.split('\n')[0]); }
console.log(next);
try { count(); } catch (error) { console.log(String(error)); }
