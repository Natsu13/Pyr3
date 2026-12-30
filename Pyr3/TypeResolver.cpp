#include <cfloat>
#include "TypeResolver.h"
#include "ModuleResolver.h"
#include "Utils.h"

TypeResolver::TypeResolver(Interpret* interpret) : copier(interpret) {
	this->interpret = interpret;
}

// ---------------------------------------------------------------- questions about types

bool TypeResolver::is_basic(AST_Type* type, int internal_type) {
	return type->kind == AST_TYPE_DEFINITION && ((AST_Type_Definition*)type)->internal_type == internal_type;
}

AST_Type* TypeResolver::base_type(AST_Type* type) {
	if (type->kind != AST_TYPE_ENUM) return type;
	auto ast_enum = (AST_Enum*)type;
	if (ast_enum->enum_type == NULL) return interpret->type_s32;
	AST_Type* base = resolve_type(ast_enum->enum_type);
	if (base->kind == AST_TYPE_ENUM || !is_integer(base)) interpret->fail(type->token, "Type of enum must be integer");
	return base;
}

bool TypeResolver::is_integer(AST_Type* type) {
	if (type->kind == AST_TYPE_ENUM) return true;
	return type->kind == AST_TYPE_DEFINITION && ((AST_Type_Definition*)type)->internal_type <= AST_Type_bool;
}

bool TypeResolver::is_float(AST_Type* type) {
	return is_basic(type, AST_Type_float) || is_basic(type, AST_Type_f64);
}

bool TypeResolver::is_signed(AST_Type* type) {
	type = base_type(type);
	return type->kind == AST_TYPE_DEFINITION && ((AST_Type_Definition*)type)->internal_type <= AST_Type_s64;
}

bool TypeResolver::is_pointer(AST_Type* type) {
	return type->kind == AST_TYPE_POINTER || is_basic(type, AST_Type_pointer);
}

bool TypeResolver::is_aggregate(AST_Type* type) {
	return type->kind == AST_TYPE_STRUCT || type->kind == AST_TYPE_UNION || type->kind == AST_TYPE_ARRAY || type->kind == AST_TYPE_VARIANT;
}

bool TypeResolver::is_view(AST_Type* type) {
	return type->kind == AST_TYPE_ARRAY && ((AST_Array*)type)->count < 0;
}

bool TypeResolver::is_fixed_array(AST_Type* type) {
	return type->kind == AST_TYPE_ARRAY && ((AST_Array*)type)->count >= 0;
}

bool TypeResolver::is_text_part(AST_Type* type) { return is_read_only_view(type) && is_basic(((AST_Array*)type)->element, AST_Type_char); }

bool TypeResolver::is_read_only_view(AST_Type* type) {
	return type->kind == AST_TYPE_ARRAY && ((AST_Array*)type)->count == READ_ONLY_VIEW;
}

bool TypeResolver::is_read_only(AST_Expression* expression) {
	if (expression->type == AST_STORED) return true;
	if (expression->type == AST_IDENT) {
		auto declaration = find_declaration(((AST_Ident*)expression)->name->value, expression->scope);
		return declaration != NULL && (declaration->flags & AST_DECLARATION_FLAG_CONSTANT) && declaration->value != NULL && is_read_only(declaration->value);
	}
	if (expression->type == AST_CAST) return is_read_only(((AST_Cast*)expression)->cast_expression);
	if (expression->type == AST_CONDITION)
		return is_read_only(((AST_Condition*)expression)->body_pass) || is_read_only(((AST_Condition*)expression)->body_fail);
	if (expression->type == AST_BINARY && ((AST_Binary*)expression)->operation == BINOP_DOT) {
		auto left = ((AST_Binary*)expression)->left;
		if (is_basic(type_of(left), AST_Type_definition)) return true; //description of the type
		return !is_pointer(type_of(left)) && is_read_only(left);
	}
	if (expression->type == AST_TYPE && (expression->flags & ARRAY_IDENT)) {
		auto index = (AST_Array*)expression;
		if (index->size->type == AST_RANGE) return false; //its type knows it
		AST_Type* type = type_of(index->point_to);
		return is_read_only_view(type) || (is_fixed_array(type) && is_read_only(index->point_to));
	}
	return false;
}

static AST_Type* pointed_type(AST_Type* type) {
	if (type->kind == AST_TYPE_POINTER) return ((AST_Pointer*)type)->point_type;
	if (type->kind == AST_TYPE_ARRAY) return ((AST_Array*)type)->element;
	return NULL;
}

bool TypeResolver::same_type(AST_Type* left, AST_Type* right) {
	if (left == right) return true;
	if (left->kind != right->kind) return false;
	if (left->kind == AST_TYPE_POINTER) return same_type(pointed_type(left), pointed_type(right));
	if (left->kind == AST_TYPE_ARRAY)
		return ((AST_Array*)left)->count == ((AST_Array*)right)->count && same_type(pointed_type(left), pointed_type(right));
	if (left->kind == AST_TYPE_PROCEDURE) {
		auto a = ((AST_ProcedureType*)left)->shape, b = ((AST_ProcedureType*)right)->shape;
		auto a_params = parameters(a), b_params = parameters(b);
		auto a_types = return_types(a), b_types = return_types(b);
		if (a_params.size() != b_params.size() || a_types.size() != b_types.size()) return false;
		for (size_t i = 0; i < a_params.size(); i++) if (!same_type(type_of_declaration(a_params[i]), type_of_declaration(b_params[i]))) return false;
		for (size_t i = 0; i < a_types.size(); i++) if (!same_type(a_types[i], b_types[i])) return false;
		return true;
	}
	return false;
}

int TypeResolver::size_of(AST_Type* type) {
	switch (type->kind) {
	case AST_TYPE_DEFINITION:	return ((AST_Type_Definition*)type)->size;
	case AST_TYPE_PROCEDURE:
	case AST_TYPE_POINTER:		return interpret->pointer_size;
	case AST_TYPE_ENUM:
		layout_enum((AST_Enum*)type);
		return size_of(base_type(type));
	case AST_TYPE_ARRAY: {
		auto array = (AST_Array*)type;
		if (array->count < 0) return VIEW_SIZE;
		long long size = array->count * size_of(array->element);
		if (size > 1 << 28) interpret->fail(array->token, "Array is too big");
		return (int)size;
	}
	}
	layout_struct((AST_Struct*)type);
	return ((AST_Struct*)type)->size;
}

int TypeResolver::align_of(AST_Type* type) {
	int size = size_of(type);
	if (type->kind == AST_TYPE_STRUCT || type->kind == AST_TYPE_UNION || type->kind == AST_TYPE_VARIANT) return ((AST_Struct*)type)->alignment;
	if (is_view(type)) return 8;
	if (type->kind == AST_TYPE_ARRAY) return align_of(((AST_Array*)type)->element);
	return size;
}

void TypeResolver::layout_struct(AST_Struct* type) {
	if (type->layout == LAYOUT_DONE) return;
	if (type->layout == LAYOUT_FAILED) throw CompileError(); //already reported
	if (type->layout == LAYOUT_IN_PROGRESS)
		interpret->fail(type->token, "Type '%s' contains itself, use pointer", type_to_string(type).c_str());
	layout_members(type);
	type->layout = LAYOUT_DONE;
}

void TypeResolver::layout_members(AST_Struct* type) {
	struct Progress { //state must be changed also when there is error
		AST_Struct* type;
		Progress(AST_Struct* type) : type(type) { type->layout = LAYOUT_IN_PROGRESS; }
		~Progress() { type->layout = LAYOUT_FAILED; }
	} progress(type);

	int size = 0;
	int biggest = 0;
	set<string> names;
	if (type->kind == AST_TYPE_VARIANT) {
		size = size_of(type->tag);
		for (auto it : type->members->expressions) {
			auto member = (AST_Declaration*)it;
			if (!names.insert(member->ident->name->value).second)
				interpret->fail(member->token, "Member '%s' is already defined", member->ident->name->value.c_str());
			member->offset = size;
			if (member->assigmet_type != NULL) biggest = max(biggest, size_of(type_of_declaration(member)));
		}
		type->size = size + biggest;
		return;
	}
	for (auto it : type->members->expressions) {
		auto member = (AST_Declaration*)it;
		bool is_value = member->value == NULL || (member->value->type != AST_PROCEDURE && member->value->type != AST_DIRECTIVE);
		if ((member->assigmet_type == NULL && member->value == NULL) || !is_value || member->param_list != NULL || (member->flags & (TYPE_DEFINITION_GENERIC | AST_DECLARATION_FLAG_CONSTANT)))
			interpret->fail(member->token, "Member of struct must be only 'name: type' or 'name: type = value'");
		if (member->value != NULL && type->kind == AST_TYPE_UNION) interpret->fail(member->token, "Member of union can't have default value");
		if (!names.insert(member->ident->name->value).second)
			interpret->fail(member->token, "Member '%s' is already defined", member->ident->name->value.c_str());

		int member_size = size_of(type_of_declaration(member));
		if (type->flags & AST_STRUCT_FLAG_C) {
			int alignment = align_of(type_of_declaration(member));
			size = (size + alignment - 1) / alignment * alignment;
			type->alignment = max(type->alignment, alignment);
		}
		member->offset = type->kind == AST_TYPE_STRUCT ? size : 0;
		size += member_size;
		biggest = max(biggest, member_size);
	}

	type->size = type->kind == AST_TYPE_STRUCT ? size : biggest;
	type->size = (type->size + type->alignment - 1) / type->alignment * type->alignment;
}

void TypeResolver::layout_enum(AST_Enum* type) {
	if (type->layout != LAYOUT_NONE) return;
	type->layout = LAYOUT_DONE;

	long long next = 0;
	for (auto it : type->members->expressions) {
		auto member = (AST_Declaration*)it;
		if (member->value != NULL && !const_int(member->value, &next))
			interpret->fail(member->token, "Value in enum must be constant number");
		member->enum_value = next++;
	}
}

string TypeResolver::type_to_string(AST_Type* type) {
	switch (type->kind) {
	case AST_TYPE_STRUCT:
	case AST_TYPE_VARIANT: case AST_TYPE_ENUM:
	case AST_TYPE_UNION: {
		string kind = type->kind == AST_TYPE_STRUCT ? "struct" : type->kind == AST_TYPE_UNION ? "union" : "enum";
		return kind + "<" + (type->name != NULL ? type->name->name->value : "") + ">";
	}
	case AST_TYPE_POINTER: return "*" + type_to_string(pointed_type(type));
	case AST_TYPE_ARRAY: {
		string sizes;
		while (type->kind == AST_TYPE_ARRAY) {
			auto array = (AST_Array*)type;
			sizes += "[" + (array->count == READ_ONLY_VIEW ? ".." : array->count < 0 ? "" : to_string(array->count)) + "]";
			type = array->element;
		}
		return (is_procedure(type) ? "(" + type_to_string(type) + ")" : type_to_string(type)) + sizes;
	}
	case AST_TYPE_PROCEDURE: {
		auto shape = ((AST_ProcedureType*)type)->shape;
		string text = "(";
		for (auto it : parameters(shape)) text += (text.size() > 1 ? ", " : "") + type_to_string(type_of_declaration(it));
		text += ")";
		auto returned = return_types(shape);
		if (returned.empty()) return text;
		string list;
		for (auto it : returned) list += (list.empty() ? "" : ", ") + type_to_string(it);
		return text + " -> " + (returned.size() > 1 ? "(" + list + ")" : list);
	}
	}

	switch (((AST_Type_Definition*)type)->internal_type) {
	case AST_Type_s8:		return "s8";
	case AST_Type_s16:		return "s16";
	case AST_Type_s32:		return "s32";
	case AST_Type_s64:		return "s64";
	case AST_Type_u8:		return "u8";
	case AST_Type_u16:		return "u16";
	case AST_Type_u32:		return "u32";
	case AST_Type_u64:		return "u64";
	case AST_Type_char:		return "char";
	case AST_Type_rune:		return "rune";
	case AST_Type_bool:		return "bool";
	case AST_Type_float:	return "float";
	case AST_Type_f64:		return "f64";
	case AST_Type_string:	return "string";
	case AST_Type_pointer:	return "ptr";
	case AST_Type_definition: return "Type";
	}
	return "void";
}

// ---------------------------------------------------------------- searching in scopes

const size_t INDEXED_BLOCK = 16; //smaller blocks are faster without index

//Calls visit(declaration) until it returns true
template<typename F> void TypeResolver::each_declaration(AST_Block* block, F visit) {
	for (auto it : block->expressions) {
		if (it->type != AST_DECLARATION) continue;
		auto declaration = (AST_Declaration*)it;
		if (declaration->param_list != NULL) {
			for (auto item : declaration->param_list->expressions) if (visit((AST_Declaration*)item)) return;
		}
		else if (visit(declaration)) return;
	}
}

//Declarations with the name in the same order as in the block, NULL when there is none. Only for bigger blocks
static const vector<AST_Declaration*>* find_in_index(const string& name, AST_Block* block) {
	auto found = block->index->names.find(name);
	return found == block->index->names.end() ? NULL : &found->second;
}

void TypeResolver::collect_declarations(const string& name, AST_Block* block, vector<AST_Declaration*>& found) {
	if (has_index(block)) {
		auto declarations = find_in_index(name, block);
		if (declarations != NULL) found.insert(found.end(), declarations->begin(), declarations->end());
		return;
	}
	each_declaration(block, [&](AST_Declaration* it) {
		if (it->ident->name->value == name) found.push_back(it);
		return false;
	});
}

//The first one or NULL
AST_Declaration* TypeResolver::find_in_block(const string& name, AST_Block* block) {
	if (has_index(block)) {
		auto declarations = find_in_index(name, block);
		return declarations == NULL ? NULL : declarations->front();
	}
	AST_Declaration* found = NULL;
	each_declaration(block, [&](AST_Declaration* it) {
		if (it->ident->name->value == name) found = it;
		return found != NULL;
	});
	return found;
}

//Prepares the index, false for small block
bool TypeResolver::has_index(AST_Block* block) {
	size_t count = block->expressions.size();
	if (count < INDEXED_BLOCK) return false;
	if (block->index != NULL && block->index->count == count) return true;

	block->index = make_unique<BlockIndex>();
	block->index->count = count;
	each_declaration(block, [&](AST_Declaration* it) {
		block->index->names[it->ident->name->value].push_back(it);
		return false;
	});
	return true;
}

//The nearest declaration is first
vector<AST_Declaration*> TypeResolver::find_declarations(const string& name, AST_Block* scope) {
	vector<AST_Declaration*> found;
	for (AST_Block* block = scope; block != NULL; block = block->scope) {
		collect_declarations(name, block, found);
		if (block->belongs_to_procedure != NULL) collect_declarations(name, block->belongs_to_procedure->header, found);
		if (block->belongs_to_header != NULL) collect_declarations(name, block->belongs_to_header, found);
		if (block->belongs_to_for != NULL) collect_declarations(name, block->belongs_to_for->header, found);
	}
	return found;
}

AST_Declaration* TypeResolver::find_declaration(const string& name, AST_Block* scope) {
	for (AST_Block* block = scope; block != NULL; block = block->scope) {
		auto found = find_in_block(name, block);
		if (found == NULL && block->belongs_to_procedure != NULL) found = find_in_block(name, block->belongs_to_procedure->header);
		if (found == NULL && block->belongs_to_header != NULL) found = find_in_block(name, block->belongs_to_header);
		if (found == NULL && block->belongs_to_for != NULL) found = find_in_block(name, block->belongs_to_for->header);
		if (found != NULL) return found;
	}
	return NULL;
}

AST_Declaration* TypeResolver::find_block(AST_Expression* expression) {
	if (expression->type != AST_UNARYOP || ((AST_Unary*)expression)->operation != UNOP_CALL || (expression->flags & UNOP_FLAG_METHOD)) return NULL;
	auto called = ((AST_Unary*)expression)->left;
	if (called->type != AST_IDENT) return NULL;
	auto declaration = find_declaration(((AST_Ident*)called)->name->value, called->scope);
	return declaration != NULL && (declaration->flags & AST_DECLARATION_FLAG_BLOCK) ? declaration : NULL;
}

AST_Declaration* TypeResolver::find_member(AST_Type* type, const string& name) {
	size_of(type); //offsets must be ready
	return find_in_block(name, ((AST_Struct*)type)->members);
}

static bool is_bits(int operation) { return operation == BINOP_BITWISE_AND || operation == BINOP_BITWISE_OR || operation == BINOP_BITWISE_XOR; }

//.Circle(2.5)
static bool is_short_call(AST_Expression* expression) { return expression->type == AST_UNARYOP && ((AST_Unary*)expression)->operation == UNOP_CALL && ((AST_Unary*)expression)->left->type == AST_SHORT; }

//Value written as .Pear or .Circle(2.5), also .Read | .Write, if a then .Pear else .Apple and if a then { 1, 2 } else { 3, 4 }
bool TypeResolver::is_short(AST_Expression* expression) {
	switch (expression->type) {
	case AST_SHORT:		return true;
	case AST_UNARYOP:	return is_short_call(expression);
	case AST_CONDITION: {
		auto pass = ((AST_Condition*)expression)->body_pass;
		auto fail = ((AST_Condition*)expression)->body_fail;
		return (expression->flags & AST_CONDITION_FLAG_VALUE) && (is_short(pass) || is_list(pass)) && (is_short(fail) || is_list(fail));
	}
	case AST_BINARY:	return is_bits(((AST_Binary*)expression)->operation) && is_short(((AST_Binary*)expression)->left) && is_short(((AST_Binary*)expression)->right);
	}
	return false;
}

static AST_Block* enum_members(AST_Type* type) { return type->kind == AST_TYPE_VARIANT ? ((AST_Struct*)type)->members : ((AST_Enum*)type)->members; }

