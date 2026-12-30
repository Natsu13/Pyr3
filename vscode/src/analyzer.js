// Finds declarations in one Pyr3 file. It never fails, because the code is usually not finished while it's being written.
'use strict';

const BASIC_TYPES = ['s8', 'u8', 's16', 'u16', 's32', 'u32', 's64', 'u64', 'int', 'long', 'float', 'f64', 'char', 'rune', 'bool', 'void', 'string', 'ptr'];
const KEYWORDS = ['if', 'else', 'for', 'while', 'switch', 'case', 'return', 'defer', 'break', 'continue', 'true', 'false', 'enum', 'struct',
	'union', 'cast', 'operator', 'typeof', 'sizeof', 'membersof', 'then'];
const RESERVED = new Set([...BASIC_TYPES, ...KEYWORDS, 'new', 'static', 'no_check', 'constructor', 'destructor']);

const TOKEN = /\/\/[^\n]*|\/\*[^]*?(?:\*\/|$)|'(?:\\[^]|[^'\\\n])*'|"(?:\\[^]|[^"\\])*(?:"|$)|0[xX][0-9a-fA-F]+l?|0[bB][01]+l?|\d+(?:\.(?!\.)\d*)?l?|[A-Za-z_]\w*|::|:=|->|\.\.\.?|==|!=|<=|>=|&&|\|\||<<=?|>>=?|\+\+|--|[-+*\/%&|^]=|[^\s]/g;

// End of the text from #text { }. While it's being written, it can end also by '}' at the start of a line, null when it isn't closed
function text_end(text, start) {
	let depth = 0;
	for (let i = start; i < text.length; i++) {
		if (text[i] === '{') depth++;
		else if (text[i] === '}' && --depth === 0) return i + 1;
	}
	const found = /\n\}/g;
	found.lastIndex = start;
	return found.test(text) ? found.lastIndex : null;
}

// Tokens have kind: id, num, str, char, sym. The block of #text is str with is_text and language, '' without name
function tokenize(text) {
	const tokens = [], comments = [];
	TOKEN.lastIndex = 0;
	for (let found; (found = TOKEN.exec(text));) {
		let v = found[0];
		const s = found.index, c = v[0];
		if (v.startsWith('//') || v.startsWith('/*')) {
			comments.push({ v, s, e: s + v.length });
			continue;
		}
		let kind = 'sym';
		if (c === '{') {
			const last = tokens.length - 1, is_text = (i) => i > 0 && tokens[i].v === 'text' && tokens[i - 1].v === '#';
			const end = is_text(last) || last > 0 && tokens[last].kind === 'id' && is_text(last - 1) ? text_end(text, s) : null;
			if (end !== null) {
				tokens.push({ kind: 'str', v: text.slice(s, end), s, e: end, is_text: true, language: is_text(last) ? '' : tokens[last].v });
				TOKEN.lastIndex = end;
				continue;
			}
		}
		if (c === '"') {
			kind = 'str';
			if (s + v.length === text.length && !/^"(?:\\[^]|[^"\\])*"$/.test(v)) { // not closed yet, the rest of the file is still a code
				const line = v.search(/\r?\n/);
				if (line !== -1) v = v.slice(0, line);
				TOKEN.lastIndex = s + v.length;
			}
		}
		else if (c === '\'' && v.length > 1) kind = 'char';
		else if (c >= '0' && c <= '9') kind = 'num';
		else if (/[A-Za-z_]/.test(c)) kind = 'id';
		tokens.push({ kind, v, s, e: s + v.length });
	}
	return { tokens, comments };
}

const CLOSING = { '(': ')', '[': ']', '{': '}' };

class Analyzer {
	constructor(text, path) {
		this.text = text;
		this.path = path;
		Object.assign(this, tokenize(text));
		this.match_brackets();
		this.transparent = new Set();	// '{' of #if, declarations from it are visible outside
		this.root = this.make_scope(null, 0, Infinity);
		this.walk(0, this.tokens.length, this.root);
	}

