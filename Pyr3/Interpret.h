#pragma once

#include "Headers.h"
#include "Token.h"

enum AST_Types {
	AST_EXPRESSION,
	AST_IDENT,
	AST_BLOCK,
	AST_DECLARATION,
	AST_BINARY,
	AST_PROCEDURE,
	AST_PARAMLIST,
	AST_UNARYOP,
	AST_DIRECTIVE,
	AST_CONDITION,
	AST_LITERAL,
	AST_RETURN,
	AST_TYPE,
	AST_CAST,
	AST_WHILE,
	AST_OPERATOR,
	AST_FOR,
	AST_RANGE,
	AST_TYPESIZEOF,
	AST_JUMP,
	AST_BLOCK_CALL,
	AST_DEFER,
	AST_ASM,
	AST_STORED,
	AST_SHORT		//.Pear, it's AST_Binary without the left side
};

struct AST_Declaration;
struct AST_Block;
struct AST_Ident;
struct AST_Procedure;
struct AST_For;
struct AST_Type;

struct AST_Expression {
	int type = AST_EXPRESSION;
	unsigned int flags = 0;

	AST_Block* scope = NULL;
	Token* token = NULL;

	//Filled by TypeResolver, type of the value of this expression
	AST_Type* resolved_type = NULL;
};

struct AST_ParamList : public AST_Expression {
	AST_ParamList() { type = AST_PARAMLIST; }

	vector<AST_Expression*> expressions;
};

const int AST_TYPESIZEOF_IS_TYPEOF = 0x1;
const int AST_TYPESIZEOF_IS_SIZEOF = 0x2;
const int AST_TYPESIZEOF_IS_MEMBERSOF = 0x4;	//for enum it is also array of its values

struct AST_TypeSizeOf : public AST_Expression {
	AST_TypeSizeOf() { type = AST_TYPESIZEOF; }

	AST_Expression* of = NULL;
};

const int AST_BLOCK_FLAG_MAIN_BLOCK = 0x1;
const int AST_BLOCK_FLAG_NO_SCOPE = 0x4; // body of #if, content belongs to the block around
const int AST_BLOCK_FLAG_SWITCH = 0x8; // switch changed to conditions
const int AST_BLOCK_FLAG_COMPLETE = 0x10; // switch #complete must have all values of the enum
const int AST_BLOCK_FLAG_BELOW = 0x20; // rest of the block given by #below, break and continue belong to the loop around
const int AST_BLOCK_FLAG_LIST = 0x2; // { 1, 2, 3 } as value of array or struct

//Declarations of bigger block by name, so they aren't searched one by one
struct BlockIndex {
	unordered_map<string, vector<AST_Declaration*>> names;
	size_t count = 0;	//expressions in the block when it was made, other count means that it's old
};

struct AST_Block : public AST_Expression {
	AST_Block() { type = AST_BLOCK; }

	vector<AST_Expression*> expressions;
	vector<Token*> names;	//{ y = 2 }, names of the last values in list
	unique_ptr<BlockIndex> index;	//reset it when expressions are changed and their count stays

	//Header of these is visible from this block
	AST_Procedure* belongs_to_procedure = NULL;
	AST_For* belongs_to_for = NULL;
	AST_Block* belongs_to_header = NULL;	//parameters of block given to procedure
};

enum AST_Internal_Types {
	AST_Type_s8,
	AST_Type_s16,
	AST_Type_s32,
	AST_Type_s64,
	AST_Type_u8,
	AST_Type_u16,
	AST_Type_u32,
	AST_Type_u64,
	AST_Type_char,
	AST_Type_rune,			//letter in Unicode
	AST_Type_bool,
	AST_Type_float,
	AST_Type_f64,
	AST_Type_void,
	AST_Type_string,
	AST_Type_pointer,		//pointer without type
	AST_Type_definition,	//value is type, for example typeof(x)
};

enum AST_Type_Types {
	AST_TYPE_DEFINITION,
	AST_TYPE_POINTER,
	AST_TYPE_STRUCT,
	AST_TYPE_ARRAY,
	AST_TYPE_ENUM,
	AST_TYPE_UNION,
	AST_TYPE_PROCEDURE,
	AST_TYPE_VARIANT		//enum with values: enum { Circle: float; Empty; }
};

struct AST_Type : public AST_Expression {
	AST_Type() { type = AST_TYPE; }

