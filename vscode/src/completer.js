// Knows types of expressions and what can be written at some place. It doesn't depend on VS Code, so it can be tested alone.
'use strict';

const fs = require('fs');
const path = require('path');
const { Analyzer, BASIC_TYPES, KEYWORDS } = require('./analyzer');
const glsl = require('./glsl');

const DIRECTIVES = {
	import: 'Adds declarations from other file, `Name :: #import "file" (PARAM = value);` puts them to own namespace',
	param: 'Constant which can be changed by import',
	if: 'Condition decided in compilation',
	inline: 'Body of the procedure is placed where it is called',
	file: 'Name of this file, as default value of parameter it is file with the call',
	line: 'Number of this line, as default value of parameter it is line of the call',
	column: 'Position on this line, as default value of parameter it is position of the call',
	procedure: 'Name of this procedure, as default value of parameter it is name of procedure with the call',
	expand: 'Same as #inline, but `@name` in the body is name from the place of the call',
	caller: 'Same as #inline, but errors in the body are reported on the line of the call',
	method: 'Procedure can be called only with dot, `member.get(object)`',
	asm: 'Instructions of the processor, every one on its own line. Variables are used by name',
	compiler: 'Body is made by the compiler, it can be used only in runtime.pyr. Struct Type in prelude.pyr has it too, variable with it is only address',
	implicit: 'Operator cast is used also without writing cast',
	must: 'Returned values can\'t be omitted',
	foreign: 'Procedure from system library',
	c_call: 'Procedure can be called from C',
	export: 'Other programs can call the procedure from library made by --build=name.dll, name.so or name.js, #export("name") gives it other name',
	c_struct: 'Members are in memory as in C',
	complete: 'Switch must have case for every value of the enum',
	block: 'Parameter is a block of code',
	below: 'Block for the procedure is everything to the end of this block',
	compare: 'Struct can be compared by == and !=, all members must be the same',
	run: 'Everything behind it runs in compilation, only the result is in the program',
	test: 'Test of the code, `#test "name" { assert(double(2) == 4); }`. It runs only with option --test, in normal program is nothing from it. With `#test "name" (check_memory = true) { }` it fails also when some memory wasn\'t freed, `(timeout = 500)` is the longest time in ms and with `(alone = true)` no other test runs at the same time',
	assert: 'Condition checked in compilation, `#assert(sizeof(T) == 8, "%s has %d bytes", T.name, sizeof(T));`. Text doesn\'t have to be there. Values from #run can be there too, `#assert(#run double(2) == 4);`',
	embed: 'Content of the file is in the program as `u8[..]`, `DATA :: #embed "file";`',
	embed_text: 'Content of the file is in the program as string',
	text: 'Text exactly as it is written up to the matching `}`, `SHADER :: #text glsl { void main() { } }`. The name is only for colors in the editor, without it is `#text { }`',
	compile_error: 'Error with own text in compilation, `#if !T.is_struct { #compile_error("%s is not struct", T.name); }`. In unused branch of #if it does nothing',
};

// Names behind #text, colors are from pyr3.tmLanguage.json
const LANGUAGES = { glsl: 'Shader for OpenGL', html: '', css: '', js: 'JavaScript', json: '', sql: '', xml: '', md: 'Markdown', c: '' };

const SNIPPETS = {
	if: 'if ${1:condition} {\n\t$0\n}',
	for: 'for ${1:i}: ${2:0}..${3:count - 1} {\n\t$0\n}',
	while: 'while ${1:condition} {\n\t$0\n}',
	switch: 'switch ${1:value} {\n\tcase ${2:1} { $0 }\n}',
	cast: 'cast(${1:s64}) $0',
	sizeof: 'sizeof(${1:s64})$0',
	typeof: 'typeof(${1:value})$0',
	membersof: 'membersof(${1:value})$0',
};

// Known in compilation, for #if in generic procedures
const QUESTIONS = {
	is_enum: 'enum without values with data', is_variant: 'enum with values with data', is_struct: 'struct, also Array from module arrays', is_array: 's64[3] and s64[]', is_view: 'only s64[] and s64[..], address and count without own memory',
	is_integer: 's64, u8 and others, not char and bool', is_signed: 'number which can be negative', is_type: 'the value is type',
};

const MAX_LINES = 20;	// of struct in hover
const MAX_FILES = 100;
const MAX_DEPTH = 40;	// a :: b; b :: a;
const COMPARISON = ['==', '!=', '<', '>', '<=', '>=', '&&', '||'];
const BINARY = ['+', '-', '*', '/', '%', '&', '|', '^', '<<', '>>'];
const SHORT_AFTER = ['|', '&', '^', '|=', '&=', '^='];
const EMPTY = new Map();

// show(args: $T..., end := "") can have any count of arguments, add(a: s64, b: s64 = 1) one or two
const takes = (it, count) => {
	const params = it.symbol.procedure.params, required = params.filter((param) => !param.many && !param.has_default).length;
	return required < params.length && count >= required && (count <= params.length || params.some((param) => param.many));
};
const is_text = (type) => type && (type.k === 'name' ? type.name === 'string' : type.k === 'array' && type.size === '..' && type.of.k === 'name' && type.of.name === 'char');
const basic = (name) => ({ is: 'value', type: { k: 'name', name }, ctx: null });

// Context (ctx) says where a name is searched: file, position in it and types known from import or generic parameters
class Completer {
	// host.read(path) returns { text, version } or null, host.folder is path from settings, host.bundled is copy in the extension
	constructor(host) {
		this.host = host;
		this.cache = new Map();
		this.depth = 0;
		this.known = new Map();
		this.declared = new WeakMap();	// symbol for the type, Fruit.Apple knows only the type
	}

	// The disk is asked only once for the same thing during one completion
	once(key, action) {
		if (!this.known.has(key)) this.known.set(key, action());
		return this.known.get(key);
	}

	load(file) {
		return this.once('file ' + file, () => this.load_file(path.normalize(file)));
	}

	load_file(key) {
		const content = this.host.read(key);
		if (!content) return null;
		let cached = this.cache.get(key);
		if (!cached || cached.version !== content.version) {
			cached = { version: content.version, doc: new Analyzer(content.text, key) };
			this.cache.set(key, cached);
		}
		return cached.doc;
	}

	// Folder with prelude.pyr
	library(doc) {
		return this.host.folder || this.once('library ' + path.dirname(doc.path), () => this.find_library(doc));
	}

	find_library(doc) {
		for (let folder = path.dirname(doc.path); ; folder = path.dirname(folder)) {
			for (const it of [folder, path.join(folder, 'library')])
				if (fs.existsSync(path.join(it, 'prelude.pyr')) && fs.existsSync(path.join(it, 'modules'))) return it;
			if (path.dirname(folder) === folder) return this.host.bundled;
		}
	}

	prelude(doc) {
		const library = this.library(doc);
		const prelude = library && this.load(path.join(library, 'prelude.pyr'));
		return prelude && prelude.path !== doc.path ? prelude : null;
	}

	find_import(doc, name) {
		return name ? this.once(`import ${path.dirname(doc.path)} ${name}`, () => this.search_import(doc, name)) : null;
	}

	search_import(doc, name) {
		const library = this.library(doc);
		for (const folder of [path.dirname(doc.path), library && path.join(library, 'modules')]) {
			if (!folder) continue;
			for (const file of [name, name + '.pyr']) {
				const full = path.join(folder, file);
				try { if (fs.statSync(full).isFile()) return this.load(full); } catch { }
			}
		}
		return null;
	}

	// Files from the same folder which place content of this one to themselves, their names can be used here too
	includers(doc) {
		return this.once('includers ' + doc.path, () => {
			const folder = path.dirname(doc.path);
			const files = this.once('folder ' + folder, () => {
				let names = [];
				try { names = fs.readdirSync(folder).filter((it) => it.endsWith('.pyr')).slice(0, MAX_FILES); } catch { }
				return names.map((it) => this.load(path.join(folder, it))).filter((it) => it && it.root.includes.length > 0);
			});
			const result = [doc];
			for (const included of result) {	// it grows during the loop
				for (const file of files)
					if (!result.includes(file) && file.root.includes.some((it) => this.find_import(file, it.path) === included)) result.push(file);
			}
			return result.slice(1);
		});
	}

	// ---------------------------------------- names
	import_subst(args, ctx, base) {
		if (args.length === 0) return base;
		const subst = new Map(base);
		for (const arg of args) if (arg.type) subst.set(arg.name, { type: arg.type, ctx });
		return subst;
	}

