#pragma once
#include "Bytecode.h"

//Finished machine code, format of file (exe) doesn't matter here
enum Section { SECTION_CODE, SECTION_DATA, SECTION_ZERO, SECTION_IMPORT };

struct Symbol {
	Section section;
	size_t offset;		//index for SECTION_IMPORT
};

//Place where must be address of the symbol written, when it's known
struct Relocation {
	Section section;
	size_t offset;
	Symbol target;
	bool absolute;		//64 bit address, otherwise 32 bit distance from the end of the instruction. ARM64 has there instructions adrp and add
	int rest;			//bytes of the instruction behind this place
};

//Part of the variable is there between two positions, only in optimized program
enum PlaceKind { PLACE_IN_REGISTER, PLACE_ON_STACK, PLACE_NUMBER };
struct NativePlace {
	int offset, size;	//in the variable, size is 0 for the whole one
	PlaceKind kind;
	long long value;	//register, offset from rsp or the number
	size_t from, to;
};

//Where is the variable on the stack, positions are from the start of the function
struct NativeVariable {
	const VariableInfo* info;
	int offset;			//from rsp
	size_t from;
	size_t to;
	vector<NativePlace> places;	//only with Program::follows_variables, offset isn't used then
};

struct NativeFunction {
	size_t start;
	size_t end;
	int prologue_size;
	int open_offset = 0;	//the frame is ready there, on ARM64 is address of return is stored by the first instruction of the opening
	int link_offset = 0;	//behind this instruction
	vector<pair<int, int>> pushes;	//offset behind the push and register, on ARM64 it's stored behind the opening
	struct SavedFloat { int position, reg, offset; };	//behind which instruction and where on the stack
	vector<SavedFloat> saved_floats;
	int stack_size;
	vector<pair<int, int>> stack_changes;	//behind the start: position and size of the frame with address of return
	int body = 0;		//parameters are on their places from here
	vector<NativeVariable> variables;	//only with Program::with_variables or follows_variables
};

//Place in source code for option --address, the exe has only a part of them
struct CodePlace {
	size_t position;
	Token* token;
	int procedure;		//-1 when it's called by the system
	bool is_error;		//rare code at the end of procedure
};

struct NativeImage {
	bool is_arm = false;
	string code;
	string data;
	size_t zero_size = 0;
	size_t entry = 0;
	size_t globals = 0;			//in SECTION_ZERO
	size_t place_offset = 0;	//in data, pointer to the place where was runtime or foreign procedure called
	vector<ForeignProcedure> imports;
	vector<pair<string, size_t>> exports;	//name and position in code, sorted by name
	vector<Relocation> relocations;
	vector<NativeFunction> functions;
	vector<CodePlace> places;	//sorted by position
};
