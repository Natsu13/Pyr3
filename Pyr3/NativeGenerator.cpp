#include "NativeGenerator.h"
#include "X64Assembler.h"
#include "Arm64Assembler.h"
#include <algorithm>

//rax, rcx, rdx and r8 - r11 are only for work inside of one instruction, every call can change them
static const Reg HOME_REGISTERS[] = { RBX, RSI, RDI, R12, R13, R14, R15, RBP };
static const Reg ARGUMENT_REGISTERS[] = { RCX, RDX, R8, R9 };
static const Reg RESULT_REGISTERS[] = { RAX, RDX, R8, R9 };
static const int PAGE_SIZE = 4096;
static const int LINE_LIBRARY = 1;	//the same numbers are in runtime.pyr
static const int LINE_START = 2;
static const int LINE_ERRORS = 4;
static const int LINE_OUTSIDE = 6;

const NativePlatform X64_WINDOWS = { { RCX, RDX, R8, R9 }, 4, 32, false, {}, 40, false };
const NativePlatform X64_LINUX = { { RDI, RSI, RDX, RCX, R8, R9 }, 6, 0, true, { RSI, RDI }, 32, false };
const NativePlatform ARM64_LINUX = { { RCX, RDX, R8, R9, R10, R11, X6, X7 }, 8, 0, true, {}, 32, true };

//Foreign procedure from library "syscall 1" is directly call of Linux
static bool is_system_call(const ForeignProcedure& foreign) { return foreign.library.compare(0, 8, "syscall ") == 0; }

static unique_ptr<Assembler> create_assembler(const NativePlatform& platform, NativeImage& image) {
	if (platform.is_arm) return make_unique<Arm64Assembler>(image);
	return make_unique<X64Assembler>(image);
}

NativeGenerator::NativeGenerator(const Program& program, const NativePlatform& platform, bool is_direct_run)
	: program(program), platform(platform), is_direct_run(is_direct_run), with_colors(is_direct_run && use_color_texts()), assembler(create_assembler(platform, image)), code(*assembler) {
	image.is_arm = platform.is_arm;
}

NativeImage NativeGenerator::generate() {
	int count = (int)program.procedures.size();
	set<int> starts;
	for (auto& procedure : program.procedures) starts.insert(procedure.address);
	vector<int> ends(count);
	for (int i = 0; i < count; i++) {
		auto next = starts.upper_bound(program.procedures[i].address);
		ends[i] = next == starts.end() ? (int)program.code.size() : *next;

		int returned = 0;
		for (int q = program.procedures[i].address; q < ends[i]; q++)
			if (program.code[q].instruction == OP_RETURN) returned = max(returned, program.code[q].b);
		results.push_back(returned);
		labels.push_back(code.new_label());
	}

	find_used(ends);
	globals = zero_memory(program.globals_size);
	image.globals = globals.offset;
	auto empty = add_string("");
	image.data.append(8, 0);
	current_place = { SECTION_DATA, image.data.size() - 8 };
	image.relocations.push_back({ SECTION_DATA, current_place.offset, empty, true, 0 });
	image.place_offset = current_place.offset;

	for (int i = 0; i < count; i++) if (used[i]) generate_procedure(i, ends[i]);
	generate_callbacks();
	generate_entry();
	code.finish_labels();
	generate_lines();
	return move(image);
}

//Compiler checks all procedures, but the exe needs only some of them
void NativeGenerator::find_used(const vector<int>& ends) {
	used.assign(ends.size(), false);
	imports.assign(program.foreigns.size(), -1);
	vector<int> waiting = program.startup;
	waiting.push_back(program.fail_procedure);
	while (!waiting.empty()) {
		int index = waiting.back();
		waiting.pop_back();
		if (used[index]) continue;
		used[index] = true;

		for (int i = program.procedures[index].address; i < ends[index]; i++) {
			auto& bc = program.code[i];
			auto target = (int)bc.imm._s64;
			if (bc.instruction == OP_CALL || bc.instruction == OP_CALLBACK) waiting.push_back(target);
			if (bc.instruction == OP_CHECK_INDEX) waiting.push_back(program.fail_index_procedure);
			if (bc.instruction == OP_CALL_FOREIGN && imports[target] < 0 && !is_system_call(program.foreigns[target])) {
				imports[target] = (int)image.imports.size();
				image.imports.push_back(program.foreigns[target]);
			}
		}
	}
}

// ---------------------------------------------------------------- data

Symbol NativeGenerator::zero_memory(size_t size) {
	Symbol symbol = { SECTION_ZERO, image.zero_size };
	image.zero_size += (size + 15) / 16 * 16;
	return symbol;
}

//StringValue with its text
Symbol NativeGenerator::add_string(const string& text, size_t size) {
	auto found = strings.find(text);
	if (found != strings.end()) return found->second;

	Symbol characters = { SECTION_DATA, image.data.size() };
	image.data += text;
	image.data.append(8 - text.size() % 8, 0); //always at least one zero for C

	Symbol symbol = { SECTION_DATA, image.data.size() };
	long long count = (long long)size;
	image.data.append(8, 0);
	image.data.append((const char*)&count, 8);
	image.relocations.push_back({ SECTION_DATA, symbol.offset, characters, true, 0 });
	strings[text] = symbol;
	return symbol;
}

Symbol NativeGenerator::add_block(const DataBlock* block) {
	auto found = blocks.find(block);
	if (found != blocks.end()) return found->second;

	//Blocks can have addresses of each other
	vector<const DataBlock*> added;
	auto place_block = [&](const DataBlock* it) {
		auto known = blocks.find(it);
		if (known != blocks.end()) return known->second;
		Symbol symbol = { SECTION_DATA, image.data.size() };
		string bytes = it->bytes;
		for (auto& place : it->places) bytes.replace(place.offset, 8, 8, 0); //address is written by relocation
		image.data += bytes;
		image.data.append((8 - bytes.size() % 8) % 8, 0);
		blocks[it] = symbol;
		added.push_back(it);
		return symbol;
	};
	Symbol first = place_block(block);
	for (size_t i = 0; i < added.size(); i++) {
		auto it = added[i];
		size_t start = blocks[it].offset;
		for (auto& place : it->places) {
			Symbol target = place.text != NULL ? add_string(string(place.text->data, (size_t)place.text->count)) : place_block(place.block);
			target.offset += place.inside;
			image.relocations.push_back({ SECTION_DATA, start + place.offset, target, true, 0 });
		}
	}
	return first;
}