	int kind = AST_TYPE_DEFINITION;
	AST_Ident* name = NULL; //for struct, union and enum
};

struct AST_Type_Definition : public AST_Type {
	AST_Type_Definition() { kind = AST_TYPE_DEFINITION; }

	int size = 1;
	int internal_type = 0;
};

const int LAYOUT_NONE = 0;
const int LAYOUT_IN_PROGRESS = 1;
const int LAYOUT_DONE = 2;
const int LAYOUT_FAILED = 3;

const int AST_STRUCT_FLAG_C = 0x100;	// struct #c_struct { }, members are aligned as in C
const int AST_STRUCT_FLAG_COMPARE = 0x200;	// struct #compare { }, == compares all members
const int AST_STRUCT_FLAG_GENERIC = 0x400;	// struct ($T) { }
const int AST_STRUCT_FLAG_COMPILER = 0x800;	// Type :: struct #compiler { } in prelude, description of type. Variable is only its address

struct AST_Enum;

//struct, union and enum with values
struct AST_Struct : public AST_Type {
	AST_Struct() { kind = AST_TYPE_STRUCT; }

	AST_Block* members = NULL;
	int size = 0;
	int alignment = 1;
	int layout = LAYOUT_NONE;

	vector<Token*> names;			//struct ($A, $B)
	vector<AST_Struct*> copies;		//of the generic struct for used types
	AST_Struct* generic = NULL;		//this is copy of it
	vector<AST_Type*> types;		//used in the copy

	AST_Enum* tag = NULL;			//AST_TYPE_VARIANT, enum with the same members. Its number is at the start and the value is behind it
};

struct AST_Enum : public AST_Type {
	AST_Enum() { kind = AST_TYPE_ENUM; }

	AST_Block* members = NULL;
	AST_Expression* enum_type = NULL;
	int layout = LAYOUT_NONE;
};

enum AST_CAST_FLAGS {
	CAST_STATIC = 0x1,
	CAST_NOCHECK = 0x2,
	CAST_LIST = 0x4		//made from { 1, 2 }, its type is from the place where it's used
};
struct AST_Cast : public AST_Expression {
	AST_Cast() { type = AST_CAST; }

	AST_Expression* cast_to = NULL;
	AST_Expression* cast_expression = NULL;
};

struct AST_Operator : public AST_Expression {
	AST_Operator() { type = AST_OPERATOR; }

	int operation = 0; //BinaryOp, TOKEN_EMPTY_INDEX or TOKEN_KEYWORD_CAST
	AST_Procedure* procedure = NULL;
};

enum AST_ARRAY_FLAGS {
	ARRAY_AUTO_SIZE = 0x2,	// s64[]
	ARRAY_IDENT = 0x4,		// x[0], it's not type but value from the array
};
//s64[] in memory is address of the first element and count, the same for all platforms
const int VIEW_COUNT = 8;	//offset
//Count of s64[..] in AST_Array, it's s64[] whose elements can't be changed. Count of s64[] is -1
const long long READ_ONLY_VIEW = -2;
const int VIEW_SIZE = 16;
struct AST_Array : public AST_Type {
	AST_Array() { kind = AST_TYPE_ARRAY; }

	AST_Expression* size = NULL;		//size of the array or the index for ARRAY_IDENT, AST_RANGE is part of the array: x[1..2]
	AST_Expression* point_to = NULL;	//type of element or the indexed value for ARRAY_IDENT

	AST_Type* element = NULL;
	long long count = -1;				//-1 when we don't know the size (s64[])
};

struct AST_Pointer : public AST_Type {
	AST_Pointer() { kind = AST_TYPE_POINTER; }

	AST_Expression* point_to = NULL;
	AST_Type* point_type = NULL;
};

struct AST_Ident : public AST_Expression {
	AST_Ident() { type = AST_IDENT; }

	Token* name = NULL;
};

const int AST_IDENT_FLAG_GENERIC = 0x2;					// $T in type of parameter
const int AST_IDENT_FLAG_NEW_VALUE = 0x4;				// hidden variable with result of call, it isn't copied
const int AST_IDENT_FLAG_OUTER = 0x8;					// @name in procedure with #expand, it's searched in the place of the call
const int AST_IDENT_FLAG_MODULE = 0x1;					// it was module.name, scope is block of the module

