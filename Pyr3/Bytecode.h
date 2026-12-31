#pragma once
#include "Interpret.h"

class TypeResolver;

//Kinds of values which the instructions work with
enum ValueKind { KIND_S8, KIND_S16, KIND_S32, KIND_S64, KIND_U8, KIND_U16, KIND_U32, KIND_U64, KIND_F32, KIND_F64, KIND_COUNT };
inline bool is_float_kind(ValueKind kind) { return kind == KIND_F32 || kind == KIND_F64; }
inline int kind_size(ValueKind kind) {
	return kind == KIND_F32 ? 4 : kind == KIND_F64 ? 8 : 1 << (kind % 4);
}
inline bool is_signed_kind(ValueKind kind) { return kind <= KIND_S64; }

//Instructions which exist for every kind: OP_ADD_S8, OP_ADD_S16, ...
#define TYPED_INSTRUCTIONS(X, KIND) \
	X(ADD, KIND)		/* r = a + b */ \
	X(SUB, KIND) \
	X(MUL, KIND) \
	X(DIV, KIND) \
	X(MOD, KIND) \
	X(BIT_AND, KIND) \
	X(BIT_OR, KIND) \
	X(BIT_XOR, KIND) \
	X(SHIFT_LEFT, KIND)	/* only the lowest 6 bits of b are used */ \
	X(SHIFT_RIGHT, KIND) \
	X(EQ, KIND)			/* r = a == b */ \
	X(NE, KIND) \
	X(LT, KIND) \
	X(LE, KIND) \
	X(LOAD, KIND)		/* r = *(a + imm) */ \
	X(STORE, KIND)		/* *(r + imm) = a */ \
	X(FROM_INT, KIND)	/* r = a, a is any integer */ \
	X(FROM_F32, KIND) \
	X(FROM_F64, KIND) \
	X(PRINT, KIND)

#define INSTRUCTIONS(X) \
	X(CONST)			/* r = imm */ \
	X(MOVE)				/* r = a */ \
	X(U64_TO_F32) \
	X(U64_TO_F64) \
	X(NOT)				/* r = a == 0 */ \
	X(STRING_EQ) \
	X(STRING_FROM_C)	/* r = string from char* in a */ \
	X(LOCAL_ADDRESS)	/* r = memory of procedure + imm */ \
	X(GLOBAL_ADDRESS)	/* r = memory of globals + imm */ \
	X(OFFSET)			/* r = a + b * imm */ \
	X(ZERO)				/* zero imm bytes on address r */ \
	X(COPY)				/* copy imm bytes from address a to address r */ \
	X(JUMP)				/* to imm */ \
	X(JUMP_IF)			/* a != 0 */ \
	X(JUMP_IF_NOT) \
	X(CALL)				/* procedure imm, arguments are in a.., count is b, results go to r.. */ \
	X(CALL_FOREIGN) \
	X(CALL_VALUE)		/* as CALL, address of the procedure is the last argument and imm is count of results */ \
	X(ASM)				/* asms[imm], variables are in a.., count is b, changed ones go to r.. */ \
	X(RETURN)			/* values are in a.., count is b */ \
	X(NO_RETURN)		/* end of procedure which should return value */ \
	X(CALLBACK)			/* r = address of native function calling procedure imm, with CALLBACK_VALUE (index b) address of the procedure */ \
	X(NATIVE)			/* r = NativeValue imm, only in exe */ \
	X(MEMORY)			/* print memory, only for --memory */ \
	X(CATCH_TEXT)		/* r = size of the text for format, a is -1 start, 0 only size, address end */ \
	X(MALLOC)			/* r = malloc(a) */ \
	X(FREE)				/* free(a) */ \
	X(CHECK_INDEX)		/* error when a is not 0..count - 1, count is in b (imm is 0 for string and 1 for array) or in imm */ \
	X(FAIL)				/* error with text a, only without target as MALLOC, FREE and PRINT */ \
	X(PRINT_BOOL) \
	X(PRINT_CHAR) \
	X(PRINT_STRING) \
	X(PRINT_POINTER)

