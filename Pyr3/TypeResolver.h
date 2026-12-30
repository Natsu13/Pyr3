#pragma once

#include "Headers.h"
#include "Interpret.h"
#include "Copier.h"

enum Conversion {
	CONVERSION_NONE = 0,
	CONVERSION_USER = 1,		//operator cast with #implicit
	CONVERSION_IMPLICIT = 2,	//for example number literal to u8
	CONVERSION_READ_ONLY = 3,	//s64[3] or s64[] to s64[..]
	CONVERSION_VIEW = 4,		//s64[3] to s64[]
	CONVERSION_EXACT = 5
};

//Answers what type has the expression. Types are resolved when somebody asks for them,
//so order of declarations in the file doesn't matter.
class TypeResolver
{
private:
	struct Binding {
		string name;
		AST_Type* type;
	};
	struct Candidate { //procedure which could be called
		AST_Procedure* procedure;
		AST_Block* level; //where is its name declared
	};
	struct Instance { //copy of generic procedure for some types
		AST_Procedure* generic;
		vector<Binding> bindings;
		AST_Procedure* procedure;
	};

	Interpret* interpret;
	Copier copier;
	vector<AST_Block*> modules;	//main block is first
	vector<Instance> instances;
	map<pair<AST_Procedure*, int>, AST_Procedure*> counted;	//copies of procedures with args: $T... for count of arguments

	AST_Type* resolve_type_of(AST_Expression* expression);
	AST_Type* resolve_declaration(AST_Declaration* declaration);
	AST_Type* resolve_member(AST_Binary* binary);
	AST_Type* resolve_binary(AST_Binary* binary);
	AST_Type* resolve_unary(AST_Unary* unary);
	AST_Type* resolve_index(AST_Array* index);

	void collect_procedures(const string& name, AST_Block* scope, vector<Candidate>& found, AST_Block* level = NULL, int depth = 0);
	bool arrange_arguments(AST_Procedure* procedure, AST_Unary* call, size_t limit, vector<AST_Expression*>& values, bool& has_default);	//to order of parameters
	int match_arguments(AST_Procedure* procedure, const vector<AST_Expression*>& arguments, vector<Binding>& bindings);
	AST_Procedure* with_count(AST_Procedure* procedure, int count, Token* name);	//copy of procedure with args: $T...
	AST_Procedure* instantiate(AST_Procedure* generic, const vector<Binding>& bindings);
	bool infer_generic(AST_Expression* pattern, AST_Type* type, vector<Binding>& bindings);	//finds what is T in *$T
	AST_Type* bound_type(AST_Expression* pattern, const vector<Binding>& bindings);		//the same with types instead of T
	AST_Type* struct_with_types(AST_Struct* generic, const vector<AST_Type*>& types, Token* token);	//Pair(s64, string)
	AST_Operator* operator_for(AST_Operator* op, AST_Type* first, AST_Type* second);	//with known types when it's generic, NULL when they don't match
	map<AST_Procedure*, AST_Operator*> made_operators;
	string pattern_to_string(AST_Expression* pattern);
	string procedure_to_string(AST_Procedure* procedure);

	template<typename F> static void each_declaration(AST_Block* block, F visit);
	void collect_declarations(const string& name, AST_Block* block, vector<AST_Declaration*>& found);
	bool has_index(AST_Block* block);
	const vector<AST_Operator*>& all_operators();
	vector<AST_Operator*> operators;
	AST_Struct* found_description = NULL;
	size_t operators_modules = 0;	//how many modules are in operators, 0 when they must be searched again
	AST_Declaration* find_in_block(const string& name, AST_Block* block);
	int align_of(AST_Type* type);
	void layout_struct(AST_Struct* type);
	void layout_members(AST_Struct* type);
	void layout_enum(AST_Enum* type);
public:
	TypeResolver(Interpret* interpret);
	void set_modules(const vector<AST_Block*>& blocks) { modules = blocks; }

