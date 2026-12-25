#pragma once
#include "NativeImage.h"

enum Reg { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15, NO_REG = -1 };

//Register or place in memory
struct Operand {
	Reg reg = NO_REG;		//value is in the register
	Reg base = NO_REG;		//otherwise [base + index * scale + offset]
	Reg index = NO_REG;
	int scale = 1;
	int offset = 0;
	bool is_symbol = false;	//or address of symbol
	Symbol symbol = {};

	Operand(Reg reg) : reg(reg) {}
	Operand(Reg base, int offset) : base(base), offset(offset) {}
	Operand(Reg base, Reg index, int scale, int offset = 0) : base(base), index(index), scale(scale), offset(offset) {}
	Operand(Symbol symbol) : is_symbol(true), symbol(symbol) {}
	bool is(Reg other) const { return reg == other && reg != NO_REG; }
	bool is_register() const { return reg != NO_REG; }
};

enum AluOperation { ALU_ADD, ALU_OR, ALU_AND = 4, ALU_SUB, ALU_XOR, ALU_CMP };
//The opposite condition has the lowest bit changed
enum Condition { IF_BELOW = 2, IF_NOT_BELOW, IF_EQUAL, IF_NOT_EQUAL, IF_NOT_ABOVE, IF_ABOVE, IF_SIGN, IF_NOT_SIGN,
	IF_PARITY, IF_NOT_PARITY, IF_LESS, IF_NOT_LESS, IF_NOT_GREATER, IF_GREATER };

//Writes instructions of x64 processor
class X64Assembler {
private:
	NativeImage& image;
	vector<long long> labels;
	vector<pair<size_t, int>> label_uses;

	void byte(int value) { image.code += (char)value; }
	void number(long long value, int size) { image.code.append((const char*)&value, size); }
	void label_distance(int label);
	static int float_prefix(bool is_double) { return is_double ? PREFIX_F2 : PREFIX_F3; }
public:
	enum Flags { WIDE = 1, PREFIX_66 = 2, PREFIX_F3 = 4, TWO_BYTES = 8, BYTE_REGISTERS = 16, PREFIX_F2 = 32 };
	void instruction(int opcode, int reg, const Operand& operand, int flags = WIDE, int immediate_size = 0, long long immediate = 0);

	X64Assembler(NativeImage& image) : image(image) {}
	size_t position() { return image.code.size(); }

	int new_label();
	void set_label(int label);
	bool is_label_set(int label) { return labels[label] >= 0; }
	void finish_labels();
	size_t label_position(int label) { return (size_t)labels[label]; }

	void move(Reg to, const Operand& from) { if (!from.is(to)) instruction(0x8B, to, from); }
	void move32(Reg to, const Operand& from) { instruction(0x8B, to, from, 0); }
	void store(const Operand& to, Reg from, int size = 8);
	void store_constant(const Operand& to, long long value, int size = 8);
	void constant(Reg to, long long value);
	void instruction_constant(Reg to, long long value) { if (value == 0) instruction(0xC7, 0, to, WIDE, 4, 0); else constant(to, value); }	//it doesn't change flags
	void address(Reg to, const Operand& from) { instruction(0x8D, to, from); }
	void address_of_label(Reg to, int label);
	void extend(Reg to, const Operand& from, ValueKind kind);	//from this kind to 64 bits

	void alu(AluOperation operation, Reg to, const Operand& from, bool wide = true) { instruction(operation * 8 + 3, to, from, wide ? WIDE : 0); }
	void alu_constant(AluOperation operation, const Operand& to, int value);
	void zero(Reg reg) { alu(ALU_XOR, reg, reg, false); }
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
	void call(Operand address) { instruction(0xFF, 2, address, 0); }
	void call(Symbol import) { instruction(0xFF, 2, import, 0); }
	void push(Reg reg) { if (reg >= R8) byte(0x41); byte(0x50 + (reg & 7)); }
	void pop(Reg reg) { if (reg >= R8) byte(0x41); byte(0x58 + (reg & 7)); }
	void ret() { byte(0xC3); }
	void system_call() { byte(0x0F); byte(0x05); }
	void trap() { byte(0xCC); }
	void repeat_copy(bool backward);
	void repeat_zero() { byte(0xF3); byte(0xAA); }

	//float and double, xmm registers are only numbers
	void load_float(int to, const Operand& from, bool is_double) { instruction(0x6E, to, from, PREFIX_66 | TWO_BYTES | (is_double ? WIDE : 0)); }
	void store_float(Reg to, int from, bool is_double) { instruction(0x7E, from, to, PREFIX_66 | TWO_BYTES | (is_double ? WIDE : 0)); }
	void float_operation(int opcode, int to, int from, bool is_double) { instruction(opcode, to, (Reg)from, float_prefix(is_double) | TWO_BYTES); }
	void compare_float(int left, int right, bool is_double) { instruction(0x2E, left, (Reg)right, TWO_BYTES | (is_double ? PREFIX_66 : 0)); }
	void float_to_int(Reg to, int from, bool is_double) { instruction(0x2C, to, (Reg)from, float_prefix(is_double) | TWO_BYTES | WIDE); }
	void int_to_float(int to, Reg from, bool is_double);
	void change_float(int to, int from, bool from_double) { instruction(0x5A, to, (Reg)from, float_prefix(from_double) | TWO_BYTES); }	//to the other size
};