Symbol NativeGenerator::place_of(Token* token) {
	if (token == NULL || program.runtime_files.count(token->file_name) != 0) return add_string("");
	string place = place_text(token);
	if (!is_direct_run && !program.is_testing) return add_string(place);
	if (with_colors) place = "\x1b[97m" + place + "\x1b[91m";
	return add_string(place + '\0' + (with_colors ? "\x1b[0m" : "") + marked_text(token, with_colors), place.size());	//runtime prints the code with error
}

void NativeGenerator::add_line(size_t position, Token* token, bool is_error) {
	image.places.push_back({ position, token, procedure_index, is_error });
	if (!program.is_debug || is_error) return;
	if ((lines.back().frame & LINE_OUTSIDE) != LINE_START && place_of(token).offset == lines.back().place.offset) return;
	lines.push_back({ position, place_of(token), is_library(token) ? frame | LINE_LIBRARY : frame });
}

bool NativeGenerator::is_library(Token* token) {
	return token != NULL && (program.library_files.count(token->file_name) != 0 || program.runtime_files.count(token->file_name) != 0);
}

//Values for start in runtime. Table of lines is used when the processor reports an error and for place of allocated memory
void NativeGenerator::generate_lines() {
	size_t start = image.data.size();
	for (auto& it : lines) {
		uint32_t values[] = { (uint32_t)it.position, (uint32_t)it.frame };
		image.data.append((const char*)values, 8);
		image.relocations.push_back({ SECTION_DATA, image.data.size(), it.place, true, 0 });
		image.data.append(8, 0);
	}

	size_t code_size = image.code.size();
	for (auto& it : native_values) {
		//it's behind Assembler::big_constant
		auto value = (NativeValue)it.rest;
		it.rest = 0;
		long long number = 0;
		switch (value) {
		case NATIVE_CODE:		it.target = { SECTION_CODE, 0 }; break;
		case NATIVE_LINES:		it.target = { SECTION_DATA, start }; break;
		case NATIVE_PLACE:		it.target = current_place; break;
		case NATIVE_GLOBALS:	it.target = { SECTION_ZERO, 0 }; break;
		case NATIVE_CODE_SIZE:	number = (long long)code_size; break;
		case NATIVE_GLOBALS_SIZE: number = (long long)image.zero_size; break;
		default:				number = (long long)lines.size(); break;
		}
		if (number != 0 || value == NATIVE_LINE_COUNT) memcpy(&image.code[it.offset], &number, 8);
		else image.relocations.push_back(it);
	}
}

// ---------------------------------------------------------------- procedures

void NativeGenerator::generate_procedure(int index, int end) {
	NativeCode native(program, index, end, results);
	procedure = &native;
	is_runtime = program.procedures[index].is_runtime;
	errors.clear();

	bool has_calls = false;
	bool has_foreign = false;
	int arguments = 4;
	int asm_registers = 0, asm_variables = 0;
	for (auto& it : native.code) {
		if (it.removed) continue;
		if (it.typed >= 0) has_calls |= it.typed == TYPED_DIV || it.typed == TYPED_MOD;
		else if (it.instruction == OP_CALL || it.instruction == OP_CALL_FOREIGN || it.instruction == OP_CALL_VALUE) {
			has_calls = true;
			has_foreign |= it.instruction == OP_CALL_FOREIGN;
			int count = it.instruction == OP_CALL_VALUE ? it.b - 1 : it.b;
			arguments = max(max(arguments, it.b), max(count, 4) + (int)it.results.size() - 4);
		}
		else if (it.instruction == OP_ASM) {
			has_calls = true;
			asm_registers |= program.asms[(size_t)it.imm._s64].used_registers;
			asm_variables = max(asm_variables, it.b);
		}
		else has_calls |= it.instruction == OP_NO_RETURN || it.instruction == OP_CHECK_INDEX;
	}
	choose_homes(has_calls, has_foreign, arguments, asm_registers, asm_variables);

	int memory = program.procedures[index].memory_size;
	memory_offset = (stack_size + 15) / 16 * 16;
	if (memory > 0) stack_size = memory_offset + memory;
	if (stack_size > 0 || has_calls || platform.is_arm) { //stack is always aligned to 16
		int other = 8 + 8 * (int)saved.size();
		stack_size = (stack_size + other + 15) / 16 * 16 - other;
	}

	while (code.position() % 16 != 0) code.trap();
	code.set_label(labels[index]);
	NativeFunction function = {};
	function.start = code.position();
	frame = stack_size + 8 * (int)saved.size();
	auto& info = program.procedures[index];
	bool is_ours = info.procedure == NULL || !is_library(info.procedure->token);
	procedure_index = index;
	lines.push_back({ function.start, add_string(is_ours && info.procedure != NULL && program.is_debug ? info.name : ""), frame | LINE_START | (is_ours ? 0 : LINE_LIBRARY) });
	image.places.push_back({ function.start, native.code[0].token, index, false });
	current_function = &function;
	generate_prologue(function);
	function.body = program.with_variables ? (int)(code.position() - function.start) : function.prologue_size;
	add_line(function.start + function.body, native.code[0].token);

	instruction_labels.clear();
	for (size_t i = 0; i <= native.code.size(); i++) instruction_labels.push_back(native.is_target[i] ? code.new_label() : -1);

	vector<size_t> positions;	//of instructions
	Token* last = native.code[0].token;
	for (size_t i = 0; i < native.code.size(); i++) {
		auto& it = native.code[i];
		if (native.is_target[i]) code.set_label(instruction_labels[i]);
		positions.push_back(code.position() - function.start);
		if (it.removed) continue;
		if (it.token != last) {
			last = it.token;
			add_line(code.position(), last);
		}
		generate_instruction(it);
		if (it.instruction == OP_ASM) last = NULL;	//it has its own lines
	}
	positions.push_back(code.position() - function.start);
	if (program.with_variables)
		for (auto& it : info.variables) {
			int offset = it.in_register ? homes[it.index].offset : memory_offset + it.index;
			function.variables.push_back({ &it, offset, positions[it.ready - info.address], positions[it.to - info.address] });
			if ((int)function.variables.size() <= info.parameter_count) function.body = max(function.body, (int)function.variables.back().from);
		}
	generate_errors();
	function.end = code.position();
	image.functions.push_back(function);
}

