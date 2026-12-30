#include "Copier.h"

Copier::Copier(Interpret* interpret) {
	this->interpret = interpret;
}

template<class T>
T* Copier::create_copy(AST_Expression* old) {
	T* news = interpret->create<T>(old->token, current_scope != NULL ? current_scope : old->scope);
	news->flags = old->flags;
	return news;
}

AST_Expression* Copier::copy(AST_Expression* expression) {
	if (expression == NULL) return NULL;
	if (call_scope != NULL && expression->type == AST_IDENT && (expression->flags & AST_IDENT_FLAG_OUTER)) {
		auto old = (AST_Ident*)expression;
		auto news = interpret->create<AST_Ident>(old->token, call_scope);
		news->name = old->name;
		news->flags = AST_IDENT_FLAG_MODULE;
		outer_names.push_back(news);
		return news;
	}

	switch (expression->type) {
	case AST_BLOCK:		return copy_block((AST_Block*)expression);
	case AST_PROCEDURE:	return copy_procedure((AST_Procedure*)expression);
	case AST_FOR:
		if (is_many(((AST_For*)expression)->each)) return copy_many_for((AST_For*)expression);
		return copy_for((AST_For*)expression);
	case AST_TYPE:		return copy_type((AST_Type*)expression);
	case AST_IDENT: {
		if (is_many(expression)) interpret->fail(expression->token, "'%s' can be used only as 'for it: %s', '%s.count', '%s[0]' or '%s...' in call",
			many_name.c_str(), many_name.c_str(), many_name.c_str(), many_name.c_str(), many_name.c_str());
		if (many_type != -1 && (expression->flags & AST_IDENT_FLAG_GENERIC)) {
			auto news = many_ident(expression->token, ((AST_Ident*)expression)->name->value, many_type);
			news->flags = expression->flags;
			return news;
		}
		auto news = create_copy<AST_Ident>(expression);
		news->name = ((AST_Ident*)expression)->name;
		if (news->flags & AST_IDENT_FLAG_MODULE) news->scope = expression->scope;
		return news;
	}
	case AST_LITERAL: {
		auto old = (AST_Literal*)expression;
		auto news = create_copy<AST_Literal>(old);
		news->value_type = old->value_type;
		news->string_value = old->string_value;
		news->integer_value = old->integer_value;
		news->float_value = old->float_value;
		news->location = old->location;
		if (news->location != LOCATION_NONE && place.token != NULL) news->set_place(place);
		return news;
	}
	case AST_DECLARATION: {
		auto old = (AST_Declaration*)expression;
		auto& name = old->ident->name->value;
		bool is_used = !many_name.empty() && name == many_name;
		for (auto& it : many_keys) is_used = is_used || it.first == name;
		if (is_used) interpret->fail(old->token, "Name '%s' is already used by the parameter or 'for' around", name.c_str());
		auto news = create_copy<AST_Declaration>(old);
		news->ident = copy_as(old->ident);
		//struct bound to T must stay the same type
		news->assigmet_type = (old->flags & DECLARATION_IS_GENERIC_TYPE_DEFINTION) ? old->assigmet_type : copy(old->assigmet_type);
		if (old->block_parameters != NULL) news->block_parameters = copy_as(old->block_parameters);
		news->value = copy(old->value);
		if (old->default_value != NULL) {
			AST_Block* saved = current_scope;
			string saved_name = many_name;
			current_scope = outer_scope;
			many_name.clear();
			news->default_value = copy(old->default_value);
			current_scope = saved;
			many_name = saved_name;
		}
		news->index = old->index;
		if (old->param_list != NULL) {
			news->param_list = copy_as(old->param_list);
			for (auto it : news->param_list->expressions) ((AST_Declaration*)it)->belongs_to = news;
		}
		if (news->value != NULL && news->value->type == AST_PROCEDURE) ((AST_Procedure*)news->value)->name = news->ident->name;
		return news;
	}
	case AST_PARAMLIST: {
		auto news = create_copy<AST_ParamList>(expression);
		copy_items(news->expressions, ((AST_ParamList*)expression)->expressions);
		return news;
	}
	case AST_SHORT:
	case AST_BINARY: {
		auto old = (AST_Binary*)expression;
		if (old->type == AST_SHORT || (old->operation == BINOP_DOT && (old->flags & BINOP_FLAG_SHORT))) { //enum can be other in the copy
			auto news = create_copy<AST_Binary>(old);
			news->type = AST_SHORT;
			news->flags &= ~BINOP_FLAG_SHORT;
			news->operation = BINOP_DOT;
			news->right = old->right;
			return news;
		}
		if (old->operation == BINOP_DOT && is_many(old->left) && old->right->type == AST_IDENT && ((AST_Ident*)old->right)->name->value == "count") {
			auto literal = create_copy<AST_Literal>(old);
			literal->flags = 0;
			literal->value_type = LITERAL_NUMBER;
			literal->integer_value = many_count;
			return literal;
		}
		auto news = create_copy<AST_Binary>(old);
		news->operation = old->operation;
		news->left = copy(old->left);
		if (old->operation == BINOP_DOT && old->right->type == AST_IDENT) { //name of member isn't the parameter
			string saved = many_name;
			many_name.clear();
			news->right = copy(old->right);
			many_name = saved;
		}
		else news->right = copy(old->right);
		if (old->operation == BINOP_ASIGN || assigned_operation(old->operation) != 0) mark_many(old->left, news->left, false);
		return news;
	}
	case AST_UNARYOP: {
		auto old = (AST_Unary*)expression;
		auto news = create_copy<AST_Unary>(old);
		news->operation = old->operation == UNOP_VARIANT ? UNOP_CALL : old->operation; //enum can be other in the copy
		news->isPreppend = old->isPreppend;
		news->called_from = place.token != NULL ? place : old->called_from;
		news->names = old->names;
		news->left = copy(old->left);
		if (old->arguments != NULL) {
			news->arguments = create_copy<AST_Block>(old->arguments);
			copy_items(news->arguments->expressions, old->arguments->expressions);
		}
		if (old->operation == UNOP_INCREMENT || old->operation == UNOP_DECREMENT || old->operation == UNOP_REF) mark_many(old->left, news->left, old->operation == UNOP_REF);
		return news;
	}
	case AST_CONDITION: {
		auto old = (AST_Condition*)expression;
		auto news = create_copy<AST_Condition>(old);
		news->condition = copy(old->condition);
		news->body_pass = copy(old->body_pass);
		news->body_fail = copy(old->body_fail);
		return news;
	}
	case AST_RETURN: {
		auto news = create_copy<AST_Return>(expression);
		news->value = copy(((AST_Return*)expression)->value);
		return news;
	}
	case AST_STORED: {
		auto news = create_copy<AST_Stored>(expression);
		news->kind = ((AST_Stored*)expression)->kind;
		for (auto it : ((AST_Stored*)expression)->arguments) news->arguments.push_back(copy(it));
		news->value = copy(((AST_Stored*)expression)->value);
		return news;
	}
	case AST_CAST: {
		auto old = (AST_Cast*)expression;
		if (old->flags & CAST_LIST) return copy(old->cast_expression); //type can be other in the copy
		auto news = create_copy<AST_Cast>(old);
		news->cast_to = copy(old->cast_to);
		news->cast_expression = copy(old->cast_expression);
		return news;
	}
	case AST_WHILE: {
		auto old = (AST_While*)expression;
		auto news = create_copy<AST_While>(old);
		news->condition = copy(old->condition);
		news->block = copy_loop(old->block);
		return news;
	}
	case AST_BLOCK_CALL: {
		auto old = (AST_BlockCall*)expression;
		auto news = create_copy<AST_BlockCall>(old);
		news->call = copy_as(old->call);
		news->names = old->names;
		news->body = copy_loop(old->body);
		return news;
	}
	case AST_DEFER: {
		auto news = create_copy<AST_Defer>(expression);
		news->body = copy_as(((AST_Defer*)expression)->body);
		return news;
	}
	case AST_JUMP: {
		if (is_in_many_for && ((AST_Jump*)expression)->name == NULL) interpret->fail(expression->token, "'%s' can't be used directly in 'for' over '%s', it isn't a loop but copies of the body", ((AST_Jump*)expression)->is_break ? "break" : "continue", many_name.empty() ? "membersof" : many_name.c_str());
		auto news = create_copy<AST_Jump>(expression);
		news->is_break = ((AST_Jump*)expression)->is_break;
		news->name = ((AST_Jump*)expression)->name;
		return news;
	}
	case AST_ASM: {
		auto old = (AST_Asm*)expression;
		auto news = create_copy<AST_Asm>(old);
		news->code = old->code;
		news->addresses = old->addresses;
		for (auto it : old->variables) news->variables.push_back(copy(it));
		return news;
	}
	case AST_RANGE: {
		auto old = (AST_Range*)expression;
		auto news = create_copy<AST_Range>(old);
		news->from = copy(old->from);
		news->to = copy(old->to);
		return news;
	}
	case AST_TYPESIZEOF: {
		auto news = create_copy<AST_TypeSizeOf>(expression);
		news->of = copy(((AST_TypeSizeOf*)expression)->of);
		return news;
	}
	}

	interpret->fail(expression->token, "This expression can't be used in generic procedure");
}

