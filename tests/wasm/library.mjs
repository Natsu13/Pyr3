//Uses library.js made from library.pyr
import * as library from './library.js';

const show = (...values) => console.log(...values.map((it) => typeof it === 'bigint' ? `${it}n` : ArrayBuffer.isView(it) ? `${it.constructor.name} ${it.join(' ')}` : typeof it === 'object' ? JSON.stringify(it) : it));
const wrong = (action) => { try { show('no error', action()); } catch (error) { console.log(`${error.name}: ${error.message.replace(/0x[0-9A-F]+/g, '0x?')}`); } };

show(library.area(2.5, 4), library.greet('Natsu 😀'), library.greet.name);
show(library.length_of('a\0b'), library.length_of(''), library.length_of('\uFEFFě'), library.greet('\uFEFF').length, `'${library.nothing()}'`);
show(library.sum_all([1, 2n, 3]), library.sum_all(new BigInt64Array([5n, 6n])), library.sum_all([]), library.sum_all([2 ** 53 - 1, 10]));
show(library.numbers(5), library.numbers(0), library.halves(4), library.biggest(), library.smallest());
show(library.many(-128, 1.5, 65535, 2.25, -5, 3, true, 2, 'text', new Uint8Array(3), 0.125, 'x', 7));
show(library.next_color(0), library.next_letter('a'), library.count_calls(), library.prepared_text(), library.is_library(), library.words('hello'));
show(library.next_sign('ž'), library.next_sign('😀'), library.next_sign(269));

//Arrays and structs are changed as in the program
const list = [1, -2], typed = new Int32Array([5, 6]), flags = [true, false], letters = ['a', 'b'];
library.double_all(list, 2);
library.double_all(typed, 2);
show(list, typed, library.flip(flags, letters), flags, letters);
const inside = [1, 2, 3];
const point = { name: 1, x: 0.1, y: 0.1, class: inside, next: null, is_on: false, letter: 'q', other: 'mine' };
const place = library.move(point, 1);
show(typeof place, point, point.class === inside, library.move(null, 1));
const line = (id) => ({ from: { ...point, class: [id, 0, 0] }, to: { ...point, x: id, class: [0, 0, id] }, id });
const lines = [line(1), line(2)];
library.swap(lines);
show(lines.map((it) => [it.id, it.from.x, it.to.x, it.from.class, it.to.class]));
show(library.points());
show(library.value_of(library.make(42)));

wrong(() => library.area(1));
wrong(() => library.area('1', 2));
wrong(() => library.greet(5));
wrong(() => library.sum_all(null));
wrong(() => library.sum_all([1, 1.5]));
wrong(() => library.many(200));
wrong(() => library.double_all([1, 2 ** 31], 2));
wrong(() => library.move({ name: 1, x: 1 }, 1));
wrong(() => library.move({ ...point, class: [1] }, 1));
wrong(() => library.next_letter('ab'));
wrong(() => library.next_sign('žž'));

//Everything is freed after the call
const values = new Float64Array(1000), text = 'text'.repeat(1000);
const call = () => { for (let i = 0; i < 1000; i++) { library.length_of(text); library.sum_all([1, 2, 3]); library.sum_all(values.map((it) => it)); library.greet; library.next_letter("a"); } };
call();
const used = library.memory_used();
call();
show(library.memory_used() === used);

library.write('one line, ');
library.write('ěšč\n');
wrong(() => library[process.argv[2] ?? 'fail_now'](7));
wrong(() => library.area(1, 2));