	// ---------------------------------------- helpers
	v(i) { const token = this.tokens[i]; return token && token.kind !== 'str' ? token.v : undefined; }
	is_name(i) { const token = this.tokens[i]; return !!token && token.kind === 'id' && !RESERVED.has(token.v); }
	start(i) { return i < this.tokens.length ? this.tokens[i].s : this.text.length; }

	match_brackets() {
		this.close = new Map();
		this.open = new Map();
		const stack = [];
		this.tokens.forEach((token, i) => {
			if (token.kind !== 'sym') return;
			if (CLOSING[token.v]) { stack.push(i); return; }
			if (token.v !== ')' && token.v !== ']' && token.v !== '}') return;
			let at = stack.length - 1;
			while (at >= 0 && CLOSING[this.tokens[stack[at]].v] !== token.v) {
				if (token.v !== '}' && this.tokens[stack[at]].v === '{') return; // ) can't close something outside of the block
				at--;
			}
			if (at < 0) return;
			this.open.set(i, stack[at]);
			while (stack.length > at) this.close.set(stack.pop(), i);
		});
		for (const i of stack) this.close.set(i, this.tokens.length);
	}

	make_scope(parent, s, e) {
		const scope = { parent, s, e, symbols: [], includes: [], children: [] };
		if (parent) parent.children.push(scope);
		return scope;
	}

	add(scope, kind, index, more) {
		const token = this.tokens[index];
		const symbol = Object.assign({ kind, name: token.v, s: token.s, visible: token.e, doc: this }, more);
		scope.symbols.push(symbol);
		return symbol;
	}

	// Index of the first token from the list which isn't inside of brackets
	find(i, end, wanted) {
		for (; i < end; i++) {
			const v = this.v(i);
			if (wanted.includes(v)) return i;
			if (this.close.has(i)) i = this.close.get(i);
			else if (v === '}') return i;
		}
		return end;
	}

	split(start, end) {
		const parts = [];
		while (start < end) {
			const comma = this.find(start, end, [',']);
			parts.push([start, comma]);
			start = comma + 1;
		}
		return parts;
	}

	// Comment above the declaration or behind it on the same line
	comment_of(symbol) {
		const clean = (v) => v.startsWith('//') ? v.slice(2).trim() : v.slice(2, -2).trim();
		const lines = [];
		let position = this.text.lastIndexOf('\n', symbol.s - 1) + 1;
		for (let i = this.comments.length - 1; i >= 0; i--) {
			const comment = this.comments[i];
			if (comment.e > position) continue;
			if (!/^[ \t]*\r?\n[ \t]*$/.test(this.text.slice(comment.e, position))) break;
			const line = this.text.lastIndexOf('\n', comment.s - 1) + 1;
			if (this.text.slice(line, comment.s).trim() !== '' || /-{5,}/.test(comment.v)) break;
			lines.unshift(clean(comment.v));
			position = line;
		}
		if (lines.length > 0) return lines.join('\n');
		let line_end = this.text.indexOf('\n', symbol.s);
		if (line_end === -1) line_end = this.text.length;
		const behind = this.comments.find((it) => it.s > symbol.s && it.s < line_end);
		return behind ? clean(behind.v) : '';
	}

	// ---------------------------------------- declarations
	walk(i, end, scope) {
		while (i < end) i = this.walk_one(i, end, scope);
	}

