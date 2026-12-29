#include "WasmGenerator.h"
#include "TypeResolver.h"

const int WASM_PAGE = 65536;
const int STACK_START = 1024;			//the first address of the program, it's 0 in memory of WebAssembly
const int STACK_END = 8 * 1024 * 1024;	//it grows down

enum WasmType { WASM_F64 = 0x7C, WASM_F32 = 0x7D, WASM_I64 = 0x7E, WASM_I32 = 0x7F, WASM_VOID = 0x40, WASM_FUNCTION = 0x60, WASM_TABLE = 0x70 };
enum WasmCode {
	WASM_UNREACHABLE = 0x00, WASM_BLOCK = 0x02, WASM_LOOP = 0x03, WASM_IF = 0x04, WASM_ELSE = 0x05, WASM_END = 0x0B, WASM_BR = 0x0C, WASM_BR_IF = 0x0D, WASM_RETURN = 0x0F,
	WASM_CALL = 0x10, WASM_CALL_INDIRECT = 0x11, WASM_GET = 0x20, WASM_SET = 0x21, WASM_TEE = 0x22, WASM_GET_GLOBAL = 0x23, WASM_SET_GLOBAL = 0x24,
	WASM_LOAD = 0x29, WASM_LOAD8 = 0x31, WASM_LOAD16 = 0x33, WASM_LOAD32 = 0x35, WASM_STORE = 0x37, WASM_STORE8 = 0x3C, WASM_STORE16 = 0x3D, WASM_STORE32 = 0x3E,
	WASM_CONST_I32 = 0x41, WASM_CONST_I64 = 0x42, WASM_CONST_F64 = 0x44, WASM_SUB_I32 = 0x6B, WASM_OR_I32 = 0x72, WASM_NOT = 0x45, WASM_EQZ = 0x50, WASM_EQ = 0x51, WASM_NE = 0x52, WASM_LT = 0x53, WASM_LE = 0x57, WASM_GE_U = 0x5A,
	WASM_LT_F64 = 0x63, WASM_GE_F64 = 0x66, WASM_ADD = 0x7C, WASM_SUB = 0x7D, WASM_MUL = 0x7E, WASM_DIV = 0x7F, WASM_MOD = 0x81, WASM_AND = 0x83, WASM_OR = 0x84, WASM_XOR = 0x85, WASM_SHL = 0x86, WASM_SHR = 0x87,
	WASM_ABS_F64 = 0x99, WASM_SUB_F64 = 0xA1, WASM_WRAP = 0xA7, WASM_WIDEN_S = 0xAC, WASM_WIDEN = 0xAD, WASM_TRUNC = 0xB0, WASM_FLOAT_FROM_S64 = 0xB4, WASM_FLOAT_FROM_U64 = 0xB5, WASM_F32_FROM_F64 = 0xB6,
	WASM_DOUBLE_FROM_S64 = 0xB9, WASM_DOUBLE_FROM_U64 = 0xBA, WASM_F64_FROM_F32 = 0xBB, WASM_BITS_OF_F32 = 0xBC, WASM_BITS_OF_F64 = 0xBD, WASM_F32_OF_BITS = 0xBE, WASM_F64_OF_BITS = 0xBF,
	WASM_EXTEND8 = 0xC2, WASM_EXTEND16 = 0xC3, WASM_EXTEND32 = 0xC4, WASM_MEMORY = 0xFC
};

//Instructions for #foreign "wasm name", all parameters and the result have the same kind
struct WasmInstruction {
	const char* name;
	ValueKind kind;
	int parameters;
	int code;
};
static const WasmInstruction instructions[] = {
	{ "memory.size", KIND_S32, 0, 0x3F }, { "memory.grow", KIND_S32, 1, 0x40 },
	{ "f32.abs", KIND_F32, 1, 0x8B }, { "f32.ceil", KIND_F32, 1, 0x8D }, { "f32.floor", KIND_F32, 1, 0x8E }, { "f32.trunc", KIND_F32, 1, 0x8F }, { "f32.nearest", KIND_F32, 1, 0x90 }, { "f32.sqrt", KIND_F32, 1, 0x91 },
	{ "f64.abs", KIND_F64, 1, 0x99 }, { "f64.ceil", KIND_F64, 1, 0x9B }, { "f64.floor", KIND_F64, 1, 0x9C }, { "f64.trunc", KIND_F64, 1, 0x9D }, { "f64.nearest", KIND_F64, 1, 0x9E }, { "f64.sqrt", KIND_F64, 1, 0x9F },
};

static const WasmInstruction* find_instruction(const ForeignProcedure& foreign) {
	string name = foreign.library.substr(5);
	for (auto& it : instructions) {
		if (name != it.name || !foreign.has_result || foreign.result != it.kind || (int)foreign.parameters.size() != it.parameters) continue;
		if (all_of(foreign.parameters.begin(), foreign.parameters.end(), [&](ValueKind kind) { return kind == it.kind; })) return &it;
	}
	return NULL;
}

static int type_of_kind(ValueKind kind) { return kind == KIND_F32 ? WASM_F32 : kind == KIND_F64 ? WASM_F64 : kind_size(kind) == 8 ? WASM_I64 : WASM_I32; }

