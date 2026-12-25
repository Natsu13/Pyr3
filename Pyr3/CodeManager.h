#pragma once
#include "Headers.h"
#include "Interpret.h"

//Adds build in procedures (print, assert, malloc) to the program when they are not declared
class CodeManager {
private:
	Interpret* interpret;
public:
	CodeManager(Interpret* interpret);
	void add_builtins(AST_Block* block);
	AST_Procedure* create_enum_name(AST_Enum* type, AST_Block* scope);	//returns name of the value or empty string
	static const char* default_prelude(); //for running without prelude.pyr
	static const char* debug_runtime();
};
