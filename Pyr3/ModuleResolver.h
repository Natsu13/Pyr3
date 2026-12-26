#pragma once

#include "Interpret.h"
#include "TypeResolver.h"

//Changes module.name to ident which is searched in the block of the module,
//so the rest of the compiler doesn't have to know about modules
class ModuleResolver {
private:
	Interpret* interpret;
	TypeResolver* types;
	bool report_unknown = true;

	template<class T> void resolve(T*& expression) { expression = (T*)resolve_expression(expression); }
	AST_Expression* resolve_expression(AST_Expression* expression);
	void resolve_block(AST_Block* block);
	void resolve_static(AST_Condition* condition);
	AST_Expression* resolve_dot(AST_Binary* binary);
	void resolve_type(AST_Type* type);
public:
	ModuleResolver(Interpret* interpret, TypeResolver* types);
	void expand_conditions(const vector<AST_Block*>& modules);	//#if outside of procedures
	void resolve(const vector<AST_Block*>& modules);
	void resolve(AST_Procedure* procedure) { resolve_expression(procedure); }
	void resolve_branch(AST_Block* branch) { resolve_block(branch); }	//used one from #if in procedure, reports what is missing there
};
