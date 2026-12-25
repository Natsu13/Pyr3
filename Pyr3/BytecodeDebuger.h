#pragma once
#include "Bytecode.h"
#include "TypeResolver.h"

//Prints the program, run Pyr3 with --bytecode
class BytecodeDebuger {
private:
	const Program& program;
	TypeResolver* types;
	map<string, vector<string>> sources; //lines of source files

	int position = 0;
	vector<int> numbers;	//printed before every instruction
	const ProcedureCode* procedure = NULL;

	string reg(int index);
	string regs(int first, int count);
	string memory(int address, long long offset);
	string source_line(Token* token);
	string global_name(long long offset);
	string place_of(const ProcedureCode& called);
	string local_name(long long offset);
	string constant(const ByteCode& bc);
	void print_typed(const ByteCode& bc);
	void print_instruction(const ByteCode& bc);
public:
	BytecodeDebuger(const Program& program, TypeResolver* types) : program(program), types(types) {}
	void debug();
};