AST_Struct* Copier::copy_struct(AST_Struct* type, AST_Block* scope) {
	AST_Block* saved = current_scope;
	current_scope = scope;
	auto news = (AST_Struct*)copy_type(type);
	current_scope = saved;
	news->flags &= ~AST_STRUCT_FLAG_GENERIC;
	return news;
}

AST_Expression* Copier::copy_type(AST_Type* type) {
	switch (type->kind) {
	case AST_TYPE_POINTER: {
		auto news = create_copy<AST_Pointer>(type);
		news->point_to = copy(((AST_Pointer*)type)->point_to);
		return news;
	}
	case AST_TYPE_ARRAY: {
		auto old = (AST_Array*)type;
		if ((old->flags & ARRAY_IDENT) && is_many(old->point_to)) return copy_many(old);
		auto news = create_copy<AST_Array>(old);
		if (old->size == NULL) news->count = old->count; //s64[] or s64[..]
		news->size = copy(old->size);
		news->point_to = copy(old->point_to);
		return news;
	}
	case AST_TYPE_PROCEDURE: {
		auto news = create_copy<AST_ProcedureType>(type);
		news->shape = copy_procedure(((AST_ProcedureType*)type)->shape);
		return news;
	}
	case AST_TYPE_STRUCT:
	case AST_TYPE_UNION: {
		auto old = (AST_Struct*)type;
		auto news = create_copy<AST_Struct>(old);
		news->kind = old->kind;
		news->name = old->name;
		news->names = old->names;
		news->members = copy_block(old->members);
		return news;
	}
	case AST_TYPE_VARIANT: {
		auto old = (AST_Struct*)type;
		auto news = create_copy<AST_Struct>(old);
		news->kind = old->kind;
		news->name = old->name;
		news->names = old->names;
		news->tag = create_copy<AST_Enum>(old->tag);
		news->tag->enum_type = copy(old->tag->enum_type);
		news->members = create_copy<AST_Block>(old->members);
		news->tag->members = news->members;
		for (auto it : old->members->expressions) {
			auto old_member = (AST_Declaration*)it;
			auto member = create_copy<AST_Declaration>(old_member);
			member->scope = news->members;
			member->ident = old_member->ident;
			member->assigmet_type = copy(old_member->assigmet_type); //names of the values aren't visible in it
			AST_Block* saved = current_scope;
			current_scope = news->members;
			member->value = copy(old_member->value);
			current_scope = saved;
			news->members->expressions.push_back(member);
		}
		return news;
	}
	}

	return type; //basic types and enums are same everywhere
}