const int AST_DECLARATION_FLAG_CONSTANT = 0x1;			// x :: 5
const int DECLARATION_IS_GENERIC_TYPE_DEFINTION = 0x2;	// T in header of copy of generic procedure
const int TYPE_DEFINITION_GENERIC = 0x8;				// x: $T
const int DECLARATION_IS_MANY = 0x40;					// args: $T...
const int AST_DECLARATION_FLAG_PARAM = 0x10;			// #param x: s64 = 5, value can be changed by the import

const int AST_DECLARATION_FLAG_TEST = 0x80;			// #test "name" { }, value is its procedure
const int AST_DECLARATION_FLAG_BLOCK = 0x20;			// block: #block (index: s64)

struct AST_Declaration : public AST_Expression {
	AST_Declaration() { type = AST_DECLARATION; }

	AST_Ident* ident = NULL;
	AST_ParamList* param_list = NULL; // a, b := x(); contains declarations

	AST_Expression* assigmet_type = NULL;
	AST_Type* inferred_type = NULL;
	AST_Expression* value = NULL;
	AST_Expression* default_value = NULL;	//only for parameters, it's used when the argument is missing
	AST_Block* block_parameters = NULL;	//only for #block
	AST_Expression* test_call = NULL;	//only for #test, call with its arguments

	AST_Declaration* belongs_to = NULL; //for a, b := x();
	AST_For* belongs_to_for = NULL;
	int index = 0;						//position in param list or in for (0 = value, 1 = key)

	int offset = 0;						//in struct
	long long enum_value = 0;

	bool is_resolving = false;
	bool failed = false;				//error was already reported
};

struct AST_Range : public AST_Expression {
	AST_Range() { type = AST_RANGE; }

	AST_Expression* from = NULL;
	AST_Expression* to = NULL;
};

const int LITERAL_NUMBER = 0x1;
const int LITERAL_STRING = 0x2;
const int LITERAL_FLOAT  = 0x4;
const int LITERAL_BOOL   = 0x8;
const int LITERAL_CHAR   = 0x10;

//Where is something written or called, for #line and others
struct Place {
	Token* token = NULL;
	string procedure;	//name of the procedure around, empty outside of them
};

enum Location { LOCATION_NONE, LOCATION_FILE, LOCATION_LINE, LOCATION_COLUMN, LOCATION_PROCEDURE };

struct AST_Literal : public AST_Expression {
	AST_Literal() { type = AST_LITERAL; }

	int value_type = 0;

	string string_value;
	long long integer_value = 0;
	double float_value = 0.0;

	int location = LOCATION_NONE;	//#line, in copy of default value or procedure with #caller it's changed to place of the call
	void set_place(const Place& place);
};

enum UnaryOp {
	UNOP_REF = '&',
	UNOP_DEF = '*',
	UNOP_MINUS = '-',
	UNOP_NOT = '!',
	UNOP_BITWISE_NOT = '~',
	UNOP_CALL = 3,	// ()
	UNOP_INCREMENT = 4, //++i++
	UNOP_DECREMENT = 5,	//--i--
	UNOP_MANY = 6,	//args... in arguments of call
	UNOP_VARIANT = 7,	//it was UNOP_CALL but it's .Circle(2.5), left is name of the value (BINOP_DOT)
};
struct AST_Unary : public AST_Expression {
	AST_Unary() { type = AST_UNARYOP; }

	AST_Expression* left = NULL;
	AST_Block* arguments = NULL;
	vector<Token*> names;			 //f(1, count = 5), names of the last arguments
	vector<AST_Expression*> values;	 //arguments in order of parameters and with default values, filled by TypeResolver
	Place called_from;		//set only inside of procedure with #caller, it's where was the procedure called
	AST_Procedure* procedure = NULL; //called procedure, filled by TypeResolver
	int used_values = 1;	//how many of returned values is taken, x(); is 0 and a, b := x(); is 2
	int operation = 0;
	bool isPreppend = true;
	bool is_value_call = false;	//called is value, procedure has only its type
};

//repeat(10) { }   or with own names of parameters   repeat(10) row: { }
struct AST_BlockCall : public AST_Expression {
	AST_BlockCall() { type = AST_BLOCK_CALL; }

