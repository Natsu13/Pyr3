//Gamepads for module gamepad. Only the page can read them, the program in its worker gives commands and gets their state by messages.
//The compiler places it to the page made by --build=name.html and to the module made by --build=name.js

//Every gamepad is null or 16 buttons and 4 numbers of the sticks. Others than standard have buttons on unknown places.
//The browser shows a gamepad after the first press of its button
const unknown_gamepads = new Set();
function read_gamepads() {
	const read = (it) => {
		if (!it || !it.connected) return null;
		const button = (i) => it.buttons[i] ? it.buttons[i].value || +it.buttons[i].pressed : 0, axis = (i) => it.axes[i] || 0;
		if (it.mapping === 'standard') return [...Array.from({ length: 16 }, (_, i) => button(i)), ...[0, 1, 2, 3].map(axis)];
		if (!unknown_gamepads.has(it.id)) console.warn(`The browser doesn't know places of buttons on gamepad ${it.id}`);
		unknown_gamepads.add(it.id);
		return null;
	};
	try { return Array.from(navigator.getGamepads(), read); }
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

//Vibrations of DualSense. Browsers know its buttons but not the motors, so messages are sent to it by WebHID. The user must allow it once.
//Without permission offer gets procedure for asking, it can be called only from a click
function make_sony(offer) {
	const PRODUCTS = [0x0ce6, 0x0df2];
	const devices = [];
	let is_known = false;
	const connect = async (list) => {
		for (const it of list) {
			if (it.vendorId !== 0x054c || !PRODUCTS.includes(it.productId) || devices.includes(it)) continue;
			if (!it.opened) await it.open();
			devices.push(it);
		}
	};
	const allow = async () => {
		if (!navigator.hid) return false;
		await connect(await navigator.hid.requestDevice({ filters: PRODUCTS.map((productId) => ({ vendorId: 0x054c, productId })) }));
		return devices.length > 0;
	};
	const message = (is_bluetooth, power) => {
		const data = new Uint8Array(is_bluetooth ? 77 : 47), first = is_bluetooth ? 2 : 0;
		data[first] = 3;		//only the motors are changed, not lights
		data[first + 2] = data[first + 3] = power * 255;
		if (!is_bluetooth) return data;
		data[1] = 0x10;
		let sum = -1;			//CRC32, two bytes are before the message
		for (const it of [0xa2, 0x31, ...data.subarray(0, 73)]) {
			sum ^= it;
			for (let i = 0; i < 8; i++) sum = sum & 1 ? sum >>> 1 ^ 0xedb88320 : sum >>> 1;
		}
		new DataView(data.buffer).setInt32(73, ~sum, true);
		return data;
	};
	return {
		is_sony: (id) => /054c/i.test(id) && /0ce6|0df2/i.test(id),
		allow,
		//power is asked when everything is prepared, it can be already changed. index is for more of them
		async send(index, power) {
			if (!navigator.hid) return;
			try {
				if (!is_known) { is_known = true; await connect(await navigator.hid.getDevices()); }
				const device = devices[index];
				if (!device) { if (power()) offer(allow); return; }
				const is_bluetooth = device.collections.some((it) => it.outputReports.some((report) => report.reportId === 0x31));
				await device.sendReport(is_bluetooth ? 0x31 : 2, message(is_bluetooth, power())).catch(() => {
					devices.splice(devices.indexOf(device), 1);		//disconnected
					is_known = false;
				});
			}
			catch (error) { }
		},
	};
}

//Returns procedure for the commands, answer gets the state when it's changed and offer procedure which asks the user for vibrations, when it's needed
function make_gamepad(answer, offer) {
	const timers = [], powers = [];
	const sony = make_sony(offer);
	let picture = 0, last = '';
	const shake = (player, power) => {
		clearInterval(timers[player]);
		powers[player] = power;
		let pads = [];
		try { pads = Array.from(navigator.getGamepads()); } catch (error) { }
		if (!pads[player]) return;
		const motor = pads[player].vibrationActuator;
		if (!motor || !motor.playEffect) {
			if (sony.is_sony(pads[player].id)) sony.send(pads.slice(0, player).filter((it) => it && sony.is_sony(it.id)).length, () => powers[player]);
			return;
		}
		if (!power) { motor.reset(); return; }
		//Browsers have 5 seconds as the most, the program ends it itself
		const play = () => motor.playEffect('dual-rumble', { duration: 5000, strongMagnitude: power, weakMagnitude: power }).catch(() => { });
		play();
		timers[player] = setInterval(play, 4500);
	};
	const quiet = () => powers.forEach((power, player) => { if (power) shake(player, 0); });
	addEventListener('blur', quiet);		//program in hidden page has no pictures, so it can't end it
	addEventListener('pagehide', quiet);
	const commands = {
		start() {
			const states = read_gamepads(), text = JSON.stringify(states);
			if (text !== last) answer(states);
			last = text;
			picture = requestAnimationFrame(commands.start);
		},
		rumble: shake,
		allow: sony.allow,
		close() { cancelAnimationFrame(picture); last = ''; quiet(); },
	};
	return (name, ...values) => commands[name](...values);
}