bool TypeResolver::short_matches(AST_Expression* expression, AST_Type* type) {
	switch (expression->type) {
	case AST_SHORT:		return is_enum(type) && find_in_block(((AST_Ident*)((AST_Binary*)expression)->right)->name->value, enum_members(type)) != NULL;
	case AST_UNARYOP:	return type->kind == AST_TYPE_VARIANT && short_matches(((AST_Unary*)expression)->left, type);
	case AST_BLOCK:		return list_matches((AST_Block*)expression, type) != CONVERSION_NONE;
	case AST_CONDITION:	return short_matches(((AST_Condition*)expression)->body_pass, type) && short_matches(((AST_Condition*)expression)->body_fail, type);
	}
	return short_matches(((AST_Binary*)expression)->left, type) && short_matches(((AST_Binary*)expression)->right, type);
}

void TypeResolver::set_short(AST_Expression* expression, AST_Type* type) {
	if (!is_short(expression)) return;
	switch (expression->type) {
	case AST_SHORT: {
		auto binary = (AST_Binary*)expression;
		auto name = ((AST_Ident*)binary->right)->name;
		if (!is_enum(type)) interpret->fail(binary->token, "'.%s' can be used only for enum, here is '%s'", name->value.c_str(), type_to_string(type).c_str());
		if (find_in_block(name->value, enum_members(type)) == NULL) interpret->fail(name, "'%s' is not value of the enum", name->value.c_str());
		binary->type = AST_BINARY;
		binary->flags |= BINOP_FLAG_SHORT;
		binary->left = type;
		return;
	}
	case AST_UNARYOP: {
		auto call = (AST_Unary*)expression;
		auto name = ((AST_Ident*)((AST_Binary*)call->left)->right)->name;
		set_short(call->left, type);
		if (resolve_variant(call) == NULL) interpret->fail(name, "'%s' has no value", name->value.c_str());
		return;
	}
	case AST_CONDITION:
		set_list(((AST_Condition*)expression)->body_pass, type);
		set_list(((AST_Condition*)expression)->body_fail, type);
		set_short(((AST_Condition*)expression)->body_pass, type);
		set_short(((AST_Condition*)expression)->body_fail, type);
		return;
	}
	set_short(((AST_Binary*)expression)->left, type);
	set_short(((AST_Binary*)expression)->right, type);
}

//The enum is known from the other side
void TypeResolver::set_short_side(AST_Expression* left, AST_Expression* right) {
	if (is_short(left) == is_short(right)) return;
	bool is_left = is_short(left);
	AST_Type* type = type_of(is_left ? right : left);
	auto variant = variant_type(type); //shape == .Circle can be also with pointer
	set_short(is_left ? left : right, variant != NULL ? variant : type);
}

void TypeResolver::set_list(AST_Expression*& expression, AST_Type* type) {
	if (!is_list(expression)) return;
	if (is_view(type)) interpret->fail(expression->token, "'%s' has no memory for values, save them to array with size first", type_to_string(type).c_str());
	if (type->kind != AST_TYPE_STRUCT && !is_fixed_array(type)) interpret->fail(expression->token, "List of values can be used only for array or struct");
	auto cast = interpret->create<AST_Cast>(expression->token, expression->scope);
	cast->flags |= CAST_LIST;
	cast->cast_to = type;
	cast->cast_expression = expression;
	expression = cast;
}

//position == { 1, 2 }, the type is known from the other side
void TypeResolver::set_list_side(AST_Expression*& left, AST_Expression*& right) {
	if (is_list(left) == is_list(right)) return;
	auto& list = is_list(left) ? left : right;
	set_list(list, type_of(is_list(left) ? right : left));
}

//for it: { 1, 2, 3 } { }, the first value which has type says it for all of them
void TypeResolver::set_list_in_for(AST_For* ast_for) {
	if (!is_list(ast_for->each)) return;
	auto list = (AST_Block*)ast_for->each;
	if (!list->names.empty()) interpret->fail(list->names[0], "Values in 'for' can't have names");
	AST_Type* element = NULL;
	for (auto it : list->expressions) {
		if (is_list(it) || is_short(it)) continue;
		AST_Type* type = type_of(it);
		if (is_basic(type, AST_Type_void)) interpret->fail(it->token, "Value in 'for' is void");
		if (element == NULL) element = type;
		else if (!same_type(type, element)) interpret->fail(it->token, "Values in 'for' have different types '%s' and '%s'", type_to_string(element).c_str(), type_to_string(type).c_str());
	}
	if (element == NULL) interpret->fail(list->token, "Type of the list of values isn't known here");
	set_list(ast_for->each, make_array(element, (long long)list->expressions.size()));
}

AST_Struct* TypeResolver::variant_type(AST_Type* type) {
	if (type->kind == AST_TYPE_POINTER && ((AST_Pointer*)type)->point_type != NULL) type = ((AST_Pointer*)type)->point_type;
	return type->kind == AST_TYPE_VARIANT ? (AST_Struct*)type : NULL;
}

AST_Declaration* TypeResolver::find_variant(AST_Expression* expression) {
	if (expression->type != AST_BINARY || ((AST_Binary*)expression)->operation != BINOP_DOT || ((AST_Binary*)expression)->right->type != AST_IDENT) return NULL;
	auto binary = (AST_Binary*)expression;
	bool is_call = binary->left->type == AST_UNARYOP && ((AST_Unary*)binary->left)->operation == UNOP_CALL;
	if (binary->left->type != AST_IDENT && !(binary->flags & BINOP_FLAG_SHORT) && !is_call) return NULL;
	AST_Type* type = static_type(binary->left);
	if (type == NULL || type->kind != AST_TYPE_VARIANT) return NULL;
	size_of(type);
	return find_in_block(((AST_Ident*)binary->right)->name->value, ((AST_Struct*)type)->members);
}

AST_Type* TypeResolver::resolve_variant(AST_Unary* call) {
	auto member = find_variant(call->left);
	if (member == NULL) return NULL;
	auto binary = (AST_Binary*)call->left;
	auto name = ((AST_Ident*)binary->right)->name;
	if (member->assigmet_type == NULL) interpret->fail(name, "'%s' has no value", name->value.c_str());
	if (call->arguments->expressions.size() != 1 || !call->names.empty() || (call->flags & UNOP_FLAG_WITH_BLOCK)) interpret->fail(name, "'%s' needs one value", name->value.c_str());
	call->operation = UNOP_VARIANT;
	return static_type(binary->left);
}

AST_Declaration* TypeResolver::tested_variant(AST_Binary* binary) {
	if (binary->operation != BINOP_ISEQUAL && binary->operation != BINOP_ISNOTEQUAL) return NULL;
	auto member = find_variant(binary->right);
	if (member == NULL) return NULL;
	return variant_type(type_of(binary->left)) == static_type(((AST_Binary*)binary->right)->left) ? member : NULL;
}

AST_Type* TypeResolver::payload_type(AST_Binary* binary) {
	auto name = ((AST_Ident*)binary->right)->name;
	AST_Type* have = type_of(binary->left);
	auto type = variant_type(have);
	if (type == NULL) interpret->fail(name, "Only enum with values can have variable in case, here is '%s'", type_to_string(have).c_str());
	auto member = find_member(type, name->value);
	if (member == NULL) interpret->fail(name, "'%s' is not value of the enum", name->value.c_str());
	if (member->assigmet_type == NULL) interpret->fail(name, "'%s' has no value", name->value.c_str());
	return type_of_declaration(member);
}

bool TypeResolver::is_variable(AST_Expression* expression) {
	if (is_read_only(expression)) return false;
	if (expression->type == AST_IDENT) return !(find_declaration(((AST_Ident*)expression)->name->value, expression->scope)->flags & AST_DECLARATION_FLAG_CONSTANT);
	if (expression->type == AST_UNARYOP && ((AST_Unary*)expression)->operation == UNOP_DEF) return true;
	AST_Expression* inside = NULL;
	if (expression->type == AST_BINARY && ((AST_Binary*)expression)->operation == BINOP_DOT && find_variant(expression) == NULL) inside = ((AST_Binary*)expression)->left;
	if (expression->type == AST_TYPE && (expression->flags & ARRAY_IDENT) && ((AST_Array*)expression)->size->type != AST_RANGE) inside = ((AST_Array*)expression)->point_to;
	if (inside == NULL) return false;
	AST_Type* type = type_of(inside);
	if (is_pointer(type) || is_view(type)) return true;
	return (expression->type == AST_BINARY || is_fixed_array(type)) && is_variable(inside);
}

//fruit == 10 is never true when no value has this number. 0 is allowed, it's also variable without value
void TypeResolver::check_enum_number(AST_Expression* value, AST_Expression* number) {
	AST_Type* type = type_of(value);
	if (type->kind != AST_TYPE_ENUM || type_of(number)->kind == AST_TYPE_ENUM) return;
	if (value->type == AST_BINARY && is_bits(((AST_Binary*)value)->operation)) return; //more flags together
	if (value->type == AST_IDENT && ((AST_Ident*)value)->name->type == TOKEN_KEYWORD_SWITCH) return; //case has own check
	long long constant;
	if (!const_int(number, &constant) || constant == 0) return;
	size_of(type);
	for (auto it : ((AST_Enum*)type)->members->expressions) if (((AST_Declaration*)it)->enum_value == constant) return;
	interpret->fail(number->token, "'%s' is not value of the enum", to_string(constant).c_str());
}

//Type.MEMBER, returns NULL when left side is not enum
AST_Declaration* TypeResolver::find_enum_member(AST_Binary* binary) {
	bool is_call = binary->left->type == AST_UNARYOP && ((AST_Unary*)binary->left)->operation == UNOP_CALL; //Result(s64).Ok
	if (binary->left->type != AST_IDENT && !(binary->flags & BINOP_FLAG_SHORT) && !is_call) return NULL;
	AST_Type* type = static_type(binary->left);
	if (type == NULL || !is_enum(type)) return NULL;

	layout_enum(type->kind == AST_TYPE_VARIANT ? ((AST_Struct*)type)->tag : (AST_Enum*)type);
	auto name = ((AST_Ident*)binary->right)->name;
	auto member = find_in_block(name->value, enum_members(type));
	if (member != NULL) return member;
	if (name->value == "count" || name->value == "name") return NULL; //name of the type
	interpret->fail(name, "'%s' is not value of the enum", name->value.c_str());
}

AST_Type* TypeResolver::type_in_membersof(AST_Expression* expression, bool* is_type, bool* is_pointer) {
	if (expression->type != AST_TYPESIZEOF || !(expression->flags & AST_TYPESIZEOF_IS_MEMBERSOF)) return NULL;
	auto of = ((AST_TypeSizeOf*)expression)->of;
	AST_Type* type = static_type(of);
	*is_type = type != NULL;
	if (type == NULL) type = type_of(of);
	*is_pointer = !*is_type && type->kind == AST_TYPE_POINTER;
	if (*is_pointer) type = pointed_type(type);
	if (type->kind != AST_TYPE_STRUCT && type->kind != AST_TYPE_ENUM && type->kind != AST_TYPE_VARIANT) interpret->fail(expression->token, "'membersof' needs struct or enum, not '%s'", type_to_string(type).c_str());
	size_of(type); //check of members
	return type;
}

bool TypeResolver::is_known_count(AST_Binary* binary, long long* count) {
	if (binary->right->type != AST_IDENT || ((AST_Ident*)binary->right)->name->value != "count") return false;
	bool is_type, is_pointer;
	auto of = type_in_membersof(binary->left, &is_type, &is_pointer);
	if (of != NULL) {
		*count = (long long)(of->kind == AST_TYPE_ENUM ? enum_members(of) : ((AST_Struct*)of)->members)->expressions.size();
		return true;
	}
	AST_Type* type = static_type(binary->left);
	if (type == NULL || !is_enum(type)) return false;

	auto& members = enum_members(type)->expressions;
	for (auto it : members) if (((AST_Declaration*)it)->ident->name->value == "count") return false;
	*count = (long long)members.size();
	return true;
}

bool TypeResolver::is_type_question(AST_Binary* binary, long long* answer) {
	if (binary->right->type != AST_IDENT) return false;
	auto& name = ((AST_Ident*)binary->right)->name->value;
	if (name != "is_enum" && name != "is_variant" && name != "is_struct" && name != "is_array" && name != "is_view" && name != "is_integer" && name != "is_signed" && name != "is_type") return false;
	AST_Type* type = static_type(binary->left);
	if (type == NULL) return false;

	bool is_enum = type->kind == AST_TYPE_ENUM;
	auto declaration = binary->left->type == AST_IDENT ? find_declaration(((AST_Ident*)binary->left)->name->value, binary->left->scope) : NULL;
	bool is_generic = declaration != NULL && (declaration->flags & DECLARATION_IS_GENERIC_TYPE_DEFINTION); //T can be any enum, so its values can't change the meaning
	if (is_enum && !is_generic) for (auto it : ((AST_Enum*)type)->members->expressions) if (((AST_Declaration*)it)->ident->name->value == name) return false;
	if (name == "is_enum") *answer = is_enum;
	else if (name == "is_variant") *answer = type->kind == AST_TYPE_VARIANT;
	else if (name == "is_struct") *answer = type->kind == AST_TYPE_STRUCT;
	else if (name == "is_array") *answer = type->kind == AST_TYPE_ARRAY;
	else if (name == "is_view") *answer = is_view(type);
	else if (name == "is_integer") *answer = is_integer(type) && !is_enum && !is_letter(type) && !is_basic(type, AST_Type_bool);
	else if (name == "is_signed") *answer = is_signed(type);
	else *answer = is_basic(type, AST_Type_definition);
	return true;
}

AST_Enum* TypeResolver::enum_in_for(AST_Expression* each) {
	if (each->type == AST_RANGE) return NULL;
	AST_Type* type = static_type(each);
	if (type == NULL || type->kind != AST_TYPE_ENUM) return NULL;
	layout_enum((AST_Enum*)type);
	return (AST_Enum*)type;
}

// ---------------------------------------------------------------- types written in code

bool TypeResolver::is_type_pattern(AST_Expression* pattern) { return pattern != NULL && pattern->type == AST_TYPESIZEOF && (pattern->flags & AST_TYPESIZEOF_IS_TYPEOF); }
static bool is_struct_pattern(AST_Expression* pattern) { return pattern->type == AST_UNARYOP && ((AST_Unary*)pattern)->operation == UNOP_CALL; } // Pair($A, $B)

AST_Struct* TypeResolver::generic_struct(AST_Expression* expression) {
	for (int i = 0; i < 100; i++) { // a :: b; b :: a;
		if (expression->type == AST_TYPE) {
			auto kind = ((AST_Type*)expression)->kind;
			return (kind == AST_TYPE_STRUCT || kind == AST_TYPE_UNION || kind == AST_TYPE_VARIANT) && (expression->flags & AST_STRUCT_FLAG_GENERIC) ? (AST_Struct*)expression : NULL;
		}
		if (expression->type != AST_IDENT) return NULL;
		auto declaration = find_declaration(((AST_Ident*)expression)->name->value, expression->scope);
		if (declaration == NULL || !(declaration->flags & AST_DECLARATION_FLAG_CONSTANT) || declaration->value == NULL) return NULL;
		expression = declaration->value;
	}
	return NULL;
}

// Pair($A, $B)
static const char* kind_name(AST_Struct* generic) { return generic->kind == AST_TYPE_VARIANT ? "Enum" : "Struct"; }
static string generic_to_string(AST_Struct* generic) {
	string text = generic->name != NULL ? generic->name->name->value : "struct ";
	for (size_t i = 0; i < generic->names.size(); i++) text += (i > 0 ? ", $" : "($") + generic->names[i]->value;
	return text + ")";
}

AST_Type* TypeResolver::struct_with_types(AST_Struct* generic, const vector<AST_Type*>& types, Token* token) {
	if (types.size() != generic->names.size()) interpret->fail(token, "%s '%s' needs %d types", kind_name(generic), generic_to_string(generic).c_str(), (int)generic->names.size());
	for (auto it : types) if (is_basic(it, AST_Type_void)) interpret->fail(token, "%s '%s' can't be used with void", kind_name(generic), generic_to_string(generic).c_str());
	for (auto made : generic->copies) {
		bool same = true;
		for (size_t i = 0; i < types.size(); i++) same = same && same_type(types[i], made->types[i]);
		if (same) return made;
	}
	if (generic->copies.size() > 200) interpret->fail(token, "Too many copies of struct '%s'", generic_to_string(generic).c_str());

	//name for Array(Point), without struct<>
	function<string(AST_Type*)> short_name = [&](AST_Type* type) {
		if ((type->kind == AST_TYPE_STRUCT || type->kind == AST_TYPE_UNION || type->kind == AST_TYPE_VARIANT) && type->name != NULL) return type->name->name->value;
		if (type->kind == AST_TYPE_POINTER) return "*" + short_name(((AST_Pointer*)type)->point_type);
		return type_to_string(type);
	};

	//T is visible in the struct as name of the type
	auto header = interpret->create<AST_Block>(generic->token, generic->scope);
	string name = generic->name != NULL ? generic->name->name->value : "struct ";
	for (size_t i = 0; i < types.size(); i++) {
		auto declaration = interpret->create<AST_Declaration>(generic->token, header);
		declaration->flags |= DECLARATION_IS_GENERIC_TYPE_DEFINTION;
		declaration->ident = interpret->create<AST_Ident>(generic->token, header);
		declaration->ident->name = generic->names[i];
		declaration->assigmet_type = types[i];
		header->expressions.push_back(declaration);
		name += (i > 0 ? ", " : "(") + short_name(types[i]);
	}
	auto made = copier.copy_struct(generic, header);
	made->name = interpret->create<AST_Ident>(generic->token, header);
	made->name->name = interpret->arena.make<Token>();
	*made->name->name = generic->name != NULL ? *generic->name->name : *generic->token;
	made->name->name->value = name + ")";
	made->generic = generic;
	made->types = types;
	generic->copies.push_back(made);
	return made;
}

