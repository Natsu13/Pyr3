#pragma once
#include "Assembler.h"

//Writes instructions of ARM64 processor, every one has 4 bytes
class Arm64Assembler : public Assembler {
private:
	void word(unsigned instruction);
	void three(unsigned opcode, int to, int a, int b) { word(opcode | b << 16 | a << 5 | to); }
	void number(int to, long long value);
	void add_number(int to, int from, long long value);
	int base_of(const Operand& operand, long long* offset);
	void memory(bool is_load, int size, bool is_signed, bool is_float, int reg, const Operand& operand);
	int value_of(const Operand& operand);		//register with the value, it can be in memory
	void label_jump(unsigned opcode, int label);
	void address_of_symbol(int to, Symbol symbol);
public:
	enum { ADDRESS = 16, VALUE = 17, LINK = 30, STACK = 31, ZERO = 31 };	//the first two are only for work inside of one instruction
	static int register_number(Reg reg);
	static int condition_number(Condition condition);

	Arm64Assembler(NativeImage& image) : Assembler(image) {}
	void finish_labels();
	void instruction(unsigned opcode) { word(opcode); }
	void label_instruction(unsigned opcode, int label) { label_jump(opcode, label); }
	void place(unsigned opcode, int size, int reg, int base, long long offset);	//reading and writing of memory
	void number_to(int to, long long value) { number(to, value); }

	void move(Reg to, const Operand& from);
	void store(const Operand& to, Reg from, int size = 8);
	void store_constant(const Operand& to, long long value, int size = 8);
	void constant(Reg to, long long value) { number(register_number(to), value); }
	void big_constant(Reg to);
	void address(Reg to, const Operand& from);
	void address_of_label(Reg to, int label);
	void extend(Reg to, const Operand& from, ValueKind kind);

	void alu(AluOperation operation, Reg to, const Operand& from);
	void alu_constant(AluOperation operation, const Operand& to, int value);
	void zero(Reg reg) { constant(reg, 0); }
	void multiply(Reg to, const Operand& from) { three(0x9B007C00, register_number(to), register_number(to), value_of(from)); }
	void multiply(Reg to, const Operand& from, int value);
	void shift_left(Reg reg, int count);
	void shift_right(Reg reg, int count, bool is_signed);
	void shift_by_cl(Reg reg, bool is_left, bool is_signed);
	void negate(Reg reg) { three(0xCB000000, register_number(reg), ZERO, register_number(reg)); }
	void divide(Reg by, bool is_signed, bool wide);
	void sign_to_rdx();
	void multiply_high(const Operand& by, bool is_signed);
	void test(Reg reg) { compare(reg, 0); }
	void compare(const Operand& left, int value) { alu_constant(ALU_CMP, left, value); }
	void set_if(Condition condition, Reg to);

	void jump(int label) { label_jump(0x14000000, label); }
	void jump_if(Condition condition, int label) { label_jump(0x54000000 | condition_number(condition), label); }
	void call(int label) { label_jump(0x94000000, label); }
	void call(Reg address) { word(0xD63F0000 | register_number(address) << 5); }
	void call(Symbol import);
	void open_frame(int size);
	void close_frame(int size);
	void ret() { word(0xD65F03C0); }
	void system_call() { word(0xD4000001); }
	void trap() { word(0xD4200000); }
	void copy_block(Reg from, Reg to, int size);	//these registers are changed and also rcx
	void zero_block(Reg to, int size);

	void load_float(int to, const Operand& from, bool is_double);
	void store_float(const Operand& to, int from, bool is_double);
	void zero_float(int reg) { word(0x9E6703E0 | reg); }
	void save_float(int reg, int offset) { memory(false, 8, false, true, reg, Operand(RSP, offset)); }
	void restore_float(int reg, int offset) { memory(true, 8, false, true, reg, Operand(RSP, offset)); }
	void float_operation(int opcode, int to, int from, bool is_double);
	void compare_float(int left, int right, bool is_double) { word((is_double ? 0x1E602000 : 0x1E202000) | right << 16 | left << 5); }
	void float_to_int(Reg to, int from, bool is_double);
	void int_to_float(int to, Reg from, bool is_double) { word((is_double ? 0x9E620000 : 0x9E220000) | register_number(from) << 5 | to); }
	void change_float(int to, int from, bool from_double) { word((from_double ? 0x1E624000 : 0x1E22C000) | from << 5 | to); }
};
