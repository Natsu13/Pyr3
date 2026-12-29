//Sounds for module sound. The browser mixes them in the page, the program gives only commands, from its worker they come by messages.
//The compiler places it to the page made by --build=name.html and to the module made by --build=name.js

//Procedures for the program, send gives the command to the player
function make_sound_calls(bytes_of, send) {
	return {
		web_sound_clip(number, samples, count, channels, rate) {
			const bytes = bytes_of(samples, Number(count) * 4).slice();
			send('clip', number, new Float32Array(bytes.buffer), channels, rate);
		},
		web_sound_free(number) { send('free', number); },
		web_sound_start(place, clip, seconds, speed, left, right, is_loop) { send('start', place, clip, seconds, speed, left, right, is_loop !== 0); },
		web_sound_change(place, speed, left, right) { send('change', place, speed, left, right); },
		web_sound_stop(place) { send('stop', place); },
		web_sound_volume(volume) { send('volume', volume); },
	};
}

//Returns procedure for the commands. The browser allows sound only after the first click or key, what should already play then continues from the right place
function make_sound() {
	const FADE = 0.01;			//sudden change of volume would click
	const RATES = [8000, 96000];	//every browser knows these
	const clips = new Map(), voices = new Map();
	let context = null, main = null, volume = 1, listening = null;

	const now = () => performance.now() / 1000;
	const place_of = (it) => it.seconds + (now() - it.start) * it.speed;

	function make_buffer(clip) {
		const count = clip.samples.length / clip.channels;
		const rate = Math.min(Math.max(clip.rate, RATES[0]), RATES[1]);
		clip.buffer = context.createBuffer(2, count, rate);
		clip.speed = clip.rate / rate;		//other rates are only faster or slower
		for (let side = 0; side < 2; side++) {
			const to = clip.buffer.getChannelData(side), from = Math.min(side, clip.channels - 1);
			for (let i = 0; i < count; i++) to[i] = clip.samples[i * clip.channels + from];
		}
	}

	//Every side has own volume, StereoPanner would count it other way than the program
	function start(it) {
		if (!context || context.state !== 'running' || it.source) return;
		const clip = clips.get(it.clip);
		if (!clip) return;
		if (!clip.buffer) make_buffer(clip);
		const length = clip.samples.length / clip.channels / clip.rate, seconds = place_of(it);
		if (!it.is_loop && seconds >= length) return;
		const source = context.createBufferSource(), sides = context.createChannelSplitter(2), together = context.createChannelMerger(2);
		source.buffer = clip.buffer;
		source.loop = it.is_loop;
		source.playbackRate.value = it.speed * clip.speed;
		it.gains = [it.left, it.right].map((value, side) => {
			const gain = context.createGain();
			gain.gain.value = value;
			sides.connect(gain, side).connect(together, 0, side);
			return gain;
		});
		source.connect(sides);
		together.connect(main);
		source.onended = () => together.disconnect();
		source.start(0, seconds % length * clip.speed);
		it.source = source;
	}
	const fade = (gain, value) => gain.gain.setTargetAtTime(value, context.currentTime, FADE / 3);
	function stop(place) {
		const it = voices.get(place);
		voices.delete(place);
		if (!it || !it.source) return;
		for (const gain of it.gains) fade(gain, 0);
		it.source.stop(context.currentTime + FADE * 2);
	}

	function allow() {
		if (!context || context.state === 'running') return;
		context.resume().catch(() => { });
	}
	function open() {
		if (context || typeof AudioContext !== 'function') return;
		context = new AudioContext();
		main = context.createGain();
		main.gain.value = volume;
		main.connect(context.destination);
		context.onstatechange = () => { if (context && context.state === 'running') for (const it of voices.values()) start(it); };
		listening = new AbortController();
		for (const name of ['pointerdown', 'pointerup', 'keydown', 'touchend']) addEventListener(name, allow, { signal: listening.signal, capture: true });
		allow();
	}

	const commands = {
		clip(number, samples, channels, rate) { clips.set(number, { samples, channels, rate }); },
		free(number) { clips.delete(number); },
		start(place, clip, seconds, speed, left, right, is_loop) {
			stop(place);
			open();
			const it = { clip, seconds, speed, left, right, is_loop, start: now(), source: null, gains: null };
			voices.set(place, it);
			start(it);
		},
		change(place, speed, left, right) {
			const it = voices.get(place);
			if (!it) return;
			Object.assign(it, { seconds: place_of(it), start: now(), speed, left, right });
			if (!it.source) return;
			it.source.playbackRate.value = speed * clips.get(it.clip).speed;
			fade(it.gains[0], left);
			fade(it.gains[1], right);
		},
		stop,
		volume(value) { volume = value; if (main) fade(main, value); },
		//Nothing plays, the program can go on
		silence() { for (const place of [...voices.keys()]) stop(place); },
		//The program ended
		close() {
			if (listening) listening.abort();
			if (context) context.close();
			context = main = listening = null;
			voices.clear();
			clips.clear();
		},
	};
	return (name, ...values) => commands[name](...values);
}
