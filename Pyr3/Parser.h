#pragma once

#include "Headers.h"
#include "Lexer.h"
#include "Interpret.h"

class Parser {
private:
	Interpret* interpret;
	bool generic_allowed = false;	//$T can be only in type of declaration
	bool generic_found = false;
	bool is_in_expand = false;	//body of procedure with #expand
	bool is_typed_list = false;	//View { 1, 2 } can be here, in condition is { start of the body
	AST_Expression* parse_outer();
	bool in_c_struct = false;	//types written inside of #c_struct are the same
	Lexer* lexer;
	AST_Block* current_scope = NULL;
	AST_Block* main_scope = NULL;
	string declared_name;	//of declaration whose value is parsed
	string procedure_name;	//which is parsed, for #procedure
	bool keeps_tests = false;	//only in the main file with --test
	int static_depth = 0; //how many #if are around

	Token* token() { return lexer->peek_next_token(); }
	bool is(int type) { return token()->type == type; }
	Token* eat();
	bool eat_if(int type);
	Token* expect(int type, const char* where);

	template<class T> T* make(Token* at) { return interpret->create<T>(at, current_scope); }

	void parse_statements(AST_Block* block);
	AST_Condition* parse_static_assert(Token* start);
	bool parse_test(vector<AST_Expression*>& list);	//false when there is something else
	AST_Block* parse_block();
	AST_Block* parse_body();
	AST_Expression* parse_statement();
	AST_Expression* parse_body_or_statement();

	bool is_declaration();
	AST_Declaration* parse_declaration(AST_Block* value_scope = NULL);
	AST_Expression* parse_list();
	AST_Expression* parse_list_or_expression();
	AST_Expression* parse_typed_list(AST_Expression* type);
	AST_Expression* parse_any_statement();
	AST_Expression* parse_choice();

	AST_Expression* parse_values();
	AST_Expression* parse_expression();
	AST_Expression* parse_binary(int prec);
	AST_Expression* parse_prefix();
	AST_Expression* parse_postfix(AST_Expression* left);
	AST_Expression* parse_operand();
	AST_Literal* parse_number();

	bool is_type_keyword();
	AST_Expression* parse_type();
	int end_of_bracket();			//position behind the bracket which starts here
	bool is_list_of_types();		//(s64, bool) behind ->, but not (s64) -> bool
	bool is_procedure_type();		//otherwise it is procedure with body
	AST_Type* parse_procedure_type();
	AST_Struct* parse_struct(int kind);
	void parse_generic_types(AST_Struct* type);	//struct ($A, $B)
	AST_Type* parse_enum();

	void mark_changed(AST_Expression* expression);
	AST_Procedure* parse_procedure(bool is_conversion = false);
	AST_Ident* parse_ident();
	AST_Expression* parse_condition();
	AST_Condition* parse_static_condition(Token* start);
	AST_Block* parse_static_body();
	AST_Expression* parse_while();
	AST_Expression* parse_switch();
	AST_Expression* parse_case(Token* name);
	AST_Block* parse_case_body(AST_Expression* condition, Token* name, AST_Expression* value);
	AST_Expression* parse_for();
	AST_Expression* parse_side(int prec);
	AST_Expression* parse_return();
	AST_Expression* parse_cast();
	AST_Expression* parse_typesizeof();
	AST_Expression* parse_operator();
	AST_Expression* parse_directive();
	AST_Expression* parse_asm(Token* start);
	void parse_asm_operand(AST_Asm* code, AsmInstruction& instruction);
	int add_asm_variable(AST_Asm* code, bool is_address);
	AST_Declaration* parse_block_parameter();
	AST_Expression* parse_return_type(AST_Procedure* procedure);
	AST_Expression* parse_block_call(AST_Unary* call);
	bool is_block_call();
	AST_Directive* parse_import(Token* start);
public:
	Parser(Interpret* interpret, Lexer* lexer);
	AST_Block* parse(AST_Block* main_block = NULL, bool with_tests = false); //adds to the main block or creates new one
};
