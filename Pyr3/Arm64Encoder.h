#pragma once
#include "AsmEncoder.h"
#include "Arm64Assembler.h"

//Changes instructions from #asm to machine code of ARM64, as AsmEncoder for x64. The stack can't be changed there
class Arm64Encoder {
private:
	struct Rule {
		string form;
		unsigned opcode = 0;
		unsigned other = 0;		//opcode with number or kind of reading
	};
	static const map<string, Rule>& rules();

	Interpret* interpret;
	const vector<AsmEncoder::Variable>& variables;
	NativeImage image;
	Arm64Assembler code;
	AsmCode result;
	map<string, int> labels;
	const AsmInstruction* it = NULL;

	[[noreturn]] void wrong() { interpret->fail(it->token, "Instruction '%s' can't have these operands", it->name.c_str()); }
	[[noreturn]] void wrong_number(const AsmOperand& operand) { interpret->fail(operand.token, "Number %lld is too big for this instruction", operand.number); }
	void prepare(AsmOperand& operand);
	void write(const AsmOperand& operand);
	int label_of(const AsmOperand& operand);
	void access(unsigned opcode, int size, int reg, const AsmOperand& operand);
	void encode(vector<AsmOperand> operands);
	void encode_rule(const Rule& rule, vector<AsmOperand>& operands);
public:
	Arm64Encoder(Interpret* interpret, const vector<AsmEncoder::Variable>& variables) : interpret(interpret), variables(variables), code(image) {}
	AsmCode encode(const AST_Asm* ast);

	static bool find_register(const string& name, AsmOperand& operand);	//false when it isn't register
	static bool is_label(const string& instruction, size_t operand);	//name on this place is label
};
