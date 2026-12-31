#pragma once
#include "DebugWriter.h"
#include "PdbTypes.h"

//Writes lines, procedures, variables and types as text, so also simple program can be debugger. Used by examples/lib/debugger.pyr
//Every line is one record: its kind, numbers and the name at the end. The same is in compiler/debug_text.pyr
class DebugText : private DebugWriter {
private:
	TypeResolver* types;
	TypeNames names;
	string text;
	vector<pair<string, AST_Type*>> used_types;		//written at the end
	map<string, size_t> type_indexes;

	void add(const char* kind, const vector<long long>& numbers, const string& name = "");
	long long use_type(AST_Type* type);
	int number_of(int reg) const;
	void add_function(const Function& function, size_t address);
	void add_type(const string& name, AST_Type* type);
public:
	DebugText(const Program& program, const NativeImage& image);
	//Addresses of the code and of the global variables, on Windows from the start of the exe
	bool write(const fs::path& file, size_t code, size_t zero);
};