// ---------------------------------------------------------------- file

void WasmGenerator::add_unsigned(string& to, unsigned long long value) {
	for (; value >= 128; value >>= 7) to += (char)(value | 128);
	to += (char)value;
}

void WasmGenerator::add_signed(string& to, long long value) {
	for (; value < -64 || value > 63; value >>= 7) to += (char)(value | 128);
	to += (char)(value & 127);
}

void WasmGenerator::add_section(string& to, int id, const string& content) {
	to += (char)id;
	add_unsigned(to, content.size());
	to += content;
}

int WasmGenerator::type_index(const string& type) {
	auto found = types.find(type);
	if (found != types.end()) return found->second;
	type_codes.push_back(type);
	return types[type] = (int)type_codes.size() - 1;
}

int WasmGenerator::type_index(int parameters, int results) {
	string type(1, (char)WASM_FUNCTION);
	add_unsigned(type, parameters);
	type.append(parameters, (char)WASM_I64);
	add_unsigned(type, results);
	type.append(results, (char)WASM_I64);
	return type_index(type);
}

//Globals are before data, so all addresses are known at once
int WasmGenerator::address_of(Symbol symbol) { return STACK_END + (int)symbol.offset + (symbol.section == SECTION_DATA ? (int)image.zero_size : 0); }

bool WasmGenerator::check(Interpret* interpret) {
	prepare();
	int errors = interpret->get_error_count();
	for (int i = 0; i < (int)program.procedures.size(); i++) {
		if (!used[i]) continue;
		for (int q = program.procedures[i].address; q < ends[i]; q++) {
			auto& it = program.code[q];
			if (it.instruction == OP_ASM) interpret->report_error(it.token, "#asm can't be used in WebAssembly");
			if (it.instruction == OP_CALLBACK && it.b != CALLBACK_VALUE) interpret->report_error(it.token, "Procedure for the system can't be used in WebAssembly");
			if (it.instruction != OP_CALL_FOREIGN) continue;
			auto& foreign = program.foreigns[(size_t)it.imm._s64];
			if (is_wasm_instruction(foreign)) {
				if (find_instruction(foreign) == NULL) interpret->report_error(it.token, "WebAssembly has no instruction '%s' with these parameters", foreign.library.c_str() + 5);
			}
			else if (foreign.library != "web") interpret->report_error(it.token, "Library '%s' can't be used in WebAssembly", foreign.library.c_str());
		}
	}
	return interpret->get_error_count() == errors;
}