	// All symbols from the end of the file, with files imported there
	*root_symbols(doc, subst, visited = new Set()) {
		if (visited.has(doc.path)) return;
		visited.add(doc.path);
		yield* this.scope_symbols(doc.root, { doc, pos: 0, subst }, visited);
	}

	*scope_symbols(scope, ctx, visited) {
		for (const symbol of scope.symbols) yield { symbol, ctx: scope.parent ? ctx : Object.assign({}, ctx, { pos: symbol.s }) };
		for (const include of scope.includes) {
			const doc = this.find_import(ctx.doc, include.path);
			if (doc) yield* this.root_symbols(doc, this.import_subst(include.args, ctx, EMPTY), visited);
		}
		if (scope.call) yield* this.block_symbols(scope, ctx);
	}

	// Values which the called procedure gives to the block
	*block_symbols(scope, ctx) {
		const doc = ctx.doc, open = scope.call.open;
		const start = doc.chain_start(open - 1);
		const outside = Object.assign({}, ctx, { pos: doc.start(open) });
		const callee = start === -1 ? null : this.evaluate(start, open, outside);
		for (const { symbol, ctx: called } of this.procedures(callee)) {
			const block = symbol.procedure.params.find((it) => it.type && it.type.k === 'block');
			if (!block) continue;
			const subst = this.bind(symbol, called, doc.split(open + 1, doc.close.get(open)), outside);
			for (let k = 0; k < block.type.params.length; k++) {
				const param = block.type.params[k], renamed = scope.call.names[k];
				const place = { doc: called.doc, pos: symbol.procedure.scope.s, subst };
				const origin = renamed ? { doc, s: renamed.s } : { doc: called.doc, s: param.s };
				yield { symbol: { kind: 'variable', name: renamed ? renamed.v : param.name, s: scope.s, visible: 0, doc, origin, known: { is: 'value', type: param.type, ctx: place } }, ctx };
			}
			return;
		}
	}

	// Symbols by levels, the inner ones are first
	*levels(ctx) {
		for (const scope of ctx.doc.scopes_at(ctx.pos)) {
			const level = [];
			for (const it of this.scope_symbols(scope, ctx, new Set([ctx.doc.path]))) {
				const is_later = it.symbol.kind === 'variable' && scope.parent && it.symbol.doc === ctx.doc && it.symbol.visible > ctx.pos;
				if (!is_later) level.push(it);
			}
			yield level;
		}
		yield* this.once('around ' + ctx.doc.path, () => {
			const visited = new Set([ctx.doc.path]);
			return this.includers(ctx.doc).map((file) => [...this.root_symbols(file, EMPTY, visited)]);
		});

		const prelude = this.prelude(ctx.doc);
		if (!prelude) return;
		const os = { kind: 'constant', name: 'OS', type: { k: 'name', name: 'System' }, help: 'System for which is the program built' };
		const arch = { kind: 'constant', name: 'ARCH', type: { k: 'name', name: 'Processor' }, help: 'Processor for which is the program built' };
		yield [...this.once('prelude ' + prelude.path, () => [...this.root_symbols(prelude, EMPTY)]), ...[os, arch].map((symbol) => ({ symbol, ctx: { doc: prelude, pos: 0, subst: EMPTY } }))];
	}

	// Names used here are the ones from prelude, also when the program has the same
	prelude_place(ctx) {
		const doc = ctx && ctx.doc && (this.prelude(ctx.doc) || ctx.doc);
		return doc ? { doc, pos: 0, subst: EMPTY } : null;
	}

	lookup(name, ctx) {
		for (const level of this.levels(ctx)) {
			const found = level.filter((it) => it.symbol.name === name);
			if (found.length > 0) return found;
		}
		return [];
	}

	// ---------------------------------------- types
	guard(action) {
		if (this.depth > MAX_DEPTH) return null;
		this.depth++;
		try { return action(); }
		finally { this.depth--; }
	}

	// Follows names, result is basic type, struct, enum, pointer or array
	resolve(type, ctx) {
		return this.guard(() => {
			if (!type) return null;
			if (type.args) return this.with_args(this.resolve(Object.assign({}, type, { args: undefined }), ctx), type.args, ctx);
			if (type.k === 'dot') return this.type_of_symbol(this.resolve_dot(type, ctx));
			if (type.k !== 'name') return { type, ctx, symbol: this.declared.get(type) };
			if (!ctx || BASIC_TYPES.includes(type.name)) return { type, ctx };
			const known = ctx.subst.get(type.name);
			if (known) return this.resolve(known.type, known.ctx);
			return this.type_of_symbol(this.lookup(type.name, ctx)[0]);
		});
	}

	// Array(Point) is struct where T is Point
	with_args(found, args, ctx) {
		if (!found || !['struct', 'enum'].includes(found.type.k) || !found.ctx) return null;
		const subst = new Map(found.ctx.subst);
		found.type.names.forEach((name, k) => { if (args[k] && args[k].generic === undefined) subst.set(name, { type: args[k], ctx }); });
		return Object.assign({}, found, { ctx: Object.assign({}, found.ctx, { subst }) });
	}

	// Finds $T in Array($T), struct is resolved type of the value
	bind_args(pattern, struct, subst) {
		if (!pattern || !pattern.args || !struct || !['struct', 'enum'].includes(struct.type.k) || !struct.ctx) return;
		pattern.args.forEach((arg, k) => {
			const known = arg && struct.ctx.subst.get(struct.type.names[k]);
			if (!known) return;
			if (arg.generic !== undefined) subst.set(arg.name, known);
			else if (arg.args) this.bind_args(arg, this.resolve(known.type, known.ctx), subst);
		});
	}

	resolve_dot(type, ctx) {
		const left = type.left.k === 'dot' ? this.resolve_dot(type.left, ctx) : this.lookup(type.left.name, ctx)[0];
		const module = left && this.module_of(left);
		return module ? module.find((it) => it.symbol.name === type.name) : null;
	}

	type_of_symbol(found) {
		if (!found) return null;
		const { symbol, ctx } = found;
		if (symbol.kind === 'type') {
			if (symbol.type) this.declared.set(symbol.type, symbol);
			return { type: symbol.type, ctx, symbol };
		}
		if ((symbol.kind === 'constant' || symbol.kind === 'param') && symbol.value)
			return this.resolve(symbol.doc.parse_type(symbol.value.range[0]).type, ctx);
		return null;
	}

	module_of({ symbol, ctx }) {
		if (symbol.kind !== 'module') return null;
		const doc = this.find_import(symbol.doc, symbol.module.path);
		return doc ? [...this.root_symbols(doc, this.import_subst(symbol.module.args, ctx, EMPTY))] : [];
	}

	format(type, ctx) {
		if (!type) return '';
		if (type.args) return `${this.format(Object.assign({}, type, { args: undefined }), null)}(${type.args.map((it) => (it && it.generic !== undefined && !(ctx && ctx.subst.has(it.name)) ? '$' : '') + this.format(it, ctx)).join(', ')})`;
		switch (type.k) {
		case 'pointer': return '*' + this.format(type.to, ctx);
		case 'type': if (!type.of) return 'Type'; return `typeof(${this.format(type.of, ctx)})`;
		case 'array': return `${this.format(type.of, ctx)}[${type.size}]`;
		case 'dot': return `${this.format(type.left, null)}.${type.name}`;
		case 'name': {
			const known = ctx && ctx.subst.get(type.name);
			return known ? this.guard(() => this.format(known.type, known.ctx)) || type.name : type.name;
		}
		case 'struct': return type.is_union ? 'union' : 'struct';
		case 'procedure': {
			const results = type.results.map((it) => this.format(it, ctx));
			const text = `(${type.params.map((it) => this.format(it.type, ctx)).join(', ')})`;
			return results.length === 0 ? text : `${text} -> ${results.length > 1 ? `(${results.join(', ')})` : results[0]}`;
		}
		}
		return type.k === 'block' ? '#block' : type.k;
	}