	// Returns index of the next token
	walk_one(i, end, scope) {
		const v = this.v(i);
		if (v === '{') return this.walk_block(i, scope);
		if (v === '#') return this.walk_directive(i, end, scope);
		if (v === '(' && this.is_anonymous(i)) return this.walk_procedure(i, scope).next;
		if (v === 'operator') {
			const at = this.find(i, end, ['::', ';', '{']);
			if (this.v(i + 1) === 'for' && this.v(at) === '::') this.add_own_for(i, at + 1);
			const is_index = this.v(at) === '::' && this.tokens.slice(i + 1, at).map((it) => it.v).join('') === '[]';
			if (this.v(at) !== '::' || this.v(at + 1) !== '(') return i + 1;
			const { next, info } = this.walk_procedure(at + 1, scope);
			if (is_index && info.params[0]) (this.own_fors = this.own_fors || []).push({ kind: '[]', type: info.params[0].type, values: info.results, s: info.scope.s });
			return next;
		}
		if (!this.is_name(i)) return i + 1;

		const before = this.v(i - 1);
		if (this.v(i + 1) === '::' && before !== '.') return this.walk_constant(i, end, scope);
		const is_param = before === 'param' && this.v(i - 2) === '#';
		// for *it: array, for << it: array
		const is_address = before === '*' && (this.v(i - 2) === 'for' || (this.v(i - 2) === '<<' && this.v(i - 3) === 'for'));
		const is_reversed = before === '<<' && this.v(i - 2) === 'for';
		if (!(i === 0 || is_param || is_address || is_reversed || before === 'for' || before === ';' || before === '{' || before === '}' || this.tokens[i - 1].is_text)) return i + 1;

		const names = [i];
		let at = i + 1;
		while (this.v(at) === ',' && this.is_name(at + 1)) { names.push(at + 1); at += 2; }

		if ((before === 'for' || is_reversed || is_address) && this.v(at) === ':') return this.walk_for(names, at + 1, end, scope, is_address, is_reversed || (is_address && this.v(i - 2) === '<<'));
		if (is_address || is_reversed) return i + 1;
		if (this.v(at) === ':=') {
			const stop = this.value_end(at + 1, end);
			const values = this.split(at + 1, stop);
			names.forEach((name, k) => {
				const value = values.length === names.length ? { range: values[k], result: 0 } : { range: values[0], result: k };
				this.add(scope, is_param ? 'param' : 'variable', name, { value, visible: this.start(stop) });
			});
			return at + 1;	// the value can have a block inside
		}
		if (this.v(at) === ':') {
			const { type, next } = this.parse_type(at + 1);
			const visible = this.start(this.find(next, end, [';']));
			for (const name of names) this.add(scope, is_param ? 'param' : 'variable', name, { type, visible });
			return Math.max(next, at + 1);
		}
		return i + 1;
	}

	walk_directive(i, end, scope) {
		const name = this.v(i + 1);
		if (name === 'if') {
			const block = this.find(i + 2, end, ['{', ';']);
			if (this.v(block) === '{') this.transparent.add(block);
		}
		else if (name === 'import' && this.tokens[i + 2] && this.tokens[i + 2].kind === 'str') {
			const { value, next } = this.parse_import(i + 2);
			scope.includes.push(value);
			return next;
		}
		else if (name === 'asm' && this.v(i + 2) === '{') return this.close.get(i + 2) + 1;	// labels aren't variables
		return i + 2;
	}

	walk_block(i, scope) {
		const close = this.close.get(i);
		if (this.transparent.has(i)) {
			if (this.v(close + 1) === 'else' && this.v(close + 2) === '{') this.transparent.add(close + 2);
			this.walk(i + 1, close, scope);
			return close + 1;
		}
		const child = this.make_scope(scope, this.tokens[i].e, this.start(close));
		child.call = this.find_block_call(i);
		this.add_case_variable(i, child);
		this.walk(i + 1, close, child);
		return close + 1;
	}

	// case .Circle radius { }  or  case .Circle *radius { }
	add_case_variable(open, scope) {
		if (!this.is_name(open - 1)) return;
		const is_address = this.v(open - 2) === '*';
		const name = open - (is_address ? 3 : 2);
		if (!this.is_name(name) || this.v(name - 1) !== '.') return;
		let start = name - 2;
		while (start > 0 && ![';', '{', '}', 'case'].includes(this.v(start))) start--;
		if (this.v(start) === 'case') this.add(scope, 'variable', open - 1, { payload: name, is_address });
	}