string WasmGenerator::generate() {
	prepare();
	string import_codes, function_codes, codes;
	add_unsigned(import_codes, image.imports.size());
	for (auto& it : image.imports) {
		string type(1, (char)WASM_FUNCTION);
		add_unsigned(type, it.parameters.size());
		for (auto kind : it.parameters) type += (char)type_of_kind(kind);
		type += (char)it.has_result;
		if (it.has_result) type += (char)type_of_kind(it.result);
		import_codes += string("\3web", 4);
		add_unsigned(import_codes, it.name.size());
		import_codes += it.name;
		import_codes += (char)0;
		add_unsigned(import_codes, type_index(type));
	}

	import_count = (int)image.imports.size();
	int count = 0;
	for (int i = 0; i < (int)program.procedures.size(); i++) {
		functions.push_back(import_count + count);
		if (!used[i]) continue;
		count++;
		//procedure which never returns has no return
		if (results[i] == 0 && program.procedures[i].procedure != NULL) results[i] = (int)program.types->return_types(program.procedures[i].procedure).size();
	}

	int function_count = count + 4;
	add_unsigned(function_codes, function_count);
	add_unsigned(codes, function_count);
	for (int i = 0; i < (int)program.procedures.size(); i++) {
		if (!used[i]) continue;
		add_unsigned(function_codes, type_index(program.procedures[i].parameter_count, results[i]));
		auto& info = program.procedures[i];
		bool is_ours = info.procedure == NULL ? i == program.init_procedure : !is_library(info.procedure->token);
		procedure_index = i;
		lines.push_back({ codes.size(), add_string(is_ours && info.procedure != NULL && program.is_debug ? info.name : ""), LINE_START | (is_ours ? 0 : LINE_LIBRARY) });
		image.places.push_back({ codes.size(), program.code[info.address].token, i, false });
		size_t first_line = lines.size(), first_place = image.places.size(), first_value = native_values.size();
		string header = generate_procedure(i);
		add_unsigned(codes, header.size() + out.size());
		codes += header;
		for (size_t q = first_line; q < lines.size(); q++) lines[q].position += codes.size();
		for (size_t q = first_place; q < image.places.size(); q++) image.places[q].position += codes.size();
		for (size_t q = first_value; q < native_values.size(); q++) native_values[q].first += codes.size();
		codes += out;
	}
	add_unsigned(function_codes, type_index(1, 1));
	add_unsigned(function_codes, type_index(1, 1));
	add_outside_line(codes, LINE_START | LINE_LIBRARY);
	generate_float_helper(codes, true);
	generate_float_helper(codes, false);
	add_unsigned(function_codes, type_index(0, 0));
	add_outside_line(codes, LINE_OUTSIDE);
	string entry(1, (char)0);
	for (int it : program.startup) {
		entry += (char)WASM_CALL;
		add_unsigned(entry, functions[it]);
	}
	entry += (char)WASM_END;
	add_unsigned(codes, entry.size());
	codes += entry;

	//Called with 1 for stack overflow and 0 for other errors reported by WebAssembly. Memory on the stack can be full too and it's needed again
	add_unsigned(function_codes, type_index(string{ (char)WASM_FUNCTION, 1, (char)WASM_I32, 0 }));
	out.clear();
	byte(0);
	byte(WASM_GET_GLOBAL); byte(0); push_constant(STACK_START); byte(WASM_LT);
	byte(WASM_GET); byte(0); byte(WASM_OR_I32); byte(WASM_WIDEN);
	push_constant(STACK_END); byte(WASM_SET_GLOBAL); byte(0);
	byte(WASM_CALL); unsigned_number(functions[program.trap_procedure]);
	byte(WASM_END);
	add_unsigned(codes, out.size());
	codes += out;

	size_t lines_start = image.data.size();
	for (auto& it : lines) {
		uint32_t values[] = { (uint32_t)it.position, (uint32_t)it.frame };
		image.data.append((const char*)values, 8);
		image.relocations.push_back({ SECTION_DATA, image.data.size(), it.place, true, 0 });
		image.data.append(8, 0);
	}

	size_t data_start = STACK_END + image.zero_size;
	for (auto& it : image.relocations) { //all of them are in data
		long long address = address_of(it.target);
		memcpy(&image.data[it.offset], &address, 8);
	}

	string file("\0asm\1\0\0\0", 8);
	string content;
	add_unsigned(content, type_codes.size());
	for (auto& it : type_codes) content += it;
	add_section(file, 1, content);
	add_section(file, 2, import_codes);
	add_section(file, 3, function_codes);

	content = string("\1", 1) + (char)WASM_TABLE + (char)0;	//the first one is empty for procedure without value
	add_unsigned(content, table_functions.size() + 1);
	add_section(file, 4, content);

	content = string("\1\0", 2);
	add_unsigned(content, (data_start - STACK_START + image.data.size() + WASM_PAGE - 1) / WASM_PAGE);
	add_section(file, 5, content);

	content = string("\1", 1) + (char)WASM_I64 + (char)1 + (char)WASM_CONST_I64;	//address of the stack
	add_signed(content, STACK_END);
	content += (char)WASM_END;
	add_section(file, 6, content);

	content.clear();
	add_unsigned(content, 4 + program.exports.size());
	content += string("\6memory\2\0\5table\1\0\5start\0", 24);	//by table can JavaScript call value of any procedure
	add_unsigned(content, import_count + function_count - 2);
	content += string("\4trap\0", 6);
	add_unsigned(content, import_count + function_count - 1);
	for (auto& it : program.exports) {
		string name = (it.procedure != NULL ? "$" : "") + it.name;
		add_unsigned(content, name.size());
		content += name + (char)0;
		add_unsigned(content, functions[it.index]);
	}
	add_section(file, 7, content);

	if (!table_functions.empty()) {
		content = string("\1\0", 2) + (char)WASM_CONST_I32 + (char)1 + (char)WASM_END;
		add_unsigned(content, table_functions.size());
		for (int it : table_functions) add_unsigned(content, it);
		add_section(file, 9, content);
	}
	file += (char)10;
	add_unsigned(file, codes.size());
	for (auto& it : native_values) {
		long long value = it.second == NATIVE_CODE ? file.size() : it.second == NATIVE_CODE_SIZE ? codes.size() : it.second == NATIVE_LINES ? address_of({ SECTION_DATA, lines_start }) : lines.size();
		for (int i = 0; i < 5; i++) codes[it.first + i] = (char)(value >> i * 7 & 127 | (i < 4 ? 128 : 0));
	}
	file += codes;
	image.code = move(codes);

	content = string("\1\0", 2) + (char)WASM_CONST_I32;
	add_signed(content, (long long)data_start - STACK_START);
	content += (char)WASM_END;
	add_unsigned(content, image.data.size());
	content += image.data;
	add_section(file, 11, content);
	return file;
}

//Number out of range is the smallest one, the same as on x64. Unsigned numbers from 2^63 are converted without it
void WasmGenerator::generate_float_helper(string& code, bool is_signed) {
	out.clear();
	byte(0);
	auto push_value = [&]() { byte(WASM_GET); byte(0); byte(WASM_F64_OF_BITS); };
	auto push_limit = [&]() { byte(WASM_CONST_F64); double limit = 9223372036854775808.0; out.append((const char*)&limit, 8); };
	if (is_signed) {
		push_value(); byte(WASM_ABS_F64); push_limit(); byte(WASM_LT_F64);
		byte(WASM_IF); byte(WASM_I64);
		push_value(); byte(WASM_TRUNC);
		byte(WASM_ELSE);
		push_constant(LLONG_MIN);
		byte(WASM_END);
	}
	else {
		int to_signed = import_count + (int)count_if(used.begin(), used.end(), [](bool it) { return it; });
		push_value(); push_limit(); byte(WASM_GE_F64);
		byte(WASM_IF); byte(WASM_I64);
		push_value(); push_limit(); byte(WASM_SUB_F64); byte(WASM_BITS_OF_F64);
		byte(WASM_CALL); unsigned_number(to_signed);
		push_constant(LLONG_MIN); byte(WASM_XOR);
		byte(WASM_ELSE);
		byte(WASM_GET); byte(0);
		byte(WASM_CALL); unsigned_number(to_signed);
		byte(WASM_END);
	}
	byte(WASM_END);
	add_unsigned(code, out.size());
	code += out;
}