//args... in arguments and args: $T... in parameters are more items
void Copier::copy_items(vector<AST_Expression*>& to, const vector<AST_Expression*>& from) {
	for (auto it : from) {
		if (it->type == AST_UNARYOP && ((AST_Unary*)it)->operation == UNOP_MANY && is_many(((AST_Unary*)it)->left)) {
			for (int i = 0; i < many_count; i++) to.push_back(many_ident(it->token, many_name, i));
		}
		else if (it->type == AST_DECLARATION && (it->flags & DECLARATION_IS_MANY) && !many_name.empty()) {
			for (int i = 0; i < many_count; i++) {
				many_type = i;
				auto parameter = (AST_Declaration*)create_copy<AST_Declaration>(it);
				parameter->flags &= ~DECLARATION_IS_MANY;
				parameter->ident = many_ident(it->token, many_name, i);
				parameter->assigmet_type = copy(((AST_Declaration*)it)->assigmet_type);
				many_type = -1;
				to.push_back(parameter);
			}
		}
		else to.push_back(copy(it));
	}
}

bool Copier::is_many(AST_Expression* expression) {
	return !many_name.empty() && expression->type == AST_IDENT && ((AST_Ident*)expression)->name->value == many_name && !(expression->flags & AST_IDENT_FLAG_OUTER);
}