	// ---------------------------------------- expressions
	// Result is null, { is: 'value', type, ctx } or { is: 'symbols', found }
	evaluate(start, end, ctx, result = 0) {
		return this.guard(() => {
			const doc = ctx.doc;
			if (start >= end) return null;
			if (doc.v(start) === '{' && doc.v(start - 1) === '::') {	// NAMES :: { "a", "b" }; has type of its values
				const values = doc.split(start + 1, doc.close.get(start)).filter(([from, to]) => from < to);
				const known = values.length > 0 && this.value_of({ value: this.evaluate(...values[0], ctx) });
				return known ? { is: 'value', type: { k: 'array', of: known.type, size: String(values.length) }, ctx: known.ctx } : null;
			}
			if (doc.v(start) === 'if') {	// if a then b else c
				const then = doc.find(start, end, ['then']);
				return this.evaluate(then + 1, doc.find(then, end, ['else']), ctx);
			}
			for (let i = start; i < end; i++) {
				if (doc.close.has(i)) i = doc.close.get(i);
				else if (COMPARISON.includes(doc.v(i))) return basic('bool');
			}
			const first = this.primary(start, end, ctx, result);
			const is_number = doc.tokens[start].kind === 'num';
			if (is_number && BINARY.includes(doc.v(start + 1))) {
				const rest = this.evaluate(start + 2, end, ctx);
				const is_whole = rest && rest.is === 'value' && rest.type.k === 'name' && rest.type.name === 's64';
				return rest && !is_whole ? rest : first && first.value;
			}
			return first && first.value;
		});
	}

	primary(i, end, ctx, result = 0) {
		const doc = ctx.doc, token = doc.tokens[i], v = doc.v(i);
		if (!token || i >= end) return null;
		if (v === '@') return this.primary(i + 1, end, ctx, result);
		if (token.kind === 'num') return { value: basic(token.v.includes('.') ? 'f64' : 's64'), next: i + 1 };
		if (token.kind === 'char') return { value: basic(v.length > 2 && v.charCodeAt(1) > 127 ? 'rune' : 'char'), next: i + 1 };
		if (token.kind === 'str') return this.postfix(basic('string'), i + 1, end, ctx, result);
		if (v === '#' && doc.v(i + 1) === 'run') {
			const found = this.value_of({ value: this.evaluate(i + 2, end, ctx, result) });	// s64[] is only for reading then
			return { value: found && found.type.k === 'array' && found.type.size === '' ? { ...found, type: { ...found.type, size: '..' } } : found, next: end };
		}
		if (v === '#' && doc.v(i + 1) === 'embed') return this.postfix({ is: 'value', type: { k: 'array', of: { k: 'name', name: 'u8' }, size: '..' }, ctx: null }, i + 3, end, ctx, result);
		if (v === '#' && doc.v(i + 1) === 'text') return this.postfix(basic('string'), doc.v(i + 2) === undefined ? i + 3 : i + 4, end, ctx, result);
		if (v === '#') return { value: basic(['line', 'column'].includes(doc.v(i + 1)) ? 's64' : 'string'), next: i + 2 };
		if (v === 'true' || v === 'false' || v === '!') return { value: basic('bool'), next: i + 1 };
		if (v === '-' || v === '~') return this.primary(i + 1, end, ctx);
		if (v === 'sizeof') return { value: basic('s64'), next: i + 1 };
		if (v === 'membersof') {
			const close = doc.close.get(i + 1);
			if (close === undefined) return null;
			if (doc.v(close + 1) === '.' && doc.v(close + 2) === 'count') return { value: basic('s64'), next: close + 3 };
			const of = this.in_membersof(doc, i, ctx);	// array with all values of the enum
			if (of && of.kind === 'struct') {	// Member[..] from prelude
				const place = this.prelude_place(ctx);
				return place && this.postfix({ is: 'value', type: { k: 'array', of: { k: 'name', name: 'Member' }, size: '..' }, ctx: place }, close + 1, end, ctx, result);
			}
			if (!of || (of.kind !== 'enum' && of.kind !== 'generic')) return null;
			return this.postfix({ is: 'value', type: { k: 'array', of: of.type, size: of.count }, ctx: of.ctx }, close + 1, end, ctx, result);
		}
		if (v === 'typeof') {
			const close = doc.close.get(i + 1);
			const value = { is: 'value', type: { k: 'type' }, ctx: null };
			return close === undefined ? { value, next: i + 1 } : this.postfix(value, close + 1, end, ctx, result);
		}
		if (v === '&') {
			const inner = this.value_of(this.primary(i + 1, end, ctx));
			return { value: inner && { is: 'value', type: { k: 'pointer', to: inner.type }, ctx: inner.ctx }, next: end };
		}
		if (v === '*') {
			const inner = this.value_of(this.primary(i + 1, end, ctx));
			return { value: inner && this.dereference(inner), next: end };
		}
		if (v === 'cast') {
			const open = doc.find(i, end, ['(']);
			if (open >= end) return null;
			return { value: { is: 'value', type: doc.parse_type(open + 1).type, ctx }, next: end };
		}
		if (v === '(') {
			const close = doc.close.get(i);
			return this.postfix(this.evaluate(i + 1, close, ctx), close + 1, end, ctx, result);
		}
		if (!doc.is_name(i)) return null;
		const named = [i + 1, i + 3].find((at) => doc.v(at) === '{' || doc.v(at) === '(' && doc.v(doc.close.get(at) + 1) === '{');
		const open = named === undefined ? -1 : doc.v(named) === '{' ? named : doc.close.get(named) + 1;
		if (open !== -1 && open < end && this.typed_list(doc, open) === i) return this.postfix({ is: 'value', type: doc.parse_type(i).type, ctx }, doc.close.get(open) + 1, end, ctx, result);	// View { 1, 2 }
		if (doc.v(i - 1) === '@') return this.postfix({ is: 'symbols', found: this.outer_symbols(ctx).filter((it) => it.symbol.name === v) }, i + 1, end, ctx, result);
		return this.postfix({ is: 'symbols', found: this.lookup(v, ctx) }, i + 1, end, ctx, result);
	}

	// Names visible in the first call of the procedure with #expand around, every level is one block
	outer_levels(ctx) {
		return this.guard(() => {
			const doc = ctx.doc;
			const scopes = doc.scopes_at(ctx.pos);
			const around = [];
			for (const scope of scopes) for (const it of scope.symbols) if (it.kind === 'procedure' && scopes.includes(it.procedure.scope)) around.push(it);
			const procedure = around[0];
			if (!procedure || !procedure.procedure.is_expand) return [];
			for (const file of [doc, ...this.includers(doc)]) {
				for (let i = 0; i < file.tokens.length; i++) {
					if (file.tokens[i].kind !== 'id' || file.v(i) !== procedure.name || file.v(i + 1) !== '(' || file.tokens[i].s === procedure.s && file === doc) continue;
					return [...this.levels({ doc: file, pos: file.tokens[i].s, subst: EMPTY })];
				}
			}
			return [];
		}) || [];
	}

	outer_symbols(ctx) {
		const known = new Set();
		return this.outer_levels(ctx).flatMap((level) => {
			const added = level.filter((it) => !known.has(it.symbol.name));
			for (const it of added) known.add(it.symbol.name);
			return added;
		});
	}

	postfix(value, i, end, ctx, result) {
		const doc = ctx.doc;
		while (i < end && value) {
			const v = doc.v(i);
			if (v === '?' && doc.v(i + 1) === '.') { i++; continue; }
			if (v === '.') {
				const name = doc.v(i + 1);
				const found = this.members(value, ctx).filter((it) => it.symbol.name === name);
				const methods = found.length > 0 ? [] : this.methods(value, ctx, name);
				value = found.length > 0 ? { is: 'symbols', found } : methods.length > 0 ? { is: 'symbols', found: methods, receiver: value } : null;
				i += 2;
			}
			else if (v === '(') {
				const close = doc.close.get(i);
				value = this.call(value, doc.split(i + 1, close), ctx, close + 1 >= end ? result : 0);
				i = close + 1;
			}
			else if (v === '[') {
				const inner = this.value_of({ value });
				const is_part = doc.find(i + 1, doc.close.get(i), ['..']) < doc.close.get(i);	// a[1..2]
				const whole = inner && this.resolve(inner.type, inner.ctx);
				value = inner && this.element(inner);
				if (value && is_part) value = whole.type.k === 'name' && whole.type.name === 'string' ? { is: 'value', type: { k: 'array', of: { k: 'name', name: 'char' }, size: '..' }, ctx: null } : { is: 'value', type: { k: 'array', of: value.type, size: whole && whole.type.size === '..' ? '..' : '' }, ctx: value.ctx };
				i = doc.close.get(i) + 1;
			}
			else break;
		}
		return { value, next: i };
	}