// ---------------------------------------------------------------- procedures

//Position is from the start of the code in the file, the browser says it for every call
void WasmGenerator::add_line(Token* token) {
	image.places.push_back({ out.size(), token, procedure_index, false });
	if (!program.is_debug) return;
	if ((lines.back().frame & LINE_OUTSIDE) != LINE_START && place_of(token).offset == lines.back().place.offset) return;
	lines.push_back({ out.size(), place_of(token), is_library(token) ? LINE_LIBRARY : 0 });
}

void WasmGenerator::add_outside_line(const string& codes, int kind) {
	lines.push_back({ codes.size(), add_string(""), kind });
	image.places.push_back({ codes.size(), NULL, -1, false });
}

//Returns what is before the code in out
string WasmGenerator::generate_procedure(int index) {
	auto& procedure = program.procedures[index];
	NativeCode prepared(program, index, ends[index], results);
	native = &prepared;
	is_runtime = procedure.is_runtime;
	result_count = results[index];
	memory_size = (procedure.memory_size + 15) / 16 * 16;
	out.clear();
	choose_homes();
	last_token = prepared.code[0].token;
	add_line(last_token);

	if (memory_size > 0) {
		byte(WASM_GET_GLOBAL); byte(0);
		push_constant(memory_size); byte(WASM_SUB);
		byte(WASM_TEE); unsigned_number(base);
		byte(WASM_SET_GLOBAL); byte(0);
	}
	find_blocks();
	frames.clear();
	generate_tree(0);
	byte(WASM_UNREACHABLE); //every way already ended
	byte(WASM_END);

	string header;
	int count = base + (memory_size > 0) - procedure.parameter_count;
	if (count > 0) {
		header += (char)1;
		add_unsigned(header, count);
		header += (char)WASM_I64;
	}
	else header += (char)0;
	return header;
}

//Two registers can share one variable when they don't have value at the same time
void WasmGenerator::choose_homes() {
	auto& ranges = native->ranges;
	int count = native->parameter_count;
	vector<int> ends_of;	//the last instruction which needs the variable
	for (int i = 0; i < count; i++) ends_of.push_back(ranges[i].last);
	homes.assign(ranges.size(), 0);

	vector<int> sorted;
	for (int i = 0; i < (int)ranges.size(); i++) {
		if (i < count) homes[i] = i;
		else if (ranges[i].is_used()) sorted.push_back(i);
	}
	stable_sort(sorted.begin(), sorted.end(), [&](int a, int b) { return ranges[a].first < ranges[b].first; });
	for (int reg : sorted) {
		int home = 0;
		while (home < (int)ends_of.size() && ends_of[home] >= ranges[reg].first) home++;
		if (home == (int)ends_of.size()) ends_of.push_back(0);
		ends_of[home] = ranges[reg].last;
		homes[reg] = home;
	}
	base = (int)ends_of.size();
}

// ---------------------------------------------------------------- jumps

int WasmGenerator::first_block(int position) {
	int i = 0;
	while (code_blocks[i].start != position) i++;
	return i;
}

