#include "Parser.h"
#include "Arm64Encoder.h"
#include "Target.h"
#include "TypeResolver.h"

Parser::Parser(Interpret* interpret, Lexer* lexer) {
	this->interpret = interpret;
	this->lexer = lexer;
}

Token* Parser::eat() {
	Token* eaten = token();
	lexer->eat_token();
	return eaten;
}

bool Parser::eat_if(int type) {
	if (!is(type)) return false;
	lexer->eat_token();
	return true;
}

Token* Parser::expect(int type, const char* where) {
	if (!is(type)) {
		interpret->fail(token(), "Expected '%s' %s but found '%s'",
			token_to_string(type).c_str(), where, token_to_string(token()->type).c_str());
	}
	return eat();
}

AST_Block* Parser::parse(AST_Block* main_block, bool with_tests) {
	keeps_tests = with_tests;
	main_scope = main_block != NULL ? main_block : make<AST_Block>(token());
	main_scope->flags |= AST_BLOCK_FLAG_MAIN_BLOCK;
	current_scope = main_scope;

	parse_statements(main_scope);
	if (!is(TOKEN_EOF)) interpret->fail(token(), "Unexpected '}', there is no open block");

	return main_scope;
}

//Constants, procedures and types can be also behind return
static bool is_code(AST_Expression* expression) {
	return expression->type != AST_OPERATOR && expression->type != AST_DIRECTIVE && !(expression->type == AST_DECLARATION && (expression->flags & AST_DECLARATION_FLAG_CONSTANT));
}

//print :: (value: $T) #intrinsic;   was needed in old programs, now it's normal procedure in prelude
static bool is_old_intrinsic(AST_Expression* expression) {
	if (expression->type != AST_DECLARATION || strcmp(expression->token->file_name, "builtins") == 0) return false;
	auto value = ((AST_Declaration*)expression)->value;
	return value != NULL && value->type == AST_PROCEDURE && (value->flags & AST_PROCEDURE_FLAG_INTRINSIC);
}

void Parser::parse_statements(AST_Block* block) {
	AST_Block* saved = current_scope;
	current_scope = block;
	AST_Expression* jump = NULL;	//nothing behind it can run

	while (!is(TOKEN_EOF) && !is('}')) {
		if (eat_if(';') || parse_test(block->expressions)) continue;

		Token* start = token();
		AST_Expression* expression = parse_statement();
		if (jump != NULL && is_code(expression)) {
			interpret->report_warning(start, "Code after '%s' never runs", jump->type == AST_RETURN ? "return" : ((AST_Jump*)jump)->is_break ? "break" : "continue");
			jump = NULL;
		}
		if (expression->type == AST_RETURN || expression->type == AST_JUMP) jump = expression;
		if (expression->type == AST_OPERATOR)
			main_scope->expressions.push_back(expression); //all operators go to main scope!
		else if (!is_old_intrinsic(expression))
			block->expressions.push_back(expression);
	}

	current_scope = saved;
}

// #test "name" { }   is procedure without parameters, main made for --test calls it. Otherwise nothing stays from it
bool Parser::parse_test(vector<AST_Expression*>& list) {
	if (!is(TOKEN_DIRECTIVE) || lexer->peek_token(1)->value != "test") return false;
	Token* start = eat();
	eat();
	if (current_scope != main_scope) interpret->fail(start, "#test can be used only outside of blocks");
	if (!is(TOKEN_STRING) || token()->value.empty()) interpret->fail(token(), "Expected name of the test in quotes after #test");
	Token* name = eat();

	auto changed = interpret->changed_names;
	auto addresses = interpret->address_taken;
	bool outer = interpret->outer_address_taken;
	size_t count = main_scope->expressions.size();
	AST_Expression* call = is('(') ? parse_postfix(make<AST_Ident>(name)) : NULL;	//arguments for procedure run in module testing
	string saved_name = procedure_name;
	procedure_name = "test \"" + name->value + "\"";

	auto procedure = make<AST_Procedure>(start);
	procedure->name = interpret->arena.make<Token>();
	*procedure->name = *start;
	procedure->name->value = procedure_name;
	procedure->header = make<AST_Block>(start);
	AST_Block* saved = current_scope;
	current_scope = procedure->header;
	procedure->body = parse_block();
	procedure->body->belongs_to_procedure = procedure;
	current_scope = saved;
	procedure_name = saved_name;

	if (!keeps_tests) {
		interpret->changed_names.swap(changed);
		interpret->address_taken.swap(addresses);
		interpret->outer_address_taken = outer;
		main_scope->expressions.resize(count);	//operators from the test are there
		return true;
	}
	auto declaration = make<AST_Declaration>(name);
	declaration->flags |= AST_DECLARATION_FLAG_CONSTANT | AST_DECLARATION_FLAG_TEST;
	declaration->test_call = call;
	declaration->ident = make<AST_Ident>(name);
	declaration->ident->name = interpret->arena.make<Token>();
	*declaration->ident->name = *start;
	declaration->ident->name->value = "__test_" + to_string(start->row) + "_" + to_string(start->column);
	declaration->value = procedure;
	list.push_back(declaration);
	return true;
}

AST_Block* Parser::parse_block() {
	AST_Block* block = make<AST_Block>(token());
	expect('{', "at the start of block");
	parse_statements(block);
	expect('}', "at the end of block");
	return block;
}

//Body of loop, one statement gets its own block too so it can see variables of the loop
AST_Block* Parser::parse_body() {
	if (is('{')) return parse_block();

	AST_Block* block = make<AST_Block>(token());
	AST_Block* saved = current_scope;
	current_scope = block;
	block->expressions.push_back(parse_statement());
	current_scope = saved;
	return block;
}

AST_Expression* Parser::parse_body_or_statement() {
	return is('{') ? parse_block() : parse_statement();
}

AST_Expression* Parser::parse_statement() {
	bool saved = is_typed_list;
	is_typed_list = false;
	auto statement = parse_any_statement();
	is_typed_list = saved;
	return statement;
}

AST_Expression* Parser::parse_any_statement() {
	switch (token()->type) {
	case '{':						return parse_block();
	case TOKEN_DIRECTIVE:			return parse_directive();
	case TOKEN_KEYWORD_IF:			return parse_condition();
	case TOKEN_KEYWORD_WHILE:		return parse_while();
	case TOKEN_KEYWORD_SWITCH:		return parse_switch();
	case TOKEN_KEYWORD_CASE:		interpret->fail(token(), "'case' can be used only in switch");
	case TOKEN_KEYWORD_FOR:			return parse_for();
	case TOKEN_KEYWORD_RETURN:		return parse_return();
	case TOKEN_KEYWORD_OPERATOR:	return parse_operator();
	case TOKEN_KEYWORD_DEFER: {
		auto defer = make<AST_Defer>(eat());
		defer->body = parse_body();
		return defer;
	}
	case TOKEN_KEYWORD_BREAK:
	case TOKEN_KEYWORD_CONTINUE: {
		auto jump = make<AST_Jump>(token());
		jump->is_break = eat()->type == TOKEN_KEYWORD_BREAK;
		if (is(TOKEN_IDENT) && token()->row == jump->token->row) jump->name = eat(); //break i
		return jump;
	}
	}

	if (is_declaration()) return parse_declaration();

	AST_Expression* left = parse_expression();
	if (left->type == AST_UNARYOP && ((AST_Unary*)left)->operation == UNOP_CALL && is_block_call()) return parse_block_call((AST_Unary*)left);
	if (!is(',')) return left;

	// a, b = b, a;
	auto list = make<AST_ParamList>(left->token);
	list->expressions.push_back(left);
	while (eat_if(',')) list->expressions.push_back(parse_binary(0));

	auto assigment = make<AST_Binary>(expect('=', "after list of variables"));
	assigment->operation = BINOP_ASIGN;
	assigment->left = list;
	for (auto it : list->expressions) mark_changed(it);
	assigment->right = parse_values();
	return assigment;
}

// { or row, column: {
static const char* BELOW = "below";
bool Parser::is_block_call() {
	if (is('{') || (is(TOKEN_DIRECTIVE) && lexer->peek_token(1)->value == BELOW)) return true;
	int i = 0;
	while (lexer->peek_token(i)->type == TOKEN_IDENT && lexer->peek_token(i + 1)->type == ',') i += 2;
	return lexer->peek_token(i)->type == TOKEN_IDENT && lexer->peek_token(i + 1)->type == ':' && lexer->peek_token(i + 2)->type == '{';
}

AST_Expression* Parser::parse_block_call(AST_Unary* call) {
	auto block_call = make<AST_BlockCall>(call->token);
	block_call->call = call;
	call->flags |= UNOP_FLAG_WITH_BLOCK;
	if (is(TOKEN_DIRECTIVE) && lexer->peek_token(1)->value == BELOW) { //use_memory(&arena) #below;   block is everything to the end of this one
		block_call->body = make<AST_Block>(eat());
		eat();
		expect(';', "after #below");
		block_call->body->flags |= AST_BLOCK_FLAG_BELOW;
		parse_statements(block_call->body);
		return block_call;
	}
	if (!is('{')) {
		do block_call->names.push_back(eat()); while (eat_if(','));
		expect(':', "before block");
	}
	block_call->body = parse_block();
	return block_call;
}

