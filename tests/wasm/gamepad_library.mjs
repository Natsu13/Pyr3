//Uses gamepad_library.js made from gamepad_library.pyr, gamepads and the page are only pretended
let next = null;
globalThis.requestAnimationFrame = (action) => { next = action; };
globalThis.cancelAnimationFrame = () => { };
let time = 1000;
performance.now = () => time;
const picture = (milliseconds = 16) => { time += milliseconds; const action = next; next = null; action(); };

const page_events = new EventTarget();
globalThis.addEventListener = (name, action) => page_events.addEventListener(name, action);
globalThis.document = { activeElement: null };
let gamepads = [null, null, null, null];
Object.defineProperty(globalThis, 'navigator', { configurable: true, value: { getGamepads: () => gamepads } });
const make = (mapping, buttons, axes) => ({
	connected: true, mapping, axes, buttons: Array.from({ length: 17 }, (_, i) => ({ pressed: i in buttons, value: buttons[i] || 0 })),
	vibrationActuator: { playEffect: async (kind, it) => console.log(kind, it.duration, it.strongMagnitude, it.weakMagnitude), reset: async () => console.log('quiet') },
});

const { default: page, start } = await import('./gamepad_library.js');
const canvas = new EventTarget();
Object.assign(canvas, { style: {}, focus() { }, setAttribute() { }, getContext: () => ({}), getBoundingClientRect: () => ({ left: 0, top: 0, width: 100, height: 100 }), ownerDocument: document });
page.canvas = canvas;
start();
picture();
canvas.dispatchEvent(new Event('focus'));
picture();
gamepads = [make('', { 0: 1 }, [0, 0, 0, 0]), make('standard', {}, [0.1, 0, 0, 0])];		//the first one has unknown places
picture(300);
picture(300);
picture(300);
gamepads[1] = make('standard', { 0: 1, 6: 1, 7: 0.56, 15: 1 }, [-1, 0, 0, 1]);
picture();
picture();
page_events.dispatchEvent(new Event('blur'));		//hidden page
canvas.dispatchEvent(new Event('blur'));
picture();
canvas.dispatchEvent(new Event('focus'));
picture();
gamepads[1] = make('standard', {}, [0, 0, 0, 0]);
picture();
gamepads[1] = make('standard', { 0: 1 }, [0, 0, 0, 0]);
picture();
gamepads[1] = null;
picture();
gamepads[1] = make('standard', { 9: 1 }, [0, 0, 0, 0]);
for (let i = 0; i < 4 && next; i++) picture(300);
console.log(next);
//DualSense has no motors for the browser, the messages go by WebHID after the user allows it
const make_device = (report) => ({
	vendorId: 0x054c, productId: 0x0df2, opened: false, collections: [{ outputReports: [{ reportId: report }] }],
	async open() { this.opened = true; }, async sendReport(id, data) { console.log('message', id, data.length, ...data.slice(0, 6), 'sum', ...data.slice(-4)); },
});
let allowed = [];
navigator.hid = { getDevices: async () => allowed, requestDevice: async ({ filters }) => { console.log('user is asked', filters.length); return allowed = [device]; } };
const wait = () => new Promise((done) => setTimeout(done, 5));
const sony = (buttons) => Object.assign(make('standard', buttons, [0, 0, 0, 0]), { id: 'DualSense Edge (STANDARD GAMEPAD Vendor: 054c Product: 0df2)', vibrationActuator: null });
let device = make_device(2);
gamepads = [sony({})];
start();
canvas.dispatchEvent(new Event('focus'));
for (let i = 0; i < 4; i++) picture(300);
const press = async () => { gamepads = [sony({ 0: 1 })]; picture(); await wait(); gamepads = [sony({})]; picture(); await wait(); };
await press();		//nothing, it isn't allowed
console.log(await page.allow_rumble());
await press();
device.sendReport = async () => { throw new Error('disconnected'); };
await press();
allowed = [make_device(0x31)];
await press();
page.stop();
picture();
await wait();

navigator.getGamepads = () => { throw new Error('forbidden'); };
start();
picture();
page.stop();
picture();