	// What is in membersof(...): enum, struct or generic, which can be any of them. With is_type there is directly the type
	in_membersof(doc, i, ctx) {
		const type = doc.parse_type(i + 2).type;
		let known = type && this.resolve(type, ctx), result = { type, ctx, is_type: true };
		if (!known && type && type.k === 'name' && this.lookup(type.name, ctx).some((it) => it.symbol.kind === 'generic')) return { ...result, kind: 'generic', count: '' };
		if (!known) {
			let value = this.value_of({ value: this.evaluate(i + 2, doc.close.get(i + 1), ctx) });
			known = value && this.resolve(value.type, value.ctx);
			if (known && known.type.k === 'pointer') {
				value = { type: known.type.to, ctx: known.ctx };
				known = this.resolve(value.type, value.ctx);
			}
			if (!known) return null;
			result = { type: value.type, ctx: value.ctx, is_type: false };
		}
		return { ...result, kind: known.type.k, count: known.type.k === 'enum' ? String(known.type.members.length) : '' };
	}

	// Type of the variable or constant
	value_of(result) {
		const value = result && result.value;
		if (!value || value.is === 'value') return value && value.type ? value : null;
		return value.found.length > 0 ? this.guard(() => this.symbol_value(value.found[0])) : null;
	}

	symbol_value({ symbol, ctx }) {
		if (symbol.known) return symbol.known;
		if (symbol.kind === 'enum_member') return symbol.owner ? { is: 'value', type: symbol.owner.type, ctx: symbol.owner.ctx, symbol: symbol.owner.symbol } : null;
		if (symbol.kind === 'procedure') return { is: 'value', type: { k: 'procedure', params: symbol.procedure.params, results: symbol.procedure.results }, ctx };
		if (!['variable', 'constant', 'param', 'member'].includes(symbol.kind)) return null;
		if (symbol.type) return { is: 'value', type: symbol.type, ctx };
		// the variable isn't visible in own value
		const place = Object.assign({}, ctx, { doc: symbol.doc, pos: symbol.s });
		if (symbol.loop) {
			const [start, end] = symbol.loop;
			if (symbol.doc.find(start, end, ['..']) < end) return basic('s64');
			if (symbol.doc.v(start) === '{') {	// for it: { a, b } { }, the first value which has type says it
				if (symbol.loop_index > 0) return basic('s64');
				const values = symbol.doc.split(start + 1, symbol.doc.close.get(start)).filter(([from]) => !['{', '.'].includes(symbol.doc.v(from)));
				const first = values.length > 0 ? this.value_of({ value: this.evaluate(values[0][0], values[0][1], place) }) : null;
				return first && symbol.is_address ? { is: 'value', type: { k: 'pointer', to: first.type }, ctx: first.ctx } : first;
			}
			if (symbol.doc.v(start) === 'membersof') {
				if (symbol.loop_index > 0) return basic('string');
				const of = this.in_membersof(symbol.doc, start, place);
				const has_data = of && of.kind === 'enum' && this.resolve(of.type, of.ctx).type.members.some((it) => it.type);
				if (has_data) return { is: 'value', type: { k: 'type' }, ctx: null };
				if (of && of.kind === 'enum') return { is: 'value', type: of.type, ctx: of.ctx };
				return of && of.is_type ? { is: 'value', type: { k: 'type' }, ctx: null } : null;	// in value has every member other type
			}
			const type = symbol.doc.parse_type(start).type;
			if (type && type.k !== 'array' && this.resolve(type, place)) return symbol.loop_index > 0 ? basic('s64') : { is: 'value', type, ctx: place };
			const array = this.value_of({ value: this.evaluate(start, end, place) });
			const own = array && this.own_for(symbol, array);
			if (own) return own;
			if (symbol.loop_index > 0) return basic('s64');
			const element = array && this.element(array);
			const each = array && this.resolve(array.type, array.ctx);
			if (each && is_text(each.type)) return basic('rune');	// loop goes through whole letters
			if (each && each.type.k === 'name' && (each.type.name === 'rune' || each.type.name === 'char')) return basic('u8');
			return element && symbol.is_address ? { is: 'value', type: { k: 'pointer', to: element.type }, ctx: element.ctx } : element;
		}
		if (symbol.payload !== undefined) {	// case .Circle radius { }
			const at = symbol.doc.tokens[symbol.payload].s;
			const short = this.short_members(symbol.doc, symbol.payload - 1, at);
			const members = short || (this.symbols_at(symbol.doc, at) || { found: [] }).found;
			const member = members.find((it) => it.symbol.name === symbol.doc.tokens[symbol.payload].v);
			if (!member || !member.symbol.type) return null;
			return { is: 'value', type: symbol.is_address ? { k: 'pointer', to: member.symbol.type } : member.symbol.type, ctx: member.ctx };
		}
		if (!symbol.value || !symbol.value.range) return null;
		return this.value_of({ value: this.evaluate(symbol.value.range[0], symbol.value.range[1], place, symbol.value.result) });
	}

	// Value in the loop through own type, from operator for in the file of the type or in this one
	own_for(symbol, value) {
		return this.own_operator((symbol.is_reversed ? '<<' : '') + (symbol.is_address ? '*' : ''), symbol.loop_index, value, symbol.doc);
	}

	own_operator(kind, index, value, value_doc) {
		const without_pointer = (type, ctx) => {
			const found = this.resolve(type, ctx);
			return found && found.type.k === 'pointer' ? this.resolve(found.type.to, found.ctx) : found;
		};
		const struct = without_pointer(value.type, value.ctx);
		if (!struct || struct.type.k !== 'struct' || !struct.ctx) return null;
		for (const doc of new Set([struct.ctx.doc, value_doc])) {
			for (const it of doc.own_fors || []) {
				if (it.kind !== kind) continue;
				const ctx = { doc, pos: it.s, subst: new Map(doc === struct.ctx.doc ? struct.ctx.subst : EMPTY) };
				const own = without_pointer(it.type, ctx);
				if (!own || own.type !== struct.type) continue;
				this.bind_args(it.type.k === 'pointer' ? it.type.to : it.type, struct, ctx.subst);
				return it.values[index] ? { is: 'value', type: it.values[index], ctx } : null;
			}
		}
		return null;
	}

	dereference(value) {
		const resolved = this.resolve(value.type, value.ctx);
		return resolved && resolved.type.k === 'pointer' ? { is: 'value', type: resolved.type.to, ctx: resolved.ctx } : null;
	}

	element(value) {
		const resolved = this.resolve(value.type, value.ctx);
		if (!resolved) return null;
		if (resolved.type.k === 'name' && resolved.type.name === 'string') return basic('char');
		if (resolved.type.k === 'array') return { is: 'value', type: resolved.type.of, ctx: resolved.ctx };
		if (resolved.type.k === 'pointer') return { is: 'value', type: resolved.type.to, ctx: resolved.ctx };
		// operator [] from the module array
		const data = resolved.type.k === 'struct' && resolved.type.members.find((it) => it.name === 'data' && it.type && it.type.k === 'pointer');
		if (data) return { is: 'value', type: data.type.to, ctx: resolved.ctx };
		return resolved.type.k === 'struct' && resolved.ctx ? this.own_operator('[]', 0, value, resolved.ctx.doc) : null;
	}

	// Follows also other names: plus :: add;
	procedures(value) {
		if (!value || value.is !== 'symbols') return [];
		const result = value.found.filter((it) => it.symbol.kind === 'procedure');
		if (result.length > 0 || value.found.length === 0) return result;
		const { symbol, ctx } = value.found[0];
		if (symbol.kind !== 'constant') return [];
		return this.guard(() => this.procedures(this.evaluate(symbol.value.range[0], symbol.value.range[1], ctx))) || [];
	}

	call(value, args, ctx, result) {
		if (value.is === 'symbols' && value.found[0] && value.found[0].symbol.kind === 'enum_member') return this.value_of({ value });	// Shape.Circle(2.5)
		if (value.receiver) args = [{ value: value.receiver }, ...args];	// p.length() is length(p)
		const procedures = this.procedures(value);
		const best = procedures.find((it) => it.symbol.procedure.params.length === args.length) || procedures.find((it) => takes(it, args.length)) || procedures[0];
		if (!best) {	// procedure in variable
			const variable = this.value_of({ value });
			const called = variable && this.resolve(variable.type, variable.ctx);
			const type = called && called.type.k === 'procedure' && called.type.results[result];
			return type ? { is: 'value', type, ctx: called.ctx } : null;
		}
		const type = best.symbol.procedure.results[result];
		if (!type) return null;
		return { is: 'value', type, ctx: { doc: best.symbol.doc, pos: best.symbol.procedure.scope.s, subst: this.bind(best.symbol, best.ctx, args, ctx) } };
	}