void WasmGenerator::find_blocks() {
	auto& code = native->code;
	int count = (int)code.size();
	auto ends_block = [](const NativeInstruction& it) {
		return !it.removed && it.typed < 0 && (it.instruction == OP_JUMP || it.instruction == OP_JUMP_IF || it.instruction == OP_JUMP_IF_NOT || it.instruction == OP_RETURN || it.instruction == OP_NO_RETURN);
	};
	code_blocks.clear();
	for (int i = 0; i <= count; i++) {
		if (i > 0 && !native->is_target[i] && !(i < count && ends_block(code[i - 1]))) continue;
		if (i > 0) code_blocks.back().end = i;
		code_blocks.push_back({ i, count });
	}

	for (int i = 0; i < (int)code_blocks.size(); i++) {
		auto& block = code_blocks[i];
		bool continues = i + 1 < (int)code_blocks.size();
		if (block.end > block.start && ends_block(code[block.end - 1])) {
			auto& last = code[block.end - 1];
			continues &= last.instruction == OP_JUMP_IF || last.instruction == OP_JUMP_IF_NOT;
			if (last.instruction == OP_JUMP || continues) block.target = first_block((int)last.imm._s64);
			if (continues) block.jump = &last;
		}
		if (continues) block.next = i + 1;
	}

	//Every block is behind the ones from which it goes there, only loops go back
	vector<int> order;
	vector<pair<int, int>> waiting = { { 0, 0 } };
	vector<bool> known(code_blocks.size(), false);
	known[0] = true;
	while (!waiting.empty()) {
		int index = waiting.back().first;
		int step = waiting.back().second++;
		if (step == 2) {
			order.push_back(index);
			waiting.pop_back();
			continue;
		}
		int to = step == 0 ? code_blocks[index].target : code_blocks[index].next;
		if (to < 0 || known[to]) continue;
		known[to] = true;
		waiting.push_back({ to, 0 });
	}
	reverse(order.begin(), order.end());
	for (int i = 0; i < (int)order.size(); i++) code_blocks[order[i]].order = i;

	vector<vector<int>> before(code_blocks.size());
	for (int index : order) {
		for (int to : { code_blocks[index].target, code_blocks[index].next }) {
			if (to < 0) continue;
			before[to].push_back(index);
			if (code_blocks[to].order <= code_blocks[index].order) code_blocks[to].is_loop = true;
			else code_blocks[to].entries++;
		}
	}

	auto common = [&](int a, int b) {
		while (a != b) {
			while (code_blocks[a].order > code_blocks[b].order) a = code_blocks[a].dominator;
			while (code_blocks[b].order > code_blocks[a].order) b = code_blocks[b].dominator;
		}
		return a;
	};
	code_blocks[0].dominator = 0;
	for (bool changed = true; changed;) {
		changed = false;
		for (int index : order) {
			if (index == 0) continue;
			int dominator = -1;
			for (int it : before[index]) if (code_blocks[it].dominator >= 0) dominator = dominator < 0 ? it : common(dominator, it);
			if (code_blocks[index].dominator == dominator) continue;
			code_blocks[index].dominator = dominator;
			changed = true;
		}
	}
	for (int index : order) {
		if (code_blocks[index].entries > 1) code_blocks[code_blocks[index].dominator].joins.push_back(index);
		if (!code_blocks[index].is_loop) continue;
		for (int it : before[index]) {
			if (code_blocks[it].order < code_blocks[index].order || common(it, index) == index) continue;
			printf("Jump to the middle of a loop can't be in WebAssembly\n"); //nothing in the language can make it
			exit(2);
		}
	}
}

int WasmGenerator::depth_of(int block) {
	int i = (int)frames.size() - 1;
	while (frames[i] != block) i--;
	return (int)frames.size() - 1 - i;
}

//Blocks where more ways go are behind the end of block, so jump out of it goes there. Others are placed directly to their only jump
void WasmGenerator::generate_tree(int index) {
	auto& block = code_blocks[index];
	if (block.is_loop) {
		byte(WASM_LOOP); byte(WASM_VOID);
		frames.push_back(index);
	}
	for (int i = (int)block.joins.size() - 1; i >= 0; i--) {
		byte(WASM_BLOCK); byte(WASM_VOID);
		frames.push_back(block.joins[i]);
	}
	generate_code(index);
	for (int it : block.joins) {
		byte(WASM_END);
		frames.pop_back();
		generate_tree(it);
	}
	if (block.is_loop) {
		byte(WASM_END);
		frames.pop_back();
	}
}

void WasmGenerator::go_to(int from, int to, bool is_last) {
	if (!is_jump(from, to)) return generate_tree(to);
	if (is_last && frames.back() == to && code_blocks[to].order > code_blocks[from].order) return; //the block just ends here
	byte(is_last ? WASM_BR : WASM_BR_IF);
	unsigned_number(depth_of(to));
}

void WasmGenerator::generate_code(int index) {
	auto& block = code_blocks[index];
	for (int i = block.start; i < block.end; i++) {
		auto& it = native->code[i];
		if (it.removed) continue;
		if (it.token != last_token) {
			last_token = it.token;
			add_line(last_token);
		}
		generate_instruction(it);
	}
	if (block.jump == NULL) {
		if (block.target >= 0) go_to(index, block.target, true);
		else if (block.next >= 0) go_to(index, block.next, true);
		return;
	}

	if (!block.jump->fused) {
		push(block.jump->a);
		push_constant(0); byte(WASM_NE);
	}
	bool is_opposite = block.jump->instruction == OP_JUMP_IF_NOT;
	if (is_jump(index, block.target)) {
		if (is_opposite) byte(WASM_NOT);
		go_to(index, block.target, false);
		go_to(index, block.next, true);
		return;
	}
	if (is_jump(index, block.next)) {
		if (!is_opposite) byte(WASM_NOT);
		go_to(index, block.next, false);
		go_to(index, block.target, true);
		return;
	}
	byte(WASM_IF); byte(WASM_VOID);
	frames.push_back(-1);
	generate_tree(is_opposite ? block.next : block.target);
	byte(WASM_END);
	frames.pop_back();
	generate_tree(is_opposite ? block.target : block.next);
}

// ---------------------------------------------------------------- instructions

void WasmGenerator::push_last(const NativeInstruction& it) {
	if (it.constant) push_constant(it.value);
	else push(it.b);
}

void WasmGenerator::push_wrapped(int reg) {
	push(reg); byte(WASM_WRAP);
	byte(WASM_CONST_I32); add_signed(out, STACK_START); byte(WASM_SUB_I32);
}

int WasmGenerator::push_address(int reg, long long offset) {
	if (offset >= 0 && offset <= INT_MAX) {
		push_wrapped(reg);
		return (int)offset;
	}
	push(reg);
	push_constant(offset - STACK_START); byte(WASM_ADD);
	byte(WASM_WRAP);
	return 0;
}