//Members are searched by names, so other prelude can have them in any order
AST_Struct* TypeResolver::description() {
	if (found_description != NULL) return found_description;
	auto declaration = modules.empty() ? NULL : find_in_block("Type", modules[0]->scope);
	if (declaration == NULL) interpret->fail(NULL, "Prelude must contain 'Type :: struct #compiler { }'");
	auto type = (AST_Struct*)declaration->value;
	if (type == NULL || type->type != AST_TYPE || type->kind != AST_TYPE_STRUCT || !(type->flags & AST_STRUCT_FLAG_COMPILER))
		interpret->fail(declaration->token, "Type in prelude must be 'struct #compiler'");

	auto need = [&](AST_Type* type, const char* name, const char* wanted, auto is_right) {
		auto member = type->kind == AST_TYPE_STRUCT ? find_member(type, name) : NULL;
		AST_Type* found = member != NULL ? type_of_declaration(member) : NULL;
		if (found == NULL || !is_right(found)) interpret->fail(type->token, "'%s' needs member '%s: %s'", type_to_string(type).c_str(), name, wanted);
		return found;
	};
	auto same = [&](AST_Type* wanted) { return [=](AST_Type* it) { return same_type(it, wanted); }; };
	auto is_list = [&](AST_Type* it) { return is_read_only_view(it); };
	need(type, "name", "string", same(interpret->type_string));
	auto kind = (AST_Enum*)need(type, "kind", "Type_Kind", [](AST_Type* it) { return it->kind == AST_TYPE_ENUM; });
	for (auto it : { "BASIC", "POINTER", "STRUCT", "ARRAY", "ENUM", "UNION", "PROCEDURE", "VARIANT" })
		if (find_in_block(it, kind->members) == NULL) interpret->fail(kind->token, "Kind of type needs value '%s'", it);
	need(type, "size", "s64", same(interpret->type_s64));
	need(type, "element", "Type", same(interpret->type_definition));
	need(type, "count", "s64", same(interpret->type_s64));
	auto member = pointed_type(need(type, "members", "Member[..]", is_list));
	need(member, "name", "string", same(interpret->type_string));
	need(member, "type", "Type", same(interpret->type_definition));
	need(member, "offset", "s64", same(interpret->type_s64));
	need(member, "owner", "Type", same(interpret->type_definition));
	auto value = pointed_type(need(type, "values", "Enum_Value[..]", is_list));
	need(value, "name", "string", same(interpret->type_string));
	need(value, "number", "s64", same(interpret->type_s64));
	return found_description = type;
}

string TypeResolver::description_key(AST_Type* type) {
	if (type->kind == AST_TYPE_POINTER) return "*" + (pointed_type(type) == NULL ? "" : description_key(pointed_type(type)));
	if (type->kind == AST_TYPE_ARRAY) return "[" + to_string(((AST_Array*)type)->count) + "]" + description_key(pointed_type(type));
	string key = type_to_string(type);
	if (type->kind == AST_TYPE_DEFINITION) return key;
	if (type->kind == AST_TYPE_PROCEDURE) {
		auto shape = ((AST_ProcedureType*)type)->shape;
		for (auto it : parameters(shape)) key += "," + description_key(type_of_declaration(it));
		for (auto it : return_types(shape)) key += ">" + description_key(it);
		return key;
	}
	if (type->token != NULL) key += "|" + to_string(type->token->row) + ":" + to_string(type->token->column) + ":" + type->token->file_name;
	if (type->kind != AST_TYPE_ENUM) { //struct in generic procedure is there once for every type
		size_of(type);
		for (auto it : ((AST_Struct*)type)->members->expressions)
			if (has_value((AST_Declaration*)it, type)) key += "," + type_to_string(type_of_declaration((AST_Declaration*)it));
	}
	return key;
}

AST_Type* TypeResolver::static_type(AST_Expression* expression) {
	if (expression->type == AST_TYPE && !(expression->flags & ARRAY_IDENT)) return resolve_type(expression);

	if (expression->type == AST_TYPESIZEOF && (expression->flags & AST_TYPESIZEOF_IS_TYPEOF)) {
		auto of = ((AST_TypeSizeOf*)expression)->of;
		AST_Type* type = static_type(of);
		return type != NULL ? type : type_of(of);
	}

	if (expression->type == AST_UNARYOP && ((AST_Unary*)expression)->operation == UNOP_DEF) { //*Node as value: T = *Node
		AST_Type* type = static_type(((AST_Unary*)expression)->left);
		return type != NULL ? make_pointer(type) : NULL;
	}

	if (expression->type == AST_UNARYOP && ((AST_Unary*)expression)->operation == UNOP_CALL) { //Pair(s64, string)
		auto call = (AST_Unary*)expression;
		if (call->left->type != AST_IDENT || (call->flags & UNOP_FLAG_METHOD)) return NULL;
		auto generic = generic_struct(call->left);
		if (generic == NULL) return NULL;
		if (!call->names.empty() || (call->flags & UNOP_FLAG_WITH_BLOCK)) interpret->fail(call->token, "%s '%s' needs only types", kind_name(generic), generic_to_string(generic).c_str());
		vector<AST_Type*> used;
		for (auto it : call->arguments->expressions) used.push_back(resolve_type(it));
		return struct_with_types(generic, used, call->token);
	}

	if (expression->type == AST_IDENT) {
		auto ident = (AST_Ident*)expression;
		auto declaration = find_declaration(ident->name->value, ident->scope);
		if (declaration == NULL) return NULL;
		if (declaration->flags & DECLARATION_IS_GENERIC_TYPE_DEFINTION) return (AST_Type*)declaration->assigmet_type;
		if (is_type_pattern(declaration->assigmet_type)) return static_type(((AST_TypeSizeOf*)declaration->assigmet_type)->of);
		if (!(declaration->flags & AST_DECLARATION_FLAG_CONSTANT) || declaration->value == NULL) return NULL;

		if (declaration->is_resolving) return NULL; // a :: a;
		if (declaration->value->type == AST_TYPE && generic_struct(declaration->value) != NULL)
			interpret->fail(ident->token, "%s '%s' needs types", kind_name((AST_Struct*)declaration->value), generic_to_string((AST_Struct*)declaration->value).c_str());
		declaration->is_resolving = true;
		AST_Type* type;
		try {
			type = static_type(declaration->value);
		}
		catch (CompileError&) {
			declaration->is_resolving = false;
			throw;
		}
		declaration->is_resolving = false;
		return type;
	}

	return NULL;
}

AST_Type* TypeResolver::resolve_type(AST_Expression* expression) {
	if (expression->type != AST_TYPE || (expression->flags & ARRAY_IDENT)) {
		AST_Type* type = static_type(expression);
		if (type != NULL) return type;
		if (expression->type == AST_IDENT)
			interpret->fail(expression->token, "Unknown type '%s'", ((AST_Ident*)expression)->name->value.c_str());
		if (is_struct_pattern(expression) && ((AST_Unary*)expression)->left->type == AST_IDENT) {
			auto left = (AST_Ident*)((AST_Unary*)expression)->left;
			type = static_type(left);
			if (type != NULL) interpret->fail(expression->token, "Type '%s' has no generic types", type_to_string(type).c_str());
			interpret->fail(expression->token, "Unknown type '%s'", left->name->value.c_str());
		}
		interpret->fail(expression->token, "Expected type");
	}

	if (generic_struct(expression) != NULL) interpret->fail(expression->token, "%s '%s' needs types", kind_name((AST_Struct*)expression), generic_to_string((AST_Struct*)expression).c_str());
	auto type = (AST_Type*)expression;
	if (type->kind == AST_TYPE_STRUCT && (type->flags & AST_STRUCT_FLAG_COMPILER)) {
		if (type->scope == NULL || type->scope->scope != NULL) interpret->fail(type->token, "#compiler can be used only for struct Type in prelude");
		return interpret->type_definition;
	}
	if (type->kind == AST_TYPE_POINTER) {
		auto pointer = (AST_Pointer*)type;
		if (pointer->point_type == NULL) pointer->point_type = resolve_type(pointer->point_to);
	}
	else if (type->kind == AST_TYPE_ARRAY) {
		auto array = (AST_Array*)type;
		if (array->element == NULL) {
			AST_Type* element = resolve_type(array->point_to);
			if (is_basic(element, AST_Type_void)) interpret->fail(array->token, "Array can't contain void");
			if (array->size != NULL) {
				if (!const_int(array->size, &array->count)) interpret->fail(array->token, "Size of array must be constant");
				if (array->count < 1) interpret->fail(array->token, "Size of array must be more than 0");
			}
			array->element = element;
		}
	}
	else if (type->kind == AST_TYPE_PROCEDURE && !((AST_ProcedureType*)type)->is_ready) {
		auto shape = ((AST_ProcedureType*)type)->shape;
		for (auto it : parameters(shape))
			if (is_basic(resolve_type(it->assigmet_type), AST_Type_void)) interpret->fail(it->token, "Parameter can't be void");
		return_types(shape);
		((AST_ProcedureType*)type)->is_ready = true;
	}
	return type;
}

bool TypeResolver::is_flat(AST_Type* type) {
	if (is_fixed_array(type)) return is_flat(((AST_Array*)type)->element);
	if (type->kind == AST_TYPE_STRUCT || type->kind == AST_TYPE_UNION) {
		for (auto it : ((AST_Struct*)type)->members->expressions) if (!is_flat(type_of_declaration((AST_Declaration*)it))) return false;
		return true;
	}
	return type->kind == AST_TYPE_ENUM || is_integer(type) || is_float(type) || is_basic(type, AST_Type_bool) || is_basic(type, AST_Type_char);
}

bool TypeResolver::can_be_stored(AST_Type* type) {
	set<AST_Type*> checked;
	return can_be_stored(type, checked);
}

bool TypeResolver::can_be_stored(AST_Type* type, set<AST_Type*>& checked) {
	if (type->kind == AST_TYPE_ARRAY) return can_be_stored(((AST_Array*)type)->element, checked);
	if (type->kind == AST_TYPE_POINTER) return can_be_stored(((AST_Pointer*)type)->point_type, checked);
	if (type->kind == AST_TYPE_STRUCT || type->kind == AST_TYPE_VARIANT) {
		if (!checked.insert(type).second) return true; //it contains itself
		size_of(type);
		for (auto it : ((AST_Struct*)type)->members->expressions) if (has_value((AST_Declaration*)it, type) && !can_be_stored(type_of_declaration((AST_Declaration*)it), checked)) return false;
		return true;
	}
	return is_basic(type, AST_Type_string) || is_basic(type, AST_Type_definition) || is_flat(type);
}

AST_Type* TypeResolver::procedure_type(AST_Procedure* procedure) {
	if (procedure->value_type == NULL) {
		auto type = interpret->arena.make<AST_ProcedureType>();
		type->token = procedure->token;
		type->shape = procedure;
		type->is_ready = true;
		procedure->value_type = type;
	}
	return procedure->value_type;
}

//Also other :: name;
bool TypeResolver::is_procedure_name(AST_Expression* value) {
	for (int i = 0; i < 100 && value->type == AST_IDENT; i++) {
		auto declaration = find_declaration(((AST_Ident*)value)->name->value, value->scope);
		if (declaration == NULL || declaration->value == NULL) return false;
		if (declaration->value->type == AST_PROCEDURE) return true;
		if (!(declaration->flags & AST_DECLARATION_FLAG_CONSTANT)) return false;
		value = declaration->value;
	}
	return false;
}

//Count is number of possible procedures in the same scope
AST_Procedure* TypeResolver::procedure_value(AST_Expression* value, AST_Type* wanted, int* count) {
	const int others = AST_PROCEDURE_FLAG_GENERIC | AST_PROCEDURE_FLAG_BLOCK | AST_PROCEDURE_FLAG_EXPAND | AST_PROCEDURE_FLAG_FOREIGN | AST_PROCEDURE_FLAG_INTRINSIC | AST_PROCEDURE_FLAG_COMPILER | AST_PROCEDURE_FLAG_INTERNAL | AST_PROCEDURE_FLAG_METHOD;
	vector<Candidate> candidates;
	if (value->type == AST_PROCEDURE) candidates.push_back({ (AST_Procedure*)value, NULL });
	else if (is_procedure_name(value)) collect_procedures(((AST_Ident*)value)->name->value, value->scope, candidates);

	AST_Procedure* found = NULL;
	AST_Block* level = NULL;
	for (auto& it : candidates) {
		if ((it.procedure->flags & others) || it.procedure->body == NULL) continue;
		if (wanted != NULL && !same_type(procedure_type(it.procedure), wanted)) continue;
		if (found == NULL) {
			found = it.procedure;
			level = it.level;
		}
		if (count != NULL && it.level == level) (*count)++;
	}
	return found;
}

AST_Type* TypeResolver::make_pointer(AST_Type* type) {
	auto pointer = interpret->arena.make<AST_Pointer>();
	pointer->point_to = type;
	pointer->point_type = type;
	return pointer;
}

AST_Array* TypeResolver::make_array(AST_Type* element, long long count) {
	auto array = interpret->arena.make<AST_Array>();
	array->token = element->token;
	array->element = element;
	array->count = count;
	return array;
}

// ---------------------------------------------------------------- list of values

bool TypeResolver::is_typed_list(AST_Expression* expression) { return expression->type == AST_CAST && is_list(((AST_Cast*)expression)->cast_expression); }

bool TypeResolver::is_list(AST_Expression* expression) {
	return expression->type == AST_BLOCK && (expression->flags & AST_BLOCK_FLAG_LIST);
}

bool TypeResolver::is_stored_list(AST_Expression* expression) {
	return expression->type == AST_STORED && ((AST_Stored*)expression)->kind == STORED_RUN && is_list(((AST_Stored*)expression)->value);
}

//All values must have the same type. Struct, list in the list and .Red don't say what they are
AST_Type* TypeResolver::type_of_values(AST_Declaration* declaration) {
	auto name = declaration->ident->name->value.c_str();
	auto list = (AST_Block*)((AST_Stored*)declaration->value)->value;
	bool is_known = !list->expressions.empty() && list->names.empty();
	for (auto it : list->expressions) if (is_list(it) || is_short(it)) is_known = false;
	if (!is_known) interpret->fail(declaration->token, "Type of '%s' must be specified for list of values", name);

	AST_Type* element = NULL;
	for (auto it : list->expressions) {
		AST_Type* type = type_of(it);
		if (is_basic(type, AST_Type_void)) interpret->fail(it->token, "Value for '%s' is void", name);
		if (element == NULL) element = type;
		else if (!same_type(type, element)) interpret->fail(it->token, "Values of '%s' have different types '%s' and '%s', so its type must be specified", name, type_to_string(element).c_str(), type_to_string(type).c_str());
	}
	return make_array(element, (long long)list->expressions.size());
}

bool TypeResolver::arrange_list(AST_Block* list, AST_Struct* type, vector<AST_Expression*>& values, bool with_error) {
	size_of(type);
	auto& members = type->members->expressions;
	size_t count = list->expressions.size() - list->names.size();
	if (list->expressions.size() > members.size() || count > members.size()) {
		if (with_error) interpret->fail(list->token, "Too many values, '%s' has only %d", type_to_string(type).c_str(), (int)members.size());
		return false;
	}
	values.assign(members.size(), NULL);
	for (size_t i = 0; i < count; i++) values[i] = list->expressions[i];
	for (size_t i = 0; i < list->names.size(); i++) {
		auto name = list->names[i];
		size_t index = 0;
		while (index < members.size() && ((AST_Declaration*)members[index])->ident->name->value != name->value) index++;
		if (with_error && index == members.size()) interpret->fail(name, "'%s' has no member '%s'", type_to_string(type).c_str(), name->value.c_str());
		if (with_error && values[index] != NULL) interpret->fail(name, "Value of '%s' is already there", name->value.c_str());
		if (index == members.size() || values[index] != NULL) return false;
		values[index] = list->expressions[count + i];
	}
	return true;
}

//Values are converted, so it's never exact match
Conversion TypeResolver::list_matches(AST_Block* list, AST_Type* type) {
	Conversion result = CONVERSION_IMPLICIT;
	auto check = [&](AST_Expression* value, AST_Type* need) {
		if (is_short(value)) result = min(result, short_matches(value, need) ? CONVERSION_IMPLICIT : CONVERSION_NONE);
		else result = min(result, is_list(value) ? list_matches((AST_Block*)value, need) : can_convert(type_of(value), need, value));
	};
	if (type->kind == AST_TYPE_ARRAY) {
		auto array = (AST_Array*)type;
		if (!list->names.empty() || (array->count >= 0 && (long long)list->expressions.size() > array->count)) return CONVERSION_NONE;
		for (auto it : list->expressions) check(it, array->element);
		return result;
	}
	vector<AST_Expression*> values;
	if (type->kind != AST_TYPE_STRUCT || !arrange_list(list, (AST_Struct*)type, values, false)) return CONVERSION_NONE;
	for (size_t i = 0; i < values.size(); i++)
		if (values[i] != NULL) check(values[i], type_of_declaration((AST_Declaration*)((AST_Struct*)type)->members->expressions[i]));
	return result;
}

bool TypeResolver::has_defaults(AST_Type* type) {
	if (is_fixed_array(type)) return has_defaults(((AST_Array*)type)->element);
	if (type->kind != AST_TYPE_STRUCT) return false;
	size_of(type); //reports struct in itself
	for (auto it : ((AST_Struct*)type)->members->expressions)
		if (((AST_Declaration*)it)->value != NULL || has_defaults(type_of_declaration((AST_Declaration*)it))) return true;
	return false;
}

// ---------------------------------------------------------------- constants

//Number with all bits which the type has
long long TypeResolver::all_bits(AST_Type* type) {
	return is_signed(type) || size_of(type) == 8 ? -1 : (1ll << size_of(type) * 8) - 1;
}