	// Finds $T from arguments
	bind(symbol, ctx, args, args_ctx) {
		let subst = ctx.subst;
		symbol.procedure.params.forEach((param, k) => {
			if (!args[k] || !param.type || (!args[k].value && args_ctx.doc.v(args[k][0] + 1) === '=')) return;
			if (param.type.k === 'type') {	// create(Point) for type: typeof($T)
				const name = param.type.of && param.type.of.generic !== undefined && param.type.of.name;
				if (!name || args[k].value) return;
				const { type } = args_ctx.doc.parse_type(args[k][0] + (args_ctx.doc.v(args[k][0] + 1) === '=' ? 2 : 0));
				if (!type) return;
				if (subst === ctx.subst) subst = new Map(subst);
				subst.set(name, { type, ctx: args_ctx });
				return;
			}
			let pattern = param.type, depth = 0;
			const is_address = pattern && pattern.k === 'pointer';
			while (pattern && (pattern.k === 'pointer' || pattern.k === 'array') && !param.many) { pattern = pattern.to || pattern.of; depth++; }
			if (!pattern || (pattern.generic === undefined && !pattern.args)) return;
			let value = this.value_of({ value: args[k].value || this.evaluate(args[k][0], args[k][1], args_ctx) });
			if (args[k].value && value) {	// receiver can be also without &
				const resolved = this.resolve(value.type, value.ctx);
				if (is_address && resolved && resolved.type.k !== 'pointer') depth--;
			}
			for (; value && depth > 0; depth--) value = this.dereference(value) || this.element(value);
			if (!value) return;
			if (subst === ctx.subst) subst = new Map(subst);
			if (pattern.args) return this.bind_args(pattern, this.resolve(value.type, value.ctx), subst);
			subst.set(pattern.name, { type: value.type, ctx: value.ctx });
		});
		return subst;
	}

	// Procedures which can be called as p.length(), the first parameter is p. The ones next to the type are first
	methods(value, ctx, name) {
		if (value.is === 'symbols' && value.found[0] && ['module', 'type'].includes(value.found[0].symbol.kind)) return [];
		value = this.value_of({ value });
		let base = value && this.resolve(value.type, value.ctx), have = '';	// have is '*' and '[' around the base type
		while (base && ['pointer', 'array'].includes(base.type.k)) {
			have += base.type.k === 'pointer' ? '*' : '[';
			base = this.resolve(base.type.to || base.type.of, base.ctx);
		}
		if (!base) return [];
		const is_own = base.ctx && ['struct', 'enum'].includes(base.type.k);
		const base_name = is_own ? base.symbol && base.symbol.name : base.type.name;

		const same_types = new Map();	// resolving is slow, so it's only once for every name in the file
		const is_base = (type, it) => {
			if ((type.k !== 'name' && type.k !== 'dot') || type.name !== base_name) return false;
			if (!is_own) return true;
			const key = `${type.k} ${it.symbol.doc.path}`;
			if (!same_types.has(key)) {
				const found = this.resolve(type, { doc: it.symbol.doc, pos: it.symbol.s, subst: it.ctx.subst });
				same_types.set(key, found !== null && found !== undefined && found.type === base.type);
			}
			return same_types.get(key);
		};
		const fits = (it) => {
			let type = it.symbol.procedure.params[0].type, need = '';
			if (have === '' && base_name === 'string' && !is_own && is_text(type)) return true;	// string changes to char[..] alone
			while (type && (type.k === 'pointer' || type.k === 'array')) {
				need += type.k === 'pointer' ? '*' : '[';
				type = type.to || type.of;
			}
			if (!type) return true;
			const forms = [have];	// &p and *p are given alone, but & only for struct and array
			if (have === '' ? !['name', 'enum', 'procedure'].includes(base.type.k) : have[0] === '[') forms.push('*' + have);
			if (have[0] === '*') forms.push(have.slice(1));
			if (type.generic !== undefined) return forms.some((form) => form.startsWith(need));
			return forms.includes(need) && is_base(type, it);
		};

		const result = [], known = new Set();
		const add = (level) => {
			for (const it of level) {
				if (it.symbol.kind !== 'procedure' || known.has(it.symbol) || (name !== undefined && it.symbol.name !== name)) continue;
				if (it.symbol.procedure.params.length === 0 || !fits(it)) continue;
				known.add(it.symbol);
				result.push(it);
			}
			return name !== undefined && result.length > 0;
		};
		if (is_own && add(this.root_symbols(base.ctx.doc, base.ctx.subst))) return result;
		for (const level of this.levels(ctx)) if (add(level)) break;
		return result;
	}

	// What can be behind the dot
	members(value, place) {
		const field = (name, type) => ({ symbol: { kind: 'member', name, type }, ctx: null });
		const name_type = (name) => ({ k: 'name', name });
		const description = () => {	// struct Type from prelude
			const where = this.prelude_place(place);
			const found = where && this.lookup('Type', where).map((it) => this.type_of_symbol(it)).find((it) => it && it.type.k === 'struct');
			return found ? found.type.members.map((symbol) => ({ symbol, ctx: found.ctx })) : [field('name', name_type('string'))];
		};
		const about_type = () => [...description(), ...Object.keys(QUESTIONS).map((name) => ({ symbol: { kind: 'member', name, type: name_type('bool'), help: QUESTIONS[name] }, ctx: null }))];

		if (value.is === 'symbols') {
			if (value.found.length === 0) return [];
			const first = value.found[0];
			if (first.symbol.kind === 'module') return this.module_of(first);
			if (first.symbol.kind === 'generic') return about_type();
			const type = this.guard(() => this.type_of_symbol(first));
			if (type && type.type.k === 'enum') {
				const owner = { type: type.type, ctx: type.ctx, symbol: type.symbol };
				const result = type.type.members.map((it) => ({ symbol: Object.assign({ owner }, it), ctx: type.ctx }));
				if (!type.type.members.some((it) => it.name === 'count')) result.push(field('count', name_type('s64')));
				return result;
			}
			value = this.value_of({ value });
			if (!value) return [];
		}

		let resolved = this.resolve(value.type, value.ctx);
		if (resolved && resolved.type.k === 'pointer') resolved = this.resolve(resolved.type.to, resolved.ctx);
		if (!resolved) return [];
		const { type, ctx } = resolved;
		if (type.k === 'struct') return type.members.map((symbol) => ({ symbol, ctx }));
		if (type.k === 'type') return about_type();
		if (type.k === 'enum') return [field('name', name_type('string'))];
		if (type.k === 'array' && type.size === '..') return [field('count', name_type('s64'))];
		if (type.k === 'array') return [field('count', name_type('s64')), { symbol: { kind: 'member', name: 'data', type: { k: 'pointer', to: type.of } }, ctx }];
		if (type.k === 'name' && (type.name === 'rune' || type.name === 'char')) return [field('count', name_type('s64'))];
		if (type.k === 'name' && type.name === 'string') return [field('count', name_type('s64')), field('data', { k: 'pointer', to: name_type('char') })];
		return [];
	}

	// Value before the dot has type from generic parameter, so its members are known only when the procedure is called
	is_generic(file, position) {
		const doc = this.load(file);
		const i = doc.tokens.findIndex((token) => token.e === position);
		const start = i > 0 ? doc.chain_start(i - 1) : -1;
		const ctx = { doc, pos: position, subst: EMPTY };
		let value = start === -1 ? null : this.guard(() => this.evaluate(start, i, ctx));
		if (value && value.is === 'symbols') value = this.value_of({ value });
		for (let steps = 0; steps < 16 && value && value.type; steps++) {
			const known = value.type.k === 'name' && value.ctx && value.ctx.subst && value.ctx.subst.get(value.type.name);	// T of Array(*$Code)
			if (value.type.k === 'pointer') value = { type: value.type.to, ctx: value.ctx };
			else if (known) value = known;
			else break;
		}
		if (value && value.type && value.type.generic !== undefined) return true;
		return !!value && !!value.type && value.type.k === 'name' && this.lookup(value.type.name, value.ctx || ctx).some((it) => it.symbol.kind === 'generic');
	}

	// ---------------------------------------- results
	describe({ symbol, ctx }) {
		if (symbol.kind === 'procedure') return symbol.procedure.signature;
		if (symbol.kind === 'module') return `#import "${symbol.module.path}"`;
		if (symbol.kind === 'type') return this.format(symbol.type, ctx);
		if (symbol.kind === 'enum_member') return symbol.owner && symbol.owner.symbol ? symbol.owner.symbol.name : '';
		const written = symbol.kind === 'constant' && symbol.value && symbol.doc.parse_type(symbol.value.range[0]).type;	// Numbers :: Array(s64);
		if (written && written.args && this.type_of_symbol({ symbol, ctx })) return this.format(written, ctx);
		const value = this.guard(() => this.symbol_value({ symbol, ctx }));
		if (!value) return '';
		return value.symbol ? value.symbol.name : this.format(value.type, value.ctx);
	}