//The most used values are in registers of processor, two values can share one when they don't exist at the same time
void NativeGenerator::choose_homes(bool has_calls, bool has_foreign, int arguments, int asm_registers, int asm_variables) {
	auto& ranges = procedure->ranges;
	stack_size = has_calls ? arguments * 8 : 0;
	asm_offset = stack_size;
	stack_size += asm_variables * 8;
	homes.assign(ranges.size(), Operand(RSP, 0));
	saved.clear();
	if (has_foreign) saved = platform.changed; //their old values belong to who called us
	for (Reg reg : HOME_REGISTERS)
		if ((asm_registers & 1 << reg) && find(saved.begin(), saved.end(), reg) == saved.end()) saved.push_back(reg);
	vector<Reg> forbidden = saved;

	vector<int> order;
	for (int i = 0; i < (int)ranges.size(); i++) if (ranges[i].is_used()) order.push_back(i);
	stable_sort(order.begin(), order.end(), [&](int a, int b) { return ranges[a].weight > ranges[b].weight; });

	map<Reg, map<int, int>> used; //the last instruction by the first one, these ranges don't overlap
	for (int reg : order) {
		bool placed = false;
		for (Reg home : HOME_REGISTERS) {
			if (procedure->kept[reg]) break;
			if (find(forbidden.begin(), forbidden.end(), home) != forbidden.end()) continue;
			auto& others = used[home];
			auto next = others.upper_bound(ranges[reg].last);
			bool is_free = next == others.begin() || prev(next)->second < ranges[reg].first;
			if (!is_free || (others.empty() && ranges[reg].weight < 2)) continue; //saving of the register is not free
			if (others.empty()) saved.push_back(home);
			others[ranges[reg].first] = ranges[reg].last;
			homes[reg] = Operand(home);
			placed = true;
			break;
		}
		if (placed) continue;
		homes[reg] = Operand(RSP, stack_size);
		stack_size += 8;
	}
}

void NativeGenerator::open_arm_frame(NativeFunction& function, int size) {
	function.link_offset = (int)(code.position() - function.start) + 4;
	code.open_frame(size);
	function.open_offset = (int)(code.position() - function.start);
}

//The return address is the last one on the stack and it's loaded by the last instruction
void NativeGenerator::close_arm_frame(NativeFunction& function, int size) {
	code.close_frame(size);
	int position = (int)(code.position() - function.start);
	if (size > 8) function.stack_changes.push_back({ position - 4, 16 });
	function.stack_changes.push_back({ position, 0 });
}

void NativeGenerator::generate_prologue(NativeFunction& function) {
	size_t start = code.position();
	if (!platform.is_arm) for (Reg reg : saved) {
		((X64Assembler&)code).push(reg);
		function.pushes.push_back({ (int)(code.position() - start), reg });
	}
	if (stack_size >= PAGE_SIZE) { //Windows adds memory to the stack only page by page
		code.constant(R10, stack_size / PAGE_SIZE);
		code.move(R11, RSP);
		int loop = code.new_label();
		code.set_label(loop);
		code.alu_constant(ALU_SUB, R11, PAGE_SIZE);
		code.store(Operand(R11, 0), R11);
		code.alu_constant(ALU_SUB, R10, 1);
		if (platform.is_arm) code.compare(R10, 0);
		code.jump_if(IF_NOT_EQUAL, loop);
	}
	if (platform.is_arm) {
		open_arm_frame(function, frame);
		for (size_t i = 0; i < saved.size(); i++) {
			code.store(Operand(RSP, stack_size + 8 * (int)i), saved[i]);
			function.pushes.push_back({ (int)(code.position() - start), saved[i] });
		}
	}
	else if (stack_size > 0) code.open_frame(stack_size);
	function.prologue_size = (int)(code.position() - start);
	function.stack_size = stack_size;

	for (int i = 0; i < procedure->parameter_count; i++) {
		if (procedure->ranges[i].first != -1) continue; //nobody reads it
		if (i < 4) save(i, ARGUMENT_REGISTERS[i]);
		else {
			Reg reg = target(i, RAX);
			code.move(reg, Operand(RSP, stack_size + 8 * (int)saved.size() + 8 + 8 * i));
			save(i, reg);
		}
	}
}

void NativeGenerator::generate_epilogue(NativeFunction& function) {
	int size = frame + 8;
	if (platform.is_arm) {
		for (size_t i = 0; i < saved.size(); i++) code.move(saved[i], Operand(RSP, stack_size + 8 * (int)i));
		close_arm_frame(function, frame);
		code.ret();
		function.stack_changes.push_back({ (int)(code.position() - function.start), size });
		return;
	}
	auto change = [&](int next) { function.stack_changes.push_back({ (int)(code.position() - function.start), next }); };
	if (stack_size > 0) { code.close_frame(stack_size); change(size - stack_size); }
	for (size_t i = saved.size(); i > 0; i--) { ((X64Assembler&)code).pop(saved[i - 1]); change((int)i * 8); }
	code.ret();
	if (size > 8) change(size);
}

int NativeGenerator::error(const NativeInstruction& it, const string& message) {
	int label = code.new_label();
	errors.push_back({ label, it.token, place_of(it.token), message, it.instruction == OP_CHECK_INDEX ? &it : NULL });
	return label;
}

