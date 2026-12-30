// Completion in small programs, | is the cursor. Then every .pyr file in the repository is analyzed, nothing may fail.
'use strict';

const fs = require('fs');
const os = require('os');
const path = require('path');
const { fork } = require('child_process');
const { Analyzer } = require('../src/analyzer');
const { Completer } = require('../src/completer');
const { find_tests, find_compiler, find_error, LogReader } = require('../src/tests');

// Files are divided between more processes, the result is printed by the main one. With --quick are only the small programs, without files
const is_quick = process.argv.includes('--quick');
const PARTS = is_quick ? 1 : Math.min(8, os.cpus().length);
const part = process.argv.includes('--part') ? Number(process.argv[process.argv.indexOf('--part') + 1]) : -1;
if (part === -1) {
	const run = (k) => new Promise((resolve) => {
		const child = fork(__filename, ['--part', k, ...process.argv.slice(2)]);
		let result = null;
		child.on('message', (it) => { result = it; });
		child.on('exit', () => resolve(result));
	});
	Promise.all(Array.from({ length: PARTS }, (_, k) => run(k))).then((results) => {
		if (results.includes(null)) { console.log('FAIL part of the tests crashed'); process.exitCode = 1; return; }
		const sum = (name) => results.reduce((all, it) => all + it[name], 0);
		let failed = sum('failed');
		for (const [name, all] of [['unknown', 'dots'], ['without', 'names']]) {
			if (sum(name) <= sum(all) * 0.001) continue;
			failed++;
			console.log(`FAIL ${name}: ${sum(name)} of ${sum(all)}, use -v`);
		}
		console.log(`${sum('count') - sum('failed')}/${sum('count')} ok, ${sum('files')} files, members ${sum('dots') - sum('unknown')}/${sum('dots')}, hover ${sum('names') - sum('without')}/${sum('names')}`);
		console.log(`slowest completion ${Math.max(...results.map((it) => it.slowest)).toFixed(0)} ms`);
		process.exitCode = failed ? 1 : 0;
	});
	return;
}

const root = path.join(__dirname, '..', '..');
const main = path.join(root, 'examples', '_test.pyr');	// only name, the file doesn't exist
let text = '', version = 0;
const contents = new Map();	// files don't change during the test
const host = {
	read(file) {
		if (file === main) return { text, version: ++version };
		if (!contents.has(file)) {
			let content = null;
			try { content = { text: fs.readFileSync(file, 'utf8'), version: 1 }; } catch { }
			contents.set(file, content);
		}
		return contents.get(file);
	},
};
const completer = new Completer(host);
let failed = 0, count = 0;

function check(name, is_ok, message) {
	count++;
	if (is_ok) return;
	failed++;
	console.log(`FAIL ${name}: ${message}`);
}

function open(code) {
	const position = code.indexOf('|');
	text = code.slice(0, position) + code.slice(position + 1);
	return position;
}

// wanted: 'name' or 'name: detail', '!name' can't be there
function complete(code, ...wanted) {
	const items = completer.complete(main, open(code));
	for (const it of wanted) {
		const [name, detail] = it.replace('!', '').split(/: (.*)/);
		const found = items.find((item) => item.name === name);
		if (it[0] === '!') check(code, !found, `unexpected ${name}`);
		else check(code, found && (detail === undefined || found.detail === detail), `expected ${it}, found ${found ? found.detail : items.slice(0, 8).map((x) => x.name)}`);
	}
	return items;
}

function signature(code, label, argument) {
	const found = completer.signature(main, open(code));
	const active = found && found.signatures[found.active].label;
	check(code, active === label && (label === null || found.argument === argument), `found ${active} ${found && found.argument}`);
}