	item(found, order) {
		const { symbol } = found;
		return {
			name: symbol.name, kind: symbol.kind, detail: this.describe(found), order, overloads: 0,
			doc: symbol.doc && symbol.s !== undefined && !symbol.known ? symbol.doc.comment_of(symbol) : symbol.help || '',
			has_params: symbol.kind === 'procedure' && symbol.procedure.params.length > 0,
		};
	}

	items(list, order, result = new Map()) {
		const added = new Set();
		for (const found of list) {
			const name = found.symbol.name;
			const existing = result.get(name);
			if (!existing) { result.set(name, this.item(found, order)); added.add(name); }
			else if (added.has(name) && existing.kind === 'procedure' && found.symbol.kind === 'procedure') {
				existing.overloads++;
				if (found.symbol.procedure.params.length > 0) existing.has_params = true;
			}
		}
		return result;
	}

	// Calls action with text of the block from #text glsl { } and position in it. undefined when the position isn't there
	in_text(doc, position, action) {
		const token = doc && doc.tokens[doc.token_before(position)];
		if (!token || !token.is_text || position <= token.s || position >= token.e) return undefined;
		return token.language === 'glsl' ? action(token.v.slice(1, -1), position - token.s - 1) : null;
	}

	complete(file, position) {
		this.known.clear();
		const doc = this.load(file);
		const inside = this.in_text(doc, position, glsl.complete);
		if (inside !== undefined) return inside || [];
		if (!doc || doc.in_comment(position)) return [];
		let i = doc.token_before(position);
		const current = doc.tokens[i];
		if (current && position <= current.e) {
			if (current.kind === 'num') return [];
			if (current.kind === 'str' && !current.is_text && (position < current.e || !/^"[^]*"$/.test(current.v)))
				return doc.v(i - 1) === 'import' ? this.complete_import(doc, doc.text.slice(current.s + 1, position)) : [];
			if (current.kind === 'id') i--;	// name which is being written
		}

		const before = doc.v(i), ctx = { doc, pos: position, subst: EMPTY };
		if (before === 'text' && doc.v(i - 1) === '#') return Object.entries(LANGUAGES).map(([name, text]) => ({ name, kind: 'keyword', detail: '', doc: text, order: 0 }));
		if (before === '#') return Object.entries(DIRECTIVES).map(([name, text]) => ({ name, kind: 'directive', detail: '#' + name, doc: text, order: 0 }));
		if (before === '@') return [...this.items(this.outer_symbols(ctx), 0).values()];
		if (before === '$' || before === '::' && doc.v(i - 2) === 'operator') return [];
		if (before === '.') {
			const short = this.short_members(doc, i, position);
			if (short) return [...this.items(short, 0).values()];
			const start = doc.chain_start(i - (doc.v(i - 1) === '?' ? 2 : 1));
			const value = start === -1 ? null : this.evaluate(start, i, ctx);
			if (!value) return [];
			const items = this.items(this.members(value, { doc }), 0);
			return [...this.items(this.methods(value, ctx), 1, items).values()];
		}

		const result = new Map();
		let order = 1;
		if (before === '(' || before === ',') {
			for (const it of this.items(this.named_params(doc, i + 1, position), 0).values()) result.set(it.name + ' =', Object.assign(it, { name: it.name + ' =', snippet: it.name + ' = $0' }));
		}
		if (before === '{' || before === ',') {
			for (const it of this.items(this.list_members(doc, i + 1, position), 0).values()) result.set(it.name + ' =', Object.assign(it, { name: it.name + ' =', snippet: it.name + ' = $0' }));
		}
		const is_shown = ({ symbol }) => symbol.kind !== 'procedure' || !symbol.procedure.is_method;	// #method is only behind the dot
		for (const level of this.levels(ctx)) this.items(level.filter(is_shown), order++, result);

		const is_type = before === ':' || before === '->' || before === '*' && [':', '->', '*', '('].includes(doc.v(i - 1)) || before === '(' && ['cast', 'sizeof'].includes(doc.v(i - 1));
		for (const name of BASIC_TYPES) result.set(name, { name, kind: 'basic_type', detail: 'type', doc: '', order: is_type ? 0 : 8 });
		for (const name of KEYWORDS) result.set(name, { name, kind: 'keyword', detail: '', doc: '', snippet: SNIPPETS[name], order: 8 });
		if (is_type) for (const it of result.values()) if (['type', 'module', 'generic'].includes(it.kind)) it.order = 0;
		return [...result.values()];
	}

	complete_import(doc, written) {
		const inside = written.slice(0, written.lastIndexOf('/') + 1);
		const library = this.library(doc);
		const result = new Map();
		for (const root of [path.dirname(doc.path), library && path.join(library, 'modules')]) {
			if (!root) continue;
			let entries = [];
			try { entries = fs.readdirSync(path.join(root, inside), { withFileTypes: true }); } catch { }
			for (const entry of entries) {
				if (entry.name.startsWith('.')) continue;
				const is_folder = entry.isDirectory();
				if (!is_folder && !entry.name.endsWith('.pyr')) continue;
				if (path.join(root, inside, entry.name) === doc.path) continue;
				const name = is_folder ? entry.name : entry.name.slice(0, -4);
				if (!result.has(name)) result.set(name, { name, kind: is_folder ? 'folder' : 'file', detail: '', doc: '', order: is_folder ? 1 : 0 });
			}
		}
		return [...result.values()];
	}

	// Symbols whose name is at the position: { start, end, found } or null
	symbols_at(doc, position) {
		if (doc.in_comment(position)) return null;
		let i = doc.token_before(position + 1);
		if (doc.tokens[i] && doc.tokens[i].s === position && doc.tokens[i].kind !== 'id') i--;	// cursor right behind the name
		const token = doc.tokens[i];
		if (!token || position > token.e || !doc.is_name(i)) return null;
		const result = (found) => ({ start: token.s, end: token.e, found });

		const declared = doc.declared_at(token.s);
		if (declared) {
			const ctx = { doc, pos: declared.scope.parent ? token.s : 0, subst: EMPTY };
			const { symbol, owner } = declared;
			return result([{ symbol: owner ? Object.assign({ owner: { type: owner.type, ctx, symbol: owner } }, symbol) : symbol, ctx }]);
		}

		// name of param in import: #import "array" (T = s64)
		if (doc.v(i + 1) === '=') {
			let open = i - 1;
			while (open >= 0 && !(doc.v(open) === '(' && doc.close.get(open) > i) && doc.v(open) !== ';') open--;
			if (doc.v(open) === '(' && doc.v(open - 2) === 'import') {
				const imported = this.find_import(doc, doc.tokens[open - 1].v.replace(/^"|"$/g, ''));
				const params = imported ? [...this.root_symbols(imported, EMPTY)] : [];
				return result(params.filter((it) => it.symbol.kind === 'param' && it.symbol.name === token.v));
			}
		}

		// new name of value in the block: repeat(5) row: { }
		const block = doc.tokens.findIndex((it, k) => k > i && it.v === '{');
		const scope = block === -1 ? null : doc.scopes_at(doc.tokens[block].e)[0];
		if (scope && scope.call && scope.call.names.includes(token)) {
			const ctx = { doc, pos: scope.s, subst: EMPTY };
			return result([...this.block_symbols(scope, ctx)].filter((it) => it.symbol.name === token.v));
		}

		// name of argument: show(1, end = "")
		if (doc.v(i + 1) === '=' && ['(', ','].includes(doc.v(i - 1))) {
			const params = this.named_params(doc, i, token.s).filter((it) => it.symbol.name === token.v);
			if (params.length > 0) return result(params.slice(0, 1));
		}

		// name of member: p: Point = { x = 1 }
		if (doc.v(i + 1) === '=' && ['{', ','].includes(doc.v(i - 1))) {
			const members = this.list_members(doc, i, token.s).filter((it) => it.symbol.name === token.v);
			if (members.length > 0) return result(members);
		}

		const short = doc.v(i - 1) === '.' && this.short_members(doc, i - 1, token.s);
		if (short) return result(short.filter((it) => it.symbol.name === token.v));

		const start = doc.chain_start(i);
		const value = start === -1 ? null : this.evaluate(start, i + 1, { doc, pos: token.s, subst: EMPTY });
		if (!value || value.is !== 'symbols') return null;
		let found = value.found;
		if (doc.v(i + 1) === '(' && found.every((it) => it.symbol.kind === 'procedure')) {
			const count = doc.split(i + 2, doc.close.get(i + 1)).length + (value.receiver ? 1 : 0);
			const same = found.filter((it) => it.symbol.procedure.params.length === count && !takes(it, count));
			const many = found.filter((it) => takes(it, count));
			if (same.length > 0) found = same;
			else if (many.length > 0) found = many;
		}
		else if (found[0] && found[0].symbol.kind !== 'procedure') found = found.slice(0, 1);
		return result(found);
	}

