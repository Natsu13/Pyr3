#include "Arm64Assembler.h"

//Arguments of our procedures are the same as for C, rax is the register with number of system call. Registers which stay the same after a call are from x19
int Arm64Assembler::register_number(Reg reg) {
	//							rax rcx rdx rbx rsp rbp rsi rdi r8 r9 r10 r11 r12 r13 r14 r15
	static const int numbers[] = { 8, 0, 1, 19, 31, 26, 20, 21, 2, 3, 4, 5, 22, 23, 24, 25, 6, 7 };
	return numbers[reg];
}

int Arm64Assembler::condition_number(Condition condition) {
	static const int numbers[] = { -1, -1, 3, 2, 0, 1, 9, 8, 4, 5, 6, 7, 11, 10, 13, 12 };
	return numbers[condition];
}

void Arm64Assembler::word(unsigned instruction) {
	image.code.append((const char*)&instruction, 4);
}

//It's composed from parts with 16 bits
void Arm64Assembler::number(int to, long long value) {
	int zeros = 0, ones = 0;
	for (int i = 0; i < 4; i++) {
		int part = value >> i * 16 & 0xFFFF;
		zeros += part == 0;
		ones += part == 0xFFFF;
	}
	bool is_negative = ones > zeros;
	int skipped = is_negative ? 0xFFFF : 0;
	bool is_first = true;
	for (int i = 0; i < 4; i++) {
		int part = value >> i * 16 & 0xFFFF;
		if (part == skipped) continue;
		if (!is_first) word(0xF2800000 | i << 21 | part << 5 | to);
		else if (is_negative) word(0x92800000 | i << 21 | (part ^ 0xFFFF) << 5 | to);
		else word(0xD2800000 | i << 21 | part << 5 | to);
		is_first = false;
	}
	if (is_first) word((is_negative ? 0x92800000 : 0xD2800000) | to);
}

void Arm64Assembler::add_number(int to, int from, long long value) {
	unsigned opcode = value < 0 ? 0xD1000000 : 0x91000000;
	long long size = value < 0 ? -value : value;
	if (size < 4096) word(opcode | (int)size << 10 | from << 5 | to);
	else if (size < 1 << 24 && size % 4096 == 0) word(opcode | 1 << 22 | (int)(size / 4096) << 10 | from << 5 | to);
	else {
		number(ADDRESS, size);
		three(value < 0 ? 0xCB206000 : 0x8B206000, to, from, ADDRESS); //this form can work also with the stack
	}
}

void Arm64Assembler::address_of_symbol(int to, Symbol symbol) {
	image.relocations.push_back({ SECTION_CODE, position(), symbol, false, 0 });
	word(0x90000000 | to);
	word(0x91000000 | to << 5 | to);
}

int Arm64Assembler::base_of(const Operand& operand, long long* offset) {
	*offset = operand.is_symbol ? 0 : operand.offset;
	if (!operand.is_symbol) return register_number(operand.base);
	address_of_symbol(ADDRESS, operand.symbol);
	return ADDRESS;
}

//Opcode is for offset from register without the size
void Arm64Assembler::place(unsigned opcode, int size, int reg, int base, long long offset) {
	int bits = size == 8 ? 3 : size == 4 ? 2 : size == 2 ? 1 : 0;
	opcode |= (unsigned)bits << 30 | base << 5 | reg;
	if (offset >= 0 && offset % size == 0 && offset / size < 4096) word(opcode | 0x01000000 | (int)(offset / size) << 10);
	else if (offset >= -256 && offset < 256) word(opcode | ((int)offset & 0x1FF) << 12);
	else {
		number(ADDRESS, offset);
		word(opcode | 0x00206800 | ADDRESS << 16);
	}
}

void Arm64Assembler::memory(bool is_load, int size, bool is_signed, bool is_float, int reg, const Operand& operand) {
	long long offset;
	int base = base_of(operand, &offset);
	place(0x38000000 | (is_float ? 1 << 26 : 0) | (!is_load ? 0 : is_signed ? 2 << 22 : 1 << 22), size, reg, base, offset);
}