if (part === 0) {
// ---------------------------------------- names
complete('main :: () { a := 10; b: s32 = 5; | later := 1; }', 'a: s64', 'b: s32', '!later', 'main: ()', 'print', 'if', 's64', 'PI: f64', 'OS', 'ARCH', 'ARM64');
complete('main :: () { if true { inner := 1; } | }', '!inner');
complete('twice :: (a: s64) -> s64 #method { return a * 2; }\nother :: (a: s64) -> s64 { return a; }\nmain :: () { | }', '!twice', 'other');
complete('twice :: (a: s64) -> s64 #method { return a * 2; }\nmain :: () { a := 5; a.| }', 'twice');
complete('P :: struct { x: s64; }\nmain :: () { m := membersof(P)[0]; m.| }', 'name: string', 'owner', 'get', 'set', 'find');
complete('main :: () { x, y := 1, "a"; r, ok := parse(); | }\nparse :: () -> f64, bool #must { }', 'x: s64', 'y: string', 'r: f64', 'ok: bool');
complete('f :: (first: s64, second: *$T) { | }', 'first: s64', 'second: *T', 'T');
complete('main :: () { for i: 0..5 { | } }', 'i: s64');
complete('main :: () { for i: 0..5 { } | }', '!i');
complete('#if OS == Windows { A :: 1; } else #if true { B :: 2; } else { C :: 3; }\nmain :: () { | }', 'A', 'B', 'C');
complete('main :: () { x := a == 5 && true; y := 1.5 * 2; z := 2 * 1.5; | }', 'x: bool', 'y: f64', 'z: f64');
complete("main :: () { a := 'a'; b := 'ž'; for letter, i: \"text\" { | } }", 'a: char', 'b: rune', 'letter: rune', 'i: s64');
complete("main :: () { for letter: \"text\" { for byte: letter { a := letter.count; | } } }", 'letter: rune', 'byte: u8', 'a: s64');
complete('main :: () { // comm|\n }', '!main');
complete('main :: () { print("ma|"); }', '!main');
check('no completion in number', complete('main :: () { a := 12| }').length === 0, 'something');
// ---------------------------------------- members
const TYPES = 'Point :: struct { x: s64; y, z: float; }\nNode :: struct { value: Point; next: *Node; size: union { radius: float; side: s64; } }\nColor :: enum { RED; GREEN :: 5; }\n';
complete(TYPES + 'main :: () { p: Point; p.| }', 'x: s64', 'y: float', 'z: float', '!main');
complete(TYPES + 'main :: () { n: *Node = 0; n.next.value.| }', 'x: s64');
complete(TYPES + 'main :: () { n: Node; n.size.| }', 'radius: float', 'side: s64');
complete(TYPES + 'main :: () { n: Node; q := &n; q.next?.| }', 'value: Point');
complete(TYPES + 'main :: () { list: Point[5]; list[1].| }', 'x: s64');
complete(TYPES + 'main :: () { list: Point[5]; list.| }', 'count: s64', 'data: *Point');
complete(TYPES + 'main :: () { p := cast(*Node) 5; p.| }', 'value');
complete(TYPES + 'LIST :: { Point { 1 }, Point { 2 } };\nmain :: () { LIST[0].| }', 'x: s64');
complete('NAMES :: { "a", "b", };\nmain :: () { | }', 'NAMES: string[2]');
complete('main :: () { INSIDE :: { 1.5, 2.5 }; first := INSIDE[0]; | }', 'first: f64', 'INSIDE: f64[2]');
complete(TYPES + 'main :: () { p := make(1).value; p.| }\nmake :: (a: s64) -> Node { }', 'x');
complete(TYPES + 'main :: () { Color.| }', 'RED: Color', 'GREEN: Color', 'count: s64');
complete(TYPES + 'main :: () { c := Color.RED; c.| }', 'name: string', '!RED');
complete(TYPES + 'main :: () { for c: Color { c.| } }', 'name: string');
const FRUIT = 'Fruit :: enum { Apple, Pear }\npeel :: (fruit: Fruit) -> string { return ""; }\neat :: (fruit: *Fruit) { }\nall :: (list: Fruit[]) { }\nlong :: (text: string) { }\n';
complete(FRUIT + 'main :: () { apple := Fruit.Apple; apple.| }', 'peel', 'name: string', '!eat', '!all', '!long');
complete(FRUIT + 'main :: () { apple := Fruit.Apple; apple.pe| }', 'peel');
complete(FRUIT + 'main :: () { Fruit.Apple.| }', 'peel', '!eat');
complete(FRUIT + 'APPLE :: Fruit.Apple;\nmain :: () { APPLE.| }', 'peel');
complete(FRUIT + 'Box :: struct { x: s64; }\nput :: (box: *Box, count: s64, fruit: Fruit) { }\nmain :: () { box: Box; box.put(1, .| ); }', 'Apple', 'Pear');
complete(FRUIT + 'main :: () { apple := Fruit.Apple; p := &apple; p.| }', 'peel', 'eat');
complete(FRUIT + 'main :: () { for it: Fruit { it.| } }', 'peel', '!eat');
complete(FRUIT + 'main :: () { list: Fruit[2]; list.| }', 'all', '!peel');
const SHAPE = 'Size :: struct { width: float; height: float; }\nShape :: enum { Circle: float; Rect: Size; Empty; }\nNode :: enum { Number: s64; Add: Pair; }\nPair :: struct { left: *Node; right: *Node; }\nResult :: enum ($T) { Ok: T; Error: string; }\narea :: (shape: Shape) -> float { }\nmake :: () -> Result(Size) { }\n';
complete(SHAPE + 'main :: () { Shape.| }', 'Circle: Shape', 'Rect: Shape', 'Empty: Shape', 'count: s64', '!width');
complete(SHAPE + 'main :: () { shape: Shape = .| }', 'Circle', 'Rect');
complete(SHAPE + 'main :: () { shape := Shape.Circle(1.0); shape.| }', 'area', 'name: string', '!Circle');
complete(SHAPE + 'main :: () { shape: Shape; switch shape { case .Circle radius { } case .| { } } }', 'Rect');
complete(SHAPE + 'main :: () { shape: Shape; switch shape { case .Rect size { size.| } } }', 'width: float', 'height: float');
complete(SHAPE + 'main :: () { shape: Shape; switch shape { case .Rect *size { size.| } } }', 'width: float');
complete(SHAPE + 'main :: () { shape: Shape; switch shape { case Shape.Rect size { size.| } } }', 'width: float');
complete(SHAPE + 'main :: () { shape: Shape; switch shape { case .Circle radius { ra| } } }', 'radius: float');
complete(SHAPE + 'main :: () { shape: Shape; switch shape { case .Circle radius { } } ra| }', '!radius');
complete(SHAPE + 'main :: () { node: *Node; switch node { case .Add pair { pair.left.| } } }', 'name: string');
complete(SHAPE + 'main :: () { switch make() { case .Ok size { size.| } } }', 'width: float');
const EXPAND = 'main :: () { count := 1; point: Point; log(); later := 5; }\nPoint :: struct { x: s64; }\n';
complete(EXPAND + 'log :: () #expand { @| }', 'count: s64', 'point: Point', 'main', '!later');
complete(EXPAND + 'log :: () #expand { @point.| }', 'x: s64');
complete(EXPAND + 'log :: () #expand { copy := @point; copy.| }', 'x: s64');
complete(EXPAND + 'log :: () { @| }', '!count');
complete(EXPAND + 'log :: () #| { }', 'expand');
const GEN = 'Pair :: struct ($A, $B) { first: A; second: B; }\n#import "arrays";\n#import "maps";\nswap :: (it: Pair($A, $B)) -> Pair(B, A) { }\nmain :: () { ';
complete(TYPES + GEN + 'a: Pair(Point, Node); a.| }', 'first', 'second');
complete(TYPES + GEN + 'a: Pair(Point, Node); a.first.| }', 'x', 'y', '!next');
complete(TYPES + GEN + 'a: Pair(Point, Node); b := swap(a); b.first.| }', 'next', '!x');
complete(TYPES + GEN + 'a: Pair(s64, Pair(s64, *Point))[3]; a[0].second.second.| }', 'x');
complete(TYPES + GEN + 'list: Array(Point); list.| }', 'count', 'add', 'pop');
complete(TYPES + GEN + 'list: Array(Point); list[0].| }', 'x', 'y');
complete(TYPES + GEN + 'list: Array(Point); list.pop().| }', 'x', 'y');
complete(TYPES + GEN + 'list: Array(Point); for *it: list { it.| } }', 'x', 'y');
complete(TYPES + GEN + 'ages: Map(string, Point); for name, value: ages { value.| } }', 'x', 'y');
complete(TYPES + GEN + 'ages: Map(string, Point); ages["Eva"].| }', 'x', 'y');
complete(TYPES + GEN + 'ages: Map(string, Point); value, ok := ages.get("Eva"); value.| }', 'x', 'y');
complete(TYPES + 'main :: () { memory: Memory; memory.| }', 'allocate', 'release', 'copy', 'state');
complete(TYPES + '#import "owners";\nmain :: () { list: List(Point); list[0].| }', 'x', 'y');
complete(TYPES + '#import "owners";\nmain :: () { list: List(Point); for it: list { it.| } }', 'x', 'y');
complete(TYPES + '#import "owners";\nmain :: () { p: Point; item := own(p); item.data.| }', 'x', 'y');
complete(TYPES + '#import "owners";\nmain :: () { p: Point; item := share(p); item.| }', 'data', 'owners');
complete(TYPES + '#import "memory";\nmain :: () { arena: Arena; arena.| }', 'use', 'free', 'size');
complete(TYPES + 'main :: () { a: Point; b := take(&a); b.| }', 'x', 'y');
complete(TYPES + 'Box :: struct { p: Point; }\noperator free :: (box: *Box) { box.p.| }', 'x', 'y');
complete(TYPES + 'operator = :: (to: *Point, from: *Point) { from.| }', 'x', 'y');
const OWN = 'Points :: #import "array" (T = Point);\nAges :: #import "map" (K = Point, V = Node);\nmain :: () { points: Points.Array; ages: Ages.Map; ';
complete(TYPES + OWN + 'for it: points { it.| } }', 'x', 'y', '!value');
complete(TYPES + OWN + 'for *it, i: points { it.| } }', 'x');
complete(TYPES + OWN + 'for << it: points { it.| } }', 'x');
complete(TYPES + OWN + 'for key, value: ages { value.| } }', 'next', '!x');
complete(TYPES + OWN + 'for key, value: ages { key.| } }', 'x', '!next');
complete(TYPES + 'Path :: struct { count: s64; }\noperator for :: (path: *Path, body: #block (point: Point, node: *Node)) { }\nmain :: () { path: Path; for a, b: path { b.| } }', 'next', '!x');
complete(FRUIT + 'main :: () { apple: Fruit = .| }', 'Apple', 'Pear', '!count', '!peel');
const BOX = 'Box :: struct { a: s64; b: enum { One, Two }; c: struct { x: s64; f: Fruit; }; d: string; }\n';
complete(FRUIT + BOX + 'main :: () { te: Box = { a = 10, b = .| }; }', 'One', 'Two', '!Apple');
complete(FRUIT + BOX + 'main :: () { te: Box = { a = 10, b = .|One, c = { x = 100, f = .Pear }, d = "Hello" }; }', 'One', 'Two');
complete(FRUIT + BOX + 'main :: () { te: Box = { b = .One, c = { x = 1, f = .| } }; }', 'Apple', 'Pear', '!One');
complete(FRUIT + BOX + 'main :: () { b := 5; te: Box = { b = .| }; }', 'One');
complete(FRUIT + BOX + 'TE : Box : { a = 1, b = .| };', 'One', 'Two');
complete(FRUIT + BOX + 'TE : Box : { a = 1, | };', 'b =', 'c =', 'd =');
complete(FRUIT + BOX + 'TE : Box : { a = 1 };\nmain :: () { TE.c.| }', 'x: s64', 'f: Fruit');
complete(FRUIT + 'ALL : Fruit[] : { .| };', 'Apple', 'Pear');
complete(FRUIT + 'BEST : Fruit : .|;', 'Apple', 'Pear');
complete(FRUIT + 'show :: (count: s64, fruit: Fruit) { }\nmain :: () { show(1, fruit = .| ) }', 'Apple');
complete(FRUIT + 'main :: () { apple: Fruit; apple = .P| }', 'Pear');
complete(FRUIT + 'main :: () { apple := Fruit.Apple; if apple == .| { } }', 'Pear');
complete(FRUIT + 'main :: () { apple := Fruit.Apple; switch apple { case .Apple, .| { } } }', 'Pear');
complete(FRUIT + 'main :: () { apple := Fruit.Apple; switch #complete apple { case .Apple { } case .| { } } }', 'Pear');
complete(FRUIT + 'main :: () { peel(.|) }', 'Pear');
complete(FRUIT + 'next :: () -> s64, Fruit { return 5, .| }', 'Pear');
complete(FRUIT + 'Box :: struct { a: s64; fruit: Fruit; }\nmain :: () { box: Box = { 1, .| }; }', 'Pear');
complete(FRUIT + 'main :: () { apple: Fruit = .Pear & .| }', 'Apple');
complete(TYPES + 'main :: () { "text".| }', 'count: s64', 'data: *char');
complete(TYPES + 'main :: () { p: Point; b := max(p, p); b.| }', 'x: s64');
complete(TYPES + 'P :: Point;\nmain :: () { p: P; p.| }', 'x: s64');
complete(TYPES + 'main :: () { p: Point; p.|\n\tother := 1;\n}\nnext :: () { }', 'x: s64');
complete('a :: b; b :: a;\nmain :: () { a.| }');
complete(TYPES + 'main :: () { list: Point[5]; for *it, i: list { it.| } }', 'x: s64');
complete(TYPES + 'main :: () { list: Point[5]; for *it, i: list { | } }', 'it: *Point', 'i: s64');
complete(TYPES + 'main :: () { list: Point[5]; for it: list { it.| } }', 'x: s64');
complete(TYPES + 'main :: () { p: Point; n := membersof(p).count; for it, name: membersof(p) { | } }', 'name: string', 'n: s64', 'it', 'membersof');
complete(TYPES + 'make :: (type: typeof($T), n := 1) -> T, bool { }\nmain :: () { p, ok := make(Point, 2); p.| }', 'x: s64');
complete(TYPES + 'make :: (type: typeof($T)) -> *T { | }', 'type: typeof(T)', 'T');
const VALUES = 'V :: struct { name: string; age: s64; color: C; place: Q; }\nC :: enum { RED; GREEN; }\nQ :: struct { x: s64; y: float; }\n';
hover(VALUES + 'main :: () { |v := V { name = "a" }; }', 'v: V');
hover(VALUES + 'main :: () { v := V { "a", 5, .RED, Q { 1, 2 } }; |p := v.place; }', 'p: Q');
hover(VALUES + 'main :: () { |n := Q { 1, 2 }.y; }', 'n: float');
hover(VALUES + 'Pair :: struct ($A, $B) { first: A; second: B; }\nmain :: () { a := Pair(s64, string) { 5, "a" }; |b := a.second; }', 'b: string');
complete(VALUES + 'main :: () { v := V { | }; }', 'name =: string', 'age =: s64');
complete(VALUES + 'show :: (v: V) { }\nmain :: () { show(V { name = "a", | }); }', 'age =: s64', 'place =');
complete(VALUES + 'main :: () { v := V { color = .| }; }', 'RED', 'GREEN');
complete(VALUES + 'f :: () -> V { return V { place = Q { | } }; }', 'x =: s64', '!age =');
complete(VALUES + 'main :: () { a: V; b: V; if a == b { | } }', '!name =', 'a: V');
hover('S :: enum { A: f64; B; }\nmain :: () { for it, name: membersof(S) { println(|name); } }', 'name: string');
complete('S :: enum { A: f64; B; }\nmain :: () { for it: membersof(S) { it.| } }', 'name: string', 'size');
complete('show :: (value: $T) { #if T.| { } }', 'is_variant: bool', 'is_view: bool', 'is_array', 'is_struct', 'is_enum', 'name: string');
complete('main :: () { #| }', 'compile_error: #compile_error', 'if');
// ---------------------------------------- tests
complete('double :: (x: s64) -> s64 { return x * 2; }\n#test "double" { result := double(2); | }', 'result: s64', 'double');
complete('#test "a" { inner := 1; }\nmain :: () { | }', '!inner', '!a');
complete('#| ', 'test: #test', 'assert: #assert');
complete('#test "a" (|) { }', 'check_memory =: bool', 'timeout =: s64', 'alone =: bool', '!name =', '!body =');
signature('#test "a" (|) { }', 'run(name: string, check_memory := false, timeout := 60000, alone := false, body: #block)', 1);
complete('#test "a" (check_memory = true) { inner := 1; | }\nmain :: () { }', 'inner: s64', 'main');
complete('show :: (value: $T) { #assert(T.|, "text"); }', 'is_integer');
{
	const same = (name, found, wanted) => check(name, JSON.stringify(found) === JSON.stringify(wanted), JSON.stringify(found));
	const code = '// #test "no" { }\n#test "one" { if true { } }\nx := "#test";\n#if OS == Windows { #test "with \\"quotes\\" \\\\" { } }\n#test "" { }\n#test "memory" (check_memory = true) { }\n#test "not finished" {';
	same('find_tests', find_tests(new Analyzer(code, main)).map((it) => [it.name, code.slice(it.start, it.end).length]), [['one', 27], ['with "quotes" \\', 30], ['memory', 40], ['not finished', 20]]);

	const log = 'ok        0.03 ms  double\r\nFAIL     10.50 ms  half one\r\n    ok        1.00 ms  printed\n    math.pyr:18,2 runtime error: Assert failed\n       18 |     assert(1 == 2);\n    memory: 0 bytes\nok        0.00 ms  last\n\n2 of 3 tests passed in 5 ms\n';
	for (const size of [1, 7, log.length]) {
		const tests = [], reader = new LogReader((it) => tests.push(it));
		for (let i = 0; i < log.length; i += size) reader.add(log.slice(i, i + size));
		reader.end();
		same('LogReader ' + size, tests.map((it) => [it.name, it.is_ok, it.time, it.details.length]), [['double', true, 0.03, 0], ['half one', false, 10.5, 4], ['last', true, 0, 0]]);
		same('find_error ' + size, find_error(tests[1].details, 'math.pyr'), { message: 'Assert failed', file: 'math.pyr', line: 17, column: 1 });
	}
	same('error of compilation', find_error(['', 'math.pyr:3,5 error: Unknown procedure \'a\''], 'math.pyr'), { message: 'Unknown procedure \'a\'', file: 'math.pyr', line: 2, column: 4 });
	same('error in other file', find_error(['list.pyr:9,1 runtime error: Bad', '  in add', '  called from test "a", math.pyr:4,2'], 'math.pyr'), { message: 'Bad', file: 'math.pyr', line: 3, column: 1 });
	same('error only in other file', find_error(['list.pyr:9,1 error: Bad'], 'math.pyr'), { message: 'Bad', file: 'list.pyr', line: 8, column: 0 });
	same('no error', find_error(['Program ended with code 0'], 'math.pyr'), null);
	same('compiler from settings', find_compiler(main, 'C:/my.exe', ''), 'C:/my.exe');

	const folder = fs.mkdtempSync(path.join(os.tmpdir(), 'pyr3-find-'));
	const exe = path.join(folder, 'Release', process.platform === 'win32' ? 'Pyr3.exe' : 'pyr');
	fs.mkdirSync(path.join(folder, 'Release'));
	fs.mkdirSync(path.join(folder, 'code'));
	fs.writeFileSync(exe, '');
	same('compiler above the file', find_compiler(path.join(folder, 'code', 'a.pyr'), '', ''), exe);
	fs.rmSync(folder, { recursive: true });
}
complete('show :: (value: $T) { #if T.is_view { #compile_error("%s", T.|); } }', 'name: string');
complete('show :: (value: $T) { #compile_error("a"); x := 5; | }', 'x: s64');
complete('make :: (type: typeof($T)) { #if type.| { } }', 'is_view: bool', 'name: string', 'size: s64', 'members: Member[..]');
complete('main :: () { x := 5; #if typeof(x).| { } }', 'is_view: bool', 'is_struct', 'name: string', '!data');
complete('main :: () { x := 5; name := typeof(x).name; name.| }', 'count: s64', '!is_view');
complete(TYPES + 'main :: () { for type, name: membersof(Point) { type.| } }', 'is_view: bool', 'name: string');
complete(FRUIT + 'main :: () { for it, name: membersof(Fruit) { | } }', 'it: Fruit', 'name: string');
complete(FRUIT + 'main :: () { f: Fruit; for it: membersof(f) { | } }', 'it: Fruit');
complete('list_type :: (type: typeof($T)) { for member, name: membersof(T) { member.| } }', 'is_view: bool', 'name: string');
complete('main :: () { list_type := (type: typeof($T)) { for member, name: membersof(T) { | } } }', 'member: Type', 'name: string');
complete(FRUIT + 'main :: () { a := membersof(Fruit); b := a[0]; f: Fruit; c := membersof(f); n := membersof(Fruit).count; for it, i: a { | } }', 'b: Fruit', 'n: s64', 'it: Fruit', 'i: s64');
complete(FRUIT + 'main :: () { a := membersof(Fruit); a.| }', 'count: s64', 'data: *Fruit');
complete('all :: (type: typeof($T)) { list := membersof(T); it := list[0]; | }', 'list: T[]', 'it: T');
complete(TYPES + 'main :: () { p: Point; for it, name: membersof(p) { | } }', 'it', 'name: string');
complete(TYPES + 'make :: (type: typeof($T)) -> *T { }\nmain :: () { p := make(Point); | }', 'p: *Point');
complete(TYPES + 'main :: () { list: Point[5]; for it: list[1..2] { it.| } }', 'x: s64');
complete('main :: () { text := "text"; part := text[1..2]; own := part.copy(); is_same := text.starts_with("t"); for letter: part { | } }', 'part: char[..]', 'own: string', 'is_same: bool', 'letter: rune');
complete('main :: () { text := "text"; text[1..2].| }', 'count: s64', 'copy', 'find', 'contains');
complete('main :: () { text := "text"; text.| }', 'count: s64', 'copy', 'find');
complete(TYPES + 'main :: () { for it, i: { Point { 1, 2 }, { 3, 4 } } { it.| } }', 'x: s64');
complete(TYPES + 'main :: () { for it, i: { "a", "b" } { | } }', 'it: string', 'i: s64');
complete(TYPES + 'main :: () { p: Point; for *it: { p, p } { it.| } }', 'x: s64');
complete(TYPES + 'main :: () { list: Point[5]; a := list[1..]; b := "text"[1..2]; c := \'}\'; d := if c == \'"\' then 1.5 else 2; e := 0b101; f := ~e; | }', 'a: Point[]', 'b: char[..]', 'c: char', 'd: f64', 'e: s64', 'f: s64');
complete(TYPES + 'main :: () { a := 1; a <<= 2; a ^= 1; p: Point = { | } }', 'x =: s64', 'y =: float');
complete(TYPES + 'show :: (count: s64, p: Point) { }\nmain :: () { show(1, { x = 1, | }) }', 'y =: float');
complete(TYPES + 'main :: () { list: Point[] = { { 1 }, { | } } }', 'x =: s64');
complete(TYPES + 'main :: () { | }', '!x =');
// ---------------------------------------- modules
const MODULES = TYPES + 'Points :: #import "array" (T = Point);\nAges :: #import "map" (K = string, V = s64);\n';
complete(MODULES + 'main :: () { Points.| }', 'Array: Arrays.Array(Point)', 'add', 'pop', '!main', '!print');
complete(MODULES + 'main :: () { a: Points.Array; a.| }', 'data: *Point', 'count: s64');
complete(MODULES + 'main :: () { a: Points.Array; a[0].| }', 'x: s64');
complete(MODULES + 'main :: () { a: Points.Array; p := Points.pop(&a); p.| }', 'x: s64');
complete(MODULES + 'main :: () { a: Ages.Map; age, ok := Ages.get(&a, "Eva"); | }', 'age: s64', 'ok: bool');
complete(MODULES + 'main :: () { a: Ages.Map; Ages.each(&a) { | } }', 'key: string', 'value: s64');
complete('#import "lib/geometry";\nmain :: () { r: Rectangle; r.| }', 'width: s64');
complete('#import "lib/|";', 'geometry', 'counter');
complete('#import "|";', 'array', 'map', 'lib');
// ---------------------------------------- blocks
const REPEAT = 'repeat :: (count: s64, block: #block (index: s64)) { }\neach :: (list: *$T, count: s64, block: #block (value: *T)) { }\n';
complete(REPEAT + 'main :: () { repeat(5) { | } }', 'index: s64');
complete(REPEAT + 'main :: () { repeat(5) row: { | } }', 'row: s64', '!index');
complete(REPEAT + TYPES + 'main :: () { list: Point[3]; each(list, 3) { value.| } }', 'x: s64');
// ---------------------------------------- others
complete('f :: () #|', 'inline', 'foreign', '!main');
check('types are first', completer.complete(main, open('f :: (a: |')).find((it) => it.name === 's64').order === 0, 'order');
signature('main :: () { clamp(1, | }', 'clamp(x: $T, low: T, high: T) -> T', 1);
signature('main :: () { print(max(1, 2), concat("a", |)); }', 'concat(a: string, b: string) -> string', 1);
signature('main :: () { print((1 + |)); }', 'print(value: $T)', 0);
signature('Numbers :: #import "array";\nmain :: () { Numbers.add(|) }', 'add(array: *Array($T), value: T)', 0);
signature('main :: () { a := 1; | }', null);
signature('main :: () { f: (s64, bool) -> string; f(1, | }', 'f(s64, bool) -> string', 1);
complete('Action :: (s64) -> string;\nadd :: (x: s64) -> f64 { }\nmain :: () { f: Action = 0; a := f(1); b := add; c := b(1); | }', 'f: Action', 'a: string', 'b: (s64) -> f64', 'c: f64', 'Action: (s64) -> string');
complete('B :: struct #compare { click: (s64) -> (s64, bool) = 0; size: s64; }\nmain :: () { b: B; x, y := b.click(1); | }', 'x: s64', 'y: bool');
complete('main :: () { apply((x: s64, y: string) -> s64 { | }, 5); }', 'x: s64', 'y: string');
complete('main :: () { list: float[3]; for << it, i: list { | } }', 'it: float', 'i: s64');
complete('main :: () { list: float[3]; for << *it: list { | } }', 'it: *float');
complete('T :: #run make();\nD :: #embed "a.png";\nS :: #embed_text "a.txt";\nmake :: () -> s64[4] { }\nmain :: () { | }', 'T: s64[4]', 'D: u8[..]', 'S: string');
complete('f :: (list: s64[..], other: $T[..]) { a := list[0]; b := list[1..2]; c: s64[]; d := c[1..]; for it: other { | } }', 'list: s64[..]', 'other: T[..]', 'a: s64', 'b: s64[..]', 'd: s64[]', 'it: T');
complete('f :: (list: s64[..]) { list.| }', 'count: s64', '!data');
complete('V :: #run make();\nmake :: () -> s64[] { }\nmain :: () { | }', 'V: s64[..]');
const METHODS = 'P :: struct { x: s64; }\nsize :: (p: P) -> float { }\nmove :: (p: *P, x: s64) -> *P { }\nother :: (n: s64) { }\nfirst :: (list: $T[]) -> T { }\nN :: #import "array" (T = s64);\n';
complete(METHODS + 'main :: () { p: P; p.| }', 'x: s64', 'size', 'move', '!other', '!first', '!main');
complete(METHODS + 'main :: () { p: *P; a := p.size(); b := p.move(1).size(); l: P[]; c := l.first(); n: N.Array; d := n.pop(); | }', 'a: float', 'b: float', 'c: P', 'd: s64');
complete(METHODS + 'main :: () { n: N.Array; n.| }', 'count: s64', 'add', 'pop', '!size');
complete(METHODS + 'main :: () { n := 5; n.| }', 'other', '!size', '!x');
signature(METHODS + 'main :: () { p: P; p.move(| }', 'move(p: *P, x: s64) -> *P', 1);
complete('main :: () { #| }', 'run', 'embed', 'embed_text', 'compare');
const NAMED = '//Joins\nshow :: (args: $T..., between := ", ", count: s64 = 1) { }\n';
signature(NAMED + 'main :: () { show(1, 2, 3, |) }', 'show(args: $T..., between := ", ", count: s64 = 1)', 0);
signature(NAMED + 'main :: () { show(1, 2, count = |) }', 'show(args: $T..., between := ", ", count: s64 = 1)', 2);
complete(NAMED + 'main :: () { show(1, |) }', 'between =: string', 'count =: s64', '!args =');
signature('main :: () { print("%d %d", 1, |) }', 'print(format: string, args: $T...)', 1);

// ---------------------------------------- hover and definition
function hover(code, wanted, doc) {
	const found = completer.hover(main, open(code));
	const part = found && found.parts[0];
	check(code, wanted === null ? !found : part && part.code === wanted && (doc === undefined || part.doc === doc), `found ${JSON.stringify(found)}`);
}
// wanted: 'file:line:column' with numbers from 1, _test.pyr is the opened file
function definition(code, ...wanted) {
	const found = completer.definition(main, open(code)).map((it) => `${path.basename(it.path)}:${it.line + 1}:${it.column + 1}`);
	check(code, found.join() === wanted.join(), `expected ${wanted}, found ${found}`);
}
hover('//Adds numbers\nadd :: (a: s64) -> s64 { }\nmain :: () { ad|d(1); }', 'add :: (a: s64) -> s64', 'Adds numbers');
hover('main :: () { add|(1); }\nadd :: (a: s64) { }', 'add :: (a: s64)');
hover('Shape :: enum { Circle: float; }\nmain :: () { a := Shape.Cir|cle(1.0); }', 'Shape.Circle: float');
hover('main :: () { count := 1; log(); }\nlog :: () #expand { @cou|nt++; }', 'count: s64');
hover('//Adds\na|dd :: (a: s64) { }', 'add :: (a: s64)', 'Adds');
hover('show :: (a: s64) { }\nshow :: (a: s64, b: s64) { }\nmain :: () { sho|w(1, 2); }', 'show :: (a: s64, b: s64)');
hover('main :: () { count := 5; print(cou|nt); }', 'count: s64');
hover('SIZE :: 5 * 2;\nmain :: () { print(SI|ZE); }', 'SIZE :: 5 * 2');
hover('P :: struct { x: s64; }\nall :: membersof(P);\nmain :: () { println(al|l); }', 'all : Member[..] : membersof(P)\n\nP :: struct { x: s64; }');
hover('P :: struct { x: s64; }\nmain :: () { p: P; al|l :: #run membersof(p); }', 'all : Member[..] : #run membersof(p)\n\nP :: struct { x: s64; }');
hover('C :: enum { A; B; }\nal|l :: membersof(C);', 'all : C[2] : membersof(C)\n\nC :: enum { A; B; }');
hover('C :: enum { A; B; }\nal|l : C[] : membersof(C);', 'all: C[]');
hover('C :: enum { A; B; }\nal|l :: membersof(C).count;', 'all :: membersof(C).count');
hover('two :: () -> s64 { return 2; }\nVAL|UE :: #run two();', 'VALUE : s64 : #run two()');
hover(TYPES + 'main :: () { p: Poi|nt; }', 'Point :: struct { x: s64; y, z: float; }');
hover(TYPES + 'main :: () { Color.RE|D; }', 'Color.RED');
hover(TYPES + 'main :: () { n: Node; n.value.|x = 1; }', 'x: s64');
hover('f :: () #inl|ine { }', '#inline');
hover(TYPES + 'main :: () { p: Point = { |y = 1 }; }', 'y: float');
hover('f :: () #call|er { }', '#caller');
hover('main :: () { print(#li|ne); }', '#line');
complete('main :: () { a := #line; b := #file; | }', 'a: s64', 'b: string');
complete('log :: (line := #line) { | }', 'line: s64');
hover('add :: (a: s64) { }\nadd :: (a: s64, b: s64 = 2, c := 1) { }\nmain :: () { a|dd(1, 2); }', 'add :: (a: s64, b: s64 = 2, c := 1)');
hover('show :: (args: $T..., count: s64 = 1) { }\nmain :: () { count := "a"; show(1, cou|nt = 5); }', 'count: s64');
definition('show :: (args: $T..., count: s64 = 1) { }\nmain :: () { show(1, cou|nt = 5); }', '_test.pyr:1:23');
hover('f :: (args: $T...) { for it, i: args { print(|i); } }', 'i: s64');
hover('main :: () { x := 1; #asm { x: jmp x; mov rax, x } y := 2; print(|y); }', 'y: s64');
hover('main :: () { x := 1; #asm { next: jmp next } print(|x); }', 'x: s64');
hover('main :: () { // ma|in\n }', null);
hover('main :: () { re|turn; }', null);
definition('main :: () { a := 1; print(|a); }', '_test.pyr:1:14');
definition('show :: (a: s64) { }\nshow :: (a: string) { }\nmain :: () { sh|ow(1); }', '_test.pyr:1:1', '_test.pyr:2:1');
definition(TYPES + 'main :: () { n: Node; n.size.rad|ius; }', '_test.pyr:2:59');
definition(MODULES + 'main :: () { Points.po|p(0); }', 'array.pyr:15:1');
definition(MODULES + 'main :: () { a: Points.Arr|ay; }', 'array.pyr:9:1');
definition('Points :: #import "array" (|T = s64);', 'array.pyr:6:8');
definition('#import "lib/geo|metry";', 'geometry.pyr:1:1');
definition('main :: () { print|ln(1); }', 'prelude.pyr:22:1');
const PRELUDE = fs.readFileSync(path.join(root, 'library', 'prelude.pyr'), 'utf8').split('\n');
const in_prelude = (start) => { const line = PRELUDE.findIndex((it) => it.trim().startsWith(start)); return `prelude.pyr:${line + 1}:${PRELUDE[line].indexOf(start) + 1}`; };
definition('main :: () { t: Ty|pe = s64; }', in_prelude('Type ::'));
definition('main :: () { t: Type = s64; t.si|ze; }', in_prelude('size:'));
definition('main :: () { t := typeof(5); t.ele|ment; }', in_prelude('element:'));
definition(TYPES + 'main :: () { println(membersof(Point)[0].off|set); }', in_prelude('Member ::').replace(/\d+$/, (it) => PRELUDE.find((line) => line.startsWith('Member ::')).indexOf('offset') + 1));
complete(TYPES + 'main :: () { list := membersof(Point); for m: list { | } }', 'list: Member[..]', 'm: Member');
complete(TYPES + 'main :: () { m := membersof(Point)[0]; m.type.| }', 'size: s64', 'kind: Type_Kind', '!is_view');
complete('Member :: enum { A; }\nP :: struct { x: s64; }\nmain :: () { m := membersof(P)[0]; m.| }', 'offset: s64');
definition(REPEAT + 'main :: () { repeat(5) { ind|ex; } }', '_test.pyr:1:39');
// ---------------------------------------- #text
const SHADER = 'S :: #text glsl {\n\tlayout(location = 0) in vec3 place;\n\tuniform mat4 matrix, other;\n\tstruct Light { vec3 color; float power; };\n\tuniform Light light;\n\tfloat half_of(float x, float y) { float inner = x; return inner; }\n\tvoid main() { vec2 p = place.xy; ~ }\n}\nafter :: 5;\nmain :: () { }';
const shader = (code) => SHADER.replace('~', code);
complete(shader('|'), 'place: vec3', 'matrix: mat4', 'light: Light', 'p: vec2', 'half_of', 'sin', 'vec4', 'uniform', 'gl_Position: vec4', '!inner', '!x', '!after', '!color', '!print');
complete(shader('place.|'), 'x: float', 'z: float', 'xy: vec2', 'rgb: vec3', '!w', '!sin');
complete(shader('p.|'), 'y: float', '!z');
complete(shader('light.|'), 'color: vec3', 'power: float', '!x');
complete(shader('light.color.|'), 'z: float', '!power');
complete(shader('place.xy.|'), 'y: float', '!z');
complete(shader('gl_Position.|'), 'w: float');
complete(shader('// p|'), '!place');
complete(shader('').replace('return inner', 'return |'), 'x: float', 'y: float', 'inner: float', '!p');
complete(shader('') .replace('main :: () { }', 'main :: () { | }'), 'S: string', 'after: s64', '!place', '!half_of');
complete('main :: () { a := #text glsl { x }; | }', 'a: string');
complete('main :: () { a := #text { x }; #text html { <p|> } }', '!main', '!p');
complete('S :: #text g|', 'glsl', 'html', '!main');
complete('S :: #text glsl {\n\tvoid main() { si| \n}\nmain :: () { }', 'sin');	// it isn't closed yet
signature(shader('mix(p, vec2(1.0, 2.0), |)'), 'T mix(T x, T y, T a)', 2);
signature(shader('half_of(1.0, |)'), 'float half_of(float x, float y)', 1);
signature(shader('p = |p;'), null);
const in_shader = (code) => { const found = completer.hover(main, open(shader(code))); return found && `${text.slice(found.start, found.end)}: ${found.parts[0].code}`; };
for (const [code, wanted] of [['si|n(1.0);', 'sin: T sin(T angle)'], ['pla|ce;', 'place: layout(location = 0) in vec3 place'], ['light.pow|er;', 'power: float power'], ['gl_Pos|ition;', 'gl_Position: out vec4 gl_Position'], ['noth|ing;', null]])
	check(code, in_shader(code) === wanted, `found ${in_shader(code)}`);
for (const [code, wanted] of [
	['FIR|ST :: #text glsl {\n\ta { }\n}\n\nSECOND :: #text { b }\ncount := 0;', 'FIRST : string : #text glsl {\n\ta { }\n}'],
	['FIRST :: #text glsl {\n\ta\n}\n\nSEC|OND :: #text {\n\tb\n}\n\ncount := 0;', 'SECOND : string : #text {\n\tb\n}'],
	['FIR|ST :: #text { a };\ncount := 0;', 'FIRST : string : #text { a }'],
]) {
	const found = completer.hover(main, open(code));
	check(code, found && found.parts[0].code.startsWith(wanted) && !/SECOND ::.*FIRST|count/s.test(found.parts[0].code) && (code.startsWith('FIR|') ? !found.parts[0].code.includes('SECOND') : true), `found ${found && found.parts[0].code}`);
}
complete('S :: #text { a }\nprogram := 0;\nmain :: () { a := #text { x }\n\tb := 1.5;\n\t| }', 'program: s64', 'a: string', 'b: f64', 'S: string');
check('variable behind #text', completer.hover(main, open('S :: #text { a }\nprog|ram := 0;')).parts[0].code === 'program: s64', 'other hover');
check('#text glsl', (completer.hover(main, open('S :: #text gl|sl { }')) || { parts: [{}] }).parts[0].doc === 'Shader for OpenGL', 'no hover');
definition(REPEAT + 'main :: () { repeat(5) row: { r|ow; } }', '_test.pyr:3:24');
definition(REPEAT + 'main :: () { repeat(5) r|ow: { } }', '_test.pyr:3:24');

}