void WasmGenerator::memory_access(int opcode, int offset) {
	byte(opcode);
	byte(0); //members of struct don't have to be aligned
	unsigned_number(offset);
}

void WasmGenerator::push_float(int reg, bool is_double) {
	push(reg);
	if (!is_double) byte(WASM_WRAP);
	byte(is_double ? WASM_F64_OF_BITS : WASM_F32_OF_BITS);
}

void WasmGenerator::pop_float(int reg, bool is_double) {
	byte(is_double ? WASM_BITS_OF_F64 : WASM_BITS_OF_F32);
	if (!is_double) byte(WASM_WIDEN);
	pop(reg);
}

void WasmGenerator::extend(ValueKind kind) {
	switch (kind) {
	case KIND_S8:	byte(WASM_EXTEND8); break;
	case KIND_S16:	byte(WASM_EXTEND16); break;
	case KIND_S32:	byte(WASM_EXTEND32); break;
	case KIND_U8:	push_constant(0xFF); byte(WASM_AND); break;
	case KIND_U16:	push_constant(0xFFFF); byte(WASM_AND); break;
	case KIND_U32:	push_constant(0xFFFFFFFF); byte(WASM_AND); break;
	}
}

void WasmGenerator::generate_instruction(const NativeInstruction& it) {
	if (it.typed >= 0) return generate_typed(it);
	long long imm = it.imm._s64;
	switch (it.instruction) {
	case OP_CONST:
		if (it.b == CONSTANT_STRING) {
			auto value = (const StringValue*)to_address(it.imm);
			imm = address_of(add_string(string(value->data, (size_t)value->count)));
		}
		else if (it.b == CONSTANT_DATA) {
			auto block = program.find_block(to_address(it.imm));
			Symbol symbol = add_block(block);
			symbol.offset += to_address(it.imm) - block->bytes.data();
			imm = address_of(symbol);
		}
		push_constant(imm);
		break;
	case OP_MOVE:			push(it.a); break;
	case OP_NOT:			push(it.a); byte(WASM_EQZ); byte(WASM_WIDEN); break;
	case OP_U64_TO_F32:		push(it.a); byte(WASM_FLOAT_FROM_U64); return pop_float(it.r, false);
	case OP_U64_TO_F64:		push(it.a); byte(WASM_DOUBLE_FROM_U64); return pop_float(it.r, true);
	case OP_LOCAL_ADDRESS:
		if (memory_size > 0) { byte(WASM_GET); unsigned_number(base); }
		else { byte(WASM_GET_GLOBAL); byte(0); } //it has only address, nothing is there
		if (imm != 0) { push_constant(imm); byte(WASM_ADD); }
		break;
	case OP_GLOBAL_ADDRESS:	push_constant(address_of({ globals.section, globals.offset + (size_t)imm })); break;
	case OP_OFFSET:
		push(it.a);
		if (it.constant) push_constant(it.value * imm);
		else {
			push(it.b);
			if (imm != 1) { push_constant(imm); byte(WASM_MUL); }
		}
		byte(WASM_ADD);
		break;
	case OP_ZERO:			return generate_zero(it.r, imm);
	case OP_COPY:			return generate_copy(it.r, it.a, imm);
	case OP_JUMP:
	case OP_JUMP_IF:
	case OP_JUMP_IF_NOT:	return; //in generate_code
	case OP_CALL:
	case OP_CALL_VALUE:		return generate_call(it);
	case OP_CALL_FOREIGN:	return generate_foreign_call(it);
	case OP_RETURN:			return generate_return(it);
	case OP_NO_RETURN:		return generate_fail(it, "Procedure '" + program.procedures[(size_t)imm].name + "' ended without return");
	case OP_CHECK_INDEX: //negative index is as big number
		push(it.a); push_last(it); byte(WASM_GE_U);
		byte(WASM_IF); byte(WASM_VOID);
		push_constant(address_of(place_of(it.token)));
		push(it.a); push_last(it);
		push_constant(it.b >= 0 && imm == 0);
		byte(WASM_CALL); unsigned_number(functions[program.fail_index_procedure]);
		byte(WASM_UNREACHABLE);
		byte(WASM_END);
		return;
	case OP_CALLBACK: {
		auto found = table.find((int)imm);
		if (found == table.end()) {
			table_functions.push_back(functions[(size_t)imm]);
			found = table.insert({ (int)imm, (int)table_functions.size() }).first;
		}
		push_constant(found->second);
		break;
	}
	case OP_NATIVE:
		if (imm == NATIVE_CODE || imm == NATIVE_CODE_SIZE || imm == NATIVE_LINES || imm == NATIVE_LINE_COUNT) {
			byte(WASM_CONST_I64);
			native_values.push_back({ out.size(), (int)imm });
			out.append(5, 0);
			break;
		}
		push_constant(imm == NATIVE_PLACE ? address_of(current_place) : imm == NATIVE_GLOBALS ? STACK_END : imm == NATIVE_GLOBALS_SIZE ? (long long)image.zero_size : imm == NATIVE_STACK ? STACK_END : 0);
		break;
	default:
		printf("Instruction %s can't be in WebAssembly\n", InstructionNames[it.instruction]);
		exit(2);
	}
	pop(it.r);
}