	AST_Type* type_of(AST_Expression* expression);				//type of value, void for nothing
	AST_Type* type_of_declaration(AST_Declaration* declaration);
	AST_Type* resolve_type(AST_Expression* expression);			//expression must be name of type or type
	AST_Struct* generic_struct(AST_Expression* expression);		//struct ($T) behind the name, NULL when it's anything else
	AST_Struct* description();									//struct Type from prelude, value of type is its address
	string description_key(AST_Type* type);						//the same for the same type also when the source code is compiled again
	AST_Type* static_type(AST_Expression* expression);			//type known in compilation or NULL when it's not type
	bool const_int(AST_Expression* expression, long long* result, int depth = 0);
	bool const_text(AST_Expression* expression, string* result, int depth = 0);	//also type, it's its name
	bool enum_name(AST_Expression* expression, string* result);
	static const char* error_name(AST_Stored* error) { return error->flags & AST_FLAG_ASSERT ? "assert" : "compile_error"; }
	bool is_stored_list(AST_Expression* expression);	//origin: Point : { 1, 2 };
	AST_Type* type_of_values(AST_Declaration* declaration);	//NAMES :: { "a", "b" }; is string[2]
	const char* stored_name(AST_Stored* stored) { return is_stored_list(stored) ? "constant" : "#run"; }
	string error_text(AST_Stored* error);	//of #compile_error
	static AST_Procedure* procedure_around(AST_Block* scope);
	static bool is_letter(AST_Type* type) { return is_basic(type, AST_Type_char) || is_basic(type, AST_Type_rune); }
	bool is_letter_count(AST_Binary* binary) { return ((AST_Ident*)binary->right)->name->value == "count" && is_letter(type_of(binary->left)); }	//bytes of the letter in UTF-8
	bool is_free_float(AST_Expression* expression, int depth = 0);	//number like 0.5 without written type, it can be also float
	bool const_float(AST_Expression* expression, double* result);	//in the full precision for f64
	bool is_constant(AST_Expression* expression);
	void expand_conditions(AST_Block* block);					//changes every #if to content of its branch
	AST_Block* static_branch(AST_Condition* condition);			//NULL when there is no else
	int when_known(AST_Expression* expression, int depth = 0);	//0 only in the program, 1 in compilation, 2 after #run
	bool are_modules_resolved = false;							//then only #if in procedures are left

	vector<AST_Declaration*> find_declarations(const string& name, AST_Block* scope);
	AST_Declaration* find_declaration(const string& name, AST_Block* scope);
	string written_type(AST_Type* type);						//as in the code: Point[3], without struct<>
	void check_is_value(AST_Expression* expression, Token* name);
	AST_Declaration* find_block(AST_Expression* expression);	//parameter with #block when it's call of block, otherwise NULL
	AST_Declaration* find_member(AST_Type* type, const string& name);
	AST_Declaration* find_enum_member(AST_Binary* binary);
	static bool is_enum(AST_Type* type) { return type->kind == AST_TYPE_ENUM || type->kind == AST_TYPE_VARIANT; }
	AST_Struct* variant_type(AST_Type* type);				//enum with values, also when it's pointer to it, otherwise NULL
	AST_Declaration* find_variant(AST_Expression* expression);	//Shape.Circle of enum with values, otherwise NULL
	AST_Type* resolve_variant(AST_Unary* call);				//Shape.Circle(2.5), returns its type or NULL when it's normal call
	AST_Declaration* tested_variant(AST_Binary* binary);	//shape == .Circle only asks which value is there, NULL for other comparing
	AST_Type* payload_type(AST_Binary* binary);				//type of the variable in case .Circle radius
	bool is_variable(AST_Expression* expression);			//it stays in memory, so switch doesn't need its copy
	static bool has_value(AST_Declaration* member, AST_Type* type) { return type->kind != AST_TYPE_VARIANT || member->assigmet_type != NULL; } //values of enum can be without type
	bool is_known_count(AST_Binary* binary, long long* count);		//Color.count, when the enum has no own value with this name, and membersof(x).count
	AST_Type* type_in_membersof(AST_Expression* expression, bool* is_type, bool* is_pointer);	//struct or enum, NULL when it isn't membersof
	bool is_type_question(AST_Binary* binary, long long* answer);	//T.is_enum, T.is_struct, T.is_array, T.is_view, T.is_integer, T.is_signed, T.is_type
	AST_Enum* enum_in_for(AST_Expression* each);				//for color: Color, otherwise NULL

	AST_Procedure* resolve_call(AST_Unary* call);
	vector<AST_Declaration*> parameters(AST_Procedure* procedure);
	vector<AST_Type*> return_types(AST_Procedure* procedure);
	Place place_of(AST_Unary* call);
	AST_Operator* find_operator(int operation, AST_Expression* left, AST_Expression* right, Token* token);
	AST_Operator* find_conversion(AST_Type* from, AST_Type* to, bool is_cast);	//operator cast, NULL when there is none
	void check_conversion(AST_Block* module, AST_Operator* conversion);			//reports operator cast which could never be used