void NativeGenerator::generate_errors() {
	if (!errors.empty() && program.is_debug) lines.push_back({ code.position(), add_string(""), frame | LINE_ERRORS });
	for (auto& it : errors) {
		code.set_label(it.label);
		add_line(code.position(), it.token, true);
		code.address(RCX, it.place);
		if (it.index != NULL) {
			code.move(RDX, homes[it.index->a]);
			if (it.index->constant) code.constant(R8, it.index->value);
			else code.move(R8, homes[it.index->b]);
			code.constant(R9, it.index->b >= 0 && it.index->imm._s64 == 0);
			code.call(labels[program.fail_index_procedure]);
		}
		else {
			code.address(RDX, add_string(it.message));
			code.call(labels[program.fail_procedure]);
		}
		code.trap();
	}
}

//System doesn't extend numbers to 64 bits
void NativeGenerator::generate_callbacks() {
	for (auto& it : callbacks) {
		auto& called = program.procedures[it.first];
		while (code.position() % 16 != 0) code.trap();
		code.set_label(it.second);
		NativeFunction function = {};
		function.start = code.position();
		image.places.push_back({ function.start, NULL, -1, false });
		lines.push_back({ function.start, add_string(""), LINE_OUTSIDE });
		int size = 56 + (max(results[it.first] - 4, 0) + 1) / 2 * 16;	//other results are there too
		function.stack_size = size;
		if (platform.is_arm) open_arm_frame(function, size);
		else code.open_frame(size);
		function.prologue_size = (int)(code.position() - function.start);

		//rsi and rdi are not arguments of our procedures, so nothing is overwritten in this order
		if (platform.arguments[0] != RCX) {
			code.move(R8, platform.arguments[2]);
			code.move(R9, platform.arguments[3]);
			code.move(RCX, platform.arguments[0]);
			code.move(RDX, platform.arguments[1]);
		}
		for (size_t i = 0; i < called.callback_parameters.size(); i++)
			if (kind_size(called.callback_parameters[i]) < 8) code.extend(ARGUMENT_REGISTERS[i], ARGUMENT_REGISTERS[i], called.callback_parameters[i]);
		code.move(RAX, current_place);
		code.store(Operand(RSP, size - 16), RAX);
		code.call(labels[it.first]);
		code.move(RCX, Operand(RSP, size - 16));
		code.store(current_place, RCX);
		if (!called.callback_returns) code.zero(RAX);
		if (platform.is_arm) code.move(RCX, RAX);

		if (platform.is_arm) close_arm_frame(function, size);
		else {
			code.close_frame(size);
			function.stack_changes.push_back({ (int)(code.position() - function.start), 8 });
		}
		code.ret();
		function.end = code.position();
		image.functions.push_back(function);
	}
}

void NativeGenerator::generate_entry() {
	while (code.position() % 16 != 0) code.trap();
	image.entry = code.position();
	NativeFunction function = {};
	function.start = code.position();
	image.places.push_back({ function.start, NULL, -1, false });
	lines.push_back({ function.start, add_string(""), LINE_OUTSIDE });
	function.stack_size = platform.entry_stack;
	code.alu_constant(ALU_SUB, RSP, platform.entry_stack);
	function.prologue_size = (int)(code.position() - function.start);
	for (int it : program.startup) code.call(labels[it]);
	code.trap(); //the last one never returns
	function.end = code.position();
	image.functions.push_back(function);
}

// ---------------------------------------------------------------- instructions

Reg NativeGenerator::load(int reg, Reg temporary) {
	if (homes[reg].is_register()) return homes[reg].reg;
	code.move(temporary, homes[reg]);
	return temporary;
}

//Is there any code before the target
bool NativeGenerator::is_next(const NativeInstruction& it, int target) {
	int next = (int)(&it - procedure->code.data()) + 1;
	while (next < target && procedure->code[next].removed) next++;
	return next == target;
}