	AST_Unary* call = NULL;
	vector<Token*> names;
	AST_Block* body = NULL;
};
const int UNOP_FLAG_WITH_BLOCK = 0x1; //call of AST_BlockCall
const int UNOP_FLAG_RECEIVER = 0x4;	  //address of p in p.length(), when p is only copy from operator [] it's address of the copy
const int UNOP_FLAG_METHOD = 0x2;	  //it was p.length(), changed to length(p), left is name of procedure and not of variable

enum BinaryOp {
	BINOP_ASIGN			= '=',
	BINOP_PLUS			= '+',
	BINOP_PLUS_ASIGN	= 13,  //+=
	BINOP_MINUS			= '-',
	BINOP_MINUS_ASIGN	= 14,  //-=
	BINOP_TIMES			= '*',
	BINOP_TIMES_ASIGN   = 15,  //*=
	BINOP_DIV			= '/',
	BINOP_DIV_ASIGN		= 16,  ///=
	BINOP_MOD			= '%',
	BINOP_ISEQUAL		= 5,   //==
	BINOP_ISNOTEQUAL	= 6,   //!=
	BINOP_GREATER		= '>',
	BINOP_GREATEREQUAL	= 8,   //>=
	BINOP_LESS			= '<',
	BINOP_LESSEQUAL		= 10,  //<=
	BINOP_LOGIC_AND		= 11,  //&&
	BINOP_LOGIC_OR		= 12,  //||
	BINOP_BITWISE_AND	= '&',
	BINOP_BITWISE_OR	= '|',
	BINOP_BITWISE_XOR	= '^',
	BINOP_SHIFT_LEFT	= 17,  //<<
	BINOP_SHIFT_RIGHT	= 18,  //>>
	BINOP_MOD_ASIGN		= 19,  //%=
	BINOP_AND_ASIGN		= 20,  //&=
	BINOP_OR_ASIGN		= 21,  //|=
	BINOP_XOR_ASIGN		= 22,  //^=
	BINOP_SHIFT_LEFT_ASIGN	= 23,  //<<=
	BINOP_SHIFT_RIGHT_ASIGN	= 24,  //>>=
	BINOP_DOT			= '.'
};
int assigned_operation(int operation);	//+ for +=, 0 when it isn't assigment with operation

enum BinaryOpFlags {
	BINOP_FLAG_NOTHARD = 0x01, // x := a?.b
	BINOP_FLAG_SHORT = 0x02, // it was .Pear (AST_SHORT) and left is the enum
	BINOP_FLAG_PAYLOAD = 0x04 // value for case .Circle radius, left is the hidden variable of switch
};
struct AST_Binary : public AST_Expression {
	AST_Binary() { type = AST_BINARY; }

	AST_Expression* left = NULL;
	AST_Expression* right = NULL;
	int operation = 0;
};

struct AST_While : public AST_Expression {
	AST_While() { type = AST_WHILE; }

	AST_Expression* condition = NULL;
	AST_Block* block = NULL;
};

const int AST_FOR_FLAG_ADDRESS = 0x1; // for *it: array, value is address of the element
const int AST_FOR_FLAG_REVERSED = 0x2; // for << it: array, from the last one

struct AST_For : public AST_Expression {
	AST_For() { type = AST_FOR; }

	AST_Declaration* value = NULL;
	AST_Declaration* key = NULL;

	AST_Expression* each = NULL;

	AST_Block* header = NULL; //contains value and key
	AST_Block* block = NULL;
};

enum AsmOperandKind { ASM_REGISTER, ASM_FLOAT_REGISTER, ASM_NUMBER, ASM_MEMORY, ASM_VARIABLE, ASM_LABEL };
struct AsmOperand {
	int kind = ASM_NUMBER;
	Token* token = NULL;
	int size = 0;			//in bytes, 0 when it isn't known
	int reg = -1;
	int base = -1;			//[base + index * scale + number]
	int index = -1;
	int scale = 1;
	long long number = 0;
	bool is_wrong = false;	//this address can't be used, maybe it's for other processor in #if
	vector<pair<int, int>> names;	//constants in address: position in AST_Asm::variables and 1 or -1
	int variable = -1;		//the same position
	string name;			//of label
};

struct AsmInstruction {
	Token* token = NULL;
	string label;			//or it's only label
	vector<string> prefixes;	//lock, rep
	string name;
	vector<AsmOperand> operands;
};

// #asm { mov rax, x }
struct AST_Asm : public AST_Expression {
	AST_Asm() { type = AST_ASM; }