// bool #must
AST_Expression* Parser::parse_return_type(AST_Procedure* procedure) {
	auto type = parse_type();
	bool must = is(TOKEN_DIRECTIVE) && lexer->peek_token(1)->value == "must";
	if (must) { eat(); eat(); }
	procedure->must.push_back(must);
	return type;
}

// block: #block (index: s64)
AST_Declaration* Parser::parse_block_parameter() {
	auto declaration = make<AST_Declaration>(token());
	declaration->flags |= AST_DECLARATION_FLAG_BLOCK;
	declaration->ident = parse_ident();
	for (int i = 0; i < 3; i++) eat(); // : # block
	declaration->block_parameters = make<AST_Block>(token());
	if (!eat_if('(')) return declaration;

	AST_Block* saved = current_scope;
	current_scope = declaration->block_parameters;
	while (!is(')')) {
		if (!is_declaration() || lexer->peek_token(1)->type == ',') interpret->fail(token(), "Expected 'name: type' as parameter of block");
		auto parameter = parse_declaration();
		if (parameter->value != NULL || parameter->assigmet_type == NULL || (parameter->flags & TYPE_DEFINITION_GENERIC))
			interpret->fail(parameter->token, "Parameter of block must be only 'name: type'");
		declaration->block_parameters->expressions.push_back(parameter);
		if (!eat_if(',')) break;
	}
	current_scope = saved;
	expect(')', "after parameters of block");
	return declaration;
}

// x: or a, b:
bool Parser::is_declaration() {
	int i = 0;
	while (lexer->peek_token(i)->type == TOKEN_IDENT && lexer->peek_token(i + 1)->type == ',') i += 2;
	return lexer->peek_token(i)->type == TOKEN_IDENT && lexer->peek_token(i + 1)->type == ':';
}

AST_Declaration* Parser::parse_declaration(AST_Block* value_scope) {
	auto declaration = make<AST_Declaration>(token());
	declaration->ident = parse_ident();

	if (is(',')) {
		declaration->param_list = make<AST_ParamList>(declaration->token);
		AST_Ident* ident = declaration->ident;
		while (true) {
			auto item = make<AST_Declaration>(ident->token);
			item->ident = ident;
			item->belongs_to = declaration;
			item->index = (int)declaration->param_list->expressions.size();
			declaration->param_list->expressions.push_back(item);
			if (!eat_if(',')) break;
			ident = parse_ident();
		}
	}

	expect(':', "in declaration");

	if (!is(':') && !is('=')) {
		if (declaration->param_list != NULL)
			interpret->fail(token(), "Param list declaration can't have specified type, please use :=");

		generic_allowed = true; //value: $T, value: *$T
		generic_found = false;
		if (is(TOKEN_KEYWORD_TYPEOF)) { //type: typeof($T), the argument is type
			auto type = make<AST_TypeSizeOf>(eat());
			type->flags |= AST_TYPESIZEOF_IS_TYPEOF;
			expect('(', "after typeof");
			type->of = parse_type();
			expect(')', "after typeof");
			if (!generic_found) interpret->fail(type->token, "'typeof' can be here only for parameter with new type, for example 'type: typeof($T)'");
			declaration->assigmet_type = type;
		}
		else declaration->assigmet_type = parse_type();
		if (generic_found) declaration->flags |= TYPE_DEFINITION_GENERIC;
		generic_allowed = generic_found = false;
	}

	if (eat_if(':')) declaration->flags |= AST_DECLARATION_FLAG_CONSTANT;
	else if (!eat_if('=')) return declaration;

	AST_Block* saved = current_scope;
	if (value_scope != NULL) current_scope = value_scope;
	const string& directive_name = lexer->peek_token(1)->value;
	if (is(TOKEN_DIRECTIVE) && (directive_name == "import" || directive_name == "program" || directive_name == "runtime")) { // math :: #import "math.pyr"
		if (!(declaration->flags & AST_DECLARATION_FLAG_CONSTANT) || declaration->param_list != NULL || declaration->assigmet_type != NULL)
			interpret->fail(token(), "%s must be 'name :: #%s'", directive_name == "import" ? "Named import" : directive_name == "program" ? "Program" : "Runtime", directive_name.c_str());
		Token* start = eat();
		Token* name = eat();
		if (name->value == "import") declaration->value = parse_import(start);
		else {
			if (current_scope != main_scope || static_depth > 0) interpret->fail(start, "#%s can be used only outside of blocks", name->value.c_str());
			auto directive = make<AST_Directive>(start);
			directive->directive_type = name->value == "program" ? AST_DIRECTIVE_TYPE_PROGRAM : AST_DIRECTIVE_TYPE_RUNTIME;
			declaration->value = directive;
		}
	}
	else if (is('{')) {
		declaration->value = parse_list();
		if ((declaration->flags & AST_DECLARATION_FLAG_CONSTANT) && declaration->param_list == NULL) { //value is made as by #run
			auto stored = make<AST_Stored>(declaration->value->token);
			stored->value = declaration->value;
			declaration->value = stored;
		}
	}
	else if (declaration->param_list != NULL) declaration->value = parse_values();
	else {
		declared_name = declaration->ident->name->value;
		declaration->value = parse_list_or_expression();
		bool is_membersof = declaration->value->type == AST_TYPESIZEOF && (declaration->value->flags & AST_TYPESIZEOF_IS_MEMBERSOF);
		if ((declaration->flags & AST_DECLARATION_FLAG_CONSTANT) && (is_membersof || TypeResolver::is_typed_list(declaration->value))) { //the same as #run membersof(x)
			auto stored = make<AST_Stored>(declaration->value->token);
			stored->value = declaration->value;
			declaration->value = stored;
		}
	}
	current_scope = saved;

	if (declaration->value->type == AST_PROCEDURE)
		((AST_Procedure*)declaration->value)->name = declaration->ident->name;
	else if (declaration->value->type == AST_TYPE)
		((AST_Type*)declaration->value)->name = declaration->ident;

	return declaration;
}

// { 1, 2, 3 }
AST_Expression* Parser::parse_list() {
	auto list = make<AST_Block>(eat());
	list->flags |= AST_BLOCK_FLAG_LIST;
	while (!is('}')) {
		if (is(TOKEN_IDENT) && lexer->peek_token(1)->type == '=') { //{ y = 2 }
			Token* name = eat();
			eat();
			for (auto it : list->names) if (it->value == name->value) interpret->fail(name, "Value of '%s' is already there", name->value.c_str());
			list->names.push_back(name);
		}
		else if (!list->names.empty()) interpret->fail(token(), "Value without name can't be behind value with name");
		list->expressions.push_back(parse_list_or_expression());
		if (!eat_if(',')) break;
	}
	expect('}', "at the end of list");
	return list;
}

AST_Expression* Parser::parse_list_or_expression() {
	bool saved = is_typed_list;
	is_typed_list = true;
	auto value = is('{') ? parse_list() : parse_expression();
	is_typed_list = saved;
	return value;
}

//View { 1, 2 } is cast of the list
AST_Expression* Parser::parse_typed_list(AST_Expression* type) {
	auto cast = make<AST_Cast>(type->token);
	cast->cast_to = type;
	cast->cast_expression = parse_list();
	return cast;
}

// if a > 3 then 1 else 2
AST_Expression* Parser::parse_choice() {
	auto condition = make<AST_Condition>(eat());
	condition->flags |= AST_CONDITION_FLAG_VALUE;
	condition->condition = parse_binary(0);
	if (!is(TOKEN_IDENT) || token()->value != "then") interpret->fail(token(), "Expected 'then' after condition, value is 'if a then b else c'");
	eat();
	condition->body_pass = parse_side(0);
	expect(TOKEN_KEYWORD_ELSE, "after value for 'then'");
	condition->body_fail = parse_side(0);
	return condition;
}

//One value or more values divided by comma
AST_Expression* Parser::parse_values() {
	AST_Expression* first = parse_list_or_expression();
	if (!is(',')) return first;

	auto list = make<AST_ParamList>(first->token);
	list->expressions.push_back(first);
	while (eat_if(',')) list->expressions.push_back(parse_list_or_expression());
	return list;
}

AST_Expression* Parser::parse_expression() {
	AST_Expression* left = parse_binary(0);

	int operation;
	switch (token()->type) {
	case '=':						operation = BINOP_ASIGN; break;
	case TOKEN_INCREMENT_ASIGN:		operation = BINOP_PLUS_ASIGN; break;
	case TOKEN_DECREMENT_ASIGN:		operation = BINOP_MINUS_ASIGN; break;
	case TOKEN_MUL_ASING:			operation = BINOP_TIMES_ASIGN; break;
	case TOKEN_DIV_ASING:			operation = BINOP_DIV_ASIGN; break;
	case TOKEN_MOD_ASING:			operation = BINOP_MOD_ASIGN; break;
	case TOKEN_BAND_ASING:			operation = BINOP_AND_ASIGN; break;
	case TOKEN_BOR_ASING:			operation = BINOP_OR_ASIGN; break;
	case TOKEN_BXOR_ASING:			operation = BINOP_XOR_ASIGN; break;
	case TOKEN_SHIFT_LEFT_ASING:	operation = BINOP_SHIFT_LEFT_ASIGN; break;
	case TOKEN_SHIFT_RIGHT_ASING:	operation = BINOP_SHIFT_RIGHT_ASIGN; break;
	default: return left;
	}

	auto assigment = make<AST_Binary>(eat());
	assigment->operation = operation;
	assigment->left = left;
	mark_changed(left);
	assigment->right = operation == BINOP_ASIGN || is('{') ? parse_list_or_expression() : parse_expression();
	return assigment;
}

