#pragma once
#include "NativeImage.h"

//Names are from x64, ARM64 has other registers for them, see Arm64Assembler.cpp
enum Reg { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15,
	X6, X7,		//only ARM64 has these two
	FLOATS = 32,	//and behind it are registers for floats, xmm on x64
	NO_REG = -1 };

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
	bool is_float() const { return reg >= FLOATS; }
};

enum AluOperation { ALU_ADD, ALU_OR, ALU_AND = 4, ALU_SUB, ALU_XOR, ALU_CMP };
//The opposite condition has the lowest bit changed
enum Condition { IF_BELOW = 2, IF_NOT_BELOW, IF_EQUAL, IF_NOT_EQUAL, IF_NOT_ABOVE, IF_ABOVE, IF_SIGN, IF_NOT_SIGN,
	IF_PARITY, IF_NOT_PARITY, IF_LESS, IF_NOT_LESS, IF_NOT_GREATER, IF_GREATER };

//Writes instructions of processor, every processor has its own class
class Assembler {
protected:
	NativeImage& image;
	vector<long long> labels;
	vector<pair<size_t, int>> label_uses;
public:
	Assembler(NativeImage& image) : image(image) {}
	virtual ~Assembler() {}
	size_t position() { return image.code.size(); }

	int new_label();
	void set_label(int label);
	virtual void finish_labels() = 0;

	virtual void move(Reg to, const Operand& from) = 0;			//also between both kinds of registers, all 64 bits
	virtual void store(const Operand& to, Reg from, int size = 8) = 0;
	virtual void store_constant(const Operand& to, long long value, int size = 8) = 0;
	virtual void constant(Reg to, long long value) = 0;
	virtual void big_constant(Reg to) = 0;						//the number is written later to the last 8 bytes
	virtual void address(Reg to, const Operand& from) = 0;
	virtual void address_of_label(Reg to, int label) = 0;
	virtual void extend(Reg to, const Operand& from, ValueKind kind) = 0;	//from this kind to 64 bits

	virtual void alu(AluOperation operation, Reg to, const Operand& from) = 0;
	virtual void alu_constant(AluOperation operation, const Operand& to, int value) = 0;
	virtual void zero(Reg reg) = 0;
	virtual void multiply(Reg to, const Operand& from) = 0;
	virtual void multiply(Reg to, const Operand& from, int value) = 0;
	virtual void shift_left(Reg reg, int count) = 0;
	virtual void shift_right(Reg reg, int count, bool is_signed) = 0;
	virtual void shift_by_cl(Reg reg, bool is_left, bool is_signed) = 0;
	virtual void negate(Reg reg) = 0;
	virtual void divide(Reg by, bool is_signed, bool wide) = 0;	//rax / by, rest is in rdx
	virtual void sign_to_rdx() = 0;
	virtual void multiply_high(const Operand& by, bool is_signed) = 0;	//rax * by, upper half is in rdx
	virtual void test(Reg reg) = 0;
	virtual void compare(const Operand& left, int value) = 0;
	virtual void set_if(Condition condition, Reg to) = 0;		//0 or 1

	virtual void jump(int label) = 0;
	virtual void jump_if(Condition condition, int label) = 0;
	virtual void call(int label) = 0;
	virtual void call(Reg address) = 0;
	virtual void call(Symbol import) = 0;
	virtual void open_frame(int size) = 0;						//on the stack, return address is behind it
	virtual void close_frame(int size) = 0;
	virtual void ret() = 0;
	virtual void system_call() = 0;
	virtual void trap() = 0;

	//float and double, their registers are only numbers
	virtual void load_float(int to, const Operand& from, bool is_double) = 0;
	virtual void store_float(const Operand& to, int from, bool is_double) = 0;
	virtual void zero_float(int reg) = 0;
	virtual void save_float(int reg, int offset) = 0;	//on the stack for who called us, on x64 it has 16 bytes
	virtual void restore_float(int reg, int offset) = 0;
	void move_float(Reg to, const Operand& from) {
		if (to >= FLOATS) load_float(to - FLOATS, from, true);
		else store_float(to, from.reg - FLOATS, true);
	}
	virtual void float_operation(int opcode, int to, int from, bool is_double) = 0;	//opcode is from x64
	virtual void compare_float(int left, int right, bool is_double) = 0;
	virtual void float_to_int(Reg to, int from, bool is_double) = 0;	//the smallest number when it doesn't fit
	virtual void int_to_float(int to, Reg from, bool is_double) = 0;
	virtual void change_float(int to, int from, bool from_double) = 0;	//to the other size, it must be other register
};
