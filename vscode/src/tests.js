// Finds #test "name" { } in the file and reads the log which the compiler prints with --test. It doesn't need VS Code
'use strict';

const fs = require('fs');
const path = require('path');

const ESCAPES = { n: '\n', r: '\r', t: '\t', 0: '\0' };
const COMPILERS = process.platform === 'win32' ? ['Pyr3.exe', 'pyr.exe'] : ['pyr', 'pyr3'];
const FOLDERS = ['', 'Release', 'Debug', path.join('x64', 'Release'), path.join('x64', 'Debug')];

// doc is from Analyzer, end is behind the last }
function find_tests(doc) {
	const tests = [];
	doc.tokens.forEach((token, i) => {
		const name = doc.tokens[i + 2];
		if (token.v !== '#' || doc.v(i + 1) !== 'test' || !name || name.kind !== 'str' || name.v.length < 3 || !name.v.endsWith('"')) return;
		const body = doc.v(i + 3) === '(' ? doc.close.get(i + 3) + 1 : i + 3;	// #test "name" (check_memory = true) { }
		const last = doc.v(body) === '{' ? doc.tokens[doc.close.get(body)] : null;
		tests.push({ name: name.v.slice(1, -1).replace(/\\([^])/g, (_, letter) => ESCAPES[letter] || letter), start: token.s, end: last ? last.e : name.e });
	});
	return tests;
}

// Compiler from settings, next to the library from settings, in the folders above the file or in PATH. The newest one from the first folder where is any
function find_compiler(file, compiler, library) {
	if (compiler) return compiler;
	const folders = library ? [library] : [];
	for (let folder = path.dirname(file); ; folder = path.dirname(folder)) {
		folders.push(folder);
		if (path.dirname(folder) === folder) break;
	}
	const newest = (files) => {
		const found = [];
		for (const it of files) {
			try {
				const info = fs.statSync(it);
				if (info.isFile()) found.push({ file: it, time: info.mtimeMs });
			} catch { }
		}
		return found.length ? found.sort((a, b) => b.time - a.time)[0].file : null;
	};
	for (const folder of folders) {
		for (const name of COMPILERS) {
			const found = newest(FOLDERS.map((it) => path.join(folder, it, name)));
			if (found) return found;
		}
	}
	for (const folder of (process.env.PATH || '').split(path.delimiter)) {
		const found = folder && newest(COMPILERS.map((it) => path.join(folder, it)));
		if (found) return found;
	}
	return null;
}

// Lines of the log are given to it as they come, on_test gets { name, is_ok, time, details } as soon as nothing more can be added to it
class LogReader {
	constructor(on_test) {
		this.on_test = on_test;
		this.rest = '';
		this.current = null;
		this.others = [];	// lines without test, for example errors of compilation
	}

	add(text) {
		const lines = (this.rest + text).split('\n');
		this.rest = lines.pop();
		for (const line of lines) this.add_line(line.replace(/\r$/, ''));
	}

	add_line(line) {
		const found = /^(ok  |FAIL) +(\d+\.\d+) ms  (.*)$/.exec(line);
		if (found) {
			this.finish_test();
			this.current = { name: found[3], is_ok: found[1] !== 'FAIL', time: Number(found[2]), details: [] };
			if (this.current.is_ok) this.finish_test();
		}
		else if (this.current && line.startsWith('    ')) this.current.details.push(line.slice(4));
		else {
			this.finish_test();
			this.others.push(line);
		}
	}

	finish_test() {
		if (this.current) this.on_test(this.current);
		this.current = null;
	}

	end() {
		if (this.rest) this.add_line(this.rest);
		this.rest = '';
		this.finish_test();
	}
}

// The first error in lines: { message, file, line, column }, numbers are from 0. File is only its name.
// Error in the library has place of the call from the wanted file, file is null when there isn't any
function find_error(lines, wanted) {
	for (let i = 0; i < lines.length; i++) {
		const found = /^(?:(.+?):(\d+),(\d+) )?(?:runtime )?error: (.*)$/.exec(lines[i]);
		if (!found) continue;
		const message = found[4];
		const place = (it) => ({ message, file: it[1], line: Number(it[2]) - 1, column: Number(it[3]) - 1 });
		if (!found[1]) return { message, file: null, line: 0, column: 0 };
		if (found[1] === wanted) return place(found);
		for (const line of lines.slice(i + 1)) {
			const call = /^ +(?:in|called from) (?:.*, )?(.+?):(\d+),(\d+)$/.exec(line);
			if (call && call[1] === wanted) return place(call);
		}
		return place(found);
	}
	return null;
}

module.exports = { find_tests, find_compiler, find_error, LogReader };