	// repeat(5) { }  or  repeat(5) name, other: { }
	find_block_call(i) {
		const names = [];
		let at = i - 1;
		if (this.v(at) === ':') {
			at--;
			while (this.is_name(at)) {
				names.unshift(at--);
				if (this.v(at) === ',') at--;
			}
		}
		if (this.v(at) !== ')' || !this.open.has(at)) return null;
		const open = this.open.get(at);
		return this.is_name(open - 1) ? { open, names: names.map((it) => this.tokens[it]) } : null;
	}

	// operator for * :: (array: *Array, body: #block (value: *T, index: s64))
	add_own_for(i, open) {
		const kind = this.tokens.slice(i + 2, open - 1).map((it) => it.v).join('');
		const [first, block] = this.v(open) === '(' && this.close.has(open) ? this.split(open + 1, this.close.get(open)) : [];
		if (!block || this.v(block[0] + 3) !== 'block' || !this.close.has(block[0] + 4)) return;
		const type_at = ([start]) => this.v(start + 1) === ':' ? this.parse_type(start + 2).type : undefined;
		this.own_fors = this.own_fors || [];
		this.own_fors.push({ kind, type: type_at(first), values: this.split(block[0] + 5, this.close.get(block[0] + 4)).map(type_at), s: this.start(open) });
	}

	walk_for(names, at, end, scope, is_address, is_reversed) {
		const is_list = this.v(at) === '{' && this.close.has(at);	// for it: { 1, 2 } { }
		const block = this.find(is_list ? this.close.get(at) + 1 : at, end, ['{', ';']);
		const close = this.v(block) === '{' ? this.close.get(block) : block;
		const child = this.make_scope(scope, this.tokens[names[0]].s, this.start(close));
		names.forEach((name, k) => this.add(child, 'variable', name, { loop: [at, block], loop_index: k, is_address, is_reversed }));
		this.walk(block + 1, close, child);
		return close + 1;
	}

	walk_constant(i, end, scope) {
		const value = i + 2, v = this.v(value);
		if (v === '(') {	// Action :: (s64) -> s64;
			const { type, next } = this.parse_type(value);
			if (this.v(next) === ';') {
				this.add(scope, 'type', i, { type });
				return next;
			}
		}
		if (v === '(' && this.is_procedure(value)) {
			const symbol = this.add(scope, 'procedure', i);
			const { next, info } = this.walk_procedure(value, scope);
			symbol.procedure = info;
			return next;
		}
		if (v === 'struct' || v === 'union' || v === 'enum') {
			const { type, next } = this.parse_type(value);
			this.add(scope, 'type', i, { type });
			return next;
		}
		if (v === '#' && this.v(value + 1) === 'import') {
			const { value: module, next } = this.parse_import(value + 2);
			this.add(scope, 'module', i, { module });
			return next;
		}
		if (v === '#' && this.v(value + 1) === 'runtime') {	// runtime.pyr is next to prelude.pyr
			this.add(scope, 'module', i, { module: { path: 'runtime', args: [] } });
			return value + 2;
		}
		if (v === '#' && this.v(value + 1) === 'program') {
			this.add(scope, 'program', i);
			return value + 2;
		}
		const stop = this.value_end(value, end);
		this.add(scope, 'constant', i, { value: { range: [value, stop], result: 0 }, visible: this.start(stop) });
		return stop;
	}

	// Index behind the value. #text glsl { } needs no ';' when the next thing is on other line
	value_end(i, end) {
		if (this.v(i) === '#' && this.v(i + 1) === 'text') {
			const block = [i + 2, i + 3].find((it) => this.tokens[it] && this.tokens[it].is_text);
			if (block !== undefined && this.text.slice(this.tokens[block].e, this.start(block + 1)).includes('\n') && this.v(block + 1) !== ';') return block + 1;
		}
		return this.find(i, end, [';']);
	}

	is_procedure(i) {
		if (this.v(i + 1) === ')') return true;
		if (this.is_name(i + 1)) return [':', ':=', ','].includes(this.v(i + 2));
		return false;
	}

