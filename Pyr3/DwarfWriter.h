#pragma once
#include "DebugWriter.h"
#include "PdbTypes.h"

//Writes DWARF, from it gdb knows lines, procedures, variables and types of the program for Linux. The same is in compiler/dwarf.pyr
class DwarfWriter : private DebugWriter {
private:
	TypeResolver* types;
	TypeNames names;
	string info, lines, frames, places;
	vector<pair<string, AST_Type*>> used_types;		//written at the end, the first ones have no type
	map<string, size_t> type_indexes;
	vector<pair<size_t, size_t>> type_uses;			//place in info and index of the type, address is known later

	void use_type(size_t index);
	void use_type(AST_Type* type);
	bool is_text(AST_Type* type) const;
	void add_variable(int kind, const string& name, AST_Type* type, const string& place);
	void add_local(int kind, const NativeVariable& variable, size_t start);
	string place_of(const NativePlace& place, const NativeVariable& variable) const;
	void add_places(const NativeVariable& variable, size_t start);
	void add_function(const Function& function, size_t address);
	void add_lines(const Function& function, size_t address);
	void add_frame(const NativeFunction& function, size_t address);
	void add_types();
	void add_type(const string& name, AST_Type* type);
	string file_table() const;
public:
	DwarfWriter(const Program& program, const NativeImage& image);
	//Names and content of sections, addresses are of the code and of the global variables
	vector<pair<string, string>> sections(size_t code, size_t zero);
};