	AST_Type* make_pointer(AST_Type* type);
	AST_Array* make_array(AST_Type* element, long long count);	//count -1 is s64[], READ_ONLY_VIEW is s64[..]
	bool is_short(AST_Expression* expression);			//.Pear, its enum must be known from the place around
	void set_short(AST_Expression* expression, AST_Type* type);	//changes .Pear to Fruit.Pear
	void set_short_side(AST_Expression* left, AST_Expression* right);
	bool is_text_part(AST_Type* type);		//char[..], in memory it's the same as what string points to
	bool is_text(AST_Type* type) { return is_basic(type, AST_Type_string) || is_text_part(type); }
	void set_list(AST_Expression*& expression, AST_Type* type);	//changes { 1, 2 } to Point { 1, 2 }
	void set_list_side(AST_Expression*& left, AST_Expression*& right);
	void set_list_in_for(AST_For* ast_for);
	bool short_matches(AST_Expression* expression, AST_Type* type);
	void check_enum_number(AST_Expression* value, AST_Expression* number);
	AST_Procedure* find_own_for(AST_For* ast_for, AST_Type* type);	//operator for
	AST_Type* own_for_type(AST_For* ast_for, AST_Type* type, int index);
	static bool is_type_pattern(AST_Expression* pattern);	//type: typeof($T)
	bool has_address(AST_Expression* expression);		//variable, member or element
	AST_Procedure* find_owner(AST_Type* type, int operation);	//operator free or = for this struct
	bool is_owner(AST_Type* type, int operation);		//it's enough when one member has the operator
	bool needs_free(AST_Type* type) { return is_owner(type, OPERATOR_FREE); }
	bool needs_copy(AST_Type* type) { return is_owner(type, OPERATOR_COPY) || is_owner(type, OPERATOR_FREE); }
	bool has_owners = false;							//some type has operator free or =
	AST_Procedure* find_setter(AST_Expression* index, int operation = OPERATOR_INDEX_SET);	//operator []= for numbers[0] = 5, NULL for normal arrays. Also operator [] *
	static bool is_typed_list(AST_Expression* expression);	//View { 1, 2 }
	static bool is_list(AST_Expression* expression);			//{ 1, 2 }, its type is known only from the place where it's used
	bool arrange_list(AST_Block* list, AST_Struct* type, vector<AST_Expression*>& values, bool with_error);	//to order of members, NULL is missing one
	Conversion list_matches(AST_Block* list, AST_Type* type);
	bool has_defaults(AST_Type* type);					//some member of the struct has default value
	bool same_type(AST_Type* left, AST_Type* right);
	Conversion can_convert_alone(AST_Type* from, AST_Type* to, AST_Expression* value, bool is_foreign = false); //without operators of the program
	bool can_cast_alone(AST_Type* from, AST_Type* to);
	Conversion can_convert(AST_Type* from, AST_Type* to, AST_Expression* value, bool is_foreign = false);
	bool is_procedure(AST_Type* type) { return type->kind == AST_TYPE_PROCEDURE; }
	bool is_flat(AST_Type* type);						//there is no address in it, so it can be saved as it is in memory
	bool can_be_stored(AST_Type* type);					//result of #run
	bool can_be_stored(AST_Type* type, set<AST_Type*>& checked);
	AST_Type* procedure_type(AST_Procedure* procedure);
	bool is_procedure_name(AST_Expression* value);
	AST_Procedure* procedure_value(AST_Expression* value, AST_Type* wanted, int* count = NULL);	//procedure used as value, NULL when there isn't any for the wanted type
	void change_method(AST_Unary* call);		//p.length(1) to length(p, 1)
	AST_Block* module_of(AST_Type* type);		//where is the type declared, NULL for types of the language
	AST_Expression* other_receiver(AST_Unary* call, AST_Procedure* procedure);	//&p or *p when procedure wants it, otherwise NULL
	AST_ProcedureType* called_type(AST_Unary* call);	//f(1) where f is variable
	string given_arguments(AST_Unary* call);
	void check_comparable(AST_Struct* type, Token* token);	//p == q
	AST_Procedure* find_own_compare(AST_Type* type);	//operator == for two values of this type
	bool is_compared_struct(AST_Binary* binary);
	bool is_constant_number(AST_Expression* value);
	AST_Type* common_type(AST_Expression* left, AST_Expression* right, Token* token);

	static bool is_basic(AST_Type* type, int internal_type);
	bool is_integer(AST_Type* type);	//with bool, char and enum
	bool is_float(AST_Type* type);		//float or f64
	bool is_signed(AST_Type* type);
	bool is_pointer(AST_Type* type);	//anything what is only address
	bool is_aggregate(AST_Type* type);	//lives only in memory: struct, union, array
	bool is_view(AST_Type* type);		//s64[], address of the first element and count, elements are somewhere else
	bool is_fixed_array(AST_Type* type);//s64[3]
	bool is_read_only_view(AST_Type* type);			//s64[..], the same in memory as s64[]
	bool is_read_only(AST_Expression* expression);	//value is in memory behind s64[..] or it's result of #run
	AST_Type* base_type(AST_Type* type);//type under the enum
	int size_of(AST_Type* type);
	long long all_bits(AST_Type* type);	//255 for u8, -1 for signed ones

	string type_to_string(AST_Type* type);
};