	// apply((x: s64) -> s64 { return x * 2; }, 5)
	is_anonymous(i) {
		const before = this.tokens[i - 1];
		if (!before || !['(', ',', '=', ':=', 'return', 'then', 'else'].includes(this.v(i - 1)) || !this.is_procedure(i)) return false;
		let next = this.close.get(i) + 1;
		if (this.v(next) === '->') next = this.parse_results(next).next;
		while (this.v(next) === '#') next += 2;
		return this.v(next) === '{';
	}

	// -> s64, bool  or  -> (s64, bool)
	parse_results(i) {
		const results = [];
		let next = i;
		if (this.v(next + 1) === '(' && this.v(this.close.get(next + 1) + 1) !== '->') {
			const close = this.close.get(next + 1);
			for (const [start] of this.split(next + 2, close)) results.push(this.parse_type(start).type);
			return { results, next: close + 1 };
		}
		do {
			const parsed = this.parse_type(next + 1);
			if (parsed.type) results.push(parsed.type);
			next = parsed.next;
		} while (this.v(next) === ',');
		return { results, next };
	}

	walk_procedure(open, scope) {
		const close = this.close.get(open);
		const params = [], symbols = [];
		for (const [start, stop] of this.split(open + 1, close)) {
			if (!this.is_name(start)) continue;
			const param = { name: this.tokens[start].v, s: this.start(start), e: start < stop ? this.tokens[stop - 1].e : this.tokens[start].e };
			if (this.v(start + 1) === ':') {
				const { type, next } = this.parse_type(start + 2);
				param.type = type;
				param.has_default = this.v(next) === '=';
				if (type && this.v(next) === '...') {	// args: $T... has any count of values, $T is different for each
					param.many = true;
					param.type = { k: 'array', of: type.generic === undefined ? type : { k: 'unknown' }, size: '' };
				}
			}
			else if (this.v(start + 1) === ':=') { param.value = { range: [start + 2, stop], result: 0 }; param.has_default = true; }
			params.push(param);
			symbols.push([start, param]);
		}

		let next = close + 1;
		let results = [];
		if (this.v(next) === '->') ({ results, next } = this.parse_results(next));
		const signature_end = next;
		let is_expand = false, is_method = false;
		while (this.v(next) === '#') {
			if (this.v(next + 1) === 'expand') is_expand = true;
			if (this.v(next + 1) === 'method') is_method = true;
			next += 2;
			if (this.tokens[next] && this.tokens[next].kind === 'str') next++;
		}

		const has_body = this.v(next) === '{';
		const body_close = has_body ? this.close.get(next) : next;
		const child = this.make_scope(scope, this.tokens[open].e, this.start(body_close));
		child.results = results;
		for (const [index, param] of symbols) {
			this.add(child, 'variable', index, { type: param.type, value: param.value, is_parameter: true });
			for (const generic of generics_of(param.type)) this.add(child, 'generic', generic);
		}
		if (has_body) this.walk(next + 1, body_close, child);

		const last = this.tokens[Math.min(signature_end, this.tokens.length) - 1];
		const signature = this.text.slice(this.tokens[open].s, last.e).replace(/\s+/g, ' ');
		return { next: has_body ? body_close + 1 : next, info: { params, results, signature, scope: child, is_expand, is_method } };
	}

	parse_import(i) {
		const token = this.tokens[i];
		const value = { path: token && token.kind === 'str' ? token.v.replace(/^"|"$/g, '') : '', args: [] };
		let next = i + 1;
		if (this.v(next) === '(') {
			const close = this.close.get(next);
			for (const [start, stop] of this.split(next + 1, close)) {
				if (this.is_name(start) && this.v(start + 1) === '=')
					value.args.push({ name: this.tokens[start].v, type: this.parse_type(start + 2).type, value: { range: [start + 2, stop], result: 0 } });
			}
			next = close + 1;
		}
		return { value, next };
	}

