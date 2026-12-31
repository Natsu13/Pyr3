#include "X64Assembler.h"

void X64Assembler::instruction(int opcode, int reg, const Operand& operand, int flags, int immediate_size, long long immediate) {
	if (flags & PREFIX_66) byte(0x66);
	if (flags & PREFIX_F3) byte(0xF3);
	if (flags & PREFIX_F2) byte(0xF2);

	Reg base = operand.is_register() ? operand.reg : operand.base;
	int rex = (flags & WIDE ? 8 : 0) | (reg >= 8 ? 4 : 0) | (operand.index >= 8 ? 2 : 0) | (base >= 8 ? 1 : 0);
	bool is_low_byte = (flags & BYTE_REGISTERS) && (reg >= 4 || (operand.is_register() && operand.reg >= 4)); //otherwise it would be ah, ch...
	if (rex != 0 || is_low_byte) byte(0x40 | rex);
	if (flags & TWO_BYTES) byte(0x0F);
	byte(opcode);

	int field = (reg & 7) << 3;
	if (operand.is_register()) byte(0xC0 | field | (operand.reg & 7));
	else if (operand.is_symbol) {
		byte(field | 5);
		image.relocations.push_back({ SECTION_CODE, position(), operand.symbol, false, immediate_size });
		number(0, 4);
	}
	else {
		int mode = operand.offset == 0 && (base & 7) != RBP ? 0 : operand.offset == (int8_t)operand.offset ? 1 : 2;
		if (operand.index != NO_REG || (base & 7) == RSP) {
			int scale = operand.scale == 8 ? 3 : operand.scale == 4 ? 2 : operand.scale == 2 ? 1 : 0;
			int index = operand.index != NO_REG ? operand.index & 7 : 4;
			byte(mode << 6 | field | 4);
			byte(scale << 6 | index << 3 | (base & 7));
		}
		else byte(mode << 6 | field | (base & 7));
		if (mode != 0) number(operand.offset, mode == 1 ? 1 : 4);
	}
	number(immediate, immediate_size);
}

int Assembler::new_label() {
	labels.push_back(-1);
	return (int)labels.size() - 1;
}

void Assembler::set_label(int label) {
	labels[label] = (long long)position();
}

void X64Assembler::label_distance(int label) {
	label_uses.push_back({ position(), label });
	number(0, 4);
}

void X64Assembler::finish_labels() {
	for (auto& it : label_uses) {
		int distance = (int)(labels[it.second] - (long long)it.first - 4);
		memcpy(&image.code[it.first], &distance, 4);
	}
	label_uses.clear();
}

void X64Assembler::address_of_label(Reg to, int label) {
	byte(to >= 8 ? 0x4C : 0x48);
	byte(0x8D);
	byte((to & 7) << 3 | 5);
	label_distance(label);
}

void X64Assembler::store(const Operand& to, Reg from, int size) {
	if (to.is_register()) return move(to.reg, from);
	if (from >= FLOATS) return store_float(to, from - FLOATS, size == 8);
	instruction(size == 1 ? 0x88 : 0x89, from, to, size == 8 ? WIDE : size == 2 ? PREFIX_66 : size == 1 ? BYTE_REGISTERS : 0);
}

void X64Assembler::store_constant(const Operand& to, long long value, int size) {
	instruction(size == 1 ? 0xC6 : 0xC7, 0, to, size == 8 ? WIDE : size == 2 ? PREFIX_66 : 0, min(size, 4), value);
}

void X64Assembler::constant(Reg to, long long value) {
	if (value == 0) zero(to);
	else if (value == (int)value && value < 0) instruction(0xC7, 0, to, WIDE, 4, value);
	else {
		bool is_big = value != (long long)(uint32_t)value;
		if (is_big || to >= 8) byte((is_big ? 0x48 : 0x40) | (to >= 8 ? 1 : 0));
		byte(0xB8 + (to & 7));
		number(value, is_big ? 8 : 4);
	}
}

void X64Assembler::extend(Reg to, const Operand& from, ValueKind kind) {
	switch (kind) {
	case KIND_S8:	instruction(0xBE, to, from, WIDE | TWO_BYTES); break;
	case KIND_S16:	instruction(0xBF, to, from, WIDE | TWO_BYTES); break;
	case KIND_S32:	instruction(0x63, to, from); break;
	case KIND_U8:	instruction(0xB6, to, from, WIDE | TWO_BYTES); break;
	case KIND_U16:	instruction(0xB7, to, from, WIDE | TWO_BYTES); break;
	case KIND_U32:
	case KIND_F32:	move32(to, from); break;
	default:		move(to, from); break;
	}
}

void X64Assembler::alu_constant(AluOperation operation, const Operand& to, int value) {
	bool is_small = value == (int8_t)value;
	instruction(is_small ? 0x83 : 0x81, operation, to, WIDE, is_small ? 1 : 4, value);
}

void X64Assembler::multiply(Reg to, const Operand& from, int value) {
	bool is_small = value == (int8_t)value;
	instruction(is_small ? 0x6B : 0x69, to, from, WIDE, is_small ? 1 : 4, value);
}

void X64Assembler::divide(Reg by, bool is_signed, bool wide) {
	if (is_signed && wide) sign_to_rdx();
	else if (is_signed) byte(0x99);
	else zero(RDX);
	instruction(0xF7, is_signed ? 7 : 6, by, wide ? WIDE : 0);
}

void X64Assembler::sign_to_rdx() {
	byte(0x48);
	byte(0x99);
}

void X64Assembler::compare(const Operand& left, int value) {
	if (value == 0 && left.is_register()) test(left.reg);
	else alu_constant(ALU_CMP, left, value);
}

void X64Assembler::set_if(Condition condition, Reg to) {
	instruction(0x90 + condition, 0, to, TWO_BYTES | BYTE_REGISTERS);
	instruction(0xB6, to, to, TWO_BYTES | BYTE_REGISTERS);
}

void X64Assembler::repeat_copy(bool backward) {
	if (backward) byte(0xFD);
	byte(0xF3);
	byte(0xA4);
	if (backward) byte(0xFC);
}

void X64Assembler::int_to_float(int to, Reg from, bool is_double) {
	zero_float(to); //without it the processor waits for the old value
	instruction(0x2A, to, from, float_prefix(is_double) | TWO_BYTES | WIDE);
}