	// Members of struct whose list of values { x = 1 } is around the token
	list_members(doc, i, position) {
		for (i--; i > 0 && doc.v(i) !== ';'; i--) {
			if (doc.v(i) === '}' && !this.is_list(doc, doc.open.get(i))) return [];
			if (doc.open.has(i)) { i = doc.open.get(i); continue; }
			if (doc.v(i) !== '{') continue;
			const type = this.guard(() => this.list_type(doc, i, position));
			return type && type.type.k === 'struct' ? type.type.members.map((symbol) => ({ symbol, ctx: type.ctx })) : [];
		}
		return [];
	}

	// { 1, 2 } and not block of code
	is_list(doc, open) { return open !== undefined && (['=', '::', '(', ',', '{', ':'].includes(doc.v(open - 1)) || this.typed_list(doc, open) !== -1); }

	// View { 1, 2 }, returns start of the name or -1. In condition is { start of the body
	typed_list(doc, open) {
		if (!doc.is_name(open - 1) && doc.v(open - 1) !== ')') return -1;
		const start = doc.chain_start(open - 1), before = start === -1 ? '' : doc.v(start - 1);
		if (start === -1 || !doc.is_name(start)) return -1;
		if (!['=', ':=', '::', ':', '(', ',', '{', 'return', 'then', 'else', ...BINARY, ...COMPARISON].includes(before)) return -1;
		for (let i = start - 1; i > 0; i--) {
			const v = doc.v(i);
			if (doc.open.has(i) && (v !== '}' || this.is_list(doc, doc.open.get(i)))) { i = doc.open.get(i); continue; }
			if (v === '(' || v === '[') return start;
			if (['if', 'while', 'for', 'switch', 'case'].includes(v)) return v === 'if' && doc.find(i, start, ['then']) < start ? start : -1;
			if (v === '{') return this.is_list(doc, i) ? start : before === '{' ? -1 : start;
			if (v === ';' || v === '}') return start;
		}
		return start;
	}

	// Values of the enum for .Pear, null when there is something before the dot
	short_members(doc, dot, position) {
		const before = doc.v(dot - 1);
		if (![...SHORT_AFTER, ...COMPARISON, 'case', 'return', '=', ':', '(', ',', '{', '..'].includes(before)) return null;
		let type = this.guard(() => this.short_type(doc, dot, position));
		if (type && type.type.k === 'pointer') type = this.resolve(type.type.to, type.ctx);	// switch node { case .Add }
		if (!type || type.type.k !== 'enum') return [];
		const owner = { type: type.type, ctx: type.ctx, symbol: type.symbol };
		return type.type.members.map((it) => ({ symbol: Object.assign({ owner }, it), ctx: type.ctx }));
	}

	short_type(doc, dot, position) {
		const ctx = { doc, pos: position, subst: EMPTY };
		const type_of = (start, end) => {
			const value = this.value_of({ value: this.evaluate(start, end, ctx) });
			return value && this.resolve(value.type, value.ctx);
		};
		const before = doc.v(dot - 1);
		if (SHORT_AFTER.includes(before) || COMPARISON.includes(before)) {	// fruit == .Pear, .Read | .Write
			if (doc.v(dot - 3) === '.' && !doc.is_name(dot - 4) && ![')', ']'].includes(doc.v(dot - 4))) return this.short_type(doc, dot - 3, position);
			const start = doc.chain_start(dot - 2);
			return start === -1 ? null : type_of(start, dot - 1);
		}
		let index = 0, i = dot - 1;
		for (; i > 0 && ![';', '{', '}', '(', '=', 'case', 'return'].includes(doc.v(i)); i--) {
			if (doc.open.has(i)) i = doc.open.get(i);
			else if (doc.v(i) === ',') index++;
		}
		if (doc.v(i) === 'case') {
			for (i--; i > 0 && doc.v(i) !== '{'; i--) if (doc.open.has(i)) i = doc.open.get(i);
			let start = i - 1;
			while (start > 0 && ![';', '{', '}', 'switch'].includes(doc.v(start))) start--;
			if (doc.v(start) !== 'switch') return null;
			return type_of(doc.v(start + 1) === '#' ? start + 3 : start + 1, i);
		}
		if (doc.v(i) === 'return') {
			const scope = doc.scopes_at(position).find((it) => it.results);
			const type = scope && scope.results[index];
			return type ? this.resolve(type, { doc, pos: scope.s, subst: EMPTY }) : null;
		}
		return this.list_type(doc, dot, position, ['enum']);
	}

	// Type for { 1, 2 } or .RED from the place where it's written
	list_type(doc, open, position, kinds = ['struct', 'array']) {
		const ctx = { doc, pos: position, subst: EMPTY };
		const before = doc.v(open - 1);
		const typed = doc.v(open) === '{' ? this.typed_list(doc, open) : -1;
		if (typed !== -1) return this.resolve(doc.parse_type(typed).type, ctx);
		if (before === ':') {	// ORIGIN : Point : { }
			for (let i = open - 2; i > 0 && ![';', '{', '}', '('].includes(doc.v(i)); i--) {
				if (doc.open.has(i)) i = doc.open.get(i);
				else if (doc.v(i) === ':') return this.resolve(doc.parse_type(i + 1).type, ctx);
			}
			return null;
		}
		if (before === '=') {
			if (doc.is_name(open - 2) && ['{', '(', ','].includes(doc.v(open - 3))) {	// { color = .RED } and show(color = .RED)
				const name = doc.v(open - 2), place = doc.tokens[open - 2].s;
				const found = [...this.named_params(doc, open - 2, place), ...this.list_members(doc, open - 2, place)].find((it) => it.symbol.name === name);
				if (found && found.symbol.type) return this.resolve(found.symbol.type, found.ctx);
			}
			const start = doc.chain_start(open - 2);
			const value = start === -1 ? null : this.value_of({ value: this.evaluate(start, open - 1, ctx) });
			if (value) return this.resolve(value.type, value.ctx);
			for (let i = open - 2; i > 0 && ![';', '{', '}', '('].includes(doc.v(i)); i--) {	// p: Point = { }
				if (doc.open.has(i)) i = doc.open.get(i);
				else if (doc.v(i) === ':') return this.resolve(doc.parse_type(i + 1).type, ctx);
			}
			return null;
		}
		if (!['(', ',', '{'].includes(before)) return null;
		for (let i = open - 1, index = 0; i > 0 && doc.v(i) !== ';'; i--) {
			const v = doc.v(i);
			if (v === '}' && !this.is_list(doc, doc.open.get(i))) return null;
			if (doc.open.has(i)) i = doc.open.get(i);
			else if (v === ',') index++;
			else if (v === '(') {
				const start = doc.chain_start(i - 1);
				if (start === -1 || !doc.is_name(i - 1)) return null;
				const value = this.evaluate(start, i, ctx);
				if (value && value.receiver) index++;	// it.paint(.RED) is paint(it, .RED)
				for (const { symbol, ctx: called } of this.procedures(value)) {
					const param = symbol.procedure.params[index];
					const type = param && param.type && this.resolve(param.type, { doc: symbol.doc, pos: symbol.procedure.scope.s, subst: called.subst });
					if (type && kinds.includes(type.type.k)) return type;
				}
				return null;
			}
			else if (v === '{') {
				const outside = this.guard(() => this.list_type(doc, i, position));
				if (!outside) return null;
				if (outside.type.k === 'array') return this.resolve(outside.type.of, outside.ctx);
				const member = outside.type.k === 'struct' && outside.type.members[index];
				return member && member.type ? this.resolve(member.type, outside.ctx) : null;
			}
		}
		return null;
	}

	// #test "name" (check_memory = true) { }   arguments are for procedure run in module testing, open is the parenthesis
	test_procedure(doc, open) {
		if (doc.v(open - 2) !== 'test' || doc.v(open - 3) !== '#' || doc.tokens[open - 1].kind !== 'str') return null;
		const module = this.find_import(doc, 'testing');
		const symbol = module && module.root.symbols.find((it) => it.kind === 'procedure' && it.name === 'run');
		return symbol ? { is: 'symbols', found: [{ symbol: Object.assign({ doc: module }, symbol), ctx: { doc: module, pos: 0, subst: EMPTY } }] } : null;
	}