//Nobody else can use name args[0], because it isn't one word
AST_Ident* Copier::many_ident(Token* token, const string& name, int index) {
	auto ident = interpret->create<AST_Ident>(token, current_scope);
	ident->name = interpret->arena.make<Token>();
	*ident->name = *token;
	ident->name->value = name + "[" + to_string(index) + "]";
	return ident;
}

AST_Expression* Copier::copy_many(AST_Array* index) {
	long long number = -1;
	if (index->size->type == AST_LITERAL && ((AST_Literal*)index->size)->value_type == LITERAL_NUMBER) number = ((AST_Literal*)index->size)->integer_value;
	else if (index->size->type == AST_IDENT) {
		for (auto& it : many_keys) if (it.first == ((AST_Ident*)index->size)->name->value) number = it.second;
	}
	if (number == -1) interpret->fail(index->size->token, "Index of '%s' must be number or key from 'for it, key: %s'", many_name.c_str(), many_name.c_str());
	if (number < 0 || number >= many_count) interpret->fail(index->size->token, "Index %lld is out of '%s' with %d values", number, many_name.c_str(), many_count);
	return many_ident(index->point_to->token, many_name, (int)number);
}

//for it, key: args { }  is { { it := args[0]; key :: 0; { } } { it := args[1]; key :: 1; { } } }
AST_Block* Copier::copy_many_for(AST_For* ast_for) {
	if (ast_for->flags & AST_FOR_FLAG_ADDRESS) interpret->fail(ast_for->token, "'for *' can be used only for array");
	auto all = create_copy<AST_Block>(ast_for);
	all->flags = 0;
	AST_Block* saved = current_scope;
	bool saved_for = is_in_many_for;
	for (int position = 0; position < many_count; position++) {
		int i = ast_for->flags & AST_FOR_FLAG_REVERSED ? many_count - 1 - position : position;
		current_scope = all;
		auto block = create_copy<AST_Block>(ast_for);
		block->flags = 0;
		current_scope = block;
		for (auto old : { ast_for->value, ast_for->key }) {
			if (old == NULL) continue;
			auto declaration = (AST_Declaration*)copy(old);
			declaration->index = 0;
			if (old == ast_for->value) declaration->value = many_ident(old->token, many_name, i);
			else {
				auto literal = create_copy<AST_Literal>(old);
				literal->flags = 0;
				literal->value_type = LITERAL_NUMBER;
				literal->integer_value = i;
				declaration->value = literal;
				declaration->flags |= AST_DECLARATION_FLAG_CONSTANT;
			}
			block->expressions.push_back(declaration);
		}
		if (ast_for->key != NULL) many_keys.push_back({ ast_for->key->ident->name->value, i });
		is_in_many_for = true;
		block->expressions.push_back(copy_block(ast_for->block));
		is_in_many_for = saved_for;
		if (ast_for->key != NULL) many_keys.pop_back();
		all->expressions.push_back(block);
	}
	current_scope = saved;
	return all;
}