bool TypeResolver::const_int(AST_Expression* expression, long long* result, int depth) {
	if (depth > 200) interpret->fail(expression->token, "Constant depends on itself");

	switch (expression->type) {
	case AST_STORED:
		if (!((AST_Stored*)expression)->is_known || !is_integer(type_of(expression))) return false;
		*result = ((AST_Stored*)expression)->number;
		return true;
	case AST_LITERAL: {
		auto literal = (AST_Literal*)expression;
		if (literal->value_type != LITERAL_NUMBER && literal->value_type != LITERAL_BOOL && literal->value_type != LITERAL_CHAR) return false;
		*result = literal->integer_value;
		return true;
	}
	case AST_IDENT: {
		auto ident = (AST_Ident*)expression;
		auto declaration = find_declaration(ident->name->value, ident->scope);
		if (declaration == NULL || declaration->value == NULL || !(declaration->flags & AST_DECLARATION_FLAG_CONSTANT)) return false;
		return const_int(declaration->value, result, depth + 1);
	}
	case AST_TYPESIZEOF: {
		if (!(expression->flags & AST_TYPESIZEOF_IS_SIZEOF)) return false;
		auto of = ((AST_TypeSizeOf*)expression)->of;
		AST_Type* type = static_type(of);
		*result = size_of(type != NULL ? type : type_of(of));
		return true;
	}
	case AST_UNARYOP: {
		auto unary = (AST_Unary*)expression;
		if (unary->operation == UNOP_BITWISE_NOT) {
			if (!const_int(unary->left, result, depth + 1)) return false;
			*result = ~*result & all_bits(type_of(expression));
			return true;
		}
		if ((unary->operation != UNOP_MINUS && unary->operation != UNOP_NOT) || !const_int(unary->left, result, depth + 1)) return false;
		*result = unary->operation == UNOP_MINUS ? (long long)(0 - (unsigned long long)*result) : !*result;
		return true;
	}
	case AST_CONDITION: {
		auto condition = (AST_Condition*)expression;
		if (!is_integer(type_of(expression)) || !const_int(condition->condition, result, depth + 1)) return false;
		return const_int(*result != 0 ? condition->body_pass : condition->body_fail, result, depth + 1);
	}
	case AST_BINARY: {
		auto binary = (AST_Binary*)expression;
		if (binary->operation == BINOP_DOT) {
			if (is_known_count(binary, result) || is_type_question(binary, result)) return true;
			auto member = find_enum_member(binary);
			long long letter;
			if (member == NULL && binary->right->type == AST_IDENT && const_int(binary->left, &letter, depth + 1) && is_letter_count(binary)) {
				*result = is_basic(type_of(binary->left), AST_Type_char) ? 1 : (long long)Utils::letter((unsigned int)letter).size();
				return true;
			}
			if (member == NULL || find_variant(binary) != NULL) return false;
			*result = member->enum_value;
			return true;
		}

		if (binary->operation == BINOP_ISEQUAL || binary->operation == BINOP_ISNOTEQUAL) { // T == string
			AST_Type* left_type = static_type(binary->left);
			AST_Type* right_type = left_type != NULL ? static_type(binary->right) : NULL;
			if (right_type != NULL) {
				*result = same_type(left_type, right_type) == (binary->operation == BINOP_ISEQUAL);
				return true;
			}
		}

		long long left, right;
		if (!const_int(binary->left, &left, depth + 1) || !const_int(binary->right, &right, depth + 1)) return false;

		switch (binary->operation) {
		case BINOP_PLUS:			*result = (long long)((unsigned long long)left + (unsigned long long)right); return true;
		case BINOP_MINUS:			*result = (long long)((unsigned long long)left - (unsigned long long)right); return true;
		case BINOP_TIMES:			*result = (long long)((unsigned long long)left * (unsigned long long)right); return true;
		case BINOP_DIV:
		case BINOP_MOD:
			if (right == 0) interpret->fail(binary->token, "Division by zero");
			if (right == -1) *result = binary->operation == BINOP_DIV ? (long long)(0 - (unsigned long long)left) : 0;
			else *result = binary->operation == BINOP_DIV ? left / right : left % right;
			return true;
		case BINOP_ISEQUAL:			*result = left == right; return true;
		case BINOP_ISNOTEQUAL:		*result = left != right; return true;
		case BINOP_GREATER:			*result = left > right; return true;
		case BINOP_GREATEREQUAL:	*result = left >= right; return true;
		case BINOP_LESS:			*result = left < right; return true;
		case BINOP_LESSEQUAL:		*result = left <= right; return true;
		case BINOP_LOGIC_AND:		*result = left && right; return true;
		case BINOP_LOGIC_OR:		*result = left || right; return true;
		case BINOP_BITWISE_AND:		*result = left & right; return true;
		case BINOP_BITWISE_OR:		*result = left | right; return true;
		case BINOP_BITWISE_XOR:		*result = left ^ right; return true;
		case BINOP_SHIFT_LEFT:
		case BINOP_SHIFT_RIGHT:
			if (right < 0 || right > 63) interpret->fail(binary->token, "Shift must be from 0 to 63");
			if (binary->operation == BINOP_SHIFT_LEFT) *result = (long long)((unsigned long long)left << right);
			else *result = is_signed(type_of(binary->left)) ? left >> right : (long long)((unsigned long long)left >> right);
			return true;
		}
	}
	}
	return false;
}

bool TypeResolver::const_text(AST_Expression* expression, string* result, int depth) {
	if (depth > 200) interpret->fail(expression->token, "Constant depends on itself");
	if (expression->type == AST_LITERAL && ((AST_Literal*)expression)->value_type == LITERAL_STRING) {
		*result = ((AST_Literal*)expression)->string_value;
		return true;
	}
	AST_Type* type = static_type(expression);
	if (type != NULL) {
		*result = type_to_string(type);
		return true;
	}
	if (expression->type == AST_STORED) {
		if (!((AST_Stored*)expression)->is_known || !is_basic(type_of(expression), AST_Type_string)) return false;
		*result = ((AST_Stored*)expression)->text;
		return true;
	}
	if (expression->type == AST_IDENT) {
		auto declaration = find_declaration(((AST_Ident*)expression)->name->value, expression->scope);
		return declaration != NULL && declaration->value != NULL && (declaration->flags & AST_DECLARATION_FLAG_CONSTANT) && const_text(declaration->value, result, depth + 1);
	}
	if (expression->type != AST_BINARY) return false;

	auto binary = (AST_Binary*)expression;
	if (binary->operation == BINOP_PLUS) {
		string right;
		if (!const_text(binary->left, result, depth + 1) || !const_text(binary->right, &right, depth + 1)) return false;
		*result += right;
		return true;
	}
	if (binary->operation != BINOP_DOT || binary->right->type != AST_IDENT || ((AST_Ident*)binary->right)->name->value != "name" || find_enum_member(binary) != NULL) return false;
	if (static_type(binary->left) != NULL) return const_text(binary->left, result, depth + 1);	//T.name
	return enum_name(binary->left, result);
}

//Name of constant Color.RED
bool TypeResolver::enum_name(AST_Expression* expression, string* result) {
	AST_Type* type = type_of(expression);
	long long number;
	if (type == NULL || type->kind != AST_TYPE_ENUM || !const_int(expression, &number)) return false;
	size_of(type);	//values must be ready
	for (auto it : ((AST_Enum*)type)->members->expressions) {
		if (((AST_Declaration*)it)->enum_value != number) continue;
		*result = ((AST_Declaration*)it)->ident->name->value;
		return true;
	}
	return false;
}

//Places are the same as in format, but only %s, %d and %v
string TypeResolver::error_text(AST_Stored* error) {
	string text, result;
	if (!const_text(error->value, &text)) interpret->fail(error->value->token, "Text of #%s must be known in compilation", error_name(error));
	if (error->arguments.empty()) return text;

	size_t used = 0;
	for (size_t i = 0; i < text.size(); i++) {
		if (text[i] != '%') { result += text[i]; continue; }
		char letter = ++i < text.size() ? text[i] : 0;
		if (letter == '%') { result += '%'; continue; }
		if (letter != 's' && letter != 'd' && letter != 'v') interpret->fail(error->value->token, "Only %%s, %%d and %%v can be in text of #%s, for %% itself write %%%%", error_name(error));
		if (used == error->arguments.size()) interpret->fail(error->value->token, "Value for '%%%c' is missing", letter);

		AST_Expression* value = error->arguments[used++];
		string part;
		long long number;
		bool is_text = const_text(value, &part);
		if (!is_text && !const_int(value, &number)) interpret->fail(value->token, "Value for #%s must be known in compilation", error_name(error));
		AST_Type* type = is_text ? NULL : type_of(value);
		if (letter == 'd' && (is_text || is_basic(type, AST_Type_bool))) interpret->fail(value->token, "Value for '%%d' has different type");
		if (is_text || (letter != 'd' && enum_name(value, &part))) result += part;
		else if (is_basic(type, AST_Type_bool)) result += number != 0 ? "true" : "false";
		else if (letter != 'd' && is_basic(type, AST_Type_char)) result += (char)number;
		else if (letter != 'd' && is_basic(type, AST_Type_rune)) result += Utils::letter((unsigned int)number);
		else result += is_signed(type) ? to_string(number) : to_string((unsigned long long)number);
	}
	if (used < error->arguments.size()) interpret->fail(error->arguments[used]->token, "There are more values than places with %% in the text");
	return result;
}

//0.1 is float, but as value for f64 it must not lose its precision
bool TypeResolver::const_float(AST_Expression* expression, double* result) {
	AST_Type* type = type_of(expression);
	if (is_integer(type)) {
		long long number;
		if (type->kind == AST_TYPE_ENUM || !const_int(expression, &number)) return false;
		*result = is_signed(type) ? (double)number : (double)(unsigned long long)number;
		return true;
	}
	if (!is_float(type)) return false;

	switch (expression->type) {
	case AST_LITERAL:
		*result = ((AST_Literal*)expression)->float_value;
		return true;
	case AST_IDENT: {
		auto declaration = find_declaration(((AST_Ident*)expression)->name->value, expression->scope);
		if (declaration->value == NULL || !(declaration->flags & AST_DECLARATION_FLAG_CONSTANT) || !const_float(declaration->value, result)) return false;
		if (declaration->assigmet_type != NULL && is_basic(type, AST_Type_float)) *result = (float)*result;
		return true;
	}
	case AST_UNARYOP:
		if (((AST_Unary*)expression)->operation != UNOP_MINUS || !const_float(((AST_Unary*)expression)->left, result)) return false;
		*result = 0 - *result;
		return true;
	case AST_CONDITION: {
		long long pass;
		auto condition = (AST_Condition*)expression;
		return const_int(condition->condition, &pass) && const_float(pass != 0 ? condition->body_pass : condition->body_fail, result);
	}
	case AST_BINARY: {
		auto binary = (AST_Binary*)expression;
		double left, right;
		if (binary->operation == BINOP_DOT || binary->operation == BINOP_ASIGN) return false;
		if (!const_float(binary->left, &left) || !const_float(binary->right, &right)) return false;
		switch (binary->operation) {
		case BINOP_PLUS:	*result = left + right; return true;
		case BINOP_MINUS:	*result = left - right; return true;
		case BINOP_TIMES:	*result = left * right; return true;
		case BINOP_DIV:		*result = left / right; return true;
		}
	}
	}
	return false;
}

bool TypeResolver::is_free_float(AST_Expression* expression, int depth) {
	double number;
	if (depth == 0 && (!is_basic(type_of(expression), AST_Type_f64) || !const_float(expression, &number))) return false;
	if (depth > 200) return false;
	if (is_integer(type_of(expression))) return true;
	switch (expression->type) {
	case AST_LITERAL:	return true;
	case AST_IDENT: {
		auto declaration = find_declaration(((AST_Ident*)expression)->name->value, expression->scope);
		return declaration->assigmet_type == NULL && declaration->value != NULL && is_free_float(declaration->value, depth + 1);
	}
	case AST_UNARYOP:	return is_free_float(((AST_Unary*)expression)->left, depth + 1);
	case AST_CONDITION:	return is_free_float(((AST_Condition*)expression)->body_pass, depth + 1) && is_free_float(((AST_Condition*)expression)->body_fail, depth + 1);
	case AST_BINARY:	return is_free_float(((AST_Binary*)expression)->left, depth + 1) && is_free_float(((AST_Binary*)expression)->right, depth + 1);
	}
	return false;
}

int TypeResolver::when_known(AST_Expression* expression, int depth) {
	if (expression->type == AST_STORED) return 2;
	if (depth > 200 || static_type(expression) != NULL || is_short(expression)) return 1;	//constant which depends on itself is reported by const_int

	auto together = [&](AST_Expression* a, AST_Expression* b) {
		int first = when_known(a, depth + 1), second = when_known(b, depth + 1);
		return first == 0 || second == 0 ? 0 : max(first, second);
	};
	switch (expression->type) {
	case AST_LITERAL:
	case AST_TYPESIZEOF: return 1;
	case AST_IDENT: {
		auto declaration = find_declaration(((AST_Ident*)expression)->name->value, expression->scope);
		return declaration != NULL && declaration->value != NULL && (declaration->flags & AST_DECLARATION_FLAG_CONSTANT) ? when_known(declaration->value, depth + 1) : 0;
	}
	case AST_CAST: return when_known(((AST_Cast*)expression)->cast_expression, depth + 1);
	case AST_UNARYOP: {
		auto unary = (AST_Unary*)expression;
		bool is_value = unary->operation == UNOP_MINUS || unary->operation == UNOP_NOT || unary->operation == UNOP_BITWISE_NOT || unary->operation == UNOP_DEF;
		return is_value ? when_known(unary->left, depth + 1) : 0;
	}
	case AST_CONDITION: {
		auto condition = (AST_Condition*)expression;
		int value = when_known(condition->condition, depth + 1), branches = together(condition->body_pass, condition->body_fail);
		return value == 0 || branches == 0 ? 0 : max(value, branches);
	}
	case AST_TYPE:
		return expression->flags & ARRAY_IDENT ? together(((AST_Array*)expression)->point_to, ((AST_Array*)expression)->size) : 0;
	case AST_RANGE: return together(((AST_Range*)expression)->from, ((AST_Range*)expression)->to);
	case AST_BINARY: {
		auto binary = (AST_Binary*)expression;
		if (binary->operation == BINOP_ASIGN) return 0;
		if (binary->operation != BINOP_DOT) return together(binary->left, binary->right);
		if (when_known(binary->left, depth + 1) == 2) return 2;
		long long number;
		string text;
		return const_int(expression, &number) || const_text(expression, &text) ? 1 : 0;
	}
	}
	return 0;
}

AST_Block* TypeResolver::static_branch(AST_Condition* condition) {
	if ((condition->flags & AST_FLAG_ASSERT) && when_known(condition->condition) == 2) { //it's checked when all #run are done
		auto value = interpret->create<AST_Stored>(condition->token, condition->scope);
		value->value = condition->condition;
		auto check = interpret->create<AST_Stored>(condition->token, condition->scope);
		check->kind = STORED_ASSERT;
		check->value = value;
		check->arguments = ((AST_Block*)condition->body_fail)->expressions;
		auto branch = (AST_Block*)condition->body_pass;
		branch->expressions = { check };
		if (are_modules_resolved) ModuleResolver(interpret, this).resolve_branch(branch);
		return branch;
	}

	type_of(condition->condition); //reports unknown names
	long long value;
	if (!const_int(condition->condition, &value)) interpret->fail(condition->token, "Condition of #%s must be known in compilation", condition->flags & AST_FLAG_ASSERT ? "assert" : "if");
	auto branch = (AST_Block*)(value != 0 ? condition->body_pass : condition->body_fail);
	if (are_modules_resolved) ModuleResolver(interpret, this).resolve_branch(branch);
	return branch;
}

//The other branch disappears, so it can contain things which are wrong for this type
void TypeResolver::expand_conditions(AST_Block* block) {
	auto& list = block->expressions;
	for (size_t i = 0; i < list.size();) {
		if (list[i]->type != AST_CONDITION || !(list[i]->flags & AST_CONDITION_FLAG_STATIC)) {
			i++;
			continue;
		}

		auto condition = (AST_Condition*)list[i];
		list.erase(list.begin() + i);
		block->index.reset();
		try {
			auto branch = static_branch(condition);
			if (branch != NULL) list.insert(list.begin() + i, branch->expressions.begin(), branch->expressions.end());
			block->index.reset();
			operators_modules = 0;	//there can be new ones
		}
		catch (CompileError&) {} //already reported
	}
}

bool TypeResolver::is_constant(AST_Expression* expression) {
	long long number;
	if (expression->type == AST_LITERAL || expression->type == AST_STORED || static_type(expression) != NULL || const_int(expression, &number)) return true;

	switch (expression->type) {
	case AST_IDENT: {
		auto ident = (AST_Ident*)expression;
		auto declaration = find_declaration(ident->name->value, ident->scope);
		return declaration != NULL && (declaration->flags & AST_DECLARATION_FLAG_CONSTANT);
	}
	case AST_CAST: {
		auto inside = ((AST_Cast*)expression)->cast_expression;
		return !is_list(inside) && is_constant(inside) && find_conversion(type_of(inside), type_of(expression), true) == NULL;
	}
	case AST_CONDITION: {
		auto condition = (AST_Condition*)expression;
		return const_int(condition->condition, &number) && is_constant(condition->body_pass) && is_constant(condition->body_fail);
	}
	case AST_UNARYOP: {
		auto unary = (AST_Unary*)expression;
		return (unary->operation == UNOP_MINUS && is_constant(unary->left)) || (unary->operation == UNOP_VARIANT && is_constant(unary->arguments->expressions[0]));
	}
	case AST_BINARY: {
		auto binary = (AST_Binary*)expression;
		if (find_variant(binary) != NULL) return true;
		return binary->operation != BINOP_DOT && binary->operation != BINOP_ASIGN
			&& is_constant(binary->left) && is_constant(binary->right)
			&& find_operator(binary->operation, binary->left, binary->right, binary->token) == NULL;
	}
	}
	return false;
}

// ---------------------------------------------------------------- types of values

AST_Type* TypeResolver::type_of(AST_Expression* expression) {
	if (expression->resolved_type == NULL) expression->resolved_type = resolve_type_of(expression);
	return expression->resolved_type;
}

