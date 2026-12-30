//Uses storage_library.js made from storage_library.pyr, the storage is only pretended
const values = new Map([['pyr3:game/best', '12.5'], ['pyr3:other/best', '1'], ['best', 'of the page']]);
let is_full = false;
const storage = {
	getItem: (key) => values.has(key) ? values.get(key) : null,
	setItem(key, text) { if (is_full) throw new Error('full'); values.set(key, text); },
	removeItem: (key) => values.delete(key),
};
Object.defineProperty(globalThis, 'localStorage', { configurable: true, get: () => storage });

const { start, read, write, remove } = await import('./storage_library.js');
start('game');
console.log(read('best'), read('second'));
console.log(write('best', 'Žluťoučký kůň 😀'), read('best'), write('empty', ''), read('empty') === '');
is_full = true;
console.log(write('best', 'new'), read('best'));
is_full = false;
console.log(remove('best'), remove('best'), read('best'));
start('other');
console.log(read('best'), JSON.stringify([...values]));

//The user can forbid it
Object.defineProperty(globalThis, 'localStorage', { get() { throw new Error('forbidden'); } });
console.log(read('best'), write('best', '5'), remove('best'));
try { read('A'); } catch (error) { console.log(error.message.split('\n')[0].replace(/^.*runtime error: /, '')); }