int Arm64Assembler::value_of(const Operand& operand) {
	if (operand.is_register()) return register_number(operand.reg);
	memory(true, 8, false, false, VALUE, operand);
	return VALUE;
}

// ---------------------------------------------------------------- labels

void Arm64Assembler::label_jump(unsigned opcode, int label) {
	label_uses.push_back({ position(), label });
	word(opcode);
}

void Arm64Assembler::finish_labels() {
	for (auto& it : label_uses) {
		unsigned opcode;
		memcpy(&opcode, &image.code[it.first], 4);
		long long target = labels[it.second];
		if ((opcode & 0x9F000000) == 0x90000000) { //address
			image.relocations.push_back({ SECTION_CODE, it.first, { SECTION_CODE, (size_t)target }, false, 0 });
			continue;
		}
		int distance = (int)(target - (long long)it.first) / 4;
		if ((opcode & 0x7C000000) == 0x14000000) opcode |= distance & 0x3FFFFFF;
		else {
			if (distance < -(1 << 18) || distance >= 1 << 18) {
				printf("Procedure is too big for ARM64\n");
				exit(2);
			}
			opcode |= (distance & 0x7FFFF) << 5;
		}
		memcpy(&image.code[it.first], &opcode, 4);
	}
	label_uses.clear();
}

void Arm64Assembler::address_of_label(Reg to, int label) {
	int reg = register_number(to);
	label_jump(0x90000000 | reg, label);
	word(0x91000000 | reg << 5 | reg);
}

// ---------------------------------------------------------------- moving

void Arm64Assembler::move(Reg to, const Operand& from) {
	if (to >= FLOATS || from.is_float()) return move_float(to, from);
	if (from.is(to)) return;
	int reg = register_number(to);
	if (!from.is_register()) memory(true, 8, false, false, reg, from);
	else if (from.reg == RSP || to == RSP) add_number(reg, register_number(from.reg), 0);
	else three(0xAA000000, reg, ZERO, register_number(from.reg));
}

void Arm64Assembler::store(const Operand& to, Reg from, int size) {
	if (to.is_register()) return move(to.reg, from);
	if (from >= FLOATS) return store_float(to, from - FLOATS, size == 8);
	memory(false, size, false, false, register_number(from), to);
}

void Arm64Assembler::store_constant(const Operand& to, long long value, int size) {
	if (value != 0) number(VALUE, value);
	memory(false, size, false, false, value != 0 ? VALUE : ZERO, to);
}

void Arm64Assembler::big_constant(Reg to) {
	word(0x58000040 | register_number(to));		//from the place behind the next instruction
	word(0x14000003);
	image.code.append(8, 0);
}

void Arm64Assembler::address(Reg to, const Operand& from) {
	int reg = register_number(to);
	if (from.is_symbol) return address_of_symbol(reg, from.symbol);
	int base = register_number(from.base);
	if (from.index != NO_REG) {
		int shift = from.scale == 8 ? 3 : from.scale == 4 ? 2 : from.scale == 2 ? 1 : 0;
		three(0x8B000000 | shift << 10, reg, base, register_number(from.index));
		base = reg;
		if (from.offset == 0) return;
	}
	add_number(reg, base, from.offset);
}

void Arm64Assembler::extend(Reg to, const Operand& from, ValueKind kind) {
	int size = kind_size(kind);
	int reg = register_number(to);
	if (!from.is_register()) return memory(true, size, size < 8 && is_signed_kind(kind), false, reg, from);
	int other = register_number(from.reg);
	switch (kind) {
	case KIND_S8:	word(0x93401C00 | other << 5 | reg); break;
	case KIND_S16:	word(0x93403C00 | other << 5 | reg); break;
	case KIND_S32:	word(0x93407C00 | other << 5 | reg); break;
	case KIND_U8:	word(0x53001C00 | other << 5 | reg); break;
	case KIND_U16:	word(0x53003C00 | other << 5 | reg); break;
	case KIND_U32:
	case KIND_F32:	three(0x2A000000, reg, ZERO, other); break;
	default:		move(to, from); break;
	}
}