AST_Type* TypeResolver::resolve_type_of(AST_Expression* expression) {
	switch (expression->type) {
	case AST_LITERAL:
		switch (((AST_Literal*)expression)->value_type) {
		case LITERAL_STRING:	return interpret->type_string;
		case LITERAL_FLOAT:		return interpret->type_f64;
		case LITERAL_BOOL:		return interpret->type_bool;
		case LITERAL_CHAR:		return ((AST_Literal*)expression)->integer_value < 128 ? interpret->type_char : interpret->type_rune;
		}
		return interpret->type_s64;
	case AST_IDENT: {
		auto name = ((AST_Ident*)expression)->name;
		auto declaration = find_declaration(name->value, expression->scope);
		if (declaration == NULL) interpret->fail(name, "Unknown identifier '%s'", name->value.c_str());
		if (static_type(expression) != NULL) return interpret->type_definition;
		if (declaration->value != NULL && declaration->value->type == AST_PROCEDURE && !(declaration->value->flags & AST_PROCEDURE_FLAG_C_CALL)) {
			auto procedure = procedure_value(expression, NULL);
			if (procedure == NULL) interpret->fail(name, "Procedure '%s' can't be used as value, it must be normal procedure with body", name->value.c_str());
			return procedure_type(procedure);
		}
		return type_of_declaration(declaration);
	}
	case AST_TYPE:
		if (expression->flags & ARRAY_IDENT) return resolve_index((AST_Array*)expression);
		resolve_type(expression);
		return interpret->type_definition;
	case AST_TYPESIZEOF:
		if (expression->flags & AST_TYPESIZEOF_IS_MEMBERSOF) { //Color[3] with all values
			bool is_type, is_pointer;
			AST_Type* type = type_in_membersof(expression, &is_type, &is_pointer);
			if (type->kind == AST_TYPE_VARIANT) interpret->fail(expression->token, "'membersof' of enum with values can be used only in 'for' and with '.count'");
			if (type->kind != AST_TYPE_ENUM) return type_of_declaration(find_member(description(), "members"));
			return make_array(type, (long long)((AST_Enum*)type)->members->expressions.size());
		}
		return (expression->flags & AST_TYPESIZEOF_IS_TYPEOF) ? interpret->type_definition : interpret->type_s64;
	case AST_STORED: {
		auto stored = (AST_Stored*)expression;
		if (stored->kind == STORED_TEXT) return interpret->type_string;
		if (stored->kind == STORED_FILE) return make_array(interpret->type_u8, READ_ONLY_VIEW);
		AST_Type* type = stored->list_type != NULL ? stored->list_type : type_of(stored->value);
		if (!can_be_stored(type)) interpret->fail(stored->token, is_stored_list(stored) ? "Value of type '%s' can't be constant" : "Value of type '%s' can't be result of #run", type_to_string(type).c_str());
		return is_view(type) ? make_array(((AST_Array*)type)->element, READ_ONLY_VIEW) : type;
	}
	case AST_CAST: {
		AST_Type* type = resolve_type(((AST_Cast*)expression)->cast_to);
		if (is_typed_list(expression) && !(expression->flags & CAST_LIST) && type->kind != AST_TYPE_STRUCT) interpret->fail(expression->token, "Values in { } behind the name can be used only for struct, not for '%s'", type_to_string(type).c_str());
		return type;
	}
	case AST_BINARY:	return resolve_binary((AST_Binary*)expression);
	case AST_UNARYOP:
		if (static_type(expression) != NULL) return interpret->type_definition;
		return resolve_unary((AST_Unary*)expression);
	case AST_PROCEDURE: {
		if (expression->flags & AST_PROCEDURE_FLAG_C_CALL) return interpret->type_pointer;
		auto procedure = procedure_value(expression, NULL);
		if (procedure == NULL) interpret->fail(expression->token, "This procedure can't be used as value, it must be normal procedure with body");
		return procedure_type(procedure);
	}
	case AST_CONDITION: {
		auto condition = (AST_Condition*)expression;
		if (!(condition->flags & AST_CONDITION_FLAG_VALUE)) break;
		set_list_side(condition->body_pass, condition->body_fail);
		set_short_side(condition->body_pass, condition->body_fail);
		AST_Type* pass = type_of(condition->body_pass);
		if (!is_basic(pass, AST_Type_void) && same_type(pass, type_of(condition->body_fail))) return pass;
		return common_type(condition->body_pass, condition->body_fail, condition->token);
	}
	}
	if (is_list(expression)) interpret->fail(expression->token, "Type of the list of values isn't known here");
	if (expression->type == AST_SHORT) interpret->fail(expression->token, "Enum of '.%s' isn't known here", ((AST_Ident*)((AST_Binary*)expression)->right)->name->value.c_str());
	if (expression->type == AST_DIRECTIVE) interpret->fail(expression->token, "Module can't be used as value");
	interpret->fail(expression->token, "This can't be used as value");
}

AST_Type* TypeResolver::type_of_declaration(AST_Declaration* declaration) {
	if (declaration->inferred_type != NULL) return declaration->inferred_type;
	if (declaration->failed) throw CompileError();
	if (declaration->is_resolving)
		interpret->fail(declaration->token, "Type of '%s' depends on itself", declaration->ident->name->value.c_str());

	declaration->is_resolving = true;
	try {
		declaration->inferred_type = resolve_declaration(declaration);
	}
	catch (CompileError&) {
		declaration->is_resolving = false;
		declaration->failed = true;
		throw;
	}
	declaration->is_resolving = false;
	return declaration->inferred_type;
}

AST_Type* TypeResolver::resolve_declaration(AST_Declaration* declaration) {
	const char* name = declaration->ident->name->value.c_str();

	if (declaration->belongs_to_for != NULL) {
		set_list_in_for(declaration->belongs_to_for);
		auto each = declaration->belongs_to_for->each;
		if (each->type == AST_RANGE) return interpret->type_s64;
		auto ast_enum = enum_in_for(each);
		if (ast_enum != NULL) return declaration->index == 1 ? (AST_Type*)interpret->type_s64 : ast_enum;
		AST_Type* type = type_of(each);
		if (type->kind != AST_TYPE_ARRAY || is_text_part(type)) return own_for_type(declaration->belongs_to_for, type, declaration->index);
		if (declaration->index == 1) return interpret->type_s64;
		AST_Type* element = ((AST_Array*)type)->element;
		return declaration->belongs_to_for->flags & AST_FOR_FLAG_ADDRESS ? make_pointer(element) : element;
	}

	if (declaration->belongs_to != NULL) { // a, b := ...;
		auto parent = declaration->belongs_to;
		if (parent->value == NULL) interpret->fail(parent->token, "Param list declaration must have value");
		size_t wanted = parent->param_list->expressions.size();

		vector<AST_Type*> types;
		bool is_call = false;
		if (parent->value->type == AST_PARAMLIST) {
			for (auto it : ((AST_ParamList*)parent->value)->expressions) types.push_back(type_of(it));
		}
		else if (parent->value->type == AST_UNARYOP && ((AST_Unary*)parent->value)->operation == UNOP_CALL) {
			types = return_types(resolve_call((AST_Unary*)parent->value));
			is_call = true;
		}
		else interpret->fail(parent->token, "Expected %d values", (int)wanted);

		if (types.size() < wanted || (types.size() > wanted && !is_call)) { //the last values of call can be omitted
			for (auto it : parent->param_list->expressions) ((AST_Declaration*)it)->failed = true; //report it only once
			interpret->fail(parent->token, "Expected %d values but got %d", (int)wanted, (int)types.size());
		}
		return types[declaration->index];
	}

	if (declaration->default_value != NULL && declaration->assigmet_type == NULL) { //count := 1 in parameters
		AST_Type* type = type_of(declaration->default_value);
		if (is_basic(type, AST_Type_void)) interpret->fail(declaration->token, "'%s' can't be void", name);
		return type;
	}

	if (declaration->assigmet_type != NULL) {
		if (declaration->flags & TYPE_DEFINITION_GENERIC) interpret->fail(declaration->token, "Generic type can be used only in parameters");

		AST_Type* type = is_type_pattern(declaration->assigmet_type) ? interpret->type_definition : resolve_type(declaration->assigmet_type);
		if (is_basic(type, AST_Type_void)) interpret->fail(declaration->token, "'%s' can't be void", name);

		//size of s64[] is from the list of values
		auto stored = declaration->value != NULL && is_stored_list(declaration->value) ? (AST_Stored*)declaration->value : NULL;
		auto list = stored != NULL ? stored->value : declaration->value;
		if (type->kind == AST_TYPE_ARRAY && ((AST_Array*)type)->count == -1 && list != NULL && is_list(list) && (stored != NULL || !((AST_Block*)list)->expressions.empty())) {
			auto array = interpret->arena.make<AST_Array>();
			array->token = type->token;
			array->element = ((AST_Array*)type)->element;
			array->count = (long long)((AST_Block*)list)->expressions.size();
			type = array;
			if (stored == NULL) return type;
		}
		if (stored != NULL) {
			stored->list_type = type;
			return type;
		}
		auto values_of = declaration->value; //also in constant and #run
		if (values_of != NULL && values_of->type == AST_STORED && ((AST_Stored*)values_of)->kind == STORED_RUN) values_of = ((AST_Stored*)values_of)->value;
		if (type->kind == AST_TYPE_ARRAY && ((AST_Array*)type)->count == -1 && values_of != NULL
			&& values_of->type == AST_TYPESIZEOF && (values_of->flags & AST_TYPESIZEOF_IS_MEMBERSOF)) {
			AST_Type* values = type_of(declaration->value);
			if (same_type(((AST_Array*)values)->element, ((AST_Array*)type)->element)) return values;
		}
		if (declaration->value != NULL) set_short(declaration->value, type);
		if (declaration->default_value != NULL) set_short(declaration->default_value, type);
		return type;
	}

	if (declaration->flags & AST_DECLARATION_FLAG_BLOCK) interpret->fail(declaration->token, "Block '%s' can be only called", name);
	if (declaration->value == NULL) interpret->fail(declaration->token, "'%s' has no type and no value", name);
	if (declaration->value->type == AST_BLOCK) interpret->fail(declaration->token, "Type of '%s' must be specified for list of values", name);
	if (is_stored_list(declaration->value)) return ((AST_Stored*)declaration->value)->list_type = type_of_values(declaration);

	int count = 0;
	if (declaration->value->type == AST_IDENT && !(declaration->flags & AST_DECLARATION_FLAG_CONSTANT)) procedure_value(declaration->value, NULL, &count);
	if (count > 1) interpret->fail(declaration->token, "There are more procedures '%s', so type of '%s' must be specified", ((AST_Ident*)declaration->value)->name->value.c_str(), name);

	AST_Type* type = type_of(declaration->value);
	if (is_basic(type, AST_Type_void)) interpret->fail(declaration->token, "Value for '%s' is void", name);
	if (declaration->ident->name->type == TOKEN_KEYWORD_SWITCH && type->kind == AST_TYPE_VARIANT && is_variable(declaration->value)) { //case .Circle *radius changes the original
		auto address = interpret->create<AST_Unary>(declaration->value->token, declaration->value->scope);
		address->operation = UNOP_REF;
		address->left = declaration->value;
		declaration->value = address;
		return make_pointer(type);
	}
	return type;
}

string TypeResolver::written_type(AST_Type* type) {
	if (type->kind == AST_TYPE_POINTER) return "*" + written_type(pointed_type(type));
	if (type->kind == AST_TYPE_ARRAY) {
		AST_Type* element = type;
		while (element->kind == AST_TYPE_ARRAY) element = pointed_type(element);
		if (is_procedure(element)) return type_to_string(type);
		return written_type(element) + type_to_string(type).substr(type_to_string(element).size());
	}
	bool has_name = type->kind == AST_TYPE_STRUCT || type->kind == AST_TYPE_UNION || type->kind == AST_TYPE_VARIANT || type->kind == AST_TYPE_ENUM;
	return has_name && type->name != NULL ? type->name->name->value : type_to_string(type);
}

//list := Array(s64); is type, so list.add(5) can't be right
void TypeResolver::check_is_value(AST_Expression* expression, Token* name) {
	if (!is_basic(type_of(expression), AST_Type_definition)) return;
	AST_Type* type = static_type(expression);
	if (type != NULL) interpret->fail(name, "'%s' is type and not its value, it has no '%s'", written_type(type).c_str(), name->value.c_str());
	if (expression->type != AST_IDENT) return;
	auto variable = ((AST_Ident*)expression)->name;
	auto declaration = find_declaration(variable->value, expression->scope);
	if (declaration == NULL || declaration->assigmet_type != NULL || declaration->value == NULL) return;
	type = static_type(declaration->value);
	if (type == NULL) return;
	string written = written_type(type);
	interpret->fail(name, "'%s' is type '%s' and not its value, write '%s: %s;'", variable->value.c_str(), written.c_str(), variable->value.c_str(), written.c_str());
}

AST_Type* TypeResolver::resolve_member(AST_Binary* binary) {
	if (binary->flags & BINOP_FLAG_PAYLOAD) return payload_type(binary);
	long long count;
	if (is_known_count(binary, &count)) return interpret->type_s64;
	if (is_type_question(binary, &count)) return interpret->type_bool;
	auto name = ((AST_Ident*)binary->right)->name;
	auto value = find_enum_member(binary);
	if (value != NULL) {
		if (value->assigmet_type != NULL) interpret->fail(name, "'%s' has value, write .%s(value)", name->value.c_str(), name->value.c_str());
		return static_type(binary->left);
	}

	AST_Type* type = type_of(binary->left);
	if (is_enum(type) && name->value == "name") return interpret->type_string;
	if (is_basic(type, AST_Type_definition)) {
		auto member = find_member(description(), name->value);
		if (member != NULL) return type_of_declaration(member);
	}
	if (type->kind == AST_TYPE_POINTER) type = pointed_type(type); //pointer to struct

	if (type->kind == AST_TYPE_STRUCT || type->kind == AST_TYPE_UNION) {
		auto member = find_member(type, name->value);
		if (member == NULL) interpret->fail(name, "'%s' has no member '%s'", type_to_string(type).c_str(), name->value.c_str());
		return type_of_declaration(member);
	}
	if (type->kind == AST_TYPE_VARIANT && find_in_block(name->value, enum_members(type)) != NULL)
		interpret->fail(name, "'%s' can be read only in switch: case .%s value { }", name->value.c_str(), name->value.c_str());
	if (is_basic(type, AST_Type_string)) {
		if (name->value == "data") return make_pointer(interpret->type_char);
		if (name->value == "count" || name->value == "size") return interpret->type_s64;
	}
	if (is_letter_count(binary)) return interpret->type_s64;
	if (type->kind == AST_TYPE_ARRAY) {
		if (name->value == "data" && (is_read_only_view(type) || (type == type_of(binary->left) && is_read_only(binary->left))))
			interpret->fail(name, "This array is only for reading, its address can be only from cast");
		if (name->value == "data") return make_pointer(pointed_type(type));
		if (name->value == "count") return interpret->type_s64;
	}
	check_is_value(binary->left, name);
	interpret->fail(name, "Type '%s' has no member '%s'", type_to_string(type).c_str(), name->value.c_str());
}

AST_Type* TypeResolver::resolve_index(AST_Array* index) {
	AST_Type* type = type_of(index->point_to);
	if (index->size->type == AST_RANGE) { //part is char[..] for string and s64[] for the others
		if (is_basic(type, AST_Type_string)) return make_array(interpret->type_char, READ_ONLY_VIEW);
		AST_Type* element = pointed_type(type);
		if (element == NULL || is_basic(element, AST_Type_void)) interpret->fail(index->token, "Type '%s' can't be divided to parts", type_to_string(type).c_str());
		if (type->kind == AST_TYPE_POINTER && ((AST_Range*)index->size)->to == NULL) interpret->fail(index->size->token, "Pointer doesn't know its end, it must be behind '..'");
		return make_array(element, is_read_only_view(type) || (is_fixed_array(type) && is_read_only(index->point_to)) ? READ_ONLY_VIEW : -1);
	}
	if (is_basic(type, AST_Type_string)) return interpret->type_char;

	AST_Type* element = pointed_type(type);
	if (element != NULL) {
		if (is_basic(element, AST_Type_void)) interpret->fail(index->token, "Can't index pointer to void");
		return element;
	}

	auto op = find_operator(TOKEN_EMPTY_INDEX, index->point_to, index->size, index->token);
	if (op != NULL) return return_types(op->procedure).front();

	interpret->fail(index->token, "Type '%s' can't be indexed", type_to_string(type).c_str());
}

AST_Type* TypeResolver::resolve_binary(AST_Binary* binary) {
	switch (binary->operation) {
	case BINOP_DOT:
		return resolve_member(binary);
	case BINOP_ASIGN:
		if (binary->left->type == AST_PARAMLIST || find_setter(binary->left) != NULL) return interpret->type_void;
		return type_of(binary->left);
	case BINOP_LOGIC_AND:
	case BINOP_LOGIC_OR:
		return interpret->type_bool;
	}
	set_list_side(binary->left, binary->right);
	if (assigned_operation(binary->operation) != 0) return find_setter(binary->left) != NULL ? interpret->type_void : type_of(binary->left);

	set_short_side(binary->left, binary->right);
	if (tested_variant(binary) != NULL) return interpret->type_bool;
	auto op = find_operator(binary->operation, binary->left, binary->right, binary->token);
	if (op != NULL) return return_types(op->procedure).front();

	if (binary->operation == BINOP_SHIFT_LEFT || binary->operation == BINOP_SHIFT_RIGHT) {
		AST_Type* left = type_of(binary->left);
		if (!is_integer(left) || !is_integer(type_of(binary->right)))
			interpret->fail(binary->token, "This operator can't be used with '%s' and '%s'",
				type_to_string(left).c_str(), type_to_string(type_of(binary->right)).c_str());
		return is_basic(left, AST_Type_bool) ? interpret->type_s64 : base_type(left);
	}

	if (is_compared_struct(binary)) {
		check_comparable((AST_Struct*)type_of(binary->left), binary->token);
		return interpret->type_bool;
	}
	if ((binary->operation == BINOP_ISEQUAL || binary->operation == BINOP_ISNOTEQUAL) && type_of(binary->left)->kind == AST_TYPE_VARIANT)
		interpret->fail(binary->token, "Values of '%s' can't be compared, only the name: value == .Name, or it needs own operator ==", type_to_string(type_of(binary->left)).c_str());
	AST_Type* common = common_type(binary->left, binary->right, binary->token);

	switch (binary->operation) {
	case BINOP_ISEQUAL:
	case BINOP_ISNOTEQUAL:
		check_enum_number(binary->left, binary->right);
		check_enum_number(binary->right, binary->left);
		return interpret->type_bool;
	case BINOP_GREATER:
	case BINOP_GREATEREQUAL:
	case BINOP_LESS:
	case BINOP_LESSEQUAL:
		if (is_text(common) || is_basic(common, AST_Type_definition) || is_procedure(common)) break;
		return interpret->type_bool;
	case BINOP_PLUS:
	case BINOP_MINUS: {
		AST_Type* left = type_of(binary->left);
		AST_Type* right = type_of(binary->right);
		if (is_pointer(left) || is_pointer(right)) {
			if (binary->operation == BINOP_PLUS && is_integer(left)) return right;
			if (is_integer(right)) return left;
			break;
		}
	} //fall through
	case BINOP_TIMES:
	case BINOP_DIV:
	case BINOP_MOD:
	case BINOP_BITWISE_AND:
	case BINOP_BITWISE_OR:
	case BINOP_BITWISE_XOR: {
		bool is_bitwise = binary->operation == BINOP_BITWISE_AND || binary->operation == BINOP_BITWISE_OR || binary->operation == BINOP_BITWISE_XOR;
		if (is_float(common) && !is_bitwise && binary->operation != BINOP_MOD) return common;
		if (!is_integer(common)) break;
		if (is_basic(common, AST_Type_bool) && !is_bitwise) return interpret->type_s64;
		if (binary->operation == BINOP_MINUS && is_letter(type_of(binary->left)) && is_letter(type_of(binary->right))) return interpret->type_s64; //'9' - '0' is number
		return common;
	}
	}

	interpret->fail(binary->token, "This operator can't be used with '%s' and '%s'",
		type_to_string(type_of(binary->left)).c_str(), type_to_string(type_of(binary->right)).c_str());
}