struct BinaryOperator {
	int prec; //bigger number binds stronger
	int operation;
};

static BinaryOperator get_binary_operator(int token_type) {
	switch (token_type) {
	case TOKEN_OR:			return { 10, BINOP_LOGIC_OR };
	case TOKEN_AND:			return { 20, BINOP_LOGIC_AND };
	case TOKEN_EQUAL:		return { 30, BINOP_ISEQUAL };
	case TOKEN_NOTEQUAL:	return { 30, BINOP_ISNOTEQUAL };
	case '<':				return { 40, BINOP_LESS };
	case '>':				return { 40, BINOP_GREATER };
	case TOKEN_LESSEQUAL:	return { 40, BINOP_LESSEQUAL };
	case TOKEN_MOREEQUAL:	return { 40, BINOP_GREATEREQUAL };
	case TOKEN_BOR:			return { 50, BINOP_BITWISE_OR };
	case TOKEN_BXOR:		return { 55, BINOP_BITWISE_XOR };
	case TOKEN_BAND:		return { 60, BINOP_BITWISE_AND };
	case TOKEN_SHIFT_LEFT:	return { 65, BINOP_SHIFT_LEFT };
	case TOKEN_SHIFT_RIGHT:	return { 65, BINOP_SHIFT_RIGHT };
	case '+':				return { 70, BINOP_PLUS };
	case '-':				return { 70, BINOP_MINUS };
	case '*':				return { 80, BINOP_TIMES };
	case '/':				return { 80, BINOP_DIV };
	case '%':				return { 80, BINOP_MOD };
	}
	return { 0, 0 };
}

//Also { 1, 2 }, body can't start behind operator, then and else
AST_Expression* Parser::parse_side(int prec) { return is('{') ? parse_list() : parse_binary(prec); }

AST_Expression* Parser::parse_binary(int prec) {
	AST_Expression* left = parse_prefix();

	while (true) {
		//procedure and type end the expression, next token belongs to the next statement
		if (left->type == AST_PROCEDURE || (left->type == AST_TYPE && !(left->flags & ARRAY_IDENT) && lexer->peek_token(-1)->type == '}'))
			return left;

		auto op = get_binary_operator(token()->type);
		if (op.prec <= prec) return left;

		auto binary = make<AST_Binary>(eat());
		binary->operation = op.operation;
		binary->left = left;
		binary->right = parse_side(op.prec);
		left = binary;
	}
}

AST_Expression* Parser::parse_prefix() {
	int operation;
	switch (token()->type) {
	case '*':				operation = UNOP_DEF; break;
	case '&':				operation = UNOP_REF; break;
	case '-':				operation = UNOP_MINUS; break;
	case '!':				operation = UNOP_NOT; break;
	case '~':				operation = UNOP_BITWISE_NOT; break;
	case TOKEN_KEYWORD_IF:	return parse_choice();
	case TOKEN_INCREMENT:	operation = UNOP_INCREMENT; break;
	case TOKEN_DECREMENT:	operation = UNOP_DECREMENT; break;
	default: return parse_postfix(parse_operand());
	}

	Token* start = eat();

	if (operation == UNOP_MINUS && is(TOKEN_NUMBER)) { // -5
		AST_Literal* number = parse_number();
		number->token = start;
		number->integer_value = (long long)(0 - (unsigned long long)number->integer_value);
		number->float_value = -number->float_value;
		return number;
	}

	auto unary = make<AST_Unary>(start);
	unary->operation = operation;
	unary->left = parse_prefix();

	if (operation == UNOP_INCREMENT || operation == UNOP_DECREMENT) mark_changed(unary->left);
	if (operation == UNOP_REF && unary->left->type == AST_IDENT && (unary->left->flags & AST_IDENT_FLAG_OUTER)) {
		interpret->outer_address_taken = true;
		interpret->address_taken.insert({ "", ((AST_Ident*)unary->left)->name->value });
	}
	else if (operation == UNOP_REF && unary->left->type == AST_IDENT)
		interpret->address_taken.insert({ ((AST_Ident*)unary->left)->name->file_name, ((AST_Ident*)unary->left)->name->value });

	return unary;
}

// a.b.c, a[0], a(), a++
AST_Expression* Parser::parse_postfix(AST_Expression* left) {
	if (left->type == AST_PROCEDURE || (left->type == AST_TYPE && !(left->flags & ARRAY_IDENT))) return left;

	while (true) {
		Token* start = token();

		if (is('.') || (is('?') && lexer->peek_token(1)->type == '.')) {
			auto binary = make<AST_Binary>(start);
			binary->operation = BINOP_DOT;
			if (eat_if('?')) binary->flags |= BINOP_FLAG_NOTHARD;
			eat();
			binary->left = left;
			binary->right = parse_ident();
			left = binary;
		}
		else if (eat_if('[')) {
			auto index = make<AST_Array>(start);
			index->flags |= ARRAY_IDENT;
			index->point_to = left;
			if (!is(TOKEN_RANGE)) index->size = parse_expression();
			if (is(TOKEN_RANGE)) { //a[1..2], a[1..], a[..2]
				auto range = make<AST_Range>(eat());
				range->from = index->size;
				if (!is(']')) range->to = parse_expression();
				index->size = range;
			}
			expect(']', "after index");
			left = index;
		}
		else if (eat_if('(')) {
			auto call = make<AST_Unary>(left->token);
			call->operation = UNOP_CALL;
			call->left = left;
			call->arguments = make<AST_Block>(start);
			while (!is(')')) {
				if (is(TOKEN_IDENT) && lexer->peek_token(1)->type == '=') { //f(count = 5)
					Token* name = eat();
					eat();
					for (auto it : call->names) if (it->value == name->value) interpret->fail(name, "Argument '%s' is already there", name->value.c_str());
					call->names.push_back(name);
				}
				else if (!call->names.empty()) interpret->fail(token(), "Argument without name can't be behind argument with name");
				auto argument = parse_list_or_expression();
				if (is(TOKEN_MANY) && call->names.empty()) { //show(args...)
					if (argument->type != AST_IDENT) interpret->fail(token(), "Only name of parameter can be before '...'");
					auto many = make<AST_Unary>(argument->token);
					eat();
					many->operation = UNOP_MANY;
					many->left = argument;
					argument = many;
				}
				call->arguments->expressions.push_back(argument);
				if (!eat_if(',')) break;
				if (is(')')) interpret->fail(token(), "Missing expression after comma in parameters");
			}
			expect(')', "after arguments");
			left = call;
		}
		else if (is(TOKEN_INCREMENT) || is(TOKEN_DECREMENT)) {
			auto unary = make<AST_Unary>(eat());
			unary->operation = start->type == TOKEN_INCREMENT ? UNOP_INCREMENT : UNOP_DECREMENT;
			unary->left = left;
			unary->isPreppend = false;
			mark_changed(left);
			left = unary;
		}
		else if (is('{') && is_typed_list && (left->type == AST_IDENT || left->type == AST_BINARY || left->type == AST_UNARYOP)) left = parse_typed_list(left);
		else return left;
	}
}