	// Parameters of procedures which are called around the token
	named_params(doc, i, position) {
		for (i--; i > 0 && ![';', '{', '}'].includes(doc.v(i)); i--) {
			if (doc.open.has(i)) { i = doc.open.get(i); continue; }
			if (doc.v(i) !== '(') continue;
			const test = this.test_procedure(doc, i);
			const start = doc.chain_start(i - 1);
			if (!test && (start === -1 || !doc.is_name(i - 1))) return [];
			return this.procedures(test || this.evaluate(start, i, { doc, pos: position, subst: EMPTY })).flatMap(({ symbol, ctx }) => {
				const inside = { doc: symbol.doc, pos: symbol.procedure.scope.s, subst: ctx.subst };
				return symbol.procedure.scope.symbols.filter((it) => it.is_parameter && !symbol.procedure.params.some((param) => param.many && param.name === it.name))
					.filter((it) => !test || ![symbol.procedure.params[0].name, symbol.procedure.params[symbol.procedure.params.length - 1].name].includes(it.name))	// the compiler gives name and body
					.map((it) => ({ symbol: it, ctx: inside }));
			});
		}
		return [];
	}

	// Places of declarations: [{ path, line, column }]
	definition(file, position) {
		this.known.clear();
		const doc = this.load(file);
		if (!doc) return [];
		const i = doc.token_before(position), token = doc.tokens[i];
		if (token && token.kind === 'str' && position <= token.e && doc.v(i - 1) === 'import') {
			const imported = this.find_import(doc, token.v.replace(/^"|"$/g, ''));
			return imported ? [{ path: imported.path, line: 0, column: 0 }] : [];
		}
		if (this.in_text(doc, position, () => null) !== undefined) return [];
		const at = this.symbols_at(doc, position);
		if (!at) return [];
		return at.found.map((it) => it.symbol.origin || it.symbol).filter((it) => it.doc && it.s !== undefined).map((it) => {
			const before = it.doc.text.slice(0, it.s);
			return { path: it.doc.path, line: before.split('\n').length - 1, column: it.s - before.lastIndexOf('\n') - 1 };
		});
	}

	// { start, end, parts: [{ code, doc }] } or null
	hover(file, position) {
		this.known.clear();
		const doc = this.load(file);
		if (!doc) return null;
		const inside = this.in_text(doc, position + 1, (text, at) => glsl.hover(text, at - 1));
		const i = doc.token_before(position + 1), token = doc.tokens[i];
		if (inside) return { ...inside, start: inside.start + token.s + 1, end: inside.end + token.s + 1 };
		if (inside === null) return null;
		if (token && token.kind === 'id' && doc.v(i - 1) === 'text' && doc.v(i - 2) === '#' && position <= token.e)
			return { start: token.s, end: token.e, parts: [{ code: '#text ' + token.v, doc: LANGUAGES[token.v] || DIRECTIVES.text }] };
		if (token && doc.v(i - 1) === '#' && position <= token.e && DIRECTIVES[token.v] && !doc.in_comment(position))
			return { start: token.s, end: token.e, parts: [{ code: '#' + token.v, doc: DIRECTIVES[token.v] }] };
		const at = this.symbols_at(doc, position);
		if (!at || at.found.length === 0) return null;
		return { start: at.start, end: at.end, parts: at.found.map((it) => ({ code: this.declaration(it), doc: this.item(it, 0).doc })) };
	}

	// Code for hover
	declaration(found) {
		const { symbol } = found, detail = this.describe(found);
		if (symbol.kind === 'program') return `${symbol.name} :: #program`;
		if (symbol.kind === 'generic') return '$' + symbol.name;
		if (symbol.kind === 'enum_member') return (detail ? `${detail}.${symbol.name}` : symbol.name) + (symbol.type ? ': ' + this.format(symbol.type, found.ctx) : '');
		if (symbol.kind === 'procedure') return `${symbol.name} :: ${detail}`;
		if (symbol.kind === 'type' || symbol.kind === 'module' || (symbol.kind === 'constant' && symbol.value)) {
			const doc = symbol.doc, first = doc.token_before(symbol.s + 1);
			let last = symbol.value && symbol.value.range ? symbol.value.range[1] : doc.find(first, doc.tokens.length, symbol.kind === 'type' ? ['{', ';'] : [';']);
			if (doc.v(last) === '{') last = doc.close.get(last) + 1;
			const lines = doc.text.slice(symbol.s, doc.tokens[Math.min(last, doc.tokens.length) - 1].e).split(/\r?\n/);
			const indent = /^\s*/.exec(lines[lines.length - 1])[0];
			const code = lines.map((it) => it.startsWith(indent) ? it.slice(indent.length) : it);
			const result = (code.length > MAX_LINES ? [...code.slice(0, MAX_LINES), '\t...', '}'] : code).join('\n');
			if (symbol.kind !== 'constant') return result;

			// Type of the value isn't visible in the code, with membersof is there also the struct or enum
			const start = symbol.value.range[0], value = doc.v(start) === '#' && doc.v(start + 1) === 'run' ? start + 2 : start;
			const is_members = doc.v(value) === 'membersof' && doc.close.get(value + 1) === last - 1;
			const typed = detail && !symbol.type && (is_members || doc.v(start) === '#') ? result.replace(/^(\w+)\s*::/, (_, name) => `${name} : ${detail} :`) : result;
			const of = is_members && this.guard(() => this.in_membersof(doc, value, Object.assign({}, found.ctx, { doc, pos: symbol.s })));
			const known = of && this.resolve(of.type, of.ctx);
			return known && known.symbol && known.symbol.kind === 'type' ? `${typed}\n\n${this.declaration(known)}` : typed;
		}
		return detail ? `${symbol.name}: ${detail}` : symbol.name;
	}

	// Procedures whose arguments are being written, or null
	signature(file, position) {
		this.known.clear();
		const doc = this.load(file);
		const inside = this.in_text(doc, position, glsl.signature);
		if (inside !== undefined) return inside;
		if (!doc || doc.in_comment(position)) return null;
		let argument = 0;
		for (let i = doc.token_before(position); i >= 0; i--) {
			const v = doc.v(i), is_done = doc.tokens[i].e <= position;
			if (v === ';' || v === '{' || v === '}') return null;
			if (v === ',') argument++;
			else if ((v === ')' || v === ']') && is_done && doc.open.has(i)) i = doc.open.get(i);
			else if (v === '(') {
				const start = doc.chain_start(i - 1);
				const test = this.test_procedure(doc, i);
				if (!test && (start === -1 || !doc.is_name(i - 1))) { argument = 0; continue; }
				const value = test || this.evaluate(start, i, { doc, pos: position, subst: EMPTY });
				const procedures = this.procedures(value);
				const name = test ? 'run' : doc.v(i - 1);
				if (test || value && value.receiver) argument++;
				if (procedures.length === 0) {	// procedure in variable
					const variable = this.value_of({ value });
					const called = variable && this.resolve(variable.type, variable.ctx);
					if (!called || called.type.k !== 'procedure') return null;
					const params = called.type.params.map((it) => (it.name ? it.name + ': ' : '') + this.format(it.type, called.ctx));
					return { signatures: [{ label: name + this.format(called.type, called.ctx), params, doc: '' }], active: 0, argument };
				}
				const signatures = procedures.map(({ symbol }) => ({
					label: name + symbol.procedure.signature,
					params: symbol.procedure.params.map((it) => symbol.doc.text.slice(it.s, it.e).replace(/\s+/g, ' ')),
					doc: symbol.doc.comment_of(symbol),
				}));
				let active = signatures.findIndex((it) => it.params.length > argument);
				if (active === -1) active = procedures.findIndex((it) => takes(it, argument + 1));
				active = Math.max(active, 0);
				const last = doc.token_before(position);	// show(1, end = |
				for (let k = last; k > i; k--) {
					if (doc.open.has(k)) { k = doc.open.get(k); continue; }
					if (doc.v(k) === ',' && k <= last) break;
					if (doc.v(k) !== '=' || !['(', ','].includes(doc.v(k - 2))) continue;
					const find = (it) => it.symbol.procedure.params.findIndex((param) => param.name === doc.v(k - 1));
					const named = procedures.findIndex((it) => find(it) !== -1);
					if (named !== -1) return { signatures, active: named, argument: find(procedures[named]) };
				}
				const many = procedures[active].symbol.procedure.params.findIndex((it) => it.many);
				return { signatures, active, argument: many !== -1 ? Math.min(argument, many) : argument };
			}
		}
		return null;
	}
}

module.exports = { Completer };