void NativeGenerator::generate_instruction(const NativeInstruction& it) {
	if (it.typed >= 0) return generate_typed(it);
	long long imm = it.imm._s64;

	switch (it.instruction) {
	case OP_CONST: {
		Reg reg = target(it.r, RAX);
		if (it.b == CONSTANT_STRING || it.b == CONSTANT_TYPE) {
			auto value = (const StringValue*)to_address(it.imm);
			code.address(reg, add_string(string(value->data, (size_t)value->count)));
		}
		else if (it.b == CONSTANT_DATA) {
			auto block = program.find_block(to_address(it.imm));
			Symbol symbol = add_block(block);
			symbol.offset += to_address(it.imm) - block->bytes.data();
			code.address(reg, symbol);
		}
		else if (!homes[it.r].is_register() && imm == (int)imm) {
			code.store_constant(homes[it.r], imm);
			break;
		}
		else code.constant(reg, imm);
		save(it.r, reg);
		break;
	}
	case OP_MOVE: {
		Reg reg = homes[it.a].is_register() ? homes[it.a].reg : target(it.r, RAX);
		code.move(reg, homes[it.a]);
		save(it.r, reg);
		break;
	}
	case OP_NOT:
		code.compare(homes[it.a], 0);
		code.set_if(IF_EQUAL, RAX);
		save(it.r, RAX);
		break;
	case OP_U64_TO_F32:
	case OP_U64_TO_F64: {
		bool is_double = it.instruction == OP_U64_TO_F64;
		//big numbers look negative, so they are divided by two and the lost bit is kept because of rounding
		int is_big = code.new_label(), end = code.new_label();
		code.move(RAX, homes[it.a]);
		code.test(RAX);
		code.jump_if(IF_SIGN, is_big);
		code.int_to_float(0, RAX, is_double);
		code.jump(end);
		code.set_label(is_big);
		code.move(RCX, RAX);
		code.shift_right(RAX, 1, false);
		code.alu_constant(ALU_AND, RCX, 1);
		code.alu(ALU_OR, RAX, RCX);
		code.int_to_float(0, RAX, is_double);
		code.float_operation(0x58, 0, 0, is_double);
		code.set_label(end);
		code.store_float(RAX, 0, is_double);
		save(it.r, RAX);
		break;
	}
	case OP_LOCAL_ADDRESS:
	case OP_GLOBAL_ADDRESS: {
		Reg reg = target(it.r, RAX);
		if (it.instruction == OP_LOCAL_ADDRESS) code.address(reg, Operand(RSP, memory_offset + (int)imm));
		else code.address(reg, Symbol{ globals.section, globals.offset + (size_t)imm });
		save(it.r, reg);
		break;
	}
	case OP_OFFSET: {
		Reg base = load(it.a, RAX);
		Reg reg = target(it.r, RAX);
		if (it.constant) code.address(reg, Operand(base, (int)(it.value * imm)));
		else {
			Reg index = load(it.b, RCX);
			if (imm == 1 || imm == 2 || imm == 4 || imm == 8) code.address(reg, Operand(base, index, (int)imm));
			else {
				code.multiply(RCX, index, (int)imm);
				code.address(reg, Operand(base, RCX, 1));
			}
		}
		save(it.r, reg);
		break;
	}
	case OP_ZERO:			generate_zero(it); break;
	case OP_COPY:			generate_copy(it); break;
	case OP_JUMP:			if (!is_next(it, (int)imm)) code.jump(instruction_labels[(size_t)imm]); break;
	case OP_JUMP_IF:
	case OP_JUMP_IF_NOT: {
		if (!it.fused) {
			code.compare(homes[it.a], 0);
			condition = IF_NOT_EQUAL;
		}
		bool is_opposite = it.instruction == OP_JUMP_IF_NOT;
		code.jump_if((Condition)(condition ^ (is_opposite ? 1 : 0)), instruction_labels[(size_t)imm]);
		break;
	}
	case OP_CALL:
	case OP_CALL_VALUE:
	case OP_CALL_FOREIGN:	generate_call(it); break;
	case OP_ASM:			generate_asm(it); break;
	case OP_RETURN:
		for (int i = it.b - 1; i >= 0; i--) {
			if (i < 4) code.move(RESULT_REGISTERS[i], homes[it.arguments[i]]);
			else {
				code.move(RAX, homes[it.arguments[i]]);
				code.store(Operand(RSP, frame + 8 + 8 * (max(procedure->parameter_count, 4) + i - 4)), RAX);
			}
		}
		generate_epilogue(*current_function);
		break;
	case OP_NO_RETURN:		code.jump(error(it, "Procedure '" + program.procedures[(size_t)imm].name + "' ended without return")); break;
	case OP_CHECK_INDEX: //negative index is as big number
		if (it.constant) code.compare(homes[it.a], (int)it.value);
		else code.alu(ALU_CMP, load(it.a, RAX), homes[it.b]);
		code.jump_if(IF_NOT_BELOW, error(it, ""));
		break;
	case OP_CALLBACK: {
		if (it.b == CALLBACK_VALUE) {
			Reg address = target(it.r, RAX);
			code.address_of_label(address, labels[(size_t)imm]);
			save(it.r, address);
			break;
		}
		auto found = callbacks.find((int)imm);
		if (found == callbacks.end()) found = callbacks.insert({ (int)imm, code.new_label() }).first;
		Reg reg = target(it.r, RAX);
		code.address_of_label(reg, found->second);
		save(it.r, reg);
		break;
	}
	case OP_NATIVE:
		if (imm == NATIVE_STACK) { //all procedures called at the start have their frames under it
			code.address(RAX, Operand(RSP, frame + 8));
			save(it.r, RAX);
			break;
		}
		code.big_constant(RAX); //changed at the end
		native_values.push_back({ SECTION_CODE, code.position() - 8, {}, true, (int)imm });
		save(it.r, RAX);
		break;
	default:
		printf("Instruction %s can't be in exe\n", InstructionNames[it.instruction]);
		exit(2);
	}
}

void NativeGenerator::generate_call(const NativeInstruction& it) {
	bool is_foreign = it.instruction == OP_CALL_FOREIGN;
	bool is_value = it.instruction == OP_CALL_VALUE;
	if (!is_runtime && !is_value && (is_foreign || program.procedures[(size_t)it.imm._s64].is_runtime)) { //error can be there, but the place is here
		code.address(RAX, place_of(it.token));
		code.store(current_place, RAX);
	}

	if (is_foreign) return generate_foreign_call(it);

	int count = is_value ? it.b - 1 : it.b;
	for (int i = 0; i < count; i++) {
		if (i < 4) code.move(ARGUMENT_REGISTERS[i], homes[it.arguments[i]]);
		else code.store(Operand(RSP, 8 * i), load(it.arguments[i], RAX));
	}

	if (is_value) {
		code.move(RAX, homes[it.arguments[count]]);
		code.test(RAX);
		code.jump_if(IF_EQUAL, error(it, "Called procedure is not set"));
		code.call(RAX);
	}
	else code.call(labels[(size_t)it.imm._s64]);
	for (int i = 0; i < (int)it.results.size(); i++) {
		if (i < 4) save(it.results[i], RESULT_REGISTERS[i]);
		else {
			code.move(RAX, Operand(RSP, 8 * (max(count, 4) + i - 4)));
			save(it.results[i], RAX);
		}
	}
}

void NativeGenerator::generate_foreign_call(const NativeInstruction& it) {
	auto& foreign = program.foreigns[(size_t)it.imm._s64];
	bool is_system = is_system_call(foreign);
	int numbers = 0, floats = 0, on_stack = 0;
	for (int i = 0; i < it.b; i++) {
		bool is_float = is_float_kind(foreign.parameters[i]);
		int& position = platform.are_floats_separated && is_float ? floats : numbers;
		int limit = platform.are_floats_separated && is_float ? 8 : platform.first_stack_argument;
		if (position >= limit) {
			code.store(Operand(RSP, platform.stack_offset + 8 * on_stack++), load(it.arguments[i], RAX));
			continue;
		}
		if (is_float) code.load_float(position, homes[it.arguments[i]], foreign.parameters[i] == KIND_F64);
		if (is_system && position == 3 && !platform.is_arm) code.move(R10, homes[it.arguments[i]]);
		else if (!is_float || !platform.are_floats_separated) code.move(platform.arguments[position], homes[it.arguments[i]]); //procedures with ... want floats also here
		position++;
	}
	if (is_system) {
		code.constant(RAX, atoi(foreign.library.c_str() + 8));
		code.system_call();
	}
	else {
		if (!platform.is_arm) code.constant(RAX, floats); //Linux wants it for procedures with ...
		code.call(Symbol{ SECTION_IMPORT, (size_t)imports[(size_t)it.imm._s64] });
	}
	if (platform.is_arm) code.move(RAX, RCX);
	if (is_float_kind(foreign.result)) code.store_float(RAX, 0, foreign.result == KIND_F64);
	save(it.r, RAX);
}