AST_Expression* Parser::parse_operand() {
	Token* start = token();

	switch (start->type) {
	case TOKEN_IDENT:	return parse_ident();
	case '@':			return parse_outer();
	case TOKEN_NUMBER:	return parse_number();
	case '.': { //.Pear, the enum is known from the place where it's used
		auto value = make<AST_Binary>(eat());
		value->type = AST_SHORT;
		value->operation = BINOP_DOT;
		value->right = parse_ident();
		return value;
	}
	case TOKEN_STRING: {
		auto literal = make<AST_Literal>(eat());
		literal->value_type = LITERAL_STRING;
		literal->string_value = start->value;
		return literal;
	}
	case TOKEN_CHAR: {
		auto literal = make<AST_Literal>(eat());
		literal->value_type = LITERAL_CHAR;
		literal->integer_value = start->number_value_i;
		return literal;
	}
	case TOKEN_KEYWORD_TRUE:
	case TOKEN_KEYWORD_FALSE: {
		auto literal = make<AST_Literal>(eat());
		literal->value_type = LITERAL_BOOL;
		literal->integer_value = start->type == TOKEN_KEYWORD_TRUE ? 1 : 0;
		return literal;
	}
	case TOKEN_DIRECTIVE: { //#line
		eat();
		Token* name = expect(TOKEN_IDENT, "after '#'");
		if (name->value == "run" || name->value == "embed" || name->value == "embed_text") {
			auto stored = make<AST_Stored>(start);
			if (name->value == "run") {
				stored->value = parse_expression();
				return stored;
			}
			stored->kind = name->value == "embed" ? STORED_FILE : STORED_TEXT;
			if (!is(TOKEN_STRING)) interpret->fail(token(), "Expected name of file after #%s", name->value.c_str());
			stored->value = parse_operand();
			return stored;
		}
		if (name->value == "text") { //#text glsl { }, the lexer made one string from the block and the name is only for the editor
			if (is(TOKEN_IDENT)) eat();
			if (!is(TOKEN_STRING)) interpret->fail(token(), "Expected '{' with the text after #text");
			return parse_operand();
		}
		auto literal = make<AST_Literal>(start);
		if (name->value == "file") literal->location = LOCATION_FILE;
		else if (name->value == "line") literal->location = LOCATION_LINE;
		else if (name->value == "column") literal->location = LOCATION_COLUMN;
		else if (name->value == "procedure") literal->location = LOCATION_PROCEDURE;
		else if (name->value == "compile_error" || name->value == "assert") interpret->fail(name, "#%s has no value, it can be only on its own", name->value.c_str());
		else interpret->fail(name, "Unknown directive '%s'", name->value.c_str());
		literal->set_place({ start, procedure_name });
		return literal;
	}
	case TOKEN_KEYWORD_CAST:	return parse_cast();
	case TOKEN_KEYWORD_TYPEOF:
	case TOKEN_KEYWORD_MEMBERSOF:
	case TOKEN_KEYWORD_SIZEOF:	return parse_typesizeof();
	case '(': {
		if (is_procedure_type()) return parse_type();
		int next = lexer->peek_token(1)->type;
		if (next == ')' || (next == TOKEN_IDENT && lexer->peek_token(2)->type == ':')) {
			auto procedure = parse_procedure();
			procedure->name = interpret->arena.make<Token>(); //declaration changes it
			*procedure->name = *start;
			procedure->name->value = "procedure";
			return procedure;
		}

		eat();
		bool saved = is_typed_list;
		is_typed_list = true;
		AST_Expression* expression = parse_expression();
		is_typed_list = saved;
		expect(')', "after expression");
		return expression;
	}
	}

	if (is_type_keyword()) return parse_type();

	interpret->fail(start, "Unexpected token '%s'", token_to_string(start->type).c_str());
}

AST_Ident* Parser::parse_ident() {
	Token* name = expect(TOKEN_IDENT, "as name");
	auto ident = make<AST_Ident>(name);
	ident->name = name;
	return ident;
}

AST_Literal* Parser::parse_number() {
	Token* number = eat();
	auto literal = make<AST_Literal>(number);
	if (number->number_flags & TOKEN_NUMBER_FLAG_FLOAT) {
		literal->value_type = LITERAL_FLOAT;
		literal->float_value = number->number_value_f;
	}
	else {
		literal->value_type = LITERAL_NUMBER;
		literal->integer_value = number->number_value_i;
	}
	return literal;
}

static AST_Type* get_basic_type(Interpret* interpret, int token_type) {
	switch (token_type) {
	case TOKEN_KEYWORD_BOOL:	return interpret->type_bool;
	case TOKEN_KEYWORD_CHAR:	return interpret->type_char;
	case TOKEN_KEYWORD_RUNE:	return interpret->type_rune;
	case TOKEN_KEYWORD_FLOAT:	return interpret->type_float;
	case TOKEN_KEYWORD_F64:		return interpret->type_f64;
	case TOKEN_KEYWORD_STRING:	return interpret->type_string;
	case TOKEN_KEYWORD_S8:		return interpret->type_s8;
	case TOKEN_KEYWORD_S16:		return interpret->type_s16;
	case TOKEN_KEYWORD_S32:		return interpret->type_s32;
	case TOKEN_KEYWORD_INT:
	case TOKEN_KEYWORD_LONG:
	case TOKEN_KEYWORD_S64:		return interpret->type_s64;
	case TOKEN_KEYWORD_U8:		return interpret->type_u8;
	case TOKEN_KEYWORD_U16:		return interpret->type_u16;
	case TOKEN_KEYWORD_U32:		return interpret->type_u32;
	case TOKEN_KEYWORD_U64:		return interpret->type_u64;
	case TOKEN_KEYWORD_POINTER:	return interpret->type_pointer;
	case TOKEN_KEYWORD_VOID:	return interpret->type_void;
	}
	return NULL;
}

bool Parser::is_type_keyword() {
	return get_basic_type(interpret, token()->type) != NULL
		|| is(TOKEN_KEYWORD_STRUCT) || is(TOKEN_KEYWORD_UNION) || is(TOKEN_KEYWORD_ENUM);
}

// s64, *s64, Name, s64[10], s64[], struct { }
//@count is count from the place where is the procedure called
AST_Expression* Parser::parse_outer() {
	Token* start = eat();
	if (!is_in_expand) interpret->fail(start, "'@' can be used only in procedure with #expand");
	auto ident = parse_ident();
	ident->flags |= AST_IDENT_FLAG_OUTER;
	return ident;
}

AST_Expression* Parser::parse_type() {
	Token* start = token();
	AST_Expression* type = NULL;

	if (eat_if('*')) {
		auto pointer = make<AST_Pointer>(start);
		pointer->point_to = parse_type();
		return pointer;
	}
	if (is('(')) return parse_procedure_type();

	if (eat_if('$')) {
		if (!generic_allowed) interpret->fail(start, "Generic type can be used only in parameters");
		generic_found = true;
		type = parse_ident();
		type->flags |= AST_IDENT_FLAG_GENERIC;
	}
	else if (is(TOKEN_IDENT) || is('@')) {
		type = is('@') ? parse_outer() : parse_ident();
		while (is('.')) { //type from module: math.Vector
			auto dot = make<AST_Binary>(eat());
			dot->operation = BINOP_DOT;
			dot->left = type;
			dot->right = parse_ident();
			type = dot;
		}
		if (is('(')) { //Pair(s64, string)
			auto call = make<AST_Unary>(type->token);
			call->operation = UNOP_CALL;
			call->left = type;
			call->arguments = make<AST_Block>(eat());
			while (!is(')')) {
				call->arguments->expressions.push_back(parse_type());
				if (!eat_if(',')) break;
			}
			expect(')', "after types of struct");
			type = call;
		}
	}
	else if (is(TOKEN_KEYWORD_STRUCT)) return parse_struct(AST_TYPE_STRUCT);
	else if (is(TOKEN_KEYWORD_UNION)) return parse_struct(AST_TYPE_UNION);
	else if (is(TOKEN_KEYWORD_ENUM)) return parse_enum();
	else {
		type = get_basic_type(interpret, start->type);
		if (type == NULL) interpret->fail(start, "Expected type but found '%s'", token_to_string(start->type).c_str());
		eat();
	}

	vector<AST_Array*> arrays;
	while (is('[')) {
		auto array = make<AST_Array>(eat());
		if (is(']')) array->flags |= ARRAY_AUTO_SIZE;
		else if (eat_if(TOKEN_RANGE)) array->count = READ_ONLY_VIEW; //s64[..]
		else array->size = parse_expression();
		expect(']', "after size of array");
		arrays.push_back(array);
	}
	//s64[2][3] is two times array of three elements
	for (size_t i = arrays.size(); i > 0; i--) {
		arrays[i - 1]->point_to = type;
		type = arrays[i - 1];
	}
	return type;
}

int Parser::end_of_bracket() {
	int i = 1;
	for (int depth = 1; depth > 0 && lexer->peek_token(i)->type != TOKEN_EOF; i++) {
		if (lexer->peek_token(i)->type == '(') depth++;
		if (lexer->peek_token(i)->type == ')') depth--;
	}
	return i;
}

bool Parser::is_list_of_types() { return is('(') && lexer->peek_token(end_of_bracket())->type != TOKEN_RETURNTYPE; }

//We are at '(' in expression. Type has no body behind it
bool Parser::is_procedure_type() {
	int i = end_of_bracket();
	int next = lexer->peek_token(i)->type;
	if (next == TOKEN_RETURNTYPE && lexer->peek_token(i + 1)->type != ';') {
		for (int depth = 0;;) {
			int type = lexer->peek_token(++i)->type;
			if (type == ';' || type == '=' || type == TOKEN_EOF || (type == ')' && depth == 0)) return true;
			if (depth == 0 && (type == '{' || type == TOKEN_DIRECTIVE)) return false;
			if (type == '(') depth++;
			if (type == ')') depth--;
		}
	}
	if (next != ';' && next != ',' && next != ')') return false;
	int first = lexer->peek_token(1)->type;
	int second = lexer->peek_token(2)->type;
	return first == ')' || (first == TOKEN_IDENT && second == ':') || (get_basic_type(interpret, first) != NULL && second == ',');
}

