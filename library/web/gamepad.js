//Gamepads for module gamepad. Only the page can read them, the program in its worker gives commands and gets their state by messages.
//The compiler places it to the page made by --build=name.html and to the module made by --build=name.js

//Every gamepad is null or 16 buttons and 4 numbers of the sticks. Others than standard have buttons on unknown places.
//The browser shows a gamepad after the first press of its button
function read_gamepads() {
	try {
		return Array.from(navigator.getGamepads(), (it) => !it || !it.connected || it.mapping !== 'standard' ? null :
			[...Array.from({ length: 16 }, (_, i) => it.buttons[i] ? it.buttons[i].value || +it.buttons[i].pressed : 0), ...Array.from({ length: 4 }, (_, i) => it.axes[i] || 0)]);
	}
	catch (error) { return []; }		//page in other page can have it forbidden
}

//Procedures for the program, send gives the command to the page and receive takes the state. With read it's in the page and doesn't wait for it
function make_gamepad_calls(bytes_of, send, read) {
	let states = null;
	return {
		web_gamepad_read(player, to) {
			if (read) states = read();
			else if (!states) { states = []; send('start'); }
			const state = states[player];
			if (!state) return 0;
			const place = bytes_of(to, 160);
			const view = new DataView(place.buffer, place.byteOffset);
			state.forEach((value, i) => view.setFloat64(i * 8, value, true));
			return 1;
		},
		web_gamepad_rumble(player, power) { send('rumble', player, power); },
		receive(value) { states = value; },
	};
}

//Returns procedure for the commands, answer gets the state when it's changed
function make_gamepad(answer) {
	const timers = [];
	let picture = 0, last = '';
	const shake = (player, power) => {
		clearInterval(timers[player]);
		timers[player] = undefined;
		let motor = null;
		try { motor = (navigator.getGamepads()[player] || {}).vibrationActuator; } catch (error) { }
		if (!motor || !motor.playEffect) return;
		if (!power) { motor.reset(); return; }
		//Browsers have 5 seconds as the most, the program ends it itself
		const play = () => motor.playEffect('dual-rumble', { duration: 5000, strongMagnitude: power, weakMagnitude: power }).catch(() => { });
		play();
		timers[player] = setInterval(play, 4500);
	};
	const quiet = () => timers.forEach((timer, player) => { if (timer !== undefined) shake(player, 0); });
	addEventListener('blur', quiet);		//program in hidden page has no pictures, so it can't end it
	const commands = {
		start() {
			const states = read_gamepads(), text = JSON.stringify(states);
			if (text !== last) answer(states);
			last = text;
			picture = requestAnimationFrame(commands.start);
		},
		rumble: shake,
		close() { cancelAnimationFrame(picture); last = ''; quiet(); },
	};
	return (name, ...values) => commands[name](...values);
}