//Address on the stack where is the procedure called from is always 8 bytes under the end of the frame. The stack is changed twice, runtime.pyr knows about it
void Arm64Assembler::open_frame(int size) {
	word(0xA9BF7BFF);	//stp xzr, x30, [sp, -16]!
	if (size > 8) add_number(STACK, STACK, 8 - size);
}

void Arm64Assembler::close_frame(int size) {
	if (size > 8) add_number(STACK, STACK, size - 8);
	word(0xA8C17BFF);	//ldp xzr, x30, [sp], 16
}

void Arm64Assembler::call(Symbol import) {
	memory(true, 8, false, false, ADDRESS, import);
	word(0xD63F0000 | ADDRESS << 5);
}

//They can overlap
void Arm64Assembler::copy_block(Reg from, Reg to, int size) {
	int source = register_number(from), target = register_number(to), count = register_number(RCX);
	int backward = new_label(), end = new_label();
	number(count, size);
	three(0xCB000000, VALUE, target, source);
	three(0xEB000000, ZERO, VALUE, count);
	jump_if(IF_BELOW, backward);

	auto copy = [&](bool is_backward) {
		auto parts = [&]() {
			int rest = size % 16;
			for (int part : { 8, 4, 2, 1 }) {
				if (!(rest & part)) continue;
				int offset = is_backward ? -part & 0x1FF : part;
				unsigned opcode = (part == 8 ? 3u : part == 4 ? 2u : part == 2 ? 1u : 0u) << 30 | 0x38000000 | offset << 12 | (is_backward ? 0xC00 : 0x400) | VALUE;
				word(opcode | 1 << 22 | source << 5);
				word(opcode | target << 5);
			}
		};
		if (is_backward) {
			add_number(source, source, size);
			add_number(target, target, size);
		}
		number(count, size / 16);
		int loop = new_label();
		set_label(loop);
		unsigned opcode = is_backward ? 0xA9BF0000 : 0xA8810000;
		word(opcode | 1 << 22 | VALUE << 10 | source << 5 | ADDRESS);
		word(opcode | VALUE << 10 | target << 5 | ADDRESS);
		word(0xF1000400 | count << 5 | count);
		jump_if(IF_NOT_EQUAL, loop);
		parts();
	};
	copy(false);
	jump(end);
	set_label(backward);
	copy(true);
	set_label(end);
}

void Arm64Assembler::zero_block(Reg to, int size) {
	int target = register_number(to), count = register_number(RCX);
	number(count, size / 16);
	int loop = new_label();
	set_label(loop);
	word(0xA8810000 | ZERO << 10 | target << 5 | ZERO);
	word(0xF1000400 | count << 5 | count);
	jump_if(IF_NOT_EQUAL, loop);
	int offset = 0;
	for (int part : { 8, 4, 2, 1 }) {
		if (!(size % 16 & part)) continue;
		store_constant(Operand(to, offset), 0, part);
		offset += part;
	}
}

// ---------------------------------------------------------------- counting

void Arm64Assembler::alu(AluOperation operation, Reg to, const Operand& from) {
	static const unsigned opcodes[] = { 0x8B000000, 0xAA000000, 0, 0, 0x8A000000, 0xCB000000, 0xCA000000, 0xEB000000 };
	three(opcodes[operation], operation == ALU_CMP ? ZERO : register_number(to), register_number(to), value_of(from));
}

void Arm64Assembler::alu_constant(AluOperation operation, const Operand& to, int value) {
	int reg = value_of(to);
	if (operation == ALU_ADD || operation == ALU_SUB) return add_number(reg, reg, operation == ALU_ADD ? value : -(long long)value);
	if (operation == ALU_CMP && value > -4096 && value < 4096) {
		word((value < 0 ? 0xB100001F : 0xF100001F) | abs(value) << 10 | reg << 5);
		return;
	}
	number(ADDRESS, value);
	static const unsigned opcodes[] = { 0, 0xAA000000, 0, 0, 0x8A000000, 0, 0xCA000000, 0xEB000000 };
	three(opcodes[operation], operation == ALU_CMP ? ZERO : reg, reg, ADDRESS);
}