// (s64, text: string) -> bool, more returned types must be in brackets
AST_Type* Parser::parse_procedure_type() {
	auto type = make<AST_ProcedureType>(token());
	auto shape = type->shape = make<AST_Procedure>(token());
	shape->header = make<AST_Block>(eat());
	while (!is(')')) {
		auto parameter = make<AST_Declaration>(token());
		if (is(TOKEN_IDENT) && lexer->peek_token(1)->type == ':') {
			parameter->ident = parse_ident();
			eat();
		}
		else {
			parameter->ident = make<AST_Ident>(token());
			parameter->ident->name = interpret->arena.make<Token>();
		}
		parameter->assigmet_type = parse_type();
		shape->header->expressions.push_back(parameter);
		if (!eat_if(',')) break;
		if (is(')')) interpret->fail(token(), "Missing parameter after comma");
	}
	expect(')', "after parameters");
	if (!eat_if(TOKEN_RETURNTYPE)) return type;

	if (is_list_of_types()) {
		auto list = make<AST_ParamList>(eat());
		do list->expressions.push_back(parse_type()); while (eat_if(','));
		expect(')', "after return types");
		shape->returnType = list;
	}
	else shape->returnType = parse_type();
	return type;
}

void Parser::parse_generic_types(AST_Struct* type) {
	if (!eat_if('(')) return;
	type->flags |= AST_STRUCT_FLAG_GENERIC;
	do {
		if (!eat_if('$')) interpret->fail(token(), "Expected generic type, for example struct ($T)");
		Token* name = expect(TOKEN_IDENT, "as name");
		for (auto it : type->names) if (it->value == name->value) interpret->fail(name, "Generic type '%s' is already there", name->value.c_str());
		type->names.push_back(name);
	} while (eat_if(','));
	expect(')', "after generic types");
}

AST_Struct* Parser::parse_struct(int kind) {
	auto type = make<AST_Struct>(eat());
	type->kind = kind;
	parse_generic_types(type);

	bool saved_c_struct = in_c_struct;
	while (eat_if(TOKEN_DIRECTIVE)) {
		Token* directive = expect(TOKEN_IDENT, "after '#'");
		if (directive->value == "c_struct") in_c_struct = true;
		else if (directive->value == "compare" && kind == AST_TYPE_STRUCT) type->flags |= AST_STRUCT_FLAG_COMPARE;
		else if (directive->value == "compiler" && kind == AST_TYPE_STRUCT) type->flags |= AST_STRUCT_FLAG_COMPILER;
		else interpret->fail(directive, "Unknown directive '%s' in struct", directive->value.c_str());
	}
	if (in_c_struct) type->flags |= AST_STRUCT_FLAG_C;

	type->members = make<AST_Block>(token());
	expect('{', "before members");

	AST_Block* saved = current_scope;
	current_scope = type->members;
	while (!is('}')) {
		if (eat_if(';')) continue;
		if (!is_declaration()) interpret->fail(token(), "Expected 'name: type' as member of %s", kind == AST_TYPE_STRUCT ? "struct" : "union");
		type->members->expressions.push_back(parse_declaration());
	}
	current_scope = saved;
	in_c_struct = saved_c_struct;

	eat();
	return type;
}

AST_Type* Parser::parse_enum() {
	auto type = make<AST_Enum>(eat());
	auto variant = make<AST_Struct>(type->token); //used when some member has type
	variant->kind = AST_TYPE_VARIANT;
	parse_generic_types(variant);
	bool has_values = variant->flags & AST_STRUCT_FLAG_GENERIC;
	if (!is('{')) type->enum_type = parse_type();
	type->members = make<AST_Block>(token());
	expect('{', "before enum members");

	AST_Block* saved = current_scope;
	current_scope = type->members;
	while (!is('}')) {
		if (eat_if(';') || eat_if(',')) continue;

		auto member = make<AST_Declaration>(token());
		member->ident = parse_ident();
		member->flags |= AST_DECLARATION_FLAG_CONSTANT;
		if (eat_if(':')) {
			if (eat_if(':')) member->value = parse_expression();
			else {
				current_scope = saved; //Circle: Circle is type around the enum
				member->assigmet_type = parse_type();
				current_scope = type->members;
				has_values = true;
			}
		}
		type->members->expressions.push_back(member);
	}
	current_scope = saved;

	eat();
	if (!has_values) return type;
	variant->tag = type;
	variant->members = type->members;
	return variant;
}

void Parser::mark_changed(AST_Expression* expression) {
	if (expression->type == AST_IDENT) interpret->changed_names.insert(((AST_Ident*)expression)->name->value);
}

AST_Procedure* Parser::parse_procedure(bool is_conversion) {
	auto procedure = make<AST_Procedure>(token());
	string saved_name = procedure_name;
	procedure_name = declared_name;
	procedure->header = make<AST_Block>(token());
	expect('(', "before parameters");

	AST_Block* saved = current_scope;
	bool has_default = false;
	current_scope = procedure->header; //types can use generic types from the header
	while (!is(')')) {
		if (!is_declaration() || lexer->peek_token(1)->type == ',') interpret->fail(token(), "Expected 'name: type' as parameter");
		if (lexer->peek_token(2)->type == TOKEN_DIRECTIVE && lexer->peek_token(3)->value == "block") {
			procedure->header->expressions.push_back(parse_block_parameter());
			procedure->flags |= AST_PROCEDURE_FLAG_BLOCK;
			if (is(',')) interpret->fail(token(), "#block must be the last parameter");
			break;
		}
		auto parameter = parse_declaration(saved); //default value doesn't see other parameters
		if (parameter->value != NULL) { //count: s64 = 1
			if (parameter->flags & AST_DECLARATION_FLAG_CONSTANT) interpret->fail(parameter->token, "Parameter can't be constant");
			if (parameter->value->type == AST_PROCEDURE) interpret->fail(parameter->value->token, "This can't be default value");
			parameter->default_value = parameter->value;
			parameter->value = NULL;
			has_default = true;
		}
		else if (has_default && !is(TOKEN_MANY) && !(procedure->flags & AST_PROCEDURE_FLAG_MANY)) interpret->fail(parameter->token, "Parameter without default value can't be behind parameter with it");
		if (parameter->flags & TYPE_DEFINITION_GENERIC) procedure->flags |= AST_PROCEDURE_FLAG_GENERIC;
		if (is(TOKEN_MANY)) { //args: $T...
			if (parameter->default_value != NULL || (procedure->flags & AST_PROCEDURE_FLAG_MANY)) interpret->fail(token(), "'...' can't be here");
			eat();
			parameter->flags |= DECLARATION_IS_MANY;
			procedure->flags |= AST_PROCEDURE_FLAG_MANY | AST_PROCEDURE_FLAG_GENERIC;
		}
		procedure->header->expressions.push_back(parameter);
		if (!eat_if(',')) break;
		if (is(')')) interpret->fail(token(), "Missing parameter after comma");
	}
	expect(')', "after parameters");

	if (eat_if(TOKEN_RETURNTYPE)) {
		if (is('{') || is(';')) interpret->fail(token(), "You need to define return type after '->'");
		bool bracket = is_list_of_types();
		if (bracket) eat();
		procedure->returnType = parse_return_type(procedure);
		if (is(',')) {
			auto list = make<AST_ParamList>(procedure->returnType->token);
			list->expressions.push_back(procedure->returnType);
			while (eat_if(',')) list->expressions.push_back(parse_return_type(procedure));
			procedure->returnType = list;
		}
		if (bracket) expect(')', "after return types");
	}
	current_scope = saved;

	while (eat_if(TOKEN_DIRECTIVE)) {
		Token* directive = expect(TOKEN_IDENT, "after '#'");
		if (directive->value == "compiler") procedure->flags |= AST_PROCEDURE_FLAG_COMPILER;
		else if (directive->value == "internal") procedure->flags |= AST_PROCEDURE_FLAG_INTERNAL;
		else if (directive->value == "intrinsic") procedure->flags |= AST_PROCEDURE_FLAG_INTRINSIC;
		else if (directive->value == "c_call") procedure->flags |= AST_PROCEDURE_FLAG_C_CALL;
		else if (directive->value == "inline") procedure->flags |= AST_PROCEDURE_FLAG_INLINE;
		else if (directive->value == "expand") procedure->flags |= AST_PROCEDURE_FLAG_INLINE | AST_PROCEDURE_FLAG_EXPAND;
		else if (directive->value == "caller") procedure->flags |= AST_PROCEDURE_FLAG_INLINE | AST_PROCEDURE_FLAG_CALLER;
		else if (directive->value == "method") {
			if (procedure->header->expressions.empty()) interpret->fail(directive, "Procedure with #method needs parameter");
			procedure->flags |= AST_PROCEDURE_FLAG_METHOD;
		}
		else if (directive->value == "implicit" && is_conversion) procedure->flags |= AST_PROCEDURE_FLAG_IMPLICIT;
		else if (directive->value == "foreign") {
			procedure->flags |= AST_PROCEDURE_FLAG_FOREIGN;
			procedure->foreign_library_expression = parse_operand();
		}
		else if (directive->value == "export") {
			if (current_scope != main_scope) interpret->fail(directive, "#export can be used only outside of blocks");
			procedure->flags |= AST_PROCEDURE_FLAG_EXPORT;
			if (eat_if('(')) { //#export("other_name")
				if (!is(TOKEN_STRING)) interpret->fail(token(), "Expected name in quotes after #export");
				procedure->export_name = eat();
				expect(')', "after name of #export");
			}
		}
		else interpret->fail(directive, "Unknown directive '%s' in procedure", directive->value.c_str());
	}

	if (is('{')) {
		bool saved_expand = is_in_expand;
		is_in_expand = procedure->flags & AST_PROCEDURE_FLAG_EXPAND;
		procedure->body = parse_block();
		is_in_expand = saved_expand;
		procedure->body->belongs_to_procedure = procedure;
	}
	if ((procedure->flags & AST_PROCEDURE_FLAG_INLINE) && (procedure->body == NULL || (procedure->flags & ~(AST_PROCEDURE_FLAG_INLINE | AST_PROCEDURE_FLAG_CALLER | AST_PROCEDURE_FLAG_EXPAND | AST_PROCEDURE_FLAG_GENERIC | AST_PROCEDURE_FLAG_MANY | AST_PROCEDURE_FLAG_IMPLICIT | AST_PROCEDURE_FLAG_METHOD))))
		interpret->fail(procedure->token, "Procedure with #%s must be normal procedure with body", procedure->flags & AST_PROCEDURE_FLAG_EXPAND ? "expand" : procedure->flags & AST_PROCEDURE_FLAG_CALLER ? "caller" : "inline");
	if (procedure->flags & AST_PROCEDURE_FLAG_BLOCK) {
		if (procedure->returnType != NULL) interpret->fail(procedure->token, "Procedure with #block can't return value");
		if (procedure->body == NULL || (procedure->flags & ~(AST_PROCEDURE_FLAG_BLOCK | AST_PROCEDURE_FLAG_GENERIC | AST_PROCEDURE_FLAG_MANY | AST_PROCEDURE_FLAG_METHOD)))
			interpret->fail(procedure->token, "Procedure with #block must be normal procedure with body");
	}
	const int other_flags = AST_PROCEDURE_FLAG_COMPILER | AST_PROCEDURE_FLAG_INTERNAL | AST_PROCEDURE_FLAG_INTRINSIC | AST_PROCEDURE_FLAG_FOREIGN | AST_PROCEDURE_FLAG_C_CALL | AST_PROCEDURE_FLAG_EXPORT;
	if ((procedure->flags & AST_PROCEDURE_FLAG_MANY) && (procedure->body == NULL || (procedure->flags & other_flags)))
		interpret->fail(procedure->token, "Procedure with '...' must be normal procedure with body");
	if ((procedure->flags & AST_PROCEDURE_FLAG_EXPORT) && (procedure->body == NULL || (procedure->flags & (~AST_PROCEDURE_FLAG_EXPORT & (other_flags | AST_PROCEDURE_FLAG_GENERIC | AST_PROCEDURE_FLAG_METHOD)))))
		interpret->fail(procedure->token, "Procedure with #export must be normal procedure with body");
	procedure_name = saved_name;

	return procedure;
}

