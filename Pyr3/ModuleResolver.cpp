#include "ModuleResolver.h"

ModuleResolver::ModuleResolver(Interpret* interpret, TypeResolver* types) {
	this->interpret = interpret;
	this->types = types;
}

void ModuleResolver::expand_conditions(const vector<AST_Block*>& modules) {
	//Conditions of #if can use constants from modules, but not everything exists yet
	report_unknown = false;
	for (auto module : modules) {
		for (auto it : module->expressions) {
			if (it->type == AST_CONDITION && (it->flags & AST_CONDITION_FLAG_STATIC)) resolve_static((AST_Condition*)it);
			if (it->type != AST_DECLARATION || !(it->flags & AST_DECLARATION_FLAG_CONSTANT)) continue;
			auto declaration = (AST_Declaration*)it;
			if (declaration->value != NULL && declaration->value->type != AST_PROCEDURE) resolve(declaration->value);
		}
	}
	report_unknown = true;

	for (auto module : modules) types->expand_conditions(module);
}

void ModuleResolver::resolve(const vector<AST_Block*>& modules) {
	for (auto module : modules) resolve_block(module);
	types->are_modules_resolved = true;
}

void ModuleResolver::resolve_static(AST_Condition* condition) {
	resolve(condition->condition);
	for (auto branch : { condition->body_pass, condition->body_fail }) {
		if (branch == NULL) continue;
		for (auto it : ((AST_Block*)branch)->expressions)
			if (it->type == AST_CONDITION && (it->flags & AST_CONDITION_FLAG_STATIC)) resolve_static((AST_Condition*)it);
	}
}

void ModuleResolver::resolve_block(AST_Block* block) {
	if (block == NULL) return;
	for (auto& it : block->expressions) resolve(it);
}

AST_Expression* ModuleResolver::resolve_expression(AST_Expression* expression) {
	if (expression == NULL) return NULL;

	switch (expression->type) {
	case AST_BLOCK:		resolve_block((AST_Block*)expression); break;
	case AST_TYPE:		resolve_type((AST_Type*)expression); break;
	case AST_OPERATOR:	resolve(((AST_Operator*)expression)->procedure); break;
	case AST_RETURN:	resolve(((AST_Return*)expression)->value); break;
	case AST_TYPESIZEOF: resolve(((AST_TypeSizeOf*)expression)->of); break;
	case AST_PARAMLIST:
		for (auto& it : ((AST_ParamList*)expression)->expressions) resolve(it);
		break;
	case AST_DECLARATION: {
		auto declaration = (AST_Declaration*)expression;
		resolve(declaration->assigmet_type);
		resolve_block(declaration->block_parameters);
		resolve(declaration->value);
		resolve(declaration->default_value);
		break;
	}
	case AST_PROCEDURE: {
		auto procedure = (AST_Procedure*)expression;
		resolve_block(procedure->header);
		resolve(procedure->returnType);
		resolve(procedure->foreign_library_expression);
		resolve_block(procedure->body);
		break;
	}
	case AST_UNARYOP:
		resolve(((AST_Unary*)expression)->left);
		resolve_block(((AST_Unary*)expression)->arguments);
		break;
	case AST_DEFER:		resolve_block(((AST_Defer*)expression)->body); break;
	case AST_BLOCK_CALL:
		resolve(((AST_BlockCall*)expression)->call);
		resolve_block(((AST_BlockCall*)expression)->body);
		break;
	case AST_CONDITION: {
		auto condition = (AST_Condition*)expression;
		resolve(condition->condition);
		bool old = report_unknown;
		if (condition->flags & AST_CONDITION_FLAG_STATIC) report_unknown = false; //it isn't known yet which branch is used
		resolve(condition->body_pass);
		resolve(condition->body_fail);
		report_unknown = old;
		break;
	}
	case AST_STORED:
		resolve(((AST_Stored*)expression)->value);
		for (auto& it : ((AST_Stored*)expression)->arguments) resolve(it);
		break;
	case AST_CAST:
		resolve(((AST_Cast*)expression)->cast_to);
		resolve(((AST_Cast*)expression)->cast_expression);
		break;
	case AST_WHILE:
		resolve(((AST_While*)expression)->condition);
		resolve_block(((AST_While*)expression)->block);
		break;
	case AST_FOR:
		resolve(((AST_For*)expression)->each);
		resolve_block(((AST_For*)expression)->block);
		break;
	case AST_RANGE:
		resolve(((AST_Range*)expression)->from);
		resolve(((AST_Range*)expression)->to);
		break;
	case AST_BINARY: {
		auto binary = (AST_Binary*)expression;
		resolve(binary->left);
		if (binary->operation == BINOP_DOT) return resolve_dot(binary);
		resolve(binary->right);
		break;
	}
	}
	return expression;
}

void ModuleResolver::resolve_type(AST_Type* type) {
	switch (type->kind) {
	case AST_TYPE_POINTER:
		resolve(((AST_Pointer*)type)->point_to);
		break;
	case AST_TYPE_ARRAY:
		resolve(((AST_Array*)type)->size);
		resolve(((AST_Array*)type)->point_to);
		break;
	case AST_TYPE_STRUCT:
	case AST_TYPE_UNION:
		resolve_block(((AST_Struct*)type)->members);
		break;
	case AST_TYPE_VARIANT:
		resolve(((AST_Struct*)type)->tag->enum_type);
		resolve_block(((AST_Struct*)type)->members);
		break;
	case AST_TYPE_PROCEDURE:
		resolve(((AST_ProcedureType*)type)->shape);
		break;
	case AST_TYPE_ENUM:
		resolve(((AST_Enum*)type)->enum_type);
		resolve_block(((AST_Enum*)type)->members);
		break;
	}
}

AST_Expression* ModuleResolver::resolve_dot(AST_Binary* binary) {
	if (binary->left->type != AST_IDENT || binary->right->type != AST_IDENT || (binary->left->flags & AST_IDENT_FLAG_OUTER)) return binary;

	auto module_name = ((AST_Ident*)binary->left)->name;
	auto declaration = types->find_declaration(module_name->value, binary->left->scope);
	if (declaration == NULL || declaration->value == NULL || declaration->value->type != AST_DIRECTIVE) return binary;

	auto module = ((AST_Directive*)declaration->value)->module;
	auto ident = (AST_Ident*)binary->right;
	auto found = types->find_declaration(ident->name->value, module);
	if ((found == NULL || found->scope != module) && !report_unknown) return binary;
	if (found == NULL || found->scope != module) //prelude is visible from the module, but it isn't part of it
		interpret->fail(ident->name, "Module '%s' has no '%s'", module_name->value.c_str(), ident->name->value.c_str());
	ident->scope = module;
	ident->flags |= AST_IDENT_FLAG_MODULE;
	return ident;
}