void WasmGenerator::generate_typed(const NativeInstruction& it) {
	bool is_float = is_float_kind(it.kind);
	bool is_double = it.kind == KIND_F64;
	bool is_signed = is_signed_kind(it.kind);
	int size = kind_size(it.kind);
	switch (it.typed) {
	case TYPED_LOAD: {
		int offset = push_address(it.a, it.imm._s64);
		if (size == 8) memory_access(WASM_LOAD, offset);
		else memory_access((size == 1 ? WASM_LOAD8 : size == 2 ? WASM_LOAD16 : WASM_LOAD32) - (is_signed && !is_float ? 1 : 0), offset);
		break;
	}
	case TYPED_STORE: {
		int offset = push_address(it.r, it.imm._s64);
		if (it.constant) push_constant(it.value);
		else push(it.a);
		return memory_access(size == 1 ? WASM_STORE8 : size == 2 ? WASM_STORE16 : size == 4 ? WASM_STORE32 : WASM_STORE, offset);
	}
	case TYPED_FROM_INT:
		push(it.a);
		if (is_float) {
			byte(is_double ? WASM_DOUBLE_FROM_S64 : WASM_FLOAT_FROM_S64);
			return pop_float(it.r, is_double);
		}
		extend(it.kind);
		break;
	case TYPED_FROM_F32:
	case TYPED_FROM_F64: {
		bool from_double = it.typed == TYPED_FROM_F64;
		if (is_float && from_double == is_double) { push(it.a); break; }
		push_float(it.a, from_double);
		if (is_float) {
			byte(is_double ? WASM_F64_FROM_F32 : WASM_F32_FROM_F64);
			return pop_float(it.r, is_double);
		}
		if (!from_double) byte(WASM_F64_FROM_F32);
		byte(WASM_BITS_OF_F64);
		int helper = import_count + (int)count_if(used.begin(), used.end(), [](bool it) { return it; });
		byte(WASM_CALL); unsigned_number(helper + (it.kind == KIND_U64 ? 1 : 0));
		extend(it.kind);
		break;
	}
	case TYPED_EQ:
	case TYPED_NE:
	case TYPED_LT:
	case TYPED_LE:
		if (is_float) {
			push_float(it.a, is_double);
			push_float(it.b, is_double);
			byte((is_double ? 0x61 : 0x5B) + (it.typed == TYPED_EQ ? 0 : it.typed == TYPED_NE ? 1 : it.typed == TYPED_LT ? 2 : 4));
		}
		else {
			push(it.a);
			push_last(it);
			byte(it.typed == TYPED_EQ ? WASM_EQ : it.typed == TYPED_NE ? WASM_NE : (it.typed == TYPED_LT ? WASM_LT : WASM_LE) + (is_signed ? 0 : 1));
		}
		if (it.fused) return;
		byte(WASM_WIDEN);
		break;
	case TYPED_DIV:
	case TYPED_MOD:
		if (!is_float) return generate_division(it);
	default:
		if (is_float) {
			push_float(it.a, is_double);
			push_float(it.b, is_double);
			byte((is_double ? 0xA0 : 0x92) + (it.typed - TYPED_ADD));
			return pop_float(it.r, is_double);
		}
		push(it.a);
		push_last(it);
		switch (it.typed) {
		case TYPED_ADD:			byte(WASM_ADD); break;
		case TYPED_SUB:			byte(WASM_SUB); break;
		case TYPED_MUL:			byte(WASM_MUL); break;
		case TYPED_BIT_AND:		byte(WASM_AND); break;
		case TYPED_BIT_OR:		byte(WASM_OR); break;
		case TYPED_BIT_XOR:		byte(WASM_XOR); break;
		case TYPED_SHIFT_LEFT:	byte(WASM_SHL); break;
		case TYPED_SHIFT_RIGHT:	byte(WASM_SHR + (is_signed ? 0 : 1)); break;
		}
		if (it.typed <= TYPED_MUL || it.typed == TYPED_SHIFT_LEFT) extend(it.kind);
	}
	pop(it.r);
}

//The smallest number / -1 is error in WebAssembly, here it's the same number
void WasmGenerator::generate_division(const NativeInstruction& it) {
	bool is_division = it.typed == TYPED_DIV;
	bool is_signed = is_signed_kind(it.kind);
	if (!it.constant) {
		push(it.b); byte(WASM_EQZ);
		byte(WASM_IF); byte(WASM_VOID);
		generate_fail(it, "Division by zero");
		byte(WASM_END);
	}
	bool can_be_opposite = is_signed && (!it.constant || it.value == -1);
	if (can_be_opposite) {
		push_last(it); push_constant(-1); byte(WASM_EQ);
		byte(WASM_IF); byte(WASM_I64);
		push_constant(0);
		if (is_division) { push(it.a); byte(WASM_SUB); }
		byte(WASM_ELSE);
	}
	push(it.a);
	push_last(it);
	byte((is_division ? WASM_DIV : WASM_MOD) + (is_signed ? 0 : 1));
	if (can_be_opposite) byte(WASM_END);
	extend(it.kind);
	pop(it.r);
}