// ---------------------------------------- all files
let files = [];
const search = (folder) => {
	for (const it of fs.readdirSync(folder, { withFileTypes: true })) {
		if (it.isDirectory()) { if (!it.name.startsWith('.')) search(path.join(folder, it.name)); }
		else if (it.name.endsWith('.pyr')) files.push(path.join(folder, it.name));
	}
};
if (!is_quick) search(root);
const sources = files.filter((it) => /[\\/](compiler|examples)[\\/]/.test(it));	// these are divided by tokens, some files are much bigger
files = files.filter((_, k) => k % PARTS === part);
let slowest = 0;
for (const file of files) {
	const doc = completer.load(file);
	for (let i = 0; i < doc.tokens.length; i += 1 + (doc.tokens.length >> 5)) {
		const start = performance.now();
		try { completer.complete(file, doc.tokens[i].e); completer.signature(file, doc.tokens[i].e); }
		catch (error) { check(file, false, error.stack); break; }
		slowest = Math.max(slowest, performance.now() - start);
	}
	count++;
}
// every name behind a dot in the compiler must be known, only members of $T can't be
let unknown = 0, dots = 0;
for (const file of sources) {
	const doc = completer.load(file);
	doc.tokens.forEach((token, i) => {
		if (i % PARTS !== part || token.v !== '.' || !doc.is_name(i + 1)) return;
		dots++;
		if (completer.complete(file, token.e).some((it) => it.name === doc.tokens[i + 1].v)) return;
		if (completer.is_generic(file, token.e)) return;
		unknown++;
		if (process.argv.includes('-v')) console.log(`${path.relative(root, file)}:${doc.text.slice(0, token.s).split('\n').length} ${doc.text.slice(token.s - 25, token.e + 15).replace(/\s+/g, ' ')}`);
	});
}
// and every name must have hover, only instructions and registers in #asm not
let without = 0, names = 0;
for (const file of sources) {
	const doc = completer.load(file);
	let asm_end = -1;
	doc.tokens.forEach((token, i) => {
		if (token.v === 'asm' && doc.v(i - 1) === '#') asm_end = doc.close.get(i + 1);
		if (i % PARTS !== part || i < asm_end || !doc.is_name(i) || doc.v(i - 1) === '#') return;
		names++;
		if (completer.hover(file, token.s)) return;
		without++;
		if (process.argv.includes('-v')) console.log(`hover ${path.relative(root, file)}:${doc.text.slice(0, token.s).split('\n').length} ${token.v}`);
	});
}
process.send({ failed, count, files: files.length, slowest, unknown, dots, without, names });