	vector<AsmInstruction> code;
	vector<AST_Expression*> variables;	//AST_Ident for every used name
	vector<bool> addresses;				//for the same names, lea needs address
};

//Runs at the end of the block where it is
enum StoredKind { STORED_RUN, STORED_FILE, STORED_TEXT, STORED_ERROR, STORED_ASSERT };	//the last one is #assert with #run, value is the condition as #run and the first argument is the error

//Value which is known after compilation: #run expression, #embed "file", #embed_text "file". #compile_error("text %s", T.name) is only statement
struct AST_Stored : public AST_Expression {
	AST_Stored() { type = AST_STORED; }

	StoredKind kind = STORED_RUN;
	AST_Expression* value = NULL;	//expression, name of the file or text of the error
	AST_Type* list_type = NULL;		//constant from list of values, origin: Point : { 1, 2 };
	vector<AST_Expression*> arguments;	//of #compile_error
	int index = -1;					//in BytecodeBuilder, -1 when it wasn't used yet
	bool is_known = false;			//value of #run for text of the error, it's in one of these
	long long number = 0;
	string text;
};

struct AST_Defer : public AST_Expression {
	AST_Defer() { type = AST_DEFER; }

	AST_Block* body = NULL;
};

//break or continue
struct AST_Jump : public AST_Expression {
	AST_Jump() { type = AST_JUMP; }

	bool is_break = true;
	Token* name = NULL;		//break i, variable of the loop
};

const int AST_DIRECTIVE_TYPE_IMPORT = 0x3;
const int AST_DIRECTIVE_TYPE_PROGRAM = 0x2;
const int AST_DIRECTIVE_TYPE_RUNTIME = 0x1;

struct AST_Directive : public AST_Expression {
	AST_Directive() { type = AST_DIRECTIVE; }

	int directive_type = 0;
	AST_Expression* value0 = NULL;
	vector<AST_Declaration*> arguments;	//#import "math" (PI = 3)
	AST_Block* module = NULL;			//content of file for name :: #import, filled by DirectiveResolver
};

struct AST_Return : public AST_Expression {
	AST_Return() { type = AST_RETURN; }

	AST_Expression* value = NULL;
};

const int AST_PROCEDURE_FLAG_COMPILER  = 0x1;
const int AST_PROCEDURE_FLAG_INTERNAL  = 0x2;
const int AST_PROCEDURE_FLAG_INTRINSIC = 0x4;
const int AST_PROCEDURE_FLAG_FOREIGN   = 0x8;
const int AST_PROCEDURE_FLAG_C_CALL	   = 0x10;
const int AST_PROCEDURE_FLAG_GENERIC   = 0x20;
const int AST_PROCEDURE_FLAG_IMPLICIT  = 0x100;	//only for operator cast, it's used also without cast
const int AST_PROCEDURE_FLAG_INLINE    = 0x80;	//body is placed directly where it's called
const int AST_PROCEDURE_FLAG_CALLER    = 0x200;	//errors in the body are on the line of the call, it's also inline
const int AST_PROCEDURE_FLAG_MANY      = 0x400;	//last parameter is args: $T..., every count of arguments has its own copy. It's also generic
const int AST_PROCEDURE_FLAG_EXPAND    = 0x800;	//@name in the body is name from the place of the call, it's also inline
const int AST_PROCEDURE_FLAG_METHOD    = 0x1000;	//it can be called only with dot: member.get(object)
const int AST_PROCEDURE_FLAG_EXPORT    = 0x2000;	//other programs can call it from the library
const int AST_PROCEDURE_FLAG_BLOCK     = 0x40;	//last parameter is #block, it's placed directly where it's called
struct AST_Procedure : public AST_Expression {
	AST_Procedure() { type = AST_PROCEDURE; }

	AST_Expression* returnType = NULL;
	vector<bool> must;		//for every returned value, it's marked by #must
	AST_Block* header = NULL;
	AST_Block* body = NULL;
	Token* name = NULL;

	Token* export_name = NULL;		//#export("name"), NULL when it has the same name
	AST_Expression* foreign_library_expression = NULL;
	AST_Type* value_type = NULL;	//type of the procedure used as value
	Token* used_at = NULL;			//copy of generic procedure, the first call of it
	AST_Procedure* used_in = NULL;	//and procedure with this call
};

// (s64, string) -> bool, shape is procedure without body with the same parameters
struct AST_ProcedureType : public AST_Type {
	AST_ProcedureType() { kind = AST_TYPE_PROCEDURE; }

