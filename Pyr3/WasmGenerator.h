#pragma once
#include "ImageGenerator.h"
#include "NativeCode.h"

//Changes bytecode to file with WebAssembly. Registers of the bytecode are local variables i64, numbers are always extended to the whole 64 bits and floats are there as their bits.
//Addresses have 64 bits as everywhere, they are made shorter only for reading and writing of memory. Memory is: stack, globals, data and then what the program adds.
//Memory of WebAssembly starts at address STACK_START of the program, so smaller addresses are out of the memory and WebAssembly itself reports them
class WasmGenerator : private ImageGenerator {
private:
	//Jumps are changed to blocks and loops, they are found by the tree of dominators (Ramsey: Beyond Relooper)
	struct CodeBlock {
		int start, end;
		int target = -1;		//block for the jump at the end
		int next = -1;			//and the one behind it, -1 when the code doesn't continue there
		const NativeInstruction* jump = NULL;	//only with condition
		int order = -1;			//from the start of the procedure, -1 when nothing goes there
		int dominator = -1;		//every way to this block goes through it
		int entries = 0;		//how many blocks before it go here
		bool is_loop = false;	//something behind it goes back here
		vector<int> joins;		//blocks which are placed behind this one, because more ways go there
	};

	struct Line {
		size_t position;
		Symbol place;
		int frame;				//what is it, nothing is on the stack
	};

	int import_count = 0;
	vector<Line> lines;			//sorted by position in the code
	vector<pair<size_t, int>> native_values;	//constants in the code which are known at the end
	int procedure_index = -1;
	map<string, int> types;
	vector<string> type_codes;
	vector<int> functions;			//index of function for every procedure
	map<int, int> table;			//index in the table for procedure used as value
	vector<int> table_functions;
	string out;						//body of the current procedure
	vector<int> homes;				//local variables for registers
	int base = 0;					//local variable with address of memory of the procedure
	int memory_size = 0;
	int result_count = 0;
	bool is_runtime = false;
	Token* last_token = NULL;
	const NativeCode* native = NULL;
	vector<CodeBlock> code_blocks;
	vector<int> frames;				//opened blocks, for every one where the jump out of it goes, -1 for if

	int type_index(const string& type);
	int type_index(int parameters, int results);
	int address_of(Symbol symbol);
	void byte(int value) { out += (char)value; }
	void unsigned_number(unsigned long long value) { add_unsigned(out, value); }
	static void add_unsigned(string& to, unsigned long long value);
	static void add_signed(string& to, long long value);
	static void add_section(string& to, int id, const string& content);

	void push(int reg) { byte(0x20); unsigned_number(homes[reg]); }
	void pop(int reg) { byte(0x21); unsigned_number(homes[reg]); }
	void push_constant(long long value) { byte(0x42); add_signed(out, value); }
	void push_last(const NativeInstruction& it);				//b or constant
	int push_address(int reg, long long offset);				//returns offset for the instruction
	void memory_access(int opcode, int offset);
	void push_float(int reg, bool is_double);
	void pop_float(int reg, bool is_double);
	void extend(ValueKind kind);

	void push_wrapped(int reg);		//address for memory of WebAssembly
	void add_line(Token* token);
	void add_outside_line(const string& codes, int kind);

	string generate_procedure(int index);
	void choose_homes();
	void find_blocks();
	int first_block(int position);
	void generate_tree(int index);
	void generate_code(int index);
	void go_to(int from, int to, bool is_last);
	bool is_jump(int from, int to) { return code_blocks[to].order <= code_blocks[from].order || code_blocks[to].entries > 1; }
	int depth_of(int block);
	void generate_instruction(const NativeInstruction& it);
	void generate_typed(const NativeInstruction& it);
	void generate_division(const NativeInstruction& it);
	void generate_call(const NativeInstruction& it);
	void generate_foreign_call(const NativeInstruction& it);
	void generate_copy(int to, int from, long long size);
	void generate_zero(int to, long long size);
	void generate_return(const NativeInstruction& it);
	void generate_fail(const NativeInstruction& it, const string& message);
	void generate_float_helper(string& code, bool is_signed);
public:
	WasmGenerator(const Program& program) : ImageGenerator(program, false) {}
	bool check(Interpret* interpret);	//what can't be in WebAssembly is reported as error
	string generate();
	const NativeImage& get_image() const { return image; }
};