void Arm64Assembler::multiply(Reg to, const Operand& from, int value) {
	int reg = value_of(from);
	number(ADDRESS, value);
	three(0x9B007C00, register_number(to), reg, ADDRESS);
}

void Arm64Assembler::shift_left(Reg reg, int count) {
	int number = register_number(reg);
	word(0xD3400000 | (64 - count & 63) << 16 | (63 - count) << 10 | number << 5 | number);
}

void Arm64Assembler::shift_right(Reg reg, int count, bool is_signed) {
	int number = register_number(reg);
	word((is_signed ? 0x9340FC00 : 0xD340FC00) | count << 16 | number << 5 | number);
}

void Arm64Assembler::shift_by_cl(Reg reg, bool is_left, bool is_signed) {
	int number = register_number(reg);
	three(is_left ? 0x9AC02000 : is_signed ? 0x9AC02800 : 0x9AC02400, number, number, register_number(RCX));
}

//Smaller numbers are already extended, so it's always for 64 bits. Nothing is error for the processor
void Arm64Assembler::divide(Reg by, bool is_signed, bool) {
	int number = register_number(RAX);
	three(is_signed ? 0x9AC00C00 : 0x9AC00800, VALUE, number, register_number(by));
	word(0x9B008000 | register_number(by) << 16 | number << 10 | VALUE << 5 | register_number(RDX));
	three(0xAA000000, number, ZERO, VALUE);
}

void Arm64Assembler::sign_to_rdx() {
	word(0x9340FC00 | 63 << 16 | register_number(RAX) << 5 | register_number(RDX));
}

void Arm64Assembler::multiply_high(const Operand& by, bool is_signed) {
	int other = value_of(by);
	three(is_signed ? 0x9B407C00 : 0x9BC07C00, register_number(RDX), register_number(RAX), other);
}

void Arm64Assembler::set_if(Condition condition, Reg to) {
	word(0x9A9F07E0 | (condition_number(condition) ^ 1) << 12 | register_number(to));
}

// ---------------------------------------------------------------- float and double

void Arm64Assembler::load_float(int to, const Operand& from, bool is_double) {
	if (from.is_float()) {
		if (from.reg - FLOATS != to) word(0x1E604000 | (from.reg - FLOATS) << 5 | to);
	}
	else if (from.is_register()) word((is_double ? 0x9E670000 : 0x1E270000) | register_number(from.reg) << 5 | to);
	else memory(true, is_double ? 8 : 4, false, true, to, from);
}

void Arm64Assembler::store_float(const Operand& to, int from, bool is_double) {
	if (to.is_register()) word((is_double ? 0x9E660000 : 0x1E260000) | from << 5 | register_number(to.reg));
	else memory(false, is_double ? 8 : 4, false, true, from, to);
}

void Arm64Assembler::float_operation(int opcode, int to, int from, bool is_double) {
	unsigned operation = opcode == 0x58 ? 0x1E202800 : opcode == 0x5C ? 0x1E203800 : opcode == 0x59 ? 0x1E200800 : 0x1E201800;
	three(operation | (is_double ? 1 << 22 : 0), to, to, from);
}

//The instruction gives the nearest number when it doesn't fit, the result must be the same as on x64
void Arm64Assembler::float_to_int(Reg to, int from, bool is_double) {
	const int LIMIT = 31;
	int reg = register_number(to);
	number(ADDRESS, is_double ? 0x43E0000000000000 : 0x5F000000);	//2^63
	word((is_double ? 0x9E670000 : 0x1E270000) | ADDRESS << 5 | LIMIT);
	number(VALUE, LLONG_MIN);
	word((is_double ? 0x9E780000 : 0x9E380000) | from << 5 | reg);
	compare_float(from, LIMIT, is_double);
	word(0x9A804000 | VALUE << 16 | reg << 5 | reg);
}
