//Keyboard and mouse for module window. The compiler places it to the page made by --build=name.html and to the module made by --build=name.js
const EVENT = { KeyDown: 1, KeyUp: 2, Text: 3, MouseMove: 4, MouseDown: 5, MouseUp: 6, Wheel: 7, FocusLost: 8, Close: 9, Focus: 10 };	//the same is in window.pyr

//Events are for web_next_event: number from EVENT and two others. size returns width and height which the program knows, the canvas can be shown in other size.
//Returns procedure which ends it
function listen(canvas, size, send) {
	const ending = new AbortController();
	const on = (name, action) => canvas.addEventListener(name, action, { signal: ending.signal, passive: false });
	const move = (event) => {
		const area = canvas.getBoundingClientRect(), { width, height } = size();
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
	return () => ending.abort();
}