	AST_Procedure* shape = NULL;
	bool is_ready = false;
};

const int AST_CONDITION_FLAG_STATIC = 0x1; // #if, only one branch is compiled
const int AST_FLAG_ASSERT = 0x4;			// #assert(a, "text"), it's #if a { } else { #compile_error("text"); }, both have this flag
const int AST_CONDITION_FLAG_VALUE = 0x2;  // if a then b else c

struct AST_Condition : public AST_Expression {
	AST_Condition() { type = AST_CONDITION; }

	AST_Expression* condition = NULL;
	AST_Expression* body_pass = NULL;
	AST_Expression* body_fail = NULL;
};

//Owns everything what is created during compilation, all is freed at once
class Arena {
private:
	struct Item {
		void* object;
		void (*destroy)(void*);
	};
	vector<Item> items;
public:
	Arena() {}
	Arena(const Arena&) = delete;
	Arena& operator=(const Arena&) = delete;
	~Arena() {
		for (auto& item : items) item.destroy(item.object);
	}

	template<class T>
	T* make() {
		T* object = new T();
		items.push_back({ object, [](void* o) { delete static_cast<T*>(o); } });
		return object;
	}
};

//Thrown after the error was reported
struct CompileError {};

struct Target;

//Prints place, message and line of the code with underlined token. In console it has colors
string place_text(Token* token);		// "test.pyr:3,11 "
string marked_text(Token* token, bool colors);	//line of the code with underlined token
bool use_color_texts();				//can be colors written directly in the text
void print_report(const char* kind, Token* token, const string& message, bool with_code);

class Interpret {
private:
	int error_count = 0;
	set<pair<Token*, string>> reported;	//procedure with #inline is built more times, but its error is printed only once
	bool is_repeated = false;			//the last error, so its info isn't printed too
	deque<string> strings;

	AST_Type_Definition* create_type(int internal_type, int size);
	void report(const char* kind, Token* token, const char* message, va_list args);
public:
	const Target* const target;	//platform of the machine code or NULL when the bytecode is run by BytecodeRunner
	const bool is_direct_run;	//without exe
	bool is_testing = false;	//--test, main runs tests of the main file
	bool is_checking = false;	//--check, main is optional
	map<string, string> unsaved;	//--unsaved, texts for whole paths of imported files
	string library_name;		//of the built library without extension, empty for normal program
	bool is_debug = true;		//errors show calls with lines and names, otherwise only addresses
	const int pointer_size;

	Interpret(const Target* target, bool is_direct_run);
	int first_argument = 1;			//of the program on its command line, for module arguments

	Arena arena;

	template<class T>
	T* create(Token* token, AST_Block* scope) {
		T* expression = arena.make<T>();
		expression->token = token;
		expression->scope = scope;
		return expression;
	}

	const char* keep_string(const string& text);
	const string& keep_code(const string& code);

	void report_error(Token* token, const char* message, ...);
	void report_warning(Token* token, const char* message, ...);
	void report_info(Token* token, const char* message, ...);
	[[noreturn]] void fail(Token* token, const char* message, ...); //report error and throw CompileError

	bool isError() { return error_count > 0; }
	int get_error_count() { return error_count; }

	AST_Type_Definition* type_bool;
	AST_Type_Definition* type_void;
	AST_Type_Definition* type_pointer;
	AST_Type_Definition* type_string;
	AST_Type_Definition* type_definition;
	AST_Type_Definition* type_float, *type_f64;
	AST_Type_Definition* type_char, *type_rune;

	AST_Type_Definition* type_s8;
	AST_Type_Definition* type_s16;
	AST_Type_Definition* type_s32;
	AST_Type_Definition* type_s64;

	AST_Type_Definition* type_u8;
	AST_Type_Definition* type_u16;
	AST_Type_Definition* type_u32;
	AST_Type_Definition* type_u64;

	set<string> changed_names;		//variables with these names are somewhere changed
	//Files and names used there with & operator, these variables can't be only in register
	set<pair<string, string>> address_taken;
	bool outer_address_taken = false; //is there any &@name, its file isn't known, so it's saved without it
	bool is_address_taken(Token* name) {
		return address_taken.count({ name->file_name, name->value }) != 0 || (outer_address_taken && address_taken.count({ "", name->value }) != 0);
	}
};