AST_Block* Copier::copy_as_block(AST_Expression* old) {
	auto block = create_copy<AST_Block>(old);
	block->flags = 0;
	return block;
}

//for it, name: membersof(x) { }  is { [members] := &x; { it := [members].a; name :: "a"; { } } { it := [members].b; name :: "b"; { } } }
//for it, name: membersof(Type) { }  has there type instead of the value
//for it, name: membersof(Enum) { }  is { [members] :: Enum; { it :: [members].A; name :: "A"; { } } }
AST_Block* Copier::copy_members_for(AST_For* ast_for, AST_Type* type, const vector<AST_Type*>& types, bool is_address) {
	bool is_type = !types.empty();
	bool is_enum = type->kind == AST_TYPE_ENUM;
	auto of = ((AST_TypeSizeOf*)ast_for->each)->of;
	auto all = copy_as_block(ast_for);
	current_scope = all;

	auto hidden = interpret->create<AST_Ident>(of->token, all); //nobody else can use this name
	hidden->name = interpret->arena.make<Token>();
	*hidden->name = *of->token;
	hidden->name->type = TOKEN_IDENT;
	hidden->name->value = "[members]";
	if (!is_type) { //the value is computed only once
		auto declaration = interpret->create<AST_Declaration>(of->token, all);
		declaration->ident = hidden;
		if (is_enum) {
			declaration->value = type;
			declaration->flags |= AST_DECLARATION_FLAG_CONSTANT;
		}
		else declaration->value = copy(of);
		if (is_address) {
			auto address = interpret->create<AST_Unary>(of->token, all);
			address->operation = UNOP_REF;
			address->left = declaration->value;
			declaration->value = address;
		}
		all->expressions.push_back(declaration);
	}

	auto& members = (is_enum ? ((AST_Enum*)type)->members : ((AST_Struct*)type)->members)->expressions;
	int count = (int)members.size();
	for (int position = 0; position < count; position++) {
		int index = ast_for->flags & AST_FOR_FLAG_REVERSED ? count - 1 - position : position;
		auto member = (AST_Declaration*)members[index];
		current_scope = all;
		auto block = copy_as_block(ast_for);
		current_scope = block;
		if (ast_for->value != NULL) {
			auto declaration = copy_as(ast_for->value);
			if (is_type) {
				declaration->assigmet_type = types[index];
				declaration->flags |= DECLARATION_IS_GENERIC_TYPE_DEFINTION;
			}
			else {
				auto value = interpret->create<AST_Binary>(ast_for->value->token, block);
				value->operation = BINOP_DOT;
				value->left = copy(hidden);
				value->right = interpret->create<AST_Ident>(ast_for->value->token, block);
				((AST_Ident*)value->right)->name = member->ident->name;
				declaration->value = value;
				if (is_enum) declaration->flags |= AST_DECLARATION_FLAG_CONSTANT;
				if (ast_for->flags & AST_FOR_FLAG_ADDRESS) {
					auto address = interpret->create<AST_Unary>(ast_for->value->token, block);
					address->operation = UNOP_REF;
					address->left = value;
					declaration->value = address;
				}
			}
			block->expressions.push_back(declaration);
		}
		if (ast_for->key != NULL) {
			auto declaration = copy_as(ast_for->key);
			declaration->index = 0;
			auto literal = interpret->create<AST_Literal>(ast_for->key->token, block);
			literal->value_type = LITERAL_STRING;
			literal->string_value = member->ident->name->value;
			declaration->value = literal;
			declaration->flags |= AST_DECLARATION_FLAG_CONSTANT;
			block->expressions.push_back(declaration);
		}
		is_in_many_for = true;
		block->expressions.push_back(copy_block(ast_for->block));
		is_in_many_for = false;
		all->expressions.push_back(block);
	}
	current_scope = NULL;
	return all;
}

