#pragma once
#include "NativeImage.h"

//Foreign procedure from library "syscall 1" is directly call of Linux and "wasm f64.sqrt" is instruction of WebAssembly
bool is_system_call(const ForeignProcedure& foreign);
//Procedure from "linked libc.so.6" is there only when the program uses also some other library, otherwise its result is -1.
//So program without libraries doesn't need libc only for it
bool is_linked_only(const ForeignProcedure& foreign);
bool is_wasm_instruction(const ForeignProcedure& foreign);

//Table of lines, the same numbers are in runtime.pyr
const int LINE_LIBRARY = 1;
const int LINE_START = 2;
const int LINE_ERRORS = 4;
const int LINE_OUTSIDE = 6;

//What is the same for machine code and WebAssembly: which procedures are used and data of the program
class ImageGenerator {
protected:
	const Program& program;
	const bool is_direct_run;
	const bool with_colors;
	NativeImage image;
	vector<int> ends;				//of code of procedures
	vector<int> results;			//counts of returned values
	vector<bool> used;				//procedures which can be really called
	vector<int> imports;			//index of import for foreign procedures
	map<string, Symbol> strings;
	map<const DataBlock*, Symbol> blocks;
	Symbol globals = {}, current_place = {};

	Symbol add_string(const string& text, size_t count);		//the program sees only the given count of characters
	Symbol add_string(const string& text) { return add_string(text, text.size()); }
	Symbol zero_memory(size_t size);
	Symbol add_block(const DataBlock* block);
	Symbol place_of(Token* token);
	bool is_library(Token* token);
	void find_used();
	void prepare();
public:
	ImageGenerator(const Program& program, bool is_direct_run);
};