// #if T == string { } else #if T == s64 { } else { }
AST_Condition* Parser::parse_static_condition(Token* start) {
	auto condition = make<AST_Condition>(start);
	condition->flags |= AST_CONDITION_FLAG_STATIC;
	expect(TOKEN_KEYWORD_IF, "after '#'");
	condition->condition = parse_expression();
	condition->body_pass = parse_static_body();
	if (!eat_if(TOKEN_KEYWORD_ELSE)) return condition;

	if (is(TOKEN_KEYWORD_IF)) interpret->fail(token(), "Use 'else #if' after #if");
	if (is(TOKEN_DIRECTIVE) && lexer->peek_token(1)->type == TOKEN_KEYWORD_IF) {
		auto block = make<AST_Block>(token());
		block->flags |= AST_BLOCK_FLAG_NO_SCOPE;
		block->expressions.push_back(parse_static_condition(eat()));
		condition->body_fail = block;
	}
	else condition->body_fail = parse_static_body();
	return condition;
}

AST_Block* Parser::parse_static_body() {
	auto block = make<AST_Block>(token());
	block->flags |= AST_BLOCK_FLAG_NO_SCOPE;
	expect('{', "after condition of #if");
	static_depth++;
	while (!is(TOKEN_EOF) && !is('}')) {
		if (eat_if(';') || parse_test(block->expressions)) continue;
		AST_Expression* expression = parse_statement();
		bool is_operator_in_procedure = expression->type == AST_OPERATOR && current_scope != main_scope;
		(is_operator_in_procedure ? main_scope : block)->expressions.push_back(expression);
	}
	static_depth--;
	expect('}', "at the end of #if");
	return block;
}

AST_Expression* Parser::parse_condition() {
	auto condition = make<AST_Condition>(eat());
	condition->condition = parse_expression();
	condition->body_pass = parse_body_or_statement();

	if (is(';') && lexer->peek_token(1)->type == TOKEN_KEYWORD_ELSE) eat(); // if x print(1); else print(2);
	if (eat_if(TOKEN_KEYWORD_ELSE)) condition->body_fail = parse_body_or_statement();

	return condition;
}

/*  switch value {      or switch #complete value {
 *      case 1, 2 { }
 *      case 5..9 { }
 *      else { }
 *  }
 *  It's changed to { switch := value; if switch == 1 || switch == 2 { } else if ... }, nobody else can use this name */
AST_Expression* Parser::parse_switch() {
	Token* start = eat();
	auto block = make<AST_Block>(start);
	block->flags |= AST_BLOCK_FLAG_SWITCH;
	if (is(TOKEN_DIRECTIVE) && lexer->peek_token(1)->value == "complete") {
		eat(); eat();
		block->flags |= AST_BLOCK_FLAG_COMPLETE;
	}
	AST_Block* saved = current_scope;
	current_scope = block;

	auto declaration = make<AST_Declaration>(start);
	declaration->ident = make<AST_Ident>(start);
	declaration->ident->name = start;
	declaration->value = parse_binary(0);
	block->expressions.push_back(declaration);

	expect('{', "after value of switch");
	AST_Condition* last = NULL;
	while (is(TOKEN_KEYWORD_CASE)) {
		auto condition = make<AST_Condition>(eat());
		condition->condition = parse_case(start);
		while (eat_if(',')) {
			auto either = make<AST_Binary>(token());
			either->operation = BINOP_LOGIC_OR;
			either->left = condition->condition;
			either->right = parse_case(start);
			condition->condition = either;
		}
		condition->body_pass = parse_case_body(condition->condition, start, declaration->value);
		if (last == NULL) block->expressions.push_back(condition);
		else last->body_fail = condition;
		last = condition;
	}
	if (eat_if(TOKEN_KEYWORD_ELSE)) {
		if (last == NULL) interpret->fail(token(), "Switch must have some case");
		last->body_fail = parse_block();
	}
	if (!is('}')) interpret->fail(token(), last != NULL && last->body_fail != NULL ? "'else' must be the last one in switch" : "Expected 'case' in switch");
	eat();

	current_scope = saved;
	return block;
}

//One value or range
//case .Circle radius { } starts with radius := value of the enum, for *radius it's its address
AST_Block* Parser::parse_case_body(AST_Expression* condition, Token* name, AST_Expression* value) {
	auto first = (AST_Binary*)condition;
	while (first->operation == BINOP_LOGIC_OR) first = (AST_Binary*)first->left;
	auto variant = (AST_Binary*)first->right;
	bool is_name = first->operation == BINOP_ISEQUAL && (variant->type == AST_SHORT || (variant->type == AST_BINARY && variant->operation == BINOP_DOT && variant->right->type == AST_IDENT));
	bool is_address = is('*') && lexer->peek_token(1)->type == TOKEN_IDENT;
	if (!is_name || (!is(TOKEN_IDENT) && !is_address)) return parse_block();
	if (is_address) {
		eat();
		mark_changed(value);
	}

	auto block = make<AST_Block>(token());
	AST_Block* saved = current_scope;
	current_scope = block;
	auto declaration = make<AST_Declaration>(token());
	declaration->ident = parse_ident();
	Token* own_name = declaration->ident->name;
	auto ident = make<AST_Ident>(own_name);
	ident->name = name;
	auto payload = make<AST_Binary>(own_name);
	payload->operation = BINOP_DOT;
	payload->flags = BINOP_FLAG_PAYLOAD;
	payload->left = ident;
	payload->right = variant->right;
	declaration->value = payload;
	if (is_address) {
		auto address = make<AST_Unary>(own_name);
		address->operation = UNOP_REF;
		address->left = payload;
		declaration->value = address;
	}
	current_scope = saved;
	block->expressions.push_back(declaration);

	expect('{', "at the start of block");
	parse_statements(block);
	expect('}', "at the end of block");
	return block;
}

AST_Expression* Parser::parse_case(Token* name) {
	auto compare = [&](int operation, AST_Expression* value) {
		auto binary = make<AST_Binary>(value->token != NULL ? value->token : name);
		auto ident = make<AST_Ident>(name);
		ident->name = name;
		binary->operation = operation;
		binary->left = ident;
		binary->right = value;
		return binary;
	};

	if (is('.') && lexer->peek_token(1)->type == TOKEN_IDENT && lexer->peek_token(2)->type == '*' && lexer->peek_token(3)->type == TOKEN_IDENT && lexer->peek_token(4)->type == '{') //case .Circle *radius { }
		return compare(BINOP_ISEQUAL, parse_operand());

	AST_Expression* from = parse_binary(0);
	if (!is(TOKEN_RANGE)) return compare(BINOP_ISEQUAL, from);

	auto range = make<AST_Binary>(eat());
	range->operation = BINOP_LOGIC_AND;
	range->left = compare(BINOP_GREATEREQUAL, from);
	range->right = compare(BINOP_LESSEQUAL, parse_binary(0));
	return range;
}

