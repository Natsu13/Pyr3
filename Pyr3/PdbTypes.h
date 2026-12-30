#pragma once
#include "TypeResolver.h"

//Names of types for debuggers. Two different structs can't have the same name
class TypeNames {
private:
	TypeResolver* types;
	map<AST_Type*, string> names;
	map<string, int> used_names;
public:
	TypeNames(TypeResolver* types) : types(types) {}
	string name_of(AST_Type* type);	//of struct or enum
	string text_of(AST_Type* type);
};

//Changes types of the program to records in PDB. Types which know other ones are always behind them,
//only struct behind pointer is written by name and its content is added later. The same is in compiler/pdb_types.pyr
class PdbTypes {
private:
	struct Member {
		AST_Declaration* declaration;
		int type;
		int offset;
	};

	TypeResolver* types;
	map<string, int> known;					//index by content of the record
	map<AST_Type*, int> structs, forwards;	//finished ones and only their names
	TypeNames names;
	vector<AST_Type*> waiting;				//somebody has only pointer to them

	int add(const string& content, const string& name = "");
	int pointer_to(int type);
	int add_view(const string& name, int data);
	int add_struct(AST_Type* type);
	int forward(AST_Type* type);
	int behind_pointer(AST_Type* type);
	int add_enum(AST_Enum* type);
	int add_procedure(int result, const vector<int>& arguments);
	int passed(AST_Type* type);
public:
	string records;
	string hashes;
	string offsets;		//where are some of the types in records
	int count = 0;

	PdbTypes(TypeResolver* types) : types(types), names(types) {}
	int add_procedure() { return add_procedure(0x03, {}); }	//without parameters and result, it's PROCEDURE_TYPE
	int add_procedure(AST_Procedure* procedure);
	int index_of(AST_Type* type);
	void finish();
};

namespace Pdb {
	const int PROCEDURE_TYPE = 0x1001;

	inline size_t align(size_t value, size_t size) { return (value + size - 1) / size * size; }
	inline void add_number(string& text, uint64_t value, size_t size) { text.append((const char*)&value, size); }
	inline void set_number(string& text, size_t offset, uint64_t value, size_t size) { memcpy(&text[offset], &value, size); }
	inline void fill_to(string& text, size_t size) { if (text.size() < size) text.resize(size); }
	uint32_t checksum(const string& text);
	uint32_t name_hash(const string& name);
}