//Registers used in the code have no values of our procedure, choose_homes knows about them
void NativeGenerator::generate_asm(const NativeInstruction& it) {
	auto& source = program.asms[(size_t)it.imm._s64];
	for (int i = 0; i < it.b; i++) code.store(Operand(RSP, asm_offset + 8 * i), load(it.arguments[i], RAX));

	size_t start = code.position();
	image.code += source.code;
	for (auto& place : source.places) {
		int offset = asm_offset + 8 * place.slot + place.depth;
		if (platform.is_arm) { //it's in the instruction divided by size of the variable
			unsigned opcode;
			memcpy(&opcode, &image.code[start + place.offset], 4);
			offset = (int)(opcode | (unsigned)offset >> (opcode >> 30) << 10);
		}
		memcpy(&image.code[start + place.offset], &offset, 4);
	}
	for (auto& line : source.lines) add_line(start + line.first, line.second);

	for (int i = 0; i < (int)it.results.size(); i++) {
		Reg reg = target(it.results[i], RAX);
		code.extend(reg, Operand(RSP, asm_offset + 8 * i), source.kinds[i]);
		save(it.results[i], reg);
	}
}

//Struct returned from procedure is still in its memory under the stack, so nothing can be called here
void NativeGenerator::generate_copy(const NativeInstruction& it) {
	int size = (int)it.imm._s64;
	static const Reg temporary[] = { RCX, R8, R9, R10 };
	vector<int> parts;
	for (int rest = size; rest > 0 && parts.size() <= 4;) {
		int part = rest >= 8 ? 8 : rest >= 4 ? 4 : rest >= 2 ? 2 : 1;
		parts.push_back(part);
		rest -= part;
	}

	Reg from = load(it.a, RAX);
	Reg to = load(it.r, RDX);
	if (parts.size() <= 4) { //everything is read before writing, they can overlap
		int offset = 0;
		for (size_t i = 0; i < parts.size(); offset += parts[i++])
			code.extend(temporary[i], Operand(from, offset), parts[i] == 8 ? KIND_U64 : parts[i] == 4 ? KIND_U32 : parts[i] == 2 ? KIND_U16 : KIND_U8);
		offset = 0;
		for (size_t i = 0; i < parts.size(); offset += parts[i++]) code.store(Operand(to, offset), temporary[i], parts[i]);
		return;
	}

	code.move(R10, from);
	code.move(R11, to);
	if (platform.is_arm) return ((Arm64Assembler&)code).copy_block(R10, R11, size);
	auto& x64 = (X64Assembler&)code;
	int backward = code.new_label(), end = code.new_label();
	code.move(R8, RSI);
	code.move(R9, RDI);
	code.move(RSI, R10);
	code.move(RDI, R11);
	code.constant(RCX, size);
	code.alu(ALU_SUB, R11, R10);
	code.alu(ALU_CMP, R11, RCX);
	code.jump_if(IF_BELOW, backward);
	x64.repeat_copy(false);
	code.jump(end);
	code.set_label(backward);
	code.address(RSI, Operand(RSI, size - 1));
	code.address(RDI, Operand(RDI, size - 1));
	x64.repeat_copy(true);
	code.set_label(end);
	code.move(RSI, R8);
	code.move(RDI, R9);
}

void NativeGenerator::generate_zero(const NativeInstruction& it) {
	int size = (int)it.imm._s64;
	Reg to = load(it.r, RDX);
	if (size <= 64) {
		for (int offset = 0; offset < size;) {
			int rest = size - offset;
			int part = rest >= 8 ? 8 : rest >= 4 ? 4 : rest >= 2 ? 2 : 1;
			code.store_constant(Operand(to, offset), 0, part);
			offset += part;
		}
		return;
	}
	if (platform.is_arm) {
		code.move(R10, to);
		return ((Arm64Assembler&)code).zero_block(R10, size);
	}
	code.move(R8, RDI);
	code.move(RDI, to);
	code.zero(RAX);
	code.constant(RCX, size);
	((X64Assembler&)code).repeat_zero();
	code.move(RDI, R8);
}

void NativeGenerator::generate_typed(const NativeInstruction& it) {
	int offset = (int)it.imm._s64;
	switch (it.typed) {
	case TYPED_LOAD: {
		Reg reg = target(it.r, RAX);
		code.extend(reg, Operand(load(it.a, RAX), offset), it.kind);
		save(it.r, reg);
		break;
	}
	case TYPED_STORE: {
		Operand to(load(it.r, RAX), offset);
		if (it.constant) code.store_constant(to, it.value, kind_size(it.kind));
		else code.store(to, load(it.a, RCX), kind_size(it.kind));
		break;
	}
	case TYPED_FROM_INT:
		if (is_float_kind(it.kind)) generate_float(it);
		else {
			Reg reg = target(it.r, RAX);
			if (homes[it.a].is_register()) code.extend(reg, homes[it.a], it.kind);
			else {
				code.move(RAX, homes[it.a]);
				code.extend(reg, RAX, it.kind);
			}
			save(it.r, reg);
		}
		break;
	case TYPED_FROM_F32:
	case TYPED_FROM_F64:	generate_from_float(it); break;
	case TYPED_EQ:
	case TYPED_NE:
	case TYPED_LT:
	case TYPED_LE:			generate_comparison(it); break;
	default:
		if (is_float_kind(it.kind)) generate_float(it);
		else if (it.typed == TYPED_DIV || it.typed == TYPED_MOD) generate_division(it);
		else if (it.typed == TYPED_SHIFT_LEFT || it.typed == TYPED_SHIFT_RIGHT) generate_shift(it);
		else generate_arithmetic(it);
	}
}