AST_Expression* Parser::parse_while() {
	auto ast_while = make<AST_While>(eat());
	ast_while->condition = parse_expression();
	ast_while->block = parse_body();
	return ast_while;
}

/*  for value, key: 0..5 {
 *  for value: 0..5 {
 *  for 0..5 {
 *  for value, key: array {
 *  for value: { 1, 2, 3 } {
 */
AST_Expression* Parser::parse_for() {
	auto ast_for = make<AST_For>(eat());
	ast_for->header = make<AST_Block>(token());

	if (eat_if(TOKEN_SHIFT_LEFT)) ast_for->flags |= AST_FOR_FLAG_REVERSED; //for << it: array
	if (is('*') && lexer->peek_token(1)->type == TOKEN_IDENT && (lexer->peek_token(2)->type == ':' || lexer->peek_token(2)->type == ',')) { //for *it: array
		eat();
		ast_for->flags |= AST_FOR_FLAG_ADDRESS;
	}
	if (is_declaration()) {
		do {
			auto declaration = make<AST_Declaration>(token());
			declaration->ident = parse_ident();
			declaration->belongs_to_for = ast_for;
			declaration->index = (int)ast_for->header->expressions.size();
			if (declaration->index == 0) ast_for->value = declaration;
			else if (declaration->index == 1) ast_for->key = declaration;
			else interpret->fail(declaration->token, "For can have only value and key");
			ast_for->header->expressions.push_back(declaration);
		} while (eat_if(','));
		expect(':', "in for");
	}

	ast_for->each = ast_for->value != NULL ? parse_side(0) : parse_binary(0);
	if (is(TOKEN_RANGE)) {
		auto range = make<AST_Range>(eat());
		range->from = ast_for->each;
		range->to = parse_binary(0);
		ast_for->each = range;
	}

	ast_for->block = parse_body();
	ast_for->block->belongs_to_for = ast_for;
	return ast_for;
}

AST_Expression* Parser::parse_return() {
	auto ast_return = make<AST_Return>(eat());
	if (!is(';') && !is('}')) ast_return->value = parse_values();
	return ast_return;
}

AST_Expression* Parser::parse_cast() {
	auto cast = make<AST_Cast>(eat());

	while (eat_if(',')) {
		Token* flag = eat();
		if (flag->type == TOKEN_KEYWORD_STATIC) cast->flags |= CAST_STATIC;
		else if (flag->type == TOKEN_KEYWORD_NOCHECK) cast->flags |= CAST_NOCHECK;
		else interpret->fail(flag, "Unexpected cast operator '%s'", token_to_string(flag->type).c_str());
	}

	expect('(', "after cast");
	cast->cast_to = parse_type();
	expect(')', "after type of cast");
	cast->cast_expression = parse_prefix(); //only the nearest value, cast(f64) a / b is (cast(f64) a) / b
	return cast;
}

AST_Expression* Parser::parse_typesizeof() {
	Token* start = eat();
	auto ast = make<AST_TypeSizeOf>(start);
	if (start->type == TOKEN_KEYWORD_TYPEOF) ast->flags |= AST_TYPESIZEOF_IS_TYPEOF;
	else if (start->type == TOKEN_KEYWORD_SIZEOF) ast->flags |= AST_TYPESIZEOF_IS_SIZEOF;
	else ast->flags |= AST_TYPESIZEOF_IS_MEMBERSOF;

	string where = "after " + token_to_string(start->type);
	expect('(', where.c_str());
	//* at the start is pointer to type for *s64 and dereference for *variable, for name of type both mean the same
	ast->of = is('*') && lexer->peek_token(1)->type != TOKEN_IDENT ? parse_type() : parse_expression();
	expect(')', where.c_str());
	return ast;
}

//operator + :: (a: Vector($T), b: Vector($T)) -> Vector(T). Alone $T would change also operators of basic types
static bool check_generic_operator(Interpret* interpret, AST_Procedure* procedure) {
	auto& params = procedure->header->expressions;
	for (size_t i = 0; i < params.size(); i++) {
		if (!(params[i]->flags & TYPE_DEFINITION_GENERIC)) continue;
		auto type = ((AST_Declaration*)params[i])->assigmet_type;
		while (type->type == AST_TYPE && ((AST_Type*)type)->kind == AST_TYPE_POINTER) type = ((AST_Pointer*)type)->point_to;
		if (type->type != AST_UNARYOP || i > 1 || (params[i]->flags & DECLARATION_IS_MANY))
			interpret->fail(params[i]->token, "Generic type in operator must be in struct, for example Array($T)");
	}
	return (procedure->flags & AST_PROCEDURE_FLAG_MANY) != 0;
}

AST_Expression* Parser::parse_operator() {
	auto op = make<AST_Operator>(eat());

	Token* name = eat();
	if (name->type == '[') { //handle [] operator
		expect(']', "in operator []");
		op->operation = eat_if('=') ? OPERATOR_INDEX_SET : eat_if('*') ? OPERATOR_INDEX_PLACE : TOKEN_EMPTY_INDEX;
	}
	else if (name->type == TOKEN_KEYWORD_FOR) { //operator for, for *, for << and for << *
		op->operation = OPERATOR_FOR;
		if (eat_if(TOKEN_SHIFT_LEFT)) op->operation += AST_FOR_FLAG_REVERSED;
		if (eat_if('*')) op->operation += AST_FOR_FLAG_ADDRESS;
	}
	else if (name->type == TOKEN_KEYWORD_CAST) op->operation = TOKEN_KEYWORD_CAST;
	else if (name->type == '=') op->operation = OPERATOR_COPY;
	else if (name->type == TOKEN_IDENT && name->value == "free") op->operation = OPERATOR_FREE;
	else {
		op->operation = get_binary_operator(name->type).operation;
		if (op->operation == 0 || op->operation == BINOP_LOGIC_AND || op->operation == BINOP_LOGIC_OR)
			interpret->fail(name, "Operator '%s' can't be defined", token_to_string(name->type).c_str());
	}

	expect(':', "after operator");
	expect(':', "after operator");
	bool is_conversion = op->operation == TOKEN_KEYWORD_CAST;
	declared_name = "operator";
	op->procedure = parse_procedure(is_conversion);
	if (op->procedure->flags & AST_PROCEDURE_FLAG_EXPAND) interpret->fail(op->token, "Operator can't have #expand");
	if (op->procedure->flags & AST_PROCEDURE_FLAG_EXPORT) interpret->fail(op->token, "Operator can't have #export");
	for (auto it : op->procedure->header->expressions)
		if (((AST_Declaration*)it)->default_value != NULL) interpret->fail(it->token, "Parameter of operator can't have default value");

	bool is_wrong = check_generic_operator(interpret, op->procedure);
	if (is_conversion) {
		if (op->procedure->header->expressions.size() != 1 || op->procedure->body == NULL || op->procedure->returnType == NULL
			|| op->procedure->returnType->type == AST_PARAMLIST || is_wrong || (op->procedure->flags & AST_PROCEDURE_FLAG_BLOCK))
			interpret->fail(op->token, "Operator cast must have one parameter, one return type and body");
		return op;
	}
	auto& header = op->procedure->header->expressions;
	if (op->operation >= OPERATOR_FOR && op->operation < OPERATOR_INDEX_SET) {
		if (header.size() != 2 || (header[0]->flags & AST_DECLARATION_FLAG_BLOCK) || !(op->procedure->flags & AST_PROCEDURE_FLAG_BLOCK)
			|| op->procedure->body == NULL || op->procedure->returnType != NULL || is_wrong)
			interpret->fail(op->token, "Operator for must have one parameter, then #block and no return type");
		return op;
	}
	if (op->operation == OPERATOR_INDEX_SET) {
		if (header.size() != 3 || op->procedure->body == NULL || op->procedure->returnType != NULL
			|| is_wrong || (op->procedure->flags & AST_PROCEDURE_FLAG_BLOCK))
			interpret->fail(op->token, "Operator []= must have three parameters and no return type");
		return op;
	}
	if (op->operation == OPERATOR_INDEX_PLACE) {
		auto is_address = [](AST_Expression* type) { return type != NULL && type->type == AST_TYPE && ((AST_Type*)type)->kind == AST_TYPE_POINTER; };
		if (header.size() != 2 || op->procedure->body == NULL || !is_address(op->procedure->returnType) || !is_address(((AST_Declaration*)header[0])->assigmet_type)
			|| is_wrong || (op->procedure->flags & AST_PROCEDURE_FLAG_BLOCK))
			interpret->fail(op->token, "Operator [] * must have two parameters, the first one with pointer, and return pointer");
		return op;
	}
	if (op->operation == OPERATOR_FREE || op->operation == OPERATOR_COPY) {
		bool is_free = op->operation == OPERATOR_FREE;
		bool has_pointers = true;
		for (auto it : header) {
			auto type = ((AST_Declaration*)it)->assigmet_type;
			if (type == NULL || type->type != AST_TYPE || ((AST_Type*)type)->kind != AST_TYPE_POINTER) has_pointers = false;
		}
		if (header.size() != (is_free ? 1 : 2) || op->procedure->body == NULL || op->procedure->returnType != NULL
			|| is_wrong || (op->procedure->flags & AST_PROCEDURE_FLAG_BLOCK) || !has_pointers)
			interpret->fail(op->token, is_free ? "Operator free must have one parameter with pointer and no return type"
				: "Operator = must have two parameters with pointer, where and what is copied, and no return type");
		return op;
	}
	if (op->procedure->header->expressions.size() != 2 || op->procedure->body == NULL || op->procedure->returnType == NULL
		|| is_wrong)
		interpret->fail(op->token, "Operator must have two parameters, return type and body");

	return op;
}

