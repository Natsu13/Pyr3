#pragma once
#include "X64Assembler.h"

//Changes instructions from #asm to machine code. Variables are during it on the stack, their place is known later
class AsmEncoder {
public:
	struct Variable { //how is the name from the source code used
		bool is_number = false;		//constant, value is directly in the instruction
		long long number = 0;
		int slot = -1;
		int size = 8;
	};
private:
	struct Rule {
		string form;
		int opcode = 0;
		int prefix = 0;
		int size = 0;
		int store = 0;			//opcode for the other direction
	};
	static const map<string, Rule>& rules();

	Interpret* interpret;
	const vector<Variable>& variables;
	NativeImage image;
	X64Assembler code;
	AsmCode result;
	map<string, int> labels;
	const AsmInstruction* it = NULL;
	int depth = 0;				//how many bytes are on the stack

	[[noreturn]] void wrong() { interpret->fail(it->token, "Instruction '%s' can't have these operands", it->name.c_str()); }
	[[noreturn]] void wrong_stack() { interpret->fail(it->token, "Stack can be changed only by push, pop, add rsp and sub rsp with number"); }
	void byte(int value) { image.code += (char)value; }
	void use_register(int reg) { result.used_registers |= 1 << reg; }
	void write(const AsmOperand& operand);
	void instruction(int opcode, int reg, const AsmOperand& operand, int flags, int immediate_size = 0, long long number = 0);
	void sized(int opcode, int reg, const AsmOperand& operand, int size, int flags = 0, int immediate_size = 0, long long number = 0);
	int common_size(const AsmOperand& a, const AsmOperand& b);
	int size_of(const AsmOperand& operand);
	void check_number(const AsmOperand& operand, int size);
	void prepare(AsmOperand& operand);
	void encode(vector<AsmOperand> operands);
	void encode_rule(const Rule& rule, vector<AsmOperand>& operands);
	void encode_float(const Rule& rule, vector<AsmOperand>& operands);
	bool encode_condition(vector<AsmOperand>& operands);
public:
	AsmEncoder(Interpret* interpret, const vector<Variable>& variables) : interpret(interpret), variables(variables), code(image) {}
	AsmCode encode(const AST_Asm* ast);

	static bool find_register(const string& name, AsmOperand& operand);	//false when it isn't register
};