void NativeGenerator::generate_arithmetic(const NativeInstruction& it) {
	bool is_free = it.constant || !homes[it.b].is(homes[it.r].reg); //b can't be overwritten before it's read
	Reg reg = is_free ? target(it.r, RAX) : RAX;

	if (it.typed == TYPED_MUL && it.constant) code.multiply(reg, homes[it.a], (int)it.value);
	else {
		static const AluOperation operations[] = { ALU_ADD, ALU_SUB, ALU_ADD, ALU_ADD, ALU_ADD, ALU_AND, ALU_OR, ALU_XOR };
		code.move(reg, homes[it.a]);
		if (it.typed == TYPED_MUL) code.multiply(reg, homes[it.b]);
		else if (it.constant) code.alu_constant(operations[it.typed], reg, (int)it.value);
		else code.alu(operations[it.typed], reg, homes[it.b]);
	}

	bool is_logic = it.typed == TYPED_BIT_AND || it.typed == TYPED_BIT_OR || it.typed == TYPED_BIT_XOR;
	if (!is_logic && kind_size(it.kind) < 8) code.extend(reg, reg, it.kind);
	save(it.r, reg);
}

void NativeGenerator::generate_shift(const NativeInstruction& it) {
	bool is_left = it.typed == TYPED_SHIFT_LEFT;
	bool is_signed = is_signed_kind(it.kind);
	Reg reg = target(it.r, RAX);

	if (!it.constant) code.move(RCX, homes[it.b]); //count can be only in cl
	code.move(reg, homes[it.a]);
	if (!it.constant) code.shift_by_cl(reg, is_left, is_signed);
	else if (is_left) code.shift_left(reg, (int)it.value & 63);
	else code.shift_right(reg, (int)it.value & 63, is_signed);

	if (is_left && kind_size(it.kind) < 8) code.extend(reg, reg, it.kind);
	save(it.r, reg);
}

//Number for multiplying, upper half of the result is moved by shift. See Hacker's Delight, chapter 10
struct Magic {
	unsigned long long number;
	int shift;
	bool is_bigger;		//number should have one more bit
};

static Magic signed_magic(long long divisor) {
	const unsigned long long limit = 1ULL << 63;
	unsigned long long size = divisor < 0 ? 0 - (unsigned long long)divisor : (unsigned long long)divisor;
	unsigned long long t = limit + ((unsigned long long)divisor >> 63);
	unsigned long long max = t - 1 - t % size;
	unsigned long long q1 = limit / max, r1 = limit - q1 * max;
	unsigned long long q2 = limit / size, r2 = limit - q2 * size;
	unsigned long long delta;
	int bits = 63;
	do {
		bits++;
		q1 *= 2; r1 *= 2;
		if (r1 >= max) { q1++; r1 -= max; }
		q2 *= 2; r2 *= 2;
		if (r2 >= size) { q2++; r2 -= size; }
		delta = size - r2;
	} while (q1 < delta || (q1 == delta && r1 == 0));
	unsigned long long number = q2 + 1;
	return { divisor < 0 ? 0 - number : number, bits - 64, false };
}

static Magic unsigned_magic(unsigned long long divisor) {
	const unsigned long long limit = 1ULL << 63;
	bool is_bigger = false;
	unsigned long long max = ~0ULL - (0 - divisor) % divisor;
	unsigned long long q1 = limit / max, r1 = limit - q1 * max;
	unsigned long long q2 = (limit - 1) / divisor, r2 = (limit - 1) - q2 * divisor;
	unsigned long long delta;
	int bits = 63;
	do {
		bits++;
		if (r1 >= max - r1) { q1 = 2 * q1 + 1; r1 = 2 * r1 - max; }
		else { q1 *= 2; r1 *= 2; }
		if (r2 + 1 >= divisor - r2) {
			if (q2 >= limit - 1) is_bigger = true;
			q2 = 2 * q2 + 1;
			r2 = 2 * r2 + 1 - divisor;
		}
		else {
			if (q2 >= limit) is_bigger = true;
			q2 *= 2;
			r2 = 2 * r2 + 1;
		}
		delta = divisor - 1 - r2;
	} while (bits < 128 && (q1 < delta || (q1 == delta && r1 == 0)));
	return { q2 + 1, bits - 64, is_bigger };
}

//Multiplying is many times faster. Result is in rax
void NativeGenerator::divide_by_constant(const NativeInstruction& it) {
	auto& number = homes[it.a];
	bool is_signed = is_signed_kind(it.kind);
	if (it.kind == KIND_U64) {
		auto magic = unsigned_magic((unsigned long long)it.value);
		code.constant(RAX, (long long)magic.number);
		code.multiply_high(number, false);
		if (magic.is_bigger) {
			code.move(RAX, number);
			code.alu(ALU_SUB, RAX, RDX);
			code.shift_right(RAX, 1, false);
			code.alu(ALU_ADD, RDX, RAX);
			magic.shift--;
		}
		if (magic.shift > 0) code.shift_right(RDX, magic.shift, false);
	}
	else { //smaller unsigned numbers are never negative here
		auto magic = signed_magic(it.value);
		code.constant(RAX, (long long)magic.number);
		code.multiply_high(number, true);
		if (it.value > 0 && (long long)magic.number < 0) code.alu(ALU_ADD, RDX, number);
		if (it.value < 0 && (long long)magic.number > 0) code.alu(ALU_SUB, RDX, number);
		if (magic.shift > 0) code.shift_right(RDX, magic.shift, true);
		if (is_signed) { //rounding is always to zero
			code.move(RAX, RDX);
			code.shift_right(RAX, 63, false);
			code.alu(ALU_ADD, RDX, RAX);
		}
	}

	if (it.typed == TYPED_DIV) {
		code.move(RAX, RDX);
		return;
	}
	code.multiply(RDX, RDX, (int)it.value); //constants in instructions have at most 32 bits
	code.move(RAX, number);
	code.alu(ALU_SUB, RAX, RDX);
}