#define KINDS(X) X(S8) X(S16) X(S32) X(S64) X(U8) X(U16) X(U32) X(U64) X(F32) X(F64)

enum TypedInstruction {
#define X(NAME, KIND) TYPED_##NAME,
	TYPED_INSTRUCTIONS(X, _)
#undef X
	TYPED_COUNT
};

enum Bytecode_Instruction : uint16_t {
#define X(NAME) OP_##NAME,
	INSTRUCTIONS(X)
#undef X
#define X(NAME, KIND) OP_##NAME##_##KIND,
#define K(KIND) TYPED_INSTRUCTIONS(X, KIND)
	KINDS(K)
#undef K
#undef X
	OP_COUNT
};

inline Bytecode_Instruction typed_instruction(TypedInstruction instruction, ValueKind kind) {
	return (Bytecode_Instruction)(OP_ADD_S8 + kind * TYPED_COUNT + instruction);
}

extern const char* InstructionNames[];

//Integers are always extended to the whole 64 bits
union Register {
	uint64_t _u64;
	int64_t _s64;
	float _float;
	double _double;
};
static_assert(sizeof(Register) == 8, "Register must have 64 bits");

inline char* to_address(Register reg) { return (char*)(uintptr_t)reg._u64; }

struct ByteCode {
	Bytecode_Instruction instruction;
	int r;
	int a;
	int b;
	Register imm;
	Token* token; //place in the source code
};

//Value of type string is pointer to this
struct StringValue {
	const char* data;
	long long count;
};

//What the exe knows about itself, for start in runtime
enum NativeValue { NATIVE_CODE, NATIVE_CODE_SIZE, NATIVE_LINES, NATIVE_LINE_COUNT, NATIVE_PLACE, NATIVE_GLOBALS, NATIVE_GLOBALS_SIZE, NATIVE_STACK, NATIVE_COUNT };

//What is in OP_CONST (index b). String is pointer to StringValue, type is CONSTANT_DATA with struct Type from prelude. CONSTANT_RUN is #run without value yet, imm is its index
const int CALLBACK_VALUE = 1;

//Finished value of struct or array for CONSTANT_DATA. Addresses are already in the bytes, places say what is there for the exe
struct DataBlock {
	struct Place {
		size_t offset;
		const StringValue* text;
		const DataBlock* block;		//when it isn't text
		size_t inside;				//where in the block
	};
	string bytes;
	vector<Place> places;
};

enum ConstantKind { CONSTANT_NUMBER = -1, CONSTANT_STRING = 1, CONSTANT_FLOAT = 3, CONSTANT_DOUBLE = 4, CONSTANT_DATA = 5, CONSTANT_RUN = 6 };

//Variable for debuger, it exists only in part of the code because its place is reused
struct VariableInfo {
	Token* name;
	AST_Type* type;
	bool in_register;
	int index;		//register or offset in memory
	int from;
	int ready;		//from here has the variable its value
	int to;			//-1 when it's still open
	const void* declaration;	//copies of inline procedure have the same names
	int size;
};

//Variable has from this place its value there, for debugger in optimized program
enum NoteKind { NOTE_LOST, NOTE_REGISTER, NOTE_NUMBER, NOTE_MEMORY };
struct VariableNote {
	int variable;		//index in ProcedureCode::variables, -1 for removed note
	NoteKind kind;
	int offset, size;	//part of the variable, size is 0 for the whole one
	int reg;
	long long number;
	int next;			//in VariableNotes
};
struct PlacedNote {
	int place;			//instruction
	bool is_behind;
	VariableNote note;
};