void WasmGenerator::generate_fail(const NativeInstruction& it, const string& message) {
	push_constant(address_of(place_of(it.token)));
	push_constant(address_of(add_string(message)));
	byte(WASM_CALL); unsigned_number(functions[program.fail_procedure]);
	byte(WASM_UNREACHABLE);
}

void WasmGenerator::generate_return(const NativeInstruction& it) {
	if (memory_size > 0) {
		byte(WASM_GET); unsigned_number(base);
		push_constant(memory_size); byte(WASM_ADD);
		byte(WASM_SET_GLOBAL); byte(0);
	}
	for (int i = 0; i < result_count; i++) {
		if (i < it.b) push(it.arguments[i]);
		else push_constant(0);
	}
	byte(WASM_RETURN);
}

void WasmGenerator::generate_call(const NativeInstruction& it) {
	bool is_value = it.instruction == OP_CALL_VALUE;
	int count = is_value ? it.b - 1 : it.b;
	if (!is_runtime && !is_value && program.procedures[(size_t)it.imm._s64].is_runtime) { //error can be there, but the place is here
		byte(WASM_CONST_I32); add_signed(out, address_of(current_place) - STACK_START);
		push_constant(address_of(place_of(it.token)));
		memory_access(WASM_STORE, 0);
	}
	if (is_value) {
		push(it.arguments[count]); byte(WASM_EQZ);
		byte(WASM_IF); byte(WASM_VOID);
		generate_fail(it, "Called procedure is not set");
		byte(WASM_END);
	}
	for (int i = 0; i < count; i++) push(it.arguments[i]);
	if (is_value) {
		push(it.arguments[count]); byte(WASM_WRAP);
		byte(WASM_CALL_INDIRECT); unsigned_number(type_index(count, (int)it.results.size())); byte(0);
	}
	else { byte(WASM_CALL); unsigned_number(functions[(size_t)it.imm._s64]); }
	for (int i = (int)it.results.size() - 1; i >= 0; i--) pop(it.results[i]);
}

//Smaller numbers are i32 there, so the result must be extended
void WasmGenerator::generate_foreign_call(const NativeInstruction& it) {
	auto& foreign = program.foreigns[(size_t)it.imm._s64];
	for (int i = 0; i < it.b; i++) {
		if (is_float_kind(foreign.parameters[i])) push_float(it.arguments[i], foreign.parameters[i] == KIND_F64);
		else {
			push(it.arguments[i]);
			if (kind_size(foreign.parameters[i]) < 8) byte(WASM_WRAP);
		}
	}
	if (is_wasm_instruction(foreign)) {
		auto instruction = find_instruction(foreign);
		byte(instruction->code);
		if (!is_float_kind(instruction->kind)) byte(0); //index of memory
	}
	else { byte(WASM_CALL); unsigned_number(imports[(size_t)it.imm._s64]); }
	if (!foreign.has_result) return;
	if (is_float_kind(foreign.result)) return pop_float(it.r, foreign.result == KIND_F64);
	if (kind_size(foreign.result) < 8) {
		byte(WASM_WIDEN_S);
		extend(foreign.result);
	}
	pop(it.r);
}

//Everything is read before writing, they can overlap
void WasmGenerator::generate_copy(int to, int from, long long size) {
	if (size > 32) {
		push_wrapped(to);
		push_wrapped(from);
		byte(WASM_CONST_I32); add_signed(out, size);
		byte(WASM_MEMORY); byte(10); byte(0); byte(0);
		return;
	}
	vector<pair<int, int>> parts;	//offset and size
	for (int offset = 0; offset < size;) {
		int part = size - offset >= 8 ? 8 : size - offset >= 4 ? 4 : size - offset >= 2 ? 2 : 1;
		parts.push_back({ offset, part });
		push_wrapped(to);
		push_wrapped(from);
		memory_access(part == 8 ? WASM_LOAD : part == 4 ? WASM_LOAD32 : part == 2 ? WASM_LOAD16 : WASM_LOAD8, offset);
		offset += part;
	}
	for (int i = (int)parts.size() - 1; i >= 0; i--)
		memory_access(parts[i].second == 8 ? WASM_STORE : parts[i].second == 4 ? WASM_STORE32 : parts[i].second == 2 ? WASM_STORE16 : WASM_STORE8, parts[i].first);
}

void WasmGenerator::generate_zero(int to, long long size) {
	if (size > 32) {
		push_wrapped(to);
		byte(WASM_CONST_I32); byte(0);
		byte(WASM_CONST_I32); add_signed(out, size);
		byte(WASM_MEMORY); byte(11); byte(0);
		return;
	}
	for (int offset = 0; offset < size;) {
		int part = size - offset >= 8 ? 8 : size - offset >= 4 ? 4 : size - offset >= 2 ? 2 : 1;
		push_wrapped(to);
		push_constant(0);
		memory_access(part == 8 ? WASM_STORE : part == 4 ? WASM_STORE32 : part == 2 ? WASM_STORE16 : WASM_STORE8, offset);
		offset += part;
	}
}
