//Keyboard and mouse for module window. The compiler places it to the page made by --build=name.html and to the module made by --build=name.js
const EVENT = { KeyDown: 1, KeyUp: 2, Text: 3, MouseMove: 4, MouseDown: 5, MouseUp: 6, Wheel: 7, FocusLost: 8, Close: 9, Focus: 10, Size: 11, Fullscreen: 12 };	//the same is in window.pyr

const CURSORS = ['default', 'text', 'pointer'];		//Cursor from window.pyr

//Events are for web_next_event: number from EVENT and two others. size returns width and height which the program knows, the canvas can be shown in other size.
//Returns procedure which ends it
function listen(canvas, size, send) {
	const ending = new AbortController();
	let full = null;		//size of the whole screen in its pixels
	const on = (name, action) => canvas.addEventListener(name, action, { signal: ending.signal, passive: false });
	const move = (event) => {
		const area = canvas.getBoundingClientRect(), { width, height } = full || size();
		send(EVENT.MouseMove, Math.floor((event.clientX - area.left) * width / area.width), Math.floor((event.clientY - area.top) * height / area.height));
	};
	const BUTTONS = [0, 2, 1];		//left, middle and right are Left, Middle and Right from mouse.pyr
	canvas.tabIndex = 0;
	canvas.style.touchAction = 'none';
	on('pointermove', move);
	on('pointerdown', (event) => { canvas.focus(); canvas.setPointerCapture(event.pointerId); });
	//Pointer events come only for the first pressed button
	on('mousedown', (event) => { move(event); if (event.button < 3) send(EVENT.MouseDown, BUTTONS[event.button], 0); event.preventDefault(); canvas.focus(); });
	on('mouseup', (event) => { move(event); if (event.button < 3) send(EVENT.MouseUp, BUTTONS[event.button], 0); });
	on('contextmenu', (event) => event.preventDefault());
	//Without focus it moves the page
	on('wheel', (event) => {
		if (canvas.ownerDocument.activeElement !== canvas) return;
		event.preventDefault();
		send(EVENT.Wheel, -event.deltaY * (event.deltaMode == 1 ? 40 : event.deltaMode == 2 ? 800 : 1.2), 0);
	});
	on('keydown', (event) => {
		const is_text = !event.isComposing && [...event.key].length == 1 && (!(event.ctrlKey || event.metaKey) || event.getModifierState('AltGraph'));
		send(EVENT.KeyDown, event.keyCode, 0);
		if (is_text) send(EVENT.Text, event.key.codePointAt(0), 0);
		//Tab goes out of the canvas and shortcuts of the browser work
		if (event.key != 'Tab' && !event.ctrlKey && !event.metaKey && !(event.keyCode >= 112 && event.keyCode <= 123)) event.preventDefault();
	});
	on('keyup', (event) => send(EVENT.KeyUp, event.keyCode, 0));
	on('blur', () => send(EVENT.FocusLost, 0, 0));
	on('focus', () => send(EVENT.Focus, 0, 0));
	if (canvas.ownerDocument.activeElement === canvas) send(EVENT.Focus, 0, 0);

	const measure = () => {
		const area = canvas.getBoundingClientRect(), old = full;
		full = canvas.ownerDocument.fullscreenElement === canvas ? { width: Math.round(area.width * devicePixelRatio), height: Math.round(area.height * devicePixelRatio) } : null;
		if (!full && !old) return;
		const { width, height } = full || size();
		send(EVENT.Size, width, height);
		if (!full != !old) send(EVENT.Fullscreen, full ? 1 : 0, 0);
	};
	canvas.addEventListener('fullscreenchange', measure);
	const observer = typeof ResizeObserver === 'function' ? new ResizeObserver(() => { if (full) measure(); }) : null;		//turned phone
	if (observer) observer.observe(canvas);
	return () => {
		ending.abort();
		canvas.removeEventListener('fullscreenchange', measure);
		if (observer) observer.disconnect();
		set_fullscreen(canvas, false);
	};
}

//The browser allows it only shortly after key or click. With locked Escape the program gets it and the user must hold it for the end, only some browsers know it
function set_fullscreen(canvas, is_on) {
	const page = canvas.ownerDocument;
	if (is_on == (page.fullscreenElement === canvas)) return;
	if (!is_on) { page.exitFullscreen().catch(() => { }); return; }
	if (!canvas.requestFullscreen) return;
	canvas.requestFullscreen().then(() => {
		if (navigator.keyboard && navigator.keyboard.lock) navigator.keyboard.lock(['Escape']).catch(() => { });
	}, () => { });
}