struct ProcedureCode {
	AST_Procedure* procedure = NULL; //NULL for initialization of globals
	string name;
	int address = -1;
	int parameter_count = 0;
	vector<bool> is_address;	//parameter is address of struct or array, it's always right
	int register_count = 0;
	int memory_size = 0;
	vector<ValueKind> callback_parameters;	//only for procedures called by system
	bool callback_returns = false;
	ValueKind callback_result = KIND_S64;	//other only for #export
	bool is_runtime = false;	//from file with runtime
	vector<VariableInfo> variables;
	vector<PlacedNote> notes;	//only with Program::follows_variables, sorted by place
};

struct ForeignProcedure {
	string library;
	string name;
	vector<ValueKind> parameters;
	ValueKind result;
	bool has_result;
	bool has_floats() const {
		return is_float_kind(result) || any_of(parameters.begin(), parameters.end(), is_float_kind);
	}
};

const int ASM_CHANGES_FLOATS = 1 << 16;	//procedure called from the code doesn't return their registers in Linux

//Machine code from #asm, variables are in it on the stack
struct AsmCode {
	struct Place {
		size_t offset;		//in code, there must be 4 bytes with place of the variable
		int slot;
		int depth;			//how many bytes were put on the stack by the code
	};
	string code;
	vector<Place> places;
	vector<pair<size_t, Token*>> lines;
	vector<ValueKind> kinds;	//of the variables
	vector<bool> written;
	int result_count = 0;		//the changed ones are first
	int used_registers = 0;		//bit for every register and ASM_CHANGES_FLOATS
};

//Procedure with #export, only in library
struct ExportedProcedure {
	string name;
	int called;			//procedure of the program
	AST_Procedure* procedure;	//the same, NULL for the ones which only work with memory
	int index = -1;		//procedure made by compiler, it changes values from C and calls the other one
};

struct Program {
	vector<ByteCode> code;
	deque<ProcedureCode> procedures;
	vector<ForeignProcedure> foreigns;
	vector<AsmCode> asms;
	int globals_size = 0;
	vector<VariableInfo> globals;
	TypeResolver* types = NULL;	//for the file for debugger
	bool with_variables = false;	//debugger sees variables, so each has its own place and nothing changes them
	bool follows_variables = false;	//debugger sees them too, but code is optimized and they are where the optimizer left them
	int init_procedure = -1;
	int start_procedure = -1;	//in prelude, it calls main
	int main_procedure = -1;

	//Only for exe
	vector<int> startup;		//procedures called one after another
	vector<ExportedProcedure> exports;	//sorted by name, then it's library and nothing is called at the start
	string library_name;
	string header;				//for C
	int fail_procedure = -1;	//gets place in source code and message
	int fail_index_procedure = -1;	//gets place, index, count and if it was string
	int trap_procedure = -1;		//only in WebAssembly, called when it reports an error, gets if it was stack overflow
	set<string> runtime_files;
	bool is_debug = true;		//lines and names of procedures are in the exe
	string debug_text;			//file for own debugger, empty without it
	bool is_testing = false;	//errors show also the code and there is no file for debugger
	set<string> library_files;	//prelude and modules next to the compiler, places in them don't say anything to the user

	//For BytecodeOptimizer, -1 when prelude doesn't have them
	int join_procedure = -1;
	int concat_procedure = -1;
	set<int> text_procedures;	//they only make new text, nothing else changes
	set<int> text_joins;		//calls of join made from a + b + c

	deque<string> string_data;
	deque<StringValue> strings;

	list<DataBlock> blocks;		//their addresses never change

	//CONSTANT_DATA has address in the bytes
	const DataBlock* find_block(const char* address) const {
		for (auto& it : blocks) if (address >= it.bytes.data() && address < it.bytes.data() + max(it.bytes.size(), (size_t)1)) return &it;
		return NULL;
	}

	const StringValue* add_string(const string& text) {
		string_data.push_back(text);
		strings.push_back({ string_data.back().c_str(), (long long)text.size() });
		return &strings.back();
	}
};
