#pragma once
#include "Bytecode.h"
#include "TypeResolver.h"

//One running procedure
struct Frame {
	const ProcedureCode* procedure;
	int address;			//next instruction
	Register* registers;
	char* memory;
	int result;				//where the caller wants the results
};

struct AllocatedBlock {
	char* address;
	size_t size;
	Token* token;			//where was malloc called
};

//Prints variables and memory of running program, run Pyr3 with --memory
class MemoryDebuger {
private:
	const Program& program;
	TypeResolver* types;
	const char* globals;
	const vector<Frame>& frames;
	const map<int, AllocatedBlock>& allocated;

	int position_of(size_t frame);
	string value_to_string(AST_Type* type, const char* address, int depth);
	string address_to_string(const char* address);
	void print_variable(const VariableInfo& variable, const string& place, const char* address);
	void print_blocks();
public:
	MemoryDebuger(const Program& program, TypeResolver* types, const char* globals, const vector<Frame>& frames, const map<int, AllocatedBlock>& allocated)
		: program(program), types(types), globals(globals), frames(frames), allocated(allocated) {}
	void print(Token* where);
};
