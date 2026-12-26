#pragma once
#include "NativeCode.h"
#include "Assembler.h"

//What is different between systems and processors
struct NativePlatform {
	vector<Reg> arguments;		//where foreign procedures want arguments
	int first_stack_argument;	//from this one they are on the stack
	int stack_offset;			//here
	bool are_floats_separated;	//the first float is always in xmm0, otherwise its position is counted with others
	vector<Reg> changed;		//registers which foreign procedures can change and our procedures can't
	int entry_stack;			//stack is aligned to 16 after this
	bool is_arm;
};
extern const NativePlatform X64_WINDOWS;
extern const NativePlatform X64_LINUX;
extern const NativePlatform ARM64_LINUX;

//Changes bytecode to machine code, Assembler writes instructions for the right processor and registers have names from x64. Our procedures are called as in Windows on all platforms:
//arguments are in rcx, rdx, r8, r9 and then on the stack, results are in rax, rdx, r8, r9 and then on the stack behind the arguments
class NativeGenerator {
private:
	struct Error { //rare code, it's behind the procedure
		int label;
		Token* token;
		Symbol place;
		string message;
		const NativeInstruction* index;	//or this instruction is OP_CHECK_INDEX
	};

	const Program& program;
	const NativePlatform& platform;
	const bool is_direct_run;
	int procedure_index = -1;
	const bool with_colors;
	NativeImage image;
	unique_ptr<Assembler> assembler;
	Assembler& code;
	vector<int> labels;				//of procedures
	vector<int> results;			//counts of returned values
	vector<bool> used;				//procedures which can be really called
	vector<int> imports;			//index of import for foreign procedures
	map<int, int> callbacks;		//labels of functions for system
	map<string, Symbol> strings;
	map<const DataBlock*, Symbol> blocks;
	unordered_map<const StringValue*, Symbol> constants;
	struct CodeLine {
		size_t position;
		Symbol place;	//in source code, name of the procedure for LINE_START
		int frame;		//bytes on the stack before the return address, lowest bits are LINE_LIBRARY and others
	};
	vector<CodeLine> lines;
	int frame = 0;
	vector<Relocation> native_values;		//they are known at the end
	Symbol globals = {}, current_place = {};

	//State of procedure which is just now generating
	const NativeCode* procedure = NULL;
	bool is_runtime = false;
	vector<Operand> homes;			//where are the bytecode registers
	vector<Reg> saved;				//registers of processor which must be returned back
	int stack_size = 0;
	int memory_offset = 0;
	int asm_offset = 0;				//variables for #asm
	vector<int> instruction_labels;
	vector<Error> errors;
	Condition condition = IF_EQUAL;	//for the next jump

	Symbol add_string(const string& text, size_t count);		//the program sees only the given count of characters
	Symbol add_string(const string& text) { return add_string(text, text.size()); }
	Symbol zero_memory(size_t size);
	Symbol add_block(const DataBlock* block);
	Symbol place_of(Token* token);

	void find_used(const vector<int>& ends);
	void generate_procedure(int index, int end);
	void choose_homes(bool has_calls, bool has_foreign, int arguments, int asm_registers, int asm_variables);
	void open_arm_frame(NativeFunction& function, int size);
	void close_arm_frame(NativeFunction& function, int size);
	void generate_prologue(NativeFunction& function);
	NativeFunction* current_function = NULL;
	void generate_epilogue(NativeFunction& function);
	void generate_instruction(const NativeInstruction& it);
	bool is_next(const NativeInstruction& it, int target);
	void generate_typed(const NativeInstruction& it);
	void generate_arithmetic(const NativeInstruction& it);
	void generate_shift(const NativeInstruction& it);
	void generate_division(const NativeInstruction& it);
	void divide_by_constant(const NativeInstruction& it);
	void generate_comparison(const NativeInstruction& it);
	void generate_float(const NativeInstruction& it);
	void generate_from_float(const NativeInstruction& it);
	void generate_call(const NativeInstruction& it);
	void generate_foreign_call(const NativeInstruction& it);
	void generate_asm(const NativeInstruction& it);
	void generate_copy(const NativeInstruction& it);
	void generate_zero(const NativeInstruction& it);
	void generate_errors();
	void generate_callbacks();
	void generate_entry();
	void add_line(size_t position, Token* token, bool is_error = false);
	bool is_library(Token* token);
	void generate_lines();

	Reg load(int reg, Reg temporary);		//register of processor with the value
	Reg target(int reg, Reg temporary) { return homes[reg].is_register() ? homes[reg].reg : temporary; }
	void save(int reg, Reg from) { code.store(homes[reg], from); }
	int error(const NativeInstruction& it, const string& message);
public:
	NativeGenerator(const Program& program, const NativePlatform& platform, bool is_direct_run = false);
	NativeImage generate();
};