// #assert(sizeof(T) == 8, "%s has %d bytes", T.name, sizeof(T))   text doesn't have to be there
AST_Condition* Parser::parse_static_assert(Token* start) {
	auto condition = make<AST_Condition>(start);
	condition->flags |= AST_CONDITION_FLAG_STATIC | AST_FLAG_ASSERT;
	expect('(', "after #assert");
	condition->condition = parse_expression();

	auto error = make<AST_Stored>(start);
	error->kind = STORED_ERROR;
	error->flags |= AST_FLAG_ASSERT;
	if (eat_if(',')) {
		error->value = parse_expression();
		while (eat_if(',')) error->arguments.push_back(parse_expression());
	}
	else {
		auto text = make<AST_Literal>(start);
		text->value_type = LITERAL_STRING;
		text->string_value = "Assert failed";
		error->value = text;
	}
	expect(')', "after arguments");

	auto pass = make<AST_Block>(start);
	auto fail = make<AST_Block>(start);
	pass->flags |= AST_BLOCK_FLAG_NO_SCOPE;
	fail->flags |= AST_BLOCK_FLAG_NO_SCOPE;
	fail->expressions.push_back(error);
	condition->body_pass = pass;
	condition->body_fail = fail;
	return condition;
}

AST_Expression* Parser::parse_directive() {
	Token* start = eat();
	if (is(TOKEN_KEYWORD_IF)) return parse_static_condition(start);
	Token* name = expect(TOKEN_IDENT, "after '#'");
	if (name->value == "import") return parse_import(start);
	if (name->value == "asm") return parse_asm(start);
	if (name->value == "assert") return parse_static_assert(start);
	if (name->value == "compile_error") { // #compile_error("text %s", T.name)
		auto stored = make<AST_Stored>(start);
		stored->kind = STORED_ERROR;
		expect('(', "after #compile_error");
		stored->value = parse_expression();
		while (eat_if(',')) stored->arguments.push_back(parse_expression());
		expect(')', "after arguments");
		return stored;
	}
	if (name->value != "param") interpret->fail(name, "Unknown directive '%s'", name->value.c_str());

	// #param name: type = default;
	if (current_scope != main_scope) interpret->fail(name, "#param can be used only outside of blocks");
	if (static_depth > 0) interpret->fail(name, "#param can't be inside of #if");
	if (!is_declaration() || lexer->peek_token(1)->type == ',') interpret->fail(token(), "Expected 'name: type' after #param");
	auto declaration = parse_declaration();
	if (declaration->flags & TYPE_DEFINITION_GENERIC) interpret->fail(name, "#param can't be generic");
	declaration->flags |= AST_DECLARATION_FLAG_PARAM | AST_DECLARATION_FLAG_CONSTANT;
	return declaration;
}

//Every instruction is on its own line or it ends with ;
AST_Expression* Parser::parse_asm(Token* start) {
	auto code = make<AST_Asm>(start);
	if (current_scope == main_scope) interpret->fail(start, "#asm can be used only in procedure");
	expect('{', "after #asm");
	while (!is('}')) {
		if (eat_if(';')) continue;
		AsmInstruction instruction;
		instruction.token = expect(TOKEN_IDENT, "as instruction");
		if (eat_if(':')) {
			instruction.label = instruction.token->value;
			code->code.push_back(instruction);
			continue;
		}
		instruction.name = instruction.token->value;
		const int row = instruction.token->row;
		static const set<string> prefixes = { "lock", "rep", "repe", "repz", "repne", "repnz" };
		while (prefixes.count(instruction.name) && is(TOKEN_IDENT) && token()->row == row) {
			instruction.prefixes.push_back(instruction.name);
			instruction.name = eat()->value;
		}
		if (token()->row == row && !is(';') && !is('}')) {
			do parse_asm_operand(code, instruction); while (eat_if(','));
			if (token()->row == row && !is(';') && !is('}')) interpret->fail(token(), "Expected ',' or new line after operand");
		}
		code->code.push_back(instruction);
	}
	eat();
	return code;
}

int Parser::add_asm_variable(AST_Asm* code, bool is_address) {
	auto ident = parse_ident();
	if (is_address) interpret->address_taken.insert({ ident->name->file_name, ident->name->value });
	else mark_changed(ident);
	code->variables.push_back(ident);
	code->addresses.push_back(is_address);
	return (int)code->variables.size() - 1;
}

// rax, 5, name, [rax + rcx * 8 - 16], dword [rax]
void Parser::parse_asm_operand(AST_Asm* code, AsmInstruction& instruction) {
	AsmOperand operand;
	operand.token = token();
	const bool is_arm_code = is_arm(interpret->target);
	auto find_register = [&](AsmOperand& found) {
		auto& name = token()->value;
		return is(TOKEN_IDENT) && (is_arm_code ? Arm64Encoder::find_register(name, found) : AsmEncoder::find_register(name, found));
	};
	auto number = [&]() {
		if (!is(TOKEN_NUMBER) || !(token()->number_flags & TOKEN_NUMBER_FLAG_INT)) interpret->fail(token(), "Expected register, name or integer in #asm");
		return eat()->number_value_i;
	};

	if (is(TOKEN_IDENT) && lexer->peek_token(1)->type == '[') {
		auto& size = token()->value;
		operand.size = size == "byte" ? 1 : size == "word" ? 2 : size == "dword" ? 4 : size == "qword" ? 8 : 0;
		if (operand.size == 0) interpret->fail(token(), "Size of memory can be only byte, word, dword or qword");
		eat();
	}
	if (eat_if('[')) {
		operand.kind = ASM_MEMORY;
		bool is_minus = eat_if('-');
		while (true) {
			AsmOperand part;
			if (find_register(part)) {
				Token* name = eat();
				if (part.kind != ASM_REGISTER || part.size != 8 || is_minus) interpret->fail(name, "Address can be only from registers with 64 bits");
				int scale = 1;
				if (eat_if('*')) {
					Token* place = token();
					long long value = number();
					if (value != 1 && value != 2 && value != 4 && value != 8) interpret->fail(place, "Register in address can be multiplied only by 1, 2, 4 or 8");
					scale = (int)value;
				}
				if (scale == 1 && operand.base < 0) operand.base = part.reg;
				else if (operand.index < 0 && (is_arm_code || part.reg != RSP)) { operand.index = part.reg; operand.scale = scale; }
				else interpret->fail(name, "Address can be only [register + register * number + number]");
			}
			else if (is(TOKEN_IDENT)) {
				operand.names.push_back({ add_asm_variable(code, false), is_minus ? -1 : 1 });
				if (eat_if('*')) { //register of other processor, #if can choose this code only for it
					number();
					operand.is_wrong = true;
				}
			}
			else operand.number += is_minus ? -number() : number();
			if (!is('+') && !is('-')) break;
			is_minus = eat()->type == '-';
		}
		expect(']', "after address");
	}
	else if (is(TOKEN_IDENT)) {
		if (find_register(operand)) eat();
		else if (is_arm_code ? Arm64Encoder::is_label(instruction.name, instruction.operands.size()) : instruction.name[0] == 'j') {
			operand.kind = ASM_LABEL;
			operand.name = eat()->value;
		}
		else {
			operand.kind = ASM_VARIABLE;
			operand.variable = add_asm_variable(code, instruction.name == (is_arm_code ? "adr" : "lea"));
		}
	}
	else {
		bool is_minus = eat_if('-');
		long long value = number();
		operand.number = is_minus ? (long long)(0 - (unsigned long long)value) : value;
	}
	instruction.operands.push_back(operand);
}

// "file.pyr" (name = value, name = value)
AST_Directive* Parser::parse_import(Token* start) {
	auto directive = make<AST_Directive>(start);
	directive->directive_type = AST_DIRECTIVE_TYPE_IMPORT;
	if (current_scope != main_scope) interpret->fail(start, "#import can be used only outside of blocks");
	if (static_depth > 0) interpret->fail(start, "#import can't be inside of #if");
	if (!is(TOKEN_STRING)) interpret->fail(token(), "Import needs name of pyr file as string");
	directive->value0 = parse_operand();

	if (!eat_if('(')) return directive;
	while (!is(')')) {
		auto argument = make<AST_Declaration>(token());
		argument->ident = parse_ident();
		expect('=', "after name of import argument");
		argument->value = parse_expression();
		directive->arguments.push_back(argument);
		if (!eat_if(',')) break;
	}
	expect(')', "after arguments of import");
	return directive;
}