//Type in which are both sides compared or counted
//Two values of the same struct without own operator
bool TypeResolver::is_compared_struct(AST_Binary* binary) {
	if (binary->operation != BINOP_ISEQUAL && binary->operation != BINOP_ISNOTEQUAL) return false;
	AST_Type* type = type_of(binary->left);
	return type->kind == AST_TYPE_STRUCT && same_type(type, type_of(binary->right));
}

AST_Procedure* TypeResolver::find_own_compare(AST_Type* type) {
	for (auto module : modules) {
		for (auto it : module->expressions) {
			if (it->type != AST_OPERATOR || ((AST_Operator*)it)->operation != BINOP_ISEQUAL) continue;
			auto op = operator_for((AST_Operator*)it, type, type);
			if (op == NULL) continue;
			auto procedure = op->procedure;
			auto params = parameters(procedure);
			if (same_type(type_of_declaration(params[0]), type) && same_type(type_of_declaration(params[1]), type)
				&& is_basic(return_types(procedure).front(), AST_Type_bool)) return procedure;
		}
	}
	return NULL;
}

void TypeResolver::check_comparable(AST_Struct* type, Token* token) {
	string name = type_to_string(type);
	if (!(type->flags & AST_STRUCT_FLAG_COMPARE)) interpret->fail(token, "Values of '%s' can't be compared, it needs 'struct #compare' or own operator ==", name.c_str());
	size_of(type);
	for (auto it : type->members->expressions) {
		AST_Type* member = type_of_declaration((AST_Declaration*)it);
		while (is_fixed_array(member)) member = ((AST_Array*)member)->element;
		if (!is_aggregate(member) || is_text_part(member) || find_own_compare(member) != NULL) continue;
		if (member->kind == AST_TYPE_STRUCT) check_comparable((AST_Struct*)member, it->token);
		else interpret->fail(it->token, "Member of type '%s' can't be compared, so '%s' can't be #compare", type_to_string(member).c_str(), name.c_str());
	}
}

static bool is_choice(AST_Expression* value) { return value->type == AST_CONDITION && (value->flags & AST_CONDITION_FLAG_VALUE); }

//Also if a then 1 else 2
bool TypeResolver::is_constant_number(AST_Expression* value) {
	long long number;
	if (const_int(value, &number)) return true;
	if (!is_choice(value)) return false;
	return is_constant_number(((AST_Condition*)value)->body_pass) && is_constant_number(((AST_Condition*)value)->body_fail);
}

AST_Type* TypeResolver::common_type(AST_Expression* left_value, AST_Expression* right_value, Token* token) {
	AST_Type* left = type_of(left_value);
	AST_Type* right = type_of(right_value);
	if (!is_aggregate(left) && !is_basic(left, AST_Type_void) && same_type(left, right)) return left;

	if (is_text(left) && is_text(right)) return is_text_part(left) ? left : right;

	bool left_const = is_constant_number(left_value);
	bool right_const = is_constant_number(right_value);

	if (is_procedure(left) && can_convert_alone(right, left, right_value) != CONVERSION_NONE) return left;
	if (is_procedure(right) && can_convert_alone(left, right, left_value) != CONVERSION_NONE) return right;
	if (is_pointer(left) && (is_pointer(right) || is_integer(right))) return left;
	if (is_pointer(right) && is_integer(left)) return right;

	bool left_float = is_float(left);
	bool right_float = is_float(right);
	//0.5 takes type from the other side
	if (is_basic(left, AST_Type_float) && right_float && can_convert_alone(right, left, right_value) != CONVERSION_NONE) return left;
	if (is_basic(right, AST_Type_float) && left_float && can_convert_alone(left, right, left_value) != CONVERSION_NONE) return right;
	if ((left_float && (right_float || is_integer(right))) || (right_float && is_integer(left)))
		return is_basic(left, AST_Type_f64) || is_basic(right, AST_Type_f64) ? interpret->type_f64 : interpret->type_float;

	if (is_integer(left) && is_integer(right)) {
		//number literal takes type from the other side when it fits there
		if (right_const && !left_const && can_convert(right, base_type(left), right_value) != CONVERSION_NONE) return left;
		if (left_const && !right_const && can_convert(left, base_type(right), left_value) != CONVERSION_NONE) return right;
		left = base_type(left);
		right = base_type(right);
		if (is_basic(left, AST_Type_bool)) return right;
		if (is_basic(right, AST_Type_bool)) return left;
		if (size_of(left) != size_of(right)) return size_of(left) > size_of(right) ? left : right;
		return is_signed(left) ? right : left;
	}

	interpret->fail(token, "Types '%s' and '%s' can't be used together", type_to_string(left).c_str(), type_to_string(right).c_str());
}

AST_Type* TypeResolver::resolve_unary(AST_Unary* unary) {
	if (unary->operation == UNOP_VARIANT) return static_type(((AST_Binary*)unary->left)->left);
	if (unary->operation == UNOP_CALL) {
		if (is_short_call(unary)) interpret->fail(unary->left->token, "Enum of '.%s' isn't known here", ((AST_Ident*)((AST_Binary*)unary->left)->right)->name->value.c_str());
		AST_Type* variant = resolve_variant(unary);
		if (variant != NULL) return variant;
		auto types = return_types(resolve_call(unary));
		return types.empty() ? interpret->type_void : types.front();
	}

	if (unary->operation == UNOP_MANY) interpret->fail(unary->token, "Only parameter with '...' can be given this way");
	if ((unary->operation == UNOP_INCREMENT || unary->operation == UNOP_DECREMENT) && find_setter(unary->left) != NULL) return interpret->type_void;
	AST_Type* type = type_of(unary->left);
	switch (unary->operation) {
	case UNOP_REF:	return make_pointer(type);
	case UNOP_NOT:	return interpret->type_bool;
	case UNOP_DEF: {
		AST_Type* pointed = is_pointer(type) ? pointed_type(type) : NULL;
		if (pointed == NULL || is_basic(pointed, AST_Type_void))
			interpret->fail(unary->token, "Type '%s' can't be dereferenced", type_to_string(type).c_str());
		return pointed;
	}
	}

	if (type->kind == AST_TYPE_ENUM || is_basic(type, AST_Type_bool) || (!is_integer(type) && (!is_float(type) || unary->operation == UNOP_BITWISE_NOT)))
		interpret->fail(unary->token, "This operator can't be used with '%s'", type_to_string(type).c_str());
	return type;
}

// ---------------------------------------------------------------- conversions

static bool fits_in(long long number, int size, bool is_signed) {
	if (size == 8) return true;
	long long limit = 1ll << (size * 8 - (is_signed ? 1 : 0));
	return number < limit && number >= (is_signed ? -limit : 0);
}

Conversion TypeResolver::can_convert(AST_Type* from, AST_Type* to, AST_Expression* value, bool is_foreign) {
	Conversion conversion = can_convert_alone(from, to, value, is_foreign);
	if (conversion == CONVERSION_NONE && find_conversion(from, to, false) != NULL) return CONVERSION_USER;
	return conversion;
}

//The same what does BytecodeBuilder::convert for cast
bool TypeResolver::can_cast_alone(AST_Type* from, AST_Type* to) {
	if (same_type(from, to)) return true;
	if (is_text_part(to) && is_basic(from, AST_Type_string)) return true;
	if (is_view(to)) return (is_fixed_array(from) || (is_view(from) && is_read_only_view(to))) && same_type(pointed_type(from), pointed_type(to));
	if (is_procedure(from)) return is_pointer(to);
	if (is_procedure(to)) return is_pointer(from) || is_integer(from);
	if (is_pointer(from)) return is_pointer(to) || is_integer(to) || is_basic(to, AST_Type_string);
	if (is_pointer(to)) return is_integer(from) || is_basic(from, AST_Type_string) || from->kind == AST_TYPE_ARRAY;
	return (is_integer(from) || is_float(from)) && (is_integer(to) || is_float(to));
}

//Only one operator is used, they are never chained. Smaller number can be given to bigger parameter (s32 to s64),
//but not bool, char and enum, for them it would be only surprise
//Operators from all modules in the same order, there is only a few of them
const vector<AST_Operator*>& TypeResolver::all_operators() {
	if (operators_modules == modules.size()) return operators;
	operators.clear();
	has_owners = false;
	for (auto module : modules)
		for (auto it : module->expressions) if (it->type == AST_OPERATOR) operators.push_back((AST_Operator*)it);
	for (auto it : operators) if (it->operation >= OPERATOR_FREE && it->operation <= OPERATOR_COPY) has_owners = true;
	operators_modules = modules.size();
	return operators;
}

AST_Operator* TypeResolver::find_conversion(AST_Type* from, AST_Type* to, bool is_cast) {
	auto is_number = [&](AST_Type* type) {
		return is_float(type) || (is_integer(type) && type->kind != AST_TYPE_ENUM && !is_basic(type, AST_Type_bool) && !is_letter(type));
	};
	if (can_cast_alone(from, to)) return NULL;

	AST_Operator* best = NULL;
	int best_score = 0;
	for (auto it : all_operators()) {
		if (it->operation != TOKEN_KEYWORD_CAST) continue;
		if (!is_cast && !(it->procedure->flags & AST_PROCEDURE_FLAG_IMPLICIT)) continue;
		it = operator_for(it, from, NULL);
		if (it == NULL) continue;
		auto procedure = it->procedure;
		if (!same_type(resolve_type(procedure->returnType), to)) continue;

		AST_Type* need = type_of_declaration(parameters(procedure).front());
		int score = 0;
		if (same_type(from, need)) score = 100;
		else if (is_number(from) && is_number(need) && is_float(from) == is_float(need) && can_convert_alone(from, need, NULL) != CONVERSION_NONE)
			score = 50 - size_of(need) * 2 + (is_signed(from) == is_signed(need) ? 1 : 0); //the nearest one
		if (score > best_score) {
			best = it;
			best_score = score;
		}
	}
	//s64[] from the operator is also good for s64[..]
	if (best == NULL && is_read_only_view(to)) return find_conversion(from, make_array(((AST_Array*)to)->element, -1), is_cast);
	return best;
}

void TypeResolver::check_conversion(AST_Block* module, AST_Operator* conversion) {
	if (conversion->procedure->flags & AST_PROCEDURE_FLAG_GENERIC) return;
	AST_Type* from = type_of_declaration(parameters(conversion->procedure).front());
	auto returned = return_types(conversion->procedure);
	if (returned.empty()) interpret->fail(conversion->token, "Operator cast must return value");
	if (can_cast_alone(from, returned.front()))
		interpret->fail(conversion->token, "Cast from '%s' to '%s' already exists and can't be changed", type_to_string(from).c_str(), type_to_string(returned.front()).c_str());

	for (auto it : module->expressions) {
		if (it == conversion) return;
		if (it->type != AST_OPERATOR || ((AST_Operator*)it)->operation != TOKEN_KEYWORD_CAST) continue;
		auto other = ((AST_Operator*)it)->procedure;
		if (other->flags & AST_PROCEDURE_FLAG_GENERIC) continue;
		auto other_returned = return_types(other);
		if (!other_returned.empty() && same_type(other_returned.front(), returned.front()) && same_type(type_of_declaration(parameters(other).front()), from))
			interpret->fail(conversion->token, "Cast from '%s' to '%s' is already defined", type_to_string(from).c_str(), type_to_string(returned.front()).c_str());
	}
}

Conversion TypeResolver::can_convert_alone(AST_Type* from, AST_Type* to, AST_Expression* value, bool is_foreign) {
	if (is_procedure(to) && value != NULL && procedure_value(value, to) != NULL) return CONVERSION_EXACT;
	if (same_type(from, to)) return CONVERSION_EXACT;
	if (is_text_part(to) && is_basic(from, AST_Type_string)) return CONVERSION_READ_ONLY;
	if (is_view(to)) {
		if (from->kind != AST_TYPE_ARRAY || !same_type(pointed_type(from), pointed_type(to))) return CONVERSION_NONE;
		if (is_read_only_view(to)) return CONVERSION_READ_ONLY;
		return is_fixed_array(from) && (value == NULL || !is_read_only(value)) ? CONVERSION_VIEW : CONVERSION_NONE;
	}

	long long number = 0;
	bool is_const = value != NULL && is_integer(from) && const_int(value, &number);
	if (!is_const && value != NULL && (is_integer(from) || is_float(from)) && is_choice(value)) { //numbers in both branches must fit
		auto pass = ((AST_Condition*)value)->body_pass, fail = ((AST_Condition*)value)->body_fail;
		return min(can_convert_alone(type_of(pass), to, pass, is_foreign), can_convert_alone(type_of(fail), to, fail, is_foreign));
	}

	if (is_basic(from, AST_Type_float) && is_basic(to, AST_Type_f64)) return CONVERSION_IMPLICIT;
	if (is_basic(from, AST_Type_f64) && is_basic(to, AST_Type_float)) {
		double real;
		if (value == NULL || !is_free_float(value) || !const_float(value, &real)) return CONVERSION_NONE;
		return real <= FLT_MAX && real >= -FLT_MAX ? CONVERSION_IMPLICIT : CONVERSION_NONE;
	}
	if (is_integer(from)) {
		if (is_float(to)) return CONVERSION_IMPLICIT;
		if (is_pointer(to) || is_procedure(to)) return is_const && number == 0 ? CONVERSION_IMPLICIT : CONVERSION_NONE;
		if (is_basic(to, AST_Type_bool)) return is_const && (number == 0 || number == 1) ? CONVERSION_IMPLICIT : CONVERSION_NONE;
		if (to->kind == AST_TYPE_ENUM || !is_integer(to)) return CONVERSION_NONE;
		if (is_const) return fits_in(number, size_of(to), is_signed(to)) ? CONVERSION_IMPLICIT : CONVERSION_NONE;

		int from_size = size_of(from);
		int to_size = size_of(to);
		if (is_basic(to, AST_Type_rune) && !is_letter(from) && !is_basic(from, AST_Type_u8)) return CONVERSION_NONE; //only byte can be letter alone
		bool fits = is_signed(from) == is_signed(to) ? from_size <= to_size : (!is_signed(from) && from_size < to_size);
		return fits ? CONVERSION_IMPLICIT : CONVERSION_NONE;
	}

	if (is_pointer(to)) {
		if (is_pointer(from)) {
			if (is_basic(from, AST_Type_pointer) || is_basic(to, AST_Type_pointer)) return CONVERSION_IMPLICIT;
			if (is_basic(pointed_type(from), AST_Type_void) || is_basic(pointed_type(to), AST_Type_void)) return CONVERSION_IMPLICIT;
			return same_type(pointed_type(from), pointed_type(to)) ? CONVERSION_IMPLICIT : CONVERSION_NONE;
		}
		//only system can get address of memory which is only for reading, the same as with string
		if (!is_foreign && (is_read_only_view(from) || (is_fixed_array(from) && value != NULL && is_read_only(value)))) return CONVERSION_NONE;
		if (from->kind == AST_TYPE_ARRAY) //array is address of the first element
			return is_basic(to, AST_Type_pointer) || same_type(pointed_type(from), pointed_type(to)) ? CONVERSION_IMPLICIT : CONVERSION_NONE;
		if (is_foreign && is_basic(from, AST_Type_string)) return CONVERSION_IMPLICIT;
	}

	//Procedures from system libraries take structs by address
	if (is_foreign && to->kind == AST_TYPE_STRUCT && from->kind == AST_TYPE_POINTER && same_type(pointed_type(from), to)) return CONVERSION_IMPLICIT;

	return CONVERSION_NONE;
}

// ---------------------------------------------------------------- procedures

vector<AST_Declaration*> TypeResolver::parameters(AST_Procedure* procedure) {
	vector<AST_Declaration*> found;
	for (auto it : procedure->header->expressions)
		if (!(it->flags & (DECLARATION_IS_GENERIC_TYPE_DEFINTION | AST_DECLARATION_FLAG_BLOCK))) found.push_back((AST_Declaration*)it);
	return found;
}

vector<AST_Type*> TypeResolver::return_types(AST_Procedure* procedure) {
	vector<AST_Type*> types;
	if (procedure->returnType != NULL && procedure->returnType->type == AST_PARAMLIST) {
		for (auto it : ((AST_ParamList*)procedure->returnType)->expressions) types.push_back(resolve_type(it));
	}
	else if (procedure->returnType != NULL) {
		AST_Type* type = resolve_type(procedure->returnType);
		if (!is_basic(type, AST_Type_void)) types.push_back(type);
	}
	return types;
}