	// ---------------------------------------- types
	parse_type(i) {
		const v = this.v(i), token = this.tokens[i];
		if (v === '*') {
			const to = this.parse_type(i + 1);
			return { type: { k: 'pointer', to: to.type }, next: to.next };
		}
		if (v === 'typeof' && this.close.has(i + 1)) return { type: { k: 'type', of: this.parse_type(i + 2).type }, next: this.close.get(i + 1) + 1 };	// type: typeof($T)
		if (v === '#') {
			const type = { k: 'block', params: [] };
			let next = i + 2;
			if (this.v(next) === '(') {
				const close = this.close.get(next);
				for (const [start] of this.split(next + 1, close))
					if (this.is_name(start) && this.v(start + 1) === ':') type.params.push({ name: this.tokens[start].v, s: this.start(start), type: this.parse_type(start + 2).type });
				next = close + 1;
			}
			return { type, next };
		}
		if (v === '(') return this.parse_procedure_type(i);
		if (v === 'struct' || v === 'union') return this.parse_struct(i);
		if (v === 'enum') return this.parse_enum(i);

		let type, next = i + 1;
		if (v === '$' && this.is_name(i + 1)) {
			type = { k: 'name', name: this.tokens[i + 1].v, s: token.s, generic: i + 1 };
			next = i + 2;
		}
		else if (this.is_name(i) || BASIC_TYPES.includes(v)) {
			type = { k: 'name', name: v, s: token.s };
			while (this.v(next) === '.' && this.is_name(next + 1)) {
				type = { k: 'dot', left: type, name: this.tokens[next + 1].v };
				next += 2;
			}
			if (this.v(next) === '(' && this.close.has(next) && !BASIC_TYPES.includes(v)) {	// Pair(s64, string)
				const close = this.close.get(next);
				type.args = this.split(next + 1, close).map(([start]) => this.parse_type(start).type);
				next = close + 1;
			}
		}
		else return { type: undefined, next: i };

		const sizes = [];
		while (this.v(next) === '[') {
			const close = this.close.get(next);
			sizes.push(this.text.slice(this.tokens[next].e, this.start(close)).trim());
			next = close + 1;
		}
		for (const size of sizes.reverse()) type = { k: 'array', of: type, size };
		return { type, next };
	}

	// (s64, text: string) -> bool, only one type behind -> can be without brackets
	parse_procedure_type(i) {
		const type = { k: 'procedure', params: [], results: [] };
		let next = this.close.get(i) + 1;
		for (const [start] of this.split(i + 1, next - 1)) {
			const has_name = this.is_name(start) && this.v(start + 1) === ':';
			type.params.push({ name: has_name ? this.tokens[start].v : '', type: this.parse_type(has_name ? start + 2 : start).type });
		}
		if (this.v(next) !== '->') return { type, next };
		if (this.v(next + 1) === '(' && this.v(this.close.get(next + 1) + 1) !== '->') {
			const parsed = this.parse_results(next);
			type.results = parsed.results;
			return { type, next: parsed.next };
		}
		const parsed = this.parse_type(next + 1);
		if (parsed.type) type.results.push(parsed.type);
		return { type, next: parsed.next };
	}

	parse_struct(i) {
		const type = { k: 'struct', is_union: this.v(i) === 'union', members: [], names: [] };
		let open = i + 1;
		if (this.v(open) === '(' && this.close.has(open)) {	// struct ($A, $B)
			const close = this.close.get(open);
			for (let at = open + 1; at < close; at++) if (this.v(at) === '$' && this.is_name(at + 1)) type.names.push(this.tokens[at + 1].v);
			open = close + 1;
		}
		while (this.v(open) === '#') open += 2;
		if (this.v(open) !== '{') return { type, next: open };
		const close = this.close.get(open);
		for (let at = open + 1; at < close;) {
			if (!this.is_name(at)) { at++; continue; }
			const names = [at++];
			while (this.v(at) === ',' && this.is_name(at + 1)) { names.push(at + 1); at += 2; }
			let member = {};
			if (this.v(at) === ':') {
				const parsed = this.parse_type(at + 1);
				member = { type: parsed.type };
				at = Math.max(parsed.next, at + 1);
			}
			else if (this.v(at) === ':=') member = { value: { range: [at + 1, this.find(at + 1, close, [';'])], result: 0 } };
			else continue;
			for (const name of names) type.members.push(Object.assign({ kind: 'member', name: this.tokens[name].v, s: this.tokens[name].s, doc: this }, member));
			at = this.find(at, close, [';']);
		}
		return { type, next: close + 1 };
	}

