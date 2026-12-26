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
	bool absolute;		//64 bit address, otherwise 32 bit distance from the end of the instruction
	int rest;			//bytes of the instruction behind this place
};

struct NativeFunction {
	size_t start;
	size_t end;
	int prologue_size;
	vector<pair<int, int>> pushes;	//offset behind the push and register
	int stack_size;
};

//Place in source code for option --address, the exe has only a part of them
struct CodePlace {
	size_t position;
	Token* token;
	int procedure;		//-1 when it's called by the system
	bool is_error;		//rare code at the end of procedure
};

struct NativeImage {
	string code;
	string data;
	size_t zero_size = 0;
	size_t entry = 0;
	size_t place_offset = 0;	//in data, pointer to the place where was runtime or foreign procedure called
	vector<ForeignProcedure> imports;
	vector<Relocation> relocations;
	vector<NativeFunction> functions;
	vector<CodePlace> places;	//sorted by position
};