//Follows aliases: test :: other_procedure;
void TypeResolver::collect_procedures(const string& name, AST_Block* scope, vector<Candidate>& found, AST_Block* level, int depth) {
	if (depth > 100) return; // a :: b; b :: a;
	for (auto it : find_declarations(name, scope)) {
		if (it->value == NULL) continue;
		if (it->value->type == AST_PROCEDURE) {
			auto procedure = (AST_Procedure*)it->value;
			auto same = [&](const Candidate& other) { return other.procedure == procedure; };
			if (find_if(found.begin(), found.end(), same) == found.end()) found.push_back({ procedure, level != NULL ? level : it->scope });
		}
		else if (it->value->type == AST_IDENT && (it->flags & AST_DECLARATION_FLAG_CONSTANT))
			collect_procedures(((AST_Ident*)it->value)->name->value, it->value->scope, found, level != NULL ? level : it->scope, depth + 1);
	}
}

//Types behind -> as they are written, void is nothing
static vector<AST_Expression*> return_patterns(AST_Procedure* shape) {
	if (shape->returnType == NULL) return {};
	if (shape->returnType->type == AST_PARAMLIST) return ((AST_ParamList*)shape->returnType)->expressions;
	if (shape->returnType->type == AST_TYPE && TypeResolver::is_basic((AST_Type*)shape->returnType, AST_Type_void)) return {};
	return { shape->returnType };
}

static AST_Procedure* pattern_shape(AST_Expression* pattern) {
	bool is_type = pattern->type == AST_TYPE && ((AST_Type*)pattern)->kind == AST_TYPE_PROCEDURE;
	return is_type ? ((AST_ProcedureType*)pattern)->shape : NULL;
}

bool TypeResolver::infer_generic(AST_Expression* pattern, AST_Type* type, vector<Binding>& bindings) {
	if (pattern->type == AST_IDENT) {
		if (!(pattern->flags & AST_IDENT_FLAG_GENERIC)) return true;
		if (is_basic(type, AST_Type_void)) return false;
		auto& name = ((AST_Ident*)pattern)->name->value;
		for (auto& it : bindings) if (it.name == name) return true;
		bindings.push_back({ name, type });
		return true;
	}
	if (is_struct_pattern(pattern)) { //Pair($A, $B)
		auto call = (AST_Unary*)pattern;
		auto generic = generic_struct(call->left);
		if (generic == NULL || (type->kind != AST_TYPE_STRUCT && type->kind != AST_TYPE_UNION && type->kind != AST_TYPE_VARIANT) || ((AST_Struct*)type)->generic != generic) return false;
		auto& types = ((AST_Struct*)type)->types;
		if (call->arguments->expressions.size() != types.size()) return false;
		for (size_t i = 0; i < types.size(); i++) if (!infer_generic(call->arguments->expressions[i], types[i], bindings)) return false;
		return true;
	}
	if (pattern->type != AST_TYPE) return true;

	auto shape = pattern_shape(pattern);
	if (shape != NULL) {
		if (!is_procedure(type)) return false;
		auto other = ((AST_ProcedureType*)type)->shape;
		auto params = parameters(shape), other_params = parameters(other);
		auto patterns = return_patterns(shape);
		auto returned = return_types(other);
		if (params.size() != other_params.size() || patterns.size() != returned.size()) return false;
		for (size_t i = 0; i < params.size(); i++) if (!infer_generic(params[i]->assigmet_type, type_of_declaration(other_params[i]), bindings)) return false;
		for (size_t i = 0; i < patterns.size(); i++) if (!infer_generic(patterns[i], returned[i], bindings)) return false;
		return true;
	}

	//array is also address of its first element
	auto kind = ((AST_Type*)pattern)->kind;
	if (kind != AST_TYPE_POINTER && kind != AST_TYPE_ARRAY) return true;
	AST_Type* element = pointed_type(type);
	if (element == NULL) return false;
	return infer_generic(kind == AST_TYPE_POINTER ? ((AST_Pointer*)pattern)->point_to : ((AST_Array*)pattern)->point_to, element, bindings);
}

AST_Type* TypeResolver::bound_type(AST_Expression* pattern, const vector<Binding>& bindings) {
	if (is_struct_pattern(pattern)) {
		auto call = (AST_Unary*)pattern;
		auto generic = generic_struct(call->left);
		if (generic == NULL) return resolve_type(pattern);
		vector<AST_Type*> types;
		for (auto it : call->arguments->expressions) types.push_back(bound_type(it, bindings));
		return struct_with_types(generic, types, pattern->token);
	}
	if (pattern->type == AST_IDENT)
		for (auto& it : bindings) if (it.name == ((AST_Ident*)pattern)->name->value) return it.type;
	if (pattern->type == AST_TYPE && ((AST_Type*)pattern)->kind == AST_TYPE_POINTER)
		return make_pointer(bound_type(((AST_Pointer*)pattern)->point_to, bindings));
	if (pattern->type == AST_TYPE && ((AST_Type*)pattern)->kind == AST_TYPE_ARRAY) {
		auto old = (AST_Array*)pattern;
		auto array = interpret->arena.make<AST_Array>();
		array->token = old->token;
		array->element = bound_type(old->point_to, bindings);
		array->count = old->count;
		if (old->size != NULL && (!const_int(old->size, &array->count) || array->count < 1))
			interpret->fail(old->token, "Size of array must be constant and more than 0");
		return array;
	}
	auto shape = pattern_shape(pattern);
	if (shape != NULL) {
		auto type = interpret->arena.make<AST_ProcedureType>();
		type->token = pattern->token;
		type->shape = interpret->create<AST_Procedure>(pattern->token, pattern->scope);
		type->shape->header = interpret->create<AST_Block>(pattern->token, pattern->scope);
		for (auto it : parameters(shape)) {
			auto parameter = interpret->create<AST_Declaration>(it->token, type->shape->header);
			parameter->ident = it->ident;
			parameter->assigmet_type = bound_type(it->assigmet_type, bindings);
			type->shape->header->expressions.push_back(parameter);
		}
		auto list = interpret->create<AST_ParamList>(pattern->token, pattern->scope);
		for (auto it : return_patterns(shape)) list->expressions.push_back(bound_type(it, bindings));
		type->shape->returnType = list;
		return type;
	}
	return resolve_type(pattern);
}

//*$T is better than $T and Pair(s64, $T) is better than Pair($A, $B)
static bool has_generic(AST_Expression* pattern);
static int generic_depth(AST_Expression* pattern) {
	if (TypeResolver::is_type_pattern(pattern)) return 1 + generic_depth(((AST_TypeSizeOf*)pattern)->of);
	if (pattern != NULL && is_struct_pattern(pattern)) {
		int depth = 0;
		for (auto it : ((AST_Unary*)pattern)->arguments->expressions) depth += has_generic(it) ? generic_depth(it) : 1;
		return 1 + depth;
	}
	if (pattern == NULL || pattern->type != AST_TYPE) return 0;
	if (((AST_Type*)pattern)->kind == AST_TYPE_POINTER) return 1 + generic_depth(((AST_Pointer*)pattern)->point_to);
	if (((AST_Type*)pattern)->kind == AST_TYPE_ARRAY) return 1 + generic_depth(((AST_Array*)pattern)->point_to);
	if (((AST_Type*)pattern)->kind == AST_TYPE_PROCEDURE) return 1;
	return 0;
}

static bool has_generic(AST_Expression* pattern) {
	if (TypeResolver::is_type_pattern(pattern)) return has_generic(((AST_TypeSizeOf*)pattern)->of);
	if (is_struct_pattern(pattern)) for (auto it : ((AST_Unary*)pattern)->arguments->expressions) if (has_generic(it)) return true;
	auto shape = pattern_shape(pattern);
	if (shape != NULL) {
		for (auto it : shape->header->expressions) if (has_generic(((AST_Declaration*)it)->assigmet_type)) return true;
		for (auto it : return_patterns(shape)) if (has_generic(it)) return true;
	}
	if (pattern->type == AST_TYPE && ((AST_Type*)pattern)->kind == AST_TYPE_POINTER) return has_generic(((AST_Pointer*)pattern)->point_to);
	if (pattern->type == AST_TYPE && ((AST_Type*)pattern)->kind == AST_TYPE_ARRAY && ((AST_Array*)pattern)->point_to != NULL) return has_generic(((AST_Array*)pattern)->point_to);
	return pattern->type == AST_IDENT && (pattern->flags & AST_IDENT_FLAG_GENERIC);
}

//Limit is count of parameters which can be without name
bool TypeResolver::arrange_arguments(AST_Procedure* procedure, AST_Unary* call, size_t limit, vector<AST_Expression*>& values, bool& has_default) {
	auto params = parameters(procedure);
	auto& arguments = call->arguments->expressions;
	size_t count = arguments.size() - call->names.size();
	if (count > limit) return false;

	values.assign(params.size(), NULL);
	for (size_t i = 0; i < count; i++) values[i] = arguments[i];
	for (size_t i = 0; i < call->names.size(); i++) {
		size_t index = 0;
		while (index < params.size() && params[index]->ident->name->value != call->names[i]->value) index++;
		if (index == params.size() || values[index] != NULL) return false;
		values[index] = arguments[count + i];
	}
	for (size_t i = 0; i < params.size(); i++) {
		if (values[i] != NULL) continue;
		if (params[i]->default_value == NULL) return false;
		values[i] = params[i]->default_value;
		has_default = true;
	}
	return true;
}

int TypeResolver::match_arguments(AST_Procedure* procedure, const vector<AST_Expression*>& arguments, vector<Binding>& bindings) {
	auto params = parameters(procedure);

	int result = CONVERSION_EXACT;
	for (size_t i = 0; i < params.size(); i++) {
		auto argument = arguments[i];
		if (is_list(argument) || is_short(argument)) { //f({ 1, 2 }) and f(.Pear)
			auto pattern = params[i]->assigmet_type;
			if (pattern != NULL && has_generic(pattern)) return CONVERSION_NONE;
			AST_Type* type = pattern != NULL && (procedure->flags & AST_PROCEDURE_FLAG_GENERIC) ? bound_type(pattern, bindings) : type_of_declaration(params[i]);
			int match = is_list(argument) ? list_matches((AST_Block*)argument, type) : short_matches(argument, type) ? CONVERSION_IMPLICIT : CONVERSION_NONE;
			if (match == CONVERSION_NONE && argument == params[i]->default_value && is_list(argument)) interpret->fail(argument->token, "List of values can't be used for '%s'", type_to_string(type).c_str());
			result = min(result, match);
			continue;
		}
		if (is_type_pattern(params[i]->assigmet_type)) { //type: typeof($T) needs type
			auto pattern = ((AST_TypeSizeOf*)params[i]->assigmet_type)->of;
			AST_Type* given = static_type(argument);
			if (given == NULL || !infer_generic(pattern, given, bindings) || !same_type(bound_type(pattern, bindings), given)) return CONVERSION_NONE;
			continue;
		}
		AST_Type* have = type_of(argument);
		AST_Type* need = NULL;

		if ((procedure->flags & AST_PROCEDURE_FLAG_GENERIC) && params[i]->assigmet_type != NULL) {
			if (!infer_generic(params[i]->assigmet_type, have, bindings)) return CONVERSION_NONE;
			need = bound_type(params[i]->assigmet_type, bindings);
		}
		else need = type_of_declaration(params[i]);

		int match = can_convert(have, need, argument, procedure->flags & AST_PROCEDURE_FLAG_FOREIGN);
		if (match == CONVERSION_NONE && argument == params[i]->default_value && !(procedure->flags & AST_PROCEDURE_FLAG_GENERIC))
			interpret->fail(argument->token, "Default value of '%s' is '%s' but the parameter is '%s'", params[i]->ident->name->value.c_str(), type_to_string(have).c_str(), type_to_string(need).c_str());
		result = min(result, match);
	}
	return result;
}

string TypeResolver::pattern_to_string(AST_Expression* pattern) {
	if (is_type_pattern(pattern)) return "typeof(" + pattern_to_string(((AST_TypeSizeOf*)pattern)->of) + ")";
	if (pattern->type == AST_IDENT) return (pattern->flags & AST_IDENT_FLAG_GENERIC ? "$" : "") + ((AST_Ident*)pattern)->name->value;
	if (pattern->type == AST_TYPE && ((AST_Type*)pattern)->kind == AST_TYPE_POINTER) return "*" + pattern_to_string(((AST_Pointer*)pattern)->point_to);
	if (pattern->type == AST_TYPE && ((AST_Type*)pattern)->kind == AST_TYPE_ARRAY) {
		string sizes;
		while (pattern->type == AST_TYPE && ((AST_Type*)pattern)->kind == AST_TYPE_ARRAY) {
			auto array = (AST_Array*)pattern;
			long long count;
			sizes += "[" + (array->size != NULL && const_int(array->size, &count) ? to_string(count) : array->count == READ_ONLY_VIEW ? ".." : "") + "]";
			pattern = array->point_to;
		}
		return pattern_to_string(pattern) + sizes;
	}
	if (is_struct_pattern(pattern)) {
		auto call = (AST_Unary*)pattern;
		if (call->left->type != AST_IDENT) return "?";
		string text;
		for (auto it : call->arguments->expressions) text += (text.empty() ? "" : ", ") + pattern_to_string(it);
		return ((AST_Ident*)call->left)->name->value + "(" + text + ")";
	}
	auto shape = pattern_shape(pattern);
	if (shape != NULL) {
		string text = "(";
		for (auto it : parameters(shape)) text += (text.size() > 1 ? ", " : "") + pattern_to_string(it->assigmet_type);
		string list;
		auto patterns = return_patterns(shape);
		for (auto it : patterns) list += (list.empty() ? "" : ", ") + pattern_to_string(it);
		return text + ")" + (patterns.empty() ? "" : " -> " + (patterns.size() > 1 ? "(" + list + ")" : list));
	}
	return type_to_string(resolve_type(pattern));
}

string TypeResolver::procedure_to_string(AST_Procedure* procedure) {
	string output = procedure->name->value + " :: (";
	bool first = true;
	for (auto param : parameters(procedure)) {
		if (!first) output += ", ";
		first = false;
		output += param->ident->name->value + ": ";
		output += param->assigmet_type != NULL ? pattern_to_string(param->assigmet_type) : type_to_string(type_of_declaration(param));
		if (param->default_value != NULL) output += " = ...";
		if (param->flags & DECLARATION_IS_MANY) output += "...";
	}
	if (procedure->flags & AST_PROCEDURE_FLAG_BLOCK) output += first ? "#block" : ", #block";
	return output + ")";
}

//NULL when it's normal call by name
void TypeResolver::change_method(AST_Unary* call) {
	if (call->left->type != AST_BINARY || ((AST_Binary*)call->left)->operation != BINOP_DOT) return;
	auto binary = (AST_Binary*)call->left;
	if (binary->right->type != AST_IDENT || static_type(binary->left) != NULL) return;

	AST_Type* type = type_of(binary->left);
	if (type->kind == AST_TYPE_POINTER) type = pointed_type(type);
	auto name = (AST_Ident*)binary->right;
	if ((type->kind == AST_TYPE_STRUCT || type->kind == AST_TYPE_UNION) && find_member(type, name->name->value) != NULL) return; //button.click(1)

	call->left = name;
	call->flags |= UNOP_FLAG_METHOD;
	call->arguments->expressions.insert(call->arguments->expressions.begin(), binary->left);
}

AST_Block* TypeResolver::module_of(AST_Type* type) {
	while (type->kind == AST_TYPE_POINTER || type->kind == AST_TYPE_ARRAY) type = pointed_type(type);
	if (type->kind != AST_TYPE_STRUCT && type->kind != AST_TYPE_UNION && !is_enum(type)) return NULL;
	AST_Block* block = type->scope;
	while (block != NULL && !(block->flags & AST_BLOCK_FLAG_MAIN_BLOCK)) block = block->scope;
	return block;
}

bool TypeResolver::has_address(AST_Expression* expression) {
	return expression->type == AST_IDENT || (expression->type == AST_BINARY && ((AST_Binary*)expression)->operation == BINOP_DOT)
		|| (expression->type == AST_TYPE && (expression->flags & ARRAY_IDENT) && ((AST_Array*)expression)->size->type != AST_RANGE)
		|| (expression->type == AST_UNARYOP && ((AST_Unary*)expression)->operation == UNOP_DEF);
}

AST_Expression* TypeResolver::other_receiver(AST_Unary* call, AST_Procedure* procedure) {
	auto receiver = call->arguments->expressions.front();
	AST_Type* type = type_of(receiver);
	int operation = UNOP_DEF;
	if (type->kind == AST_TYPE_POINTER) {
		if (is_basic(pointed_type(type), AST_Type_void)) return NULL;
	}
	else {
		//numbers and others can be only in register, so only these have always address
		if (!is_aggregate(type) || !has_address(receiver)) return NULL;

		//&p can't change to ptr alone, numbers.free() would release wrong memory
		auto param = parameters(procedure).front();
		auto pattern = param->assigmet_type;
		if (procedure->flags & AST_PROCEDURE_FLAG_GENERIC) {
			if (pattern == NULL || pattern->type != AST_TYPE || ((AST_Type*)pattern)->kind != AST_TYPE_POINTER) return NULL;
		}
		else if (!same_type(type_of_declaration(param), make_pointer(type))) return NULL;
		operation = UNOP_REF;
	}
	auto unary = interpret->create<AST_Unary>(receiver->token, call->scope);
	unary->operation = operation;
	unary->left = receiver;
	if (operation == UNOP_REF) unary->flags |= UNOP_FLAG_RECEIVER;
	return unary;
}

AST_ProcedureType* TypeResolver::called_type(AST_Unary* call) {
	if (call->flags & UNOP_FLAG_METHOD) return NULL;
	if (call->left->type == AST_IDENT) {
		auto declaration = find_declaration(((AST_Ident*)call->left)->name->value, call->left->scope);
		if (declaration == NULL || declaration->is_resolving || (declaration->flags & AST_DECLARATION_FLAG_BLOCK) || is_procedure_name(call->left) || static_type(call->left) != NULL
			|| (declaration->value != NULL && declaration->value->type == AST_DIRECTIVE)) return NULL;
		AST_Type* type = type_of_declaration(declaration);
		return is_procedure(type) ? (AST_ProcedureType*)type : NULL;
	}
	AST_Type* type = type_of(call->left);
	if (!is_procedure(type)) interpret->fail(call->token, "Only procedure can be called");
	return (AST_ProcedureType*)type;
}