void NativeGenerator::generate_division(const NativeInstruction& it) {
	bool is_signed = is_signed_kind(it.kind);
	bool is_division = it.typed == TYPED_DIV;
	bool is_wide = kind_size(it.kind) == 8;

	code.move(RAX, homes[it.a]);
	if (it.constant && it.value > 0 && (it.value & (it.value - 1)) == 0) { //power of two
		int bits = 0;
		while ((1LL << bits) < it.value) bits++;
		if (is_signed && bits > 0) { //rounding is always to zero
			code.sign_to_rdx();
			code.shift_right(RDX, 64 - bits, false);
			code.alu(ALU_ADD, RAX, RDX);
		}
		if (is_division) { if (bits > 0) code.shift_right(RAX, bits, is_signed); }
		else {
			code.alu_constant(ALU_AND, RAX, (int)(it.value - 1));
			if (is_signed && bits > 0) code.alu(ALU_SUB, RAX, RDX);
		}
		save(it.r, RAX);
		return;
	}

	if (it.constant && it.value != -1) {
		divide_by_constant(it);
		save(it.r, RAX);
		return;
	}

	if (it.constant) code.constant(RCX, it.value);
	else {
		code.move(RCX, homes[it.b]);
		code.test(RCX);
		code.jump_if(IF_EQUAL, error(it, "Division by zero"));
	}

	int end = code.new_label();
	if (is_signed && (!it.constant || it.value == -1) && !platform.is_arm) { //the smallest number / -1 is error for the processor
		int normal = code.new_label();
		code.compare(RCX, -1);
		code.jump_if(IF_NOT_EQUAL, normal);
		if (is_division) code.negate(RAX);
		else code.zero(RDX);
		code.jump(end);
		code.set_label(normal);
	}
	if (is_wide && !platform.is_arm) { //division of small numbers is much faster
		int is_big = code.new_label();
		code.move(RDX, RAX);
		code.alu(ALU_OR, RDX, RCX);
		code.shift_right(RDX, 32, false);
		code.jump_if(IF_NOT_EQUAL, is_big);
		code.divide(RCX, false, false);
		code.jump(end);
		code.set_label(is_big);
	}
	code.divide(RCX, is_signed, is_wide);
	code.set_label(end);

	Reg result = is_division ? RAX : RDX;
	if (!is_wide) code.extend(result, result, it.kind);
	save(it.r, result);
}

void NativeGenerator::generate_comparison(const NativeInstruction& it) {
	if (is_float_kind(it.kind)) {
		bool is_double = it.kind == KIND_F64;
		code.load_float(0, homes[it.a], is_double);
		code.load_float(1, homes[it.b], is_double);
		if (it.typed == TYPED_LT || it.typed == TYPED_LE) {
			code.compare_float(1, 0, is_double); //in this order is comparison with NaN false
			if (platform.is_arm) condition = it.typed == TYPED_LT ? IF_GREATER : IF_NOT_LESS;
			else condition = it.typed == TYPED_LT ? IF_ABOVE : IF_NOT_BELOW;
		}
		else {
			bool is_equal = it.typed == TYPED_EQ;
			code.compare_float(0, 1, is_double);
			code.set_if(is_equal ? IF_NOT_PARITY : IF_PARITY, RCX);
			code.compare_float(0, 1, is_double);
			code.set_if(is_equal ? IF_EQUAL : IF_NOT_EQUAL, RAX);
			code.alu(is_equal ? ALU_AND : ALU_OR, RAX, RCX);
			save(it.r, RAX);
			return;
		}
	}
	else {
		if (it.constant) code.compare(homes[it.a], (int)it.value);
		else code.alu(ALU_CMP, load(it.a, RAX), homes[it.b]);
		bool is_signed = is_signed_kind(it.kind);
		condition = it.typed == TYPED_EQ ? IF_EQUAL : it.typed == TYPED_NE ? IF_NOT_EQUAL
			: it.typed == TYPED_LT ? (is_signed ? IF_LESS : IF_BELOW) : (is_signed ? IF_NOT_GREATER : IF_NOT_ABOVE);
	}
	if (it.fused) return;
	code.set_if(condition, RAX);
	save(it.r, RAX);
}

void NativeGenerator::generate_float(const NativeInstruction& it) {
	bool is_double = it.kind == KIND_F64;
	if (it.typed == TYPED_FROM_INT) code.int_to_float(0, load(it.a, RAX), is_double);
	else {
		int opcode = it.typed == TYPED_ADD ? 0x58 : it.typed == TYPED_SUB ? 0x5C : it.typed == TYPED_MUL ? 0x59 : 0x5E;
		code.load_float(0, homes[it.a], is_double);
		code.load_float(1, homes[it.b], is_double);
		code.float_operation(opcode, 0, 1, is_double);
	}
	Reg reg = target(it.r, RAX);
	code.store_float(reg, 0, is_double);
	save(it.r, reg);
}

void NativeGenerator::generate_from_float(const NativeInstruction& it) {
	bool is_double = it.typed == TYPED_FROM_F64;
	code.load_float(0, homes[it.a], is_double);
	if (is_float_kind(it.kind)) {
		if (is_double != (it.kind == KIND_F64)) code.change_float(0, 0, is_double);
		Reg reg = target(it.r, RAX);
		code.store_float(reg, 0, it.kind == KIND_F64);
		save(it.r, reg);
		return;
	}
	code.float_to_int(RAX, 0, is_double);
	if (it.kind == KIND_U64) { //instruction is only for signed numbers
		int end = code.new_label();
		code.constant(RCX, is_double ? 0x43E0000000000000 : 0x5F000000); //2^63
		code.load_float(1, RCX, is_double);
		code.compare_float(0, 1, is_double);
		code.jump_if(platform.is_arm ? IF_LESS : IF_BELOW, end); //also for NaN
		code.float_operation(0x5C, 0, 1, is_double);
		code.float_to_int(RAX, 0, is_double);
		code.constant(RCX, LLONG_MIN);
		code.alu(ALU_XOR, RAX, RCX);
		code.set_label(end);
	}
	else if (it.kind != KIND_S64) code.extend(RAX, RAX, it.kind);
	save(it.r, RAX);
}
