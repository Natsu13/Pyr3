#pragma once

#include "Headers.h"
#include "Interpret.h"

//Makes copy of generic procedure, only things created by parser are copied
class Copier {
private:
	Interpret* interpret;
	AST_Block* current_scope = NULL;

	AST_Block* outer_scope = NULL;	//around the procedure, default values of its parameters are there

	//Only for copy of procedure with args: $T...
	string many_name;				//args, empty when nothing is expanded
	int many_count = 0;
	int many_type = -1;				//which copy of the parameter is made, $T is there $T[0]
	bool is_in_many_for = false;	//directly in for it: args, so without loops inside
	vector<pair<string, int>> many_keys;	//i in for it, i: args

	template<class T> T* create_copy(AST_Expression* old);
	template<class T> T* copy_as(T* expression) { return (T*)copy(expression); }

	void copy_items(vector<AST_Expression*>& to, const vector<AST_Expression*>& from);
	bool is_many(AST_Expression* expression);
	AST_Ident* many_ident(Token* token, const string& name, int index);
	AST_Expression* copy_many(AST_Array* index);
	AST_Block* copy_many_for(AST_For* ast_for);
	void mark_many(AST_Expression* old, AST_Expression* copy, bool is_reference);
	AST_Block* copy_loop(AST_Block* block);
	AST_Block* copy_as_block(AST_Expression* old);

	AST_Block* copy_block(AST_Block* block);
	AST_Expression* copy_type(AST_Type* type);
	AST_For* copy_for(AST_For* ast_for);
public:
	Place place;	//of the call, #line and others are changed to it
	AST_Block* call_scope = NULL;	//block with the call of procedure with #expand, @name is searched there
	vector<AST_Ident*> outer_names;	//all of them in the copy

	Copier(Interpret* interpret);

	AST_Expression* copy(AST_Expression* expression);
	AST_Procedure* copy_procedure(AST_Procedure* procedure);
	//for it, name: membersof(x). Types of the members are only for membersof(Type), is_address when members are changed in x and not in its copy
	AST_Block* copy_members_for(AST_For* ast_for, AST_Type* type, const vector<AST_Type*>& types, bool is_address);
	AST_Struct* copy_struct(AST_Struct* type, AST_Block* scope); //with types which are declared in the scope
	AST_Procedure* copy_with_count(AST_Procedure* procedure, int count); //args: $T... is changed to count of normal parameters
};