	parse_enum(i) {
		const type = { k: 'enum', members: [], names: [] };
		let open = i + 1;
		if (this.v(open) === '(' && this.close.has(open)) {	// enum ($T)
			const close = this.close.get(open);
			for (let at = open + 1; at < close; at++) if (this.v(at) === '$' && this.is_name(at + 1)) type.names.push(this.tokens[at + 1].v);
			open = close + 1;
		}
		if (this.v(open) !== '{') open = this.parse_type(open).next;
		if (this.v(open) !== '{') return { type, next: open };
		const close = this.close.get(open);
		let is_start = true;
		for (let at = open + 1; at < close; at++) {
			if (is_start && this.is_name(at)) {
				const member = { kind: 'enum_member', name: this.tokens[at].v, s: this.tokens[at].s, doc: this };
				type.members.push(member);
				if (this.v(at + 1) === ':') {	// Circle: float
					const parsed = this.parse_type(at + 2);
					member.type = parsed.type;
					at = Math.max(parsed.next, at + 2);
				}
			}
			is_start = this.v(at) === ';' || this.v(at) === ',';
		}
		return { type, next: close + 1 };
	}

	// ---------------------------------------- positions
	// Index of the last token which starts before the position
	token_before(position) {
		let low = 0, high = this.tokens.length;
		while (low < high) {
			const middle = (low + high) >> 1;
			if (this.tokens[middle].s < position) low = middle + 1; else high = middle;
		}
		return low - 1;
	}

	// Symbol which is declared at this place, also member of struct or enum
	declared_at(position) {
		const in_type = (type) => {
			if (!type) return null;
			for (const member of type.members || []) {
				if (member.s === position) return member;
				const inner = in_type(member.type);
				if (inner) return inner;
			}
			return in_type(type.to || type.of);
		};
		const in_scope = (scope) => {
			for (const symbol of scope.symbols) {
				const found = symbol.s === position ? symbol : in_type(symbol.type);
				if (found) return { symbol: found, scope, owner: found.kind === 'enum_member' ? symbol : null };
			}
			for (const child of scope.children) {
				const found = in_scope(child);
				if (found) return found;
			}
			return null;
		};
		return in_scope(this.root);
	}

	in_comment(position) {
		return this.comments.some((it) => it.s < position && (position < it.e || (position === it.e && !it.v.endsWith('*/'))));
	}

	// From the inner one to the root
	scopes_at(position) {
		let scope = this.root;
		for (let next = scope; next; next = scope.children.find((it) => it.s <= position && position <= it.e)) scope = next;
		const result = [];
		for (; scope; scope = scope.parent) result.push(scope);
		return result;
	}

	// Start of a.b[1].c(2) which ends with this token, or -1
	chain_start(i) {
		while (i >= 0) {
			const v = this.v(i);
			if (v === ')' || v === ']') {
				if (!this.open.has(i)) return -1;
				i = this.open.get(i);
				const before = this.v(i - 1);
				if (before === 'typeof' || before === 'membersof') return i - 1;
				if (this.is_name(i - 1) || before === ']' || (before === ')' && v === ']')) { i--; continue; }
				return v === ')' ? i : -1;
			}
			if (this.tokens[i].kind !== 'str' && !this.is_name(i)) return -1;
			if (this.v(i - 1) !== '.') return i;
			i -= this.v(i - 2) === '?' ? 3 : 2;
		}
		return -1;
	}
}

function generics_of(type) {
	if (!type) return [];
	if (type.generic !== undefined) return [type.generic];
	if (type.k === 'procedure') return [...type.params.map((it) => it.type), ...type.results].flatMap(generics_of);
	if (type.args) return type.args.flatMap(generics_of);
	return generics_of(type.to || type.of);
}

module.exports = { Analyzer, BASIC_TYPES, KEYWORDS };