//Parser knows only changes of normal names
void Copier::mark_many(AST_Expression* old, AST_Expression* copy, bool is_reference) {
	if (old->type != AST_TYPE || ((AST_Type*)old)->kind != AST_TYPE_ARRAY || !is_many(((AST_Array*)old)->point_to)) return;
	auto name = ((AST_Ident*)copy)->name;
	if (is_reference) interpret->address_taken.insert({ name->file_name, name->value });
	else interpret->changed_names.insert(name->value);
}

AST_Block* Copier::copy_loop(AST_Block* block) {
	bool saved = is_in_many_for;
	is_in_many_for = false;
	auto news = copy_block(block);
	is_in_many_for = saved;
	return news;
}

AST_Procedure* Copier::copy_with_count(AST_Procedure* procedure, int count) {
	Copier copier(interpret);
	for (auto it : procedure->header->expressions) if (it->flags & DECLARATION_IS_MANY) copier.many_name = ((AST_Declaration*)it)->ident->name->value;
	copier.many_count = count;
	auto news = copier.copy_procedure(procedure);
	news->flags &= ~(AST_PROCEDURE_FLAG_MANY | AST_PROCEDURE_FLAG_GENERIC);
	for (auto it : news->header->expressions) if (it->flags & TYPE_DEFINITION_GENERIC) news->flags |= AST_PROCEDURE_FLAG_GENERIC;
	return news;
}

AST_Procedure* Copier::copy_procedure(AST_Procedure* procedure) {
	if (current_scope != NULL && !many_name.empty()) { //procedure inside doesn't see parameters
		Copier copier(interpret);
		copier.current_scope = current_scope;
		return copier.copy_procedure(procedure);
	}
	Place saved_place = place;
	AST_Block* saved_call_scope = call_scope;
	if (current_scope != NULL) { //procedure inside is called from other places
		place = Place();
		call_scope = NULL;
	}
	auto news = create_copy<AST_Procedure>(procedure);
	news->name = procedure->name;
	news->must = procedure->must;
	news->used_at = procedure->used_at;
	news->used_in = procedure->used_in;
	AST_Block* saved_outer = outer_scope;
	outer_scope = current_scope;
	news->header = copy_block(procedure->header);
	outer_scope = saved_outer;

	if (procedure->returnType != NULL) {
		AST_Block* saved = current_scope;
		current_scope = news->header;
		news->returnType = copy(procedure->returnType);
		current_scope = saved;
	}

	if (procedure->body != NULL) {
		news->body = copy_block(procedure->body);
		news->body->belongs_to_procedure = news;
	}

	news->foreign_library_expression = copy(procedure->foreign_library_expression);
	place = saved_place;
	call_scope = saved_call_scope;
	return news;
}

AST_For* Copier::copy_for(AST_For* ast_for) {
	auto news = create_copy<AST_For>(ast_for);
	news->each = copy(ast_for->each);
	news->header = copy_block(ast_for->header);
	for (auto it : news->header->expressions) {
		auto declaration = (AST_Declaration*)it;
		declaration->belongs_to_for = news;
		(declaration->index == 0 ? news->value : news->key) = declaration;
	}
	news->block = copy_loop(ast_for->block);
	news->block->belongs_to_for = news;
	return news;
}

AST_Block* Copier::copy_block(AST_Block* block) {
	auto news = create_copy<AST_Block>(block);
	news->names = block->names;

	AST_Block* saved = current_scope;
	if (!(block->flags & AST_BLOCK_FLAG_NO_SCOPE)) current_scope = news;
	copy_items(news->expressions, block->expressions);
	current_scope = saved;

	return news;
}