string TypeResolver::given_arguments(AST_Unary* call) {
	string given;
	auto& arguments = call->arguments->expressions;
	for (size_t i = 0; i < arguments.size(); i++) {
		if (i > 0) given += ", ";
		if (i + call->names.size() >= arguments.size()) given += call->names[i + call->names.size() - arguments.size()]->value + " = ";
		if (is_short_call(arguments[i])) given += "." + ((AST_Ident*)((AST_Binary*)((AST_Unary*)arguments[i])->left)->right)->name->value + "(...)";
		else if (arguments[i]->type == AST_SHORT) given += "." + ((AST_Ident*)((AST_Binary*)arguments[i])->right)->name->value;
		else given += is_list(arguments[i]) ? "{...}" : type_to_string(type_of(arguments[i]));
	}
	if (call->flags & UNOP_FLAG_WITH_BLOCK) given += given.empty() ? "#block" : ", #block";
	return given;
}

AST_Procedure* TypeResolver::resolve_call(AST_Unary* call) {
	if (call->procedure != NULL) return call->procedure;
	change_method(call);
	auto value_type = called_type(call);
	if (value_type != NULL) {
		auto& arguments = call->arguments->expressions;
		vector<Binding> bindings;
		if (!call->names.empty() || (call->flags & UNOP_FLAG_WITH_BLOCK) || arguments.size() != parameters(value_type->shape).size()
			|| match_arguments(value_type->shape, arguments, bindings) == CONVERSION_NONE)
			interpret->fail(call->left->type == AST_IDENT ? ((AST_Ident*)call->left)->name : call->token, "Value of type '%s' can't be called with (%s)", type_to_string(value_type).c_str(), given_arguments(call).c_str());
		call->values = arguments;
		call->is_value_call = true;
		return call->procedure = value_type->shape;
	}

	auto name = ((AST_Ident*)call->left)->name;
	if (find_block(call) != NULL) interpret->fail(name, "Block '%s' can be called only as statement, it has no value", name->value.c_str());
	vector<Candidate> candidates;
	bool is_method = call->flags & UNOP_FLAG_METHOD;
	if (is_method) { //procedures next to the type are first
		AST_Block* module = module_of(type_of(call->arguments->expressions.front()));
		if (module != NULL) collect_procedures(name->value, module, candidates);
		candidates.erase(remove_if(candidates.begin(), candidates.end(), [&](const Candidate& it) { return it.level != module; }), candidates.end());
	}
	collect_procedures(name->value, call->left->scope, candidates);
	if (candidates.empty() && is_method) {
		check_is_value(call->arguments->expressions.front(), name);
		interpret->fail(name, "Type '%s' has no member or procedure '%s'", type_to_string(type_of(call->arguments->expressions.front())).c_str(), name->value.c_str());
	}
	if (candidates.empty()) interpret->fail(name, "Unknown procedure '%s'", name->value.c_str());
	if (!is_method) {
		auto only_method = [](const Candidate& it) { return (it.procedure->flags & AST_PROCEDURE_FLAG_METHOD) != 0; };
		candidates.erase(remove_if(candidates.begin(), candidates.end(), only_method), candidates.end());
		if (candidates.empty()) interpret->fail(name, "Procedure '%s' has #method, so it can be called only as value.%s()", name->value.c_str(), name->value.c_str());
	}

	if (candidates.front().procedure->flags & (AST_PROCEDURE_FLAG_INTRINSIC | AST_PROCEDURE_FLAG_COMPILER)) {
		if (call->flags & UNOP_FLAG_WITH_BLOCK) interpret->fail(name, "'%s' has no #block", name->value.c_str());
		if (call->arguments->expressions.size() != 1 || !call->names.empty()) interpret->fail(name, "'%s' needs one argument", name->value.c_str());
		return call->procedure = candidates.front().procedure;
	}

	//Procedures from the nearest scope are first, so program can replace procedure from prelude.
	//Order in one scope: exact match, s64[3] to s64[], generic, match with implicit conversion, match with operator cast
	AST_Procedure* best = NULL;
	vector<Binding> best_bindings;
	vector<AST_Expression*> best_values;
	int best_score = 0;
	AST_Block* best_level = NULL;
	bool ambiguous = false;
	bool is_converted = false; //then exact match from next scopes is better: free(pointer) isn't free(list: *List)
	for (auto& [original, level] : candidates) {
		auto candidate = original;
		bool is_next = best != NULL && level != best_level;
		if (is_next && !is_converted) break;
		if (is_next && (candidate->flags & (AST_PROCEDURE_FLAG_MANY | AST_PROCEDURE_FLAG_GENERIC))) continue;
		if (!(candidate->flags & AST_PROCEDURE_FLAG_BLOCK) != !(call->flags & UNOP_FLAG_WITH_BLOCK)) continue;
		size_t limit;
		if (candidate->flags & AST_PROCEDURE_FLAG_MANY) {
			auto params = parameters(candidate);
			int before = 0;
			while (!(params[before]->flags & DECLARATION_IS_MANY)) before++;
			int count = max((int)(call->arguments->expressions.size() - call->names.size()) - before, 0);
			candidate = with_count(candidate, count, name);
			limit = before + count;
		}
		else limit = parameters(candidate).size();
		vector<AST_Expression*> values;
		bool has_default = false;
		if (!arrange_arguments(candidate, call, limit, values, has_default)) continue;
		vector<Binding> bindings;
		int match = match_arguments(candidate, values, bindings);
		bool is_changed = false;
		if (match == CONVERSION_NONE && is_method) { //p.move() for move :: (p: *Point)
			auto receiver = other_receiver(call, candidate);
			if (receiver == NULL) continue;
			values[0] = receiver;
			bindings.clear();
			match = match_arguments(candidate, values, bindings);
			is_changed = true;
		}
		if (match == CONVERSION_NONE) continue;

		int score = match == CONVERSION_USER ? 1 : 2;
		if (match >= CONVERSION_READ_ONLY) {
			score = match == CONVERSION_EXACT ? 1000 : match == CONVERSION_VIEW ? 900 : 800;
			if (is_changed) score -= 50;
			if (candidate->flags & AST_PROCEDURE_FLAG_GENERIC) {
				score = 3;
				for (auto param : parameters(candidate)) score += min(generic_depth(param->assigmet_type), 10);
			}
		}
		//exact count of parameters, then with default values, any count of arguments is the last possibility
		if (!(original->flags & AST_PROCEDURE_FLAG_MANY)) score += has_default ? 2000 : 4000;
		if (is_next && score != 5000) continue;
		if (score > best_score) {
			is_converted = match < CONVERSION_READ_ONLY;
			best = candidate;
			best_level = level;
			best_bindings = bindings;
			best_values = values;
			best_score = score;
			ambiguous = false;
		}
		else if (score == best_score) ambiguous = true;
	}

	if (best == NULL || ambiguous) {
		string given = given_arguments(call);
		bool with_part = false, needs_string = false; //text[1..3] for string
		for (auto it : call->arguments->expressions) if (!is_list(it) && !is_short(it) && is_text_part(type_of(it))) with_part = true;
		for (auto& it : candidates) if (procedure_to_string(it.procedure).find(": string") != string::npos) needs_string = true;
		interpret->report_error(name, ambiguous ? "More procedures '%s' match arguments (%s)" : "No procedure '%s' matches arguments (%s)%s",
			name->value.c_str(), given.c_str(), with_part && needs_string ? ", text.copy() makes string from char[..]" : "");
		for (auto& it : candidates) interpret->report_info(it.procedure->token, "%s", procedure_to_string(it.procedure).c_str());
		throw CompileError();
	}

	//every call has its own copy of default values
	auto best_params = parameters(best);
	Copier defaults(interpret);
	defaults.place = place_of(call);
	for (size_t i = 0; i < best_values.size(); i++)
		if (best_values[i] == best_params[i]->default_value) best_values[i] = defaults.copy(best_values[i]);
	call->values = best_values;
	if (is_method) call->arguments->expressions[0] = best_values[0];
	if (best->flags & AST_PROCEDURE_FLAG_GENERIC) {
		best = instantiate(best, best_bindings);
		if (best->used_at == NULL) {
			best->used_at = place_of(call).token;
			best->used_in = procedure_around(call->scope);
		}
	}
	return call->procedure = best;
}

AST_Procedure* TypeResolver::procedure_around(AST_Block* scope) {
	for (; scope != NULL; scope = scope->scope) if (scope->belongs_to_procedure != NULL && scope->belongs_to_procedure->used_at != NULL) return scope->belongs_to_procedure;
	return NULL;
}

Place TypeResolver::place_of(AST_Unary* call) {
	if (call->called_from.token != NULL) return call->called_from;
	Place place;
	place.token = call->left->type == AST_IDENT ? ((AST_Ident*)call->left)->name : call->token;
	for (AST_Block* block = call->scope; block != NULL; block = block->scope) {
		if (block->belongs_to_procedure == NULL) continue;
		auto name = block->belongs_to_procedure->name;
		place.procedure = name != NULL ? name->value : "operator";
		break;
	}
	return place;
}

AST_Procedure* TypeResolver::with_count(AST_Procedure* procedure, int count, Token* name) {
	if (count > 100) interpret->fail(name, "Too many arguments for '%s'", name->value.c_str()); //or it calls itself with more and more
	auto& copy = counted[{ procedure, count }];
	if (copy == NULL) copy = copier.copy_with_count(procedure, count);
	return copy;
}

AST_Procedure* TypeResolver::instantiate(AST_Procedure* generic, const vector<Binding>& bindings) {
	int copies = 0;
	for (auto& instance : instances) {
		if (instance.generic != generic) continue;
		copies++;
		bool same = true;
		for (size_t i = 0; i < bindings.size(); i++) same = same && same_type(bindings[i].type, instance.bindings[i].type);
		if (same) return instance.procedure;
	}
	if (copies > 200) interpret->fail(generic->token, "Too many copies of generic procedure '%s'", generic->name != NULL ? generic->name->value.c_str() : "operator");

	auto copy = copier.copy_procedure(generic);
	copy->flags &= ~AST_PROCEDURE_FLAG_GENERIC;
	for (auto param : parameters(copy)) param->flags &= ~TYPE_DEFINITION_GENERIC;

	//T is visible in the whole procedure as name of the type
	for (auto& binding : bindings) {
		auto declaration = interpret->create<AST_Declaration>(generic->token, copy->header);
		declaration->flags |= DECLARATION_IS_GENERIC_TYPE_DEFINTION;
		declaration->ident = interpret->create<AST_Ident>(generic->token, copy->header);
		declaration->ident->name = interpret->arena.make<Token>();
		declaration->ident->name->value = binding.name;
		declaration->assigmet_type = binding.type;
		copy->header->expressions.push_back(declaration);
	}

	instances.push_back({ generic, bindings, copy });
	return copy;
}

//*Array and Array are the same for operators which work with the original variable
static AST_Type* without_pointer(AST_Type* type) {
	AST_Type* pointed = type->kind == AST_TYPE_POINTER ? ((AST_Pointer*)type)->point_type : NULL;
	return pointed != NULL && (pointed->kind == AST_TYPE_STRUCT || pointed->kind == AST_TYPE_VARIANT) ? pointed : type;
}

AST_Operator* TypeResolver::operator_for(AST_Operator* op, AST_Type* first, AST_Type* second) {
	if (!(op->procedure->flags & AST_PROCEDURE_FLAG_GENERIC)) return op;
	auto params = parameters(op->procedure);
	vector<Binding> bindings;
	auto pattern = params[0]->assigmet_type;
	if (op->operation >= OPERATOR_FOR && op->operation <= OPERATOR_INDEX_PLACE) { //original variable or its copy
		first = without_pointer(first);
		if (pattern->type == AST_TYPE && ((AST_Type*)pattern)->kind == AST_TYPE_POINTER) pattern = ((AST_Pointer*)pattern)->point_to;
	}
	else if (op->operation == TOKEN_EMPTY_INDEX && first->kind == AST_TYPE_STRUCT && pattern->type == AST_TYPE && ((AST_Type*)pattern)->kind == AST_TYPE_POINTER)
		pattern = ((AST_Pointer*)pattern)->point_to;
	if (!infer_generic(pattern, first, bindings)) return NULL;
	if (second != NULL && params.size() > 1 && !infer_generic(params[1]->assigmet_type, second, bindings)) return NULL;
	auto procedure = instantiate(op->procedure, bindings);
	auto& made = made_operators[procedure];
	if (made == NULL) {
		made = interpret->create<AST_Operator>(op->token, op->scope);
		made->operation = op->operation;
		made->procedure = procedure;
	}
	return made;
}

//Own loop through other types than arrays
AST_Procedure* TypeResolver::find_own_for(AST_For* ast_for, AST_Type* type) {
	int flags = ast_for->flags & (AST_FOR_FLAG_ADDRESS | AST_FOR_FLAG_REVERSED);
	for (auto it : all_operators()) {
		if (it->operation != OPERATOR_FOR + flags) continue;
		it = operator_for(it, type, NULL);
		if (it == NULL) continue;
		AST_Type* need = type_of_declaration(parameters(it->procedure).front());
		if (same_type(without_pointer(need), without_pointer(type))) return it->procedure;
	}
	string kind;
	if (flags & AST_FOR_FLAG_REVERSED) kind = " <<";
	if (flags & AST_FOR_FLAG_ADDRESS) kind += " *";
	if (!kind.empty()) kind = " by 'for" + kind + "'";
	interpret->fail(ast_for->each->token != NULL ? ast_for->each->token : ast_for->token, "Can't iterate through '%s'%s", type_to_string(type).c_str(), kind.c_str());
}

//Type of value or index in own loop
AST_Type* TypeResolver::own_for_type(AST_For* ast_for, AST_Type* type, int index) {
	auto& values = ((AST_Declaration*)find_own_for(ast_for, type)->header->expressions[1])->block_parameters->expressions;
	if (index >= (int)values.size())
		interpret->fail(ast_for->header->expressions[index]->token, "Operator for of '%s' has only %d values", type_to_string(type).c_str(), (int)values.size());
	return type_of_declaration((AST_Declaration*)values[index]);
}

AST_Procedure* TypeResolver::find_owner(AST_Type* type, int operation) {
	if (type->kind != AST_TYPE_STRUCT && type->kind != AST_TYPE_VARIANT) return NULL;
	for (auto it : all_operators()) {
		if (it->operation != operation) continue;
		it = operator_for(it, type, NULL);
		if (it != NULL && same_type(without_pointer(type_of_declaration(parameters(it->procedure)[0])), type)) return it->procedure;
	}
	return NULL;
}
bool TypeResolver::is_owner(AST_Type* type, int operation) {
	all_operators();
	if (!has_owners) return false;
	if (is_fixed_array(type)) return is_owner(((AST_Array*)type)->element, operation);
	if (type->kind != AST_TYPE_STRUCT && type->kind != AST_TYPE_VARIANT) return false;
	if (find_owner(type, operation) != NULL) return true;
	size_of(type); //reports struct in itself
	for (auto it : ((AST_Struct*)type)->members->expressions) if (has_value((AST_Declaration*)it, type) && is_owner(type_of_declaration((AST_Declaration*)it), operation)) return true;
	return false;
}
AST_Procedure* TypeResolver::find_setter(AST_Expression* expression, int operation) {
	if (expression->type != AST_TYPE || !(expression->flags & ARRAY_IDENT)) return NULL;
	auto index = (AST_Array*)expression;
	if (index->size->type == AST_RANGE) return NULL;
	AST_Type* type = type_of(index->point_to);
	if (type->kind != AST_TYPE_STRUCT) return NULL;
	AST_Procedure* best = NULL;
	int best_match = CONVERSION_NONE;
	for (auto it : all_operators()) {
		if (it->operation != operation) continue;
		it = operator_for(it, type, NULL);
		if (it == NULL) continue;
		auto params = parameters(it->procedure);
		if (!same_type(without_pointer(type_of_declaration(params[0])), type)) continue;
		AST_Type* need = type_of_declaration(params[1]);
		int match;
		if (is_short(index->size)) match = short_matches(index->size, need) ? CONVERSION_IMPLICIT : CONVERSION_NONE;
		else match = can_convert(type_of(index->size), need, index->size);
		if (match > best_match) { best = it->procedure; best_match = match; }
	}
	return best;
}

AST_Operator* TypeResolver::find_operator(int operation, AST_Expression* left, AST_Expression* right, Token* token) {
	AST_Type* left_type = type_of(left);
	AST_Type* right_type = type_of(right);
	if (!is_aggregate(left_type) && !is_aggregate(right_type)) { //basic types have fixed operators, string has only == and !=
		bool left_string = is_basic(left_type, AST_Type_string);
		bool right_string = is_basic(right_type, AST_Type_string);
		if (!left_string && !right_string) return NULL;
		if (left_string && right_string && (operation == BINOP_ISEQUAL || operation == BINOP_ISNOTEQUAL)) return NULL;
	}

	AST_Operator* best = NULL;
	int best_match = CONVERSION_NONE;
	bool ambiguous = false;
	for (auto it : all_operators()) {
		if (it->operation != operation) continue;
		it = operator_for(it, left_type, right_type);
		if (it == NULL) continue;
		auto params = parameters(it->procedure);
		AST_Type* need = type_of_declaration(params[0]);
		int match = can_convert(left_type, need, left);
		//operator [] :: (list: *List, index: s64) gets address, so nothing is copied
		if (operation == TOKEN_EMPTY_INDEX && left_type->kind == AST_TYPE_STRUCT && has_address(left) && same_type(need, make_pointer(left_type))) match = CONVERSION_EXACT;
		if (match != CONVERSION_NONE) match = min(match, (int)can_convert(right_type, type_of_declaration(params[1]), right));
		if (match > best_match) {
			best = it;
			best_match = match;
			ambiguous = false;
		}
		else if (match == best_match && match == CONVERSION_USER) ambiguous = true;
	}
	if (ambiguous) interpret->fail(token, "More operators match '%s' and '%s'", type_to_string(left_type).c_str(), type_to_string(right_type).c_str());
	return best;
}
