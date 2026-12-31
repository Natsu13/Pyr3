#pragma once
#include "Assembler.h"

//Writes instructions of x64 processor
class X64Assembler : public Assembler {
private:
	void byte(int value) { image.code += (char)value; }
	void number(long long value, int size) { image.code.append((const char*)&value, size); }
	void label_distance(int label);
	static int float_prefix(bool is_double) { return is_double ? PREFIX_F2 : PREFIX_F3; }
public:
	enum Flags { WIDE = 1, PREFIX_66 = 2, PREFIX_F3 = 4, TWO_BYTES = 8, BYTE_REGISTERS = 16, PREFIX_F2 = 32 };
	void instruction(int opcode, int reg, const Operand& operand, int flags = WIDE, int immediate_size = 0, long long immediate = 0);

	X64Assembler(NativeImage& image) : Assembler(image) {}
	void finish_labels();

	void move(Reg to, const Operand& from) {
		if (to >= FLOATS || from.is_float()) move_float(to, from);
		else if (!from.is(to)) instruction(0x8B, to, from);
	}
	void move32(Reg to, const Operand& from) { instruction(0x8B, to, from, 0); }
	void store(const Operand& to, Reg from, int size = 8);
	void store_constant(const Operand& to, long long value, int size = 8);
	void constant(Reg to, long long value);
	void instruction_constant(Reg to, long long value) { if (value == 0) instruction(0xC7, 0, to, WIDE, 4, 0); else constant(to, value); }	//it doesn't change flags
	void big_constant(Reg to) { constant(to, LLONG_MAX); }
	void address(Reg to, const Operand& from) { instruction(0x8D, to, from); }
	void address_of_label(Reg to, int label);
	void extend(Reg to, const Operand& from, ValueKind kind);	//from this kind to 64 bits

	void alu(AluOperation operation, Reg to, const Operand& from) { instruction(operation * 8 + 3, to, from); }
	void alu_constant(AluOperation operation, const Operand& to, int value);
	void zero(Reg reg) { instruction(ALU_XOR * 8 + 3, reg, reg, 0); }
	void multiply(Reg to, const Operand& from) { instruction(0xAF, to, from, WIDE | TWO_BYTES); }
	void multiply(Reg to, const Operand& from, int value);
	void shift_left(Reg reg, int count) { instruction(0xC1, 4, reg, WIDE, 1, count); }
	void shift_right(Reg reg, int count, bool is_signed) { instruction(0xC1, is_signed ? 7 : 5, reg, WIDE, 1, count); }
	void shift_by_cl(Reg reg, bool is_left, bool is_signed) { instruction(0xD3, is_left ? 4 : is_signed ? 7 : 5, reg); }
	void negate(Reg reg) { instruction(0xF7, 3, reg); }
	void divide(Reg by, bool is_signed, bool wide);				//rax / by, rest is in rdx
	void sign_to_rdx();
	void multiply_high(const Operand& by, bool is_signed) { instruction(0xF7, is_signed ? 5 : 4, by); }	//rax * by, upper half is in rdx
	void test(Reg reg) { instruction(0x85, reg, reg); }
	void compare(const Operand& left, int value);
	void set_if(Condition condition, Reg to);					//0 or 1

	void jump(int label) { byte(0xE9); label_distance(label); }
	void jump_if(Condition condition, int label) { byte(0x0F); byte(0x80 + condition); label_distance(label); }
	void call(int label) { byte(0xE8); label_distance(label); }
	void call(Reg address) { instruction(0xFF, 2, address, 0); }
	void call(Symbol import) { instruction(0xFF, 2, import, 0); }
	void push(Reg reg) { if (reg >= R8) byte(0x41); byte(0x50 + (reg & 7)); }
	void pop(Reg reg) { if (reg >= R8) byte(0x41); byte(0x58 + (reg & 7)); }
	void open_frame(int size) { alu_constant(ALU_SUB, RSP, size); }
	void close_frame(int size) { alu_constant(ALU_ADD, RSP, size); }
	void ret() { byte(0xC3); }
	void system_call() { byte(0x0F); byte(0x05); }
	void trap() { byte(0xCC); }
	void repeat_copy(bool backward);
	void repeat_zero() { byte(0xF3); byte(0xAA); }

	//float and double, xmm registers are only numbers
	void load_float(int to, const Operand& from, bool is_double) {
		if (!from.is_float()) instruction(0x6E, to, from, PREFIX_66 | TWO_BYTES | (is_double ? WIDE : 0));
		else if (from.reg - FLOATS != to) instruction(0x28, to, (Reg)(from.reg - FLOATS), TWO_BYTES);
	}
	void store_float(const Operand& to, int from, bool is_double) { instruction(0x7E, from, to, PREFIX_66 | TWO_BYTES | (is_double ? WIDE : 0)); }
	void zero_float(int reg) { instruction(0x57, reg, (Reg)reg, TWO_BYTES); }
	void save_float(int reg, int offset) { instruction(0x11, reg, Operand(RSP, offset), TWO_BYTES); }
	void restore_float(int reg, int offset) { instruction(0x10, reg, Operand(RSP, offset), TWO_BYTES); }
	void float_operation(int opcode, int to, int from, bool is_double) { instruction(opcode, to, (Reg)from, float_prefix(is_double) | TWO_BYTES); }
	void compare_float(int left, int right, bool is_double) { instruction(0x2E, left, (Reg)right, TWO_BYTES | (is_double ? PREFIX_66 : 0)); }
	void float_to_int(Reg to, int from, bool is_double) { instruction(0x2C, to, (Reg)from, float_prefix(is_double) | TWO_BYTES | WIDE); }
	void int_to_float(int to, Reg from, bool is_double);
	void change_float(int to, int from, bool from_double) {
		zero_float(to);	//without it the processor waits for the old value and its upper half would stay there
		instruction(0x5A, to, (Reg)from, float_prefix(from_double) | TWO_BYTES);
	}	//to the other size
};
