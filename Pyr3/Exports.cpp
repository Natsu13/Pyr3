#include "BytecodeBuilder.h"
#include "CodeManager.h"
#include "Utils.h"

//Procedures with #export: other programs call procedure made here, it changes values from C to ours and calls the real one.
//Also file with their declarations for C is made here

static const set<string> c_words = {
	"auto", "bool", "break", "case", "catch", "char", "class", "const", "continue", "default", "delete", "do", "double", "else", "enum", "extern", "false",
	"float", "for", "friend", "goto", "if", "inline", "int", "long", "namespace", "new", "operator", "private", "protected", "public", "register", "restrict",
	"return", "short", "signed", "sizeof", "static", "struct", "switch", "template", "this", "throw", "true", "try", "typedef", "typename", "union", "unsigned",
	"using", "virtual", "void", "volatile", "while"
};

static bool is_c_name(const string& name) {
	if (name.empty() || (name[0] >= '0' && name[0] <= '9') || c_words.count(name)) return false;
	for (char it : name) if (!(it >= 'a' && it <= 'z') && !(it >= 'A' && it <= 'Z') && !(it >= '0' && it <= '9') && it != '_') return false;
	return true;
}

//Names of types for C, structs used by them are written before the procedures
class HeaderWriter {
private:
	TypeResolver* types;
	map<string, AST_Struct*> structs;	//by name, NULL when it can't be in C
	string names;
	string bodies;

	//Other pointers are void*
	bool add_struct(AST_Type* type) {
		auto structure = (AST_Struct*)type;
		if (type->kind != AST_TYPE_STRUCT || type->name == NULL || structure->generic != NULL || !(type->flags & AST_STRUCT_FLAG_C)) return false;
		auto& name = type->name->name->value;
		auto found = structs.find(name);
		if (found != structs.end()) return found->second == structure;
		if (!is_c_name(name) || !can_be_in_c(type)) return false;

		structs[name] = structure; //it can point to itself
		names += "typedef struct " + name + " " + name + ";\n";
		types->size_of(type);
		string body = "struct " + name + " {\n";
		for (auto it : structure->members->expressions) {
			auto member = (AST_Declaration*)it;
			AST_Type* member_type = types->type_of_declaration(member);
			string count;
			while (types->is_fixed_array(member_type)) {
				count += "[" + to_string(((AST_Array*)member_type)->count) + "]";
				member_type = ((AST_Array*)member_type)->element;
			}
			auto& member_name = member->ident->name->value;
			body += "\t" + type_name(member_type) + " " + (is_c_name(member_name) ? member_name : member_name + "_") + count + ";\n";
		}
		bodies += body + "};\n";
		return true;
	}
public:
	HeaderWriter(TypeResolver* types) : types(types) {}

	//Is it the same in memory in C
	bool can_be_in_c(AST_Type* type) {
		if (types->is_procedure(type) || types->is_basic(type, AST_Type_string) || types->is_view(type)) return false;
		if (types->is_fixed_array(type)) return ((AST_Array*)type)->count > 0 && can_be_in_c(((AST_Array*)type)->element);
		if (type->kind == AST_TYPE_STRUCT) {
			auto structure = (AST_Struct*)type;
			if (type->flags & AST_STRUCT_FLAG_COMPILER) return false;
			if (!(type->flags & AST_STRUCT_FLAG_C) || type->name == NULL || structure->generic != NULL || structure->members->expressions.empty()) return false;
			for (auto it : structure->members->expressions) {
				if (it->type != AST_DECLARATION || ((AST_Declaration*)it)->ident == NULL || (it->flags & AST_DECLARATION_FLAG_CONSTANT)) return false;
				if (!can_be_in_c(types->type_of_declaration((AST_Declaration*)it))) return false;
			}
			return true;
		}
		return types->is_integer(type) || types->is_float(type) || types->is_pointer(type);
	}

	string type_name(AST_Type* type) {
		type = types->base_type(type);
		if (type->kind == AST_TYPE_STRUCT) return add_struct(type) ? type->name->name->value : "void";
		if (type->kind == AST_TYPE_POINTER) {
			AST_Type* target = ((AST_Pointer*)type)->point_type;
			bool is_known = target->kind == AST_TYPE_STRUCT || types->is_integer(target) || types->is_float(target) || types->is_pointer(target);
			return (is_known && can_be_in_c_or_pointer(target) ? type_name(target) : "void") + "*";
		}
		if (type->kind != AST_TYPE_DEFINITION) return "void*";
		switch (((AST_Type_Definition*)type)->internal_type) {
		case AST_Type_s8:		return "int8_t";
		case AST_Type_s16:		return "int16_t";
		case AST_Type_s32:		return "int32_t";
		case AST_Type_s64:		return "int64_t";
		case AST_Type_u8:		return "uint8_t";
		case AST_Type_u16:		return "uint16_t";
		case AST_Type_u32:		return "uint32_t";
		case AST_Type_u64:		return "uint64_t";
		case AST_Type_char:		return "char";
		case AST_Type_bool:		return "bool";
		case AST_Type_float:	return "float";
		case AST_Type_f64:		return "double";
		}
		return "void*";
	}

	bool can_be_in_c_or_pointer(AST_Type* type) { return type->kind == AST_TYPE_STRUCT || can_be_in_c(type); }

	string text(const string& declarations) {
		string result = "//Created by Pyr3\n#pragma once\n#include <stdbool.h>\n#include <stdint.h>\n\n#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n";
		if (!names.empty()) result += names + "\n" + bodies + "\n";
		return result + declarations + "\n#ifdef __cplusplus\n}\n#endif\n";
	}
};

// ---------------------------------------------------------------- checking

void BytecodeBuilder::check_exports(const vector<AST_Block*>& modules) {
	for (auto module : modules) {
		for (auto it : module->expressions) {
			if (it->type != AST_DECLARATION) continue;
			auto declaration = (AST_Declaration*)it;
			if (declaration->value == NULL || declaration->value->type != AST_PROCEDURE || !(declaration->value->flags & AST_PROCEDURE_FLAG_EXPORT)) continue;
			try {
				check_export(declaration);
			}
			catch (CompileError&) {} //already reported
		}
	}
	if (interpret->library_name.empty()) program.exports.clear(); //it was only checked
	else if (program.exports.empty() && !interpret->isError()) interpret->report_error(NULL, "Library needs some procedure with #export");
}

void BytecodeBuilder::check_export(AST_Declaration* declaration) {
	auto procedure = (AST_Procedure*)declaration->value;
	if (procedure->name == NULL || !(declaration->flags & AST_DECLARATION_FLAG_CONSTANT)) interpret->fail(procedure->token, "Procedure with #export must have constant name");
	Token* name = procedure->export_name != NULL ? procedure->export_name : declaration->ident->name;
	if (!is_c_name(name->value)) interpret->fail(name, "'%s' can't be name of procedure in C, use #export(\"other_name\")", name->value.c_str());

	HeaderWriter header(types);
	for (auto param : types->parameters(procedure)) {
		AST_Type* type = types->type_of_declaration(param);
		bool is_right = types->is_view(type) ? header.can_be_in_c(((AST_Array*)type)->element)
			: types->is_basic(type, AST_Type_string) || (!types->is_aggregate(type) && header.can_be_in_c(type));
		if (!is_right) interpret->fail(param->token, "Procedure with #export can't have parameter '%s'", types->type_to_string(type).c_str());
	}
	auto returned = types->return_types(procedure);
	if (returned.size() > 1) interpret->fail(procedure->token, "Procedure with #export can return only one value");
	for (auto type : returned) {
		bool is_right = types->is_view(type) ? header.can_be_in_c(((AST_Array*)type)->element)
			: types->is_basic(type, AST_Type_string) || (!types->is_aggregate(type) && header.can_be_in_c(type));
		if (!is_right) interpret->fail(procedure->token, "Procedure with #export can't return '%s'", types->type_to_string(type).c_str());
	}
	for (auto& it : program.exports) if (it.name == name->value) interpret->fail(name, "Procedure '%s' is already exported", name->value.c_str());
	program.exports.push_back({ name->value, procedure_index(procedure), procedure });
}

// ---------------------------------------------------------------- procedures called from C

//Everything what the library uses is known when they are built
void BytecodeBuilder::add_exports() {
	if (interpret->isError()) return;
	program.library_name = interpret->library_name;

	HeaderWriter header(types);
	string free_name;
	for (char it : interpret->library_name) free_name += isalnum((unsigned char)it) ? it : '_';
	if (isdigit((unsigned char)free_name[0])) free_name = "_" + free_name;
	free_name += "_free";

	string declarations;
	bool returns_memory = false;
	for (auto& it : program.exports) {
		set<string> used;
		string parameters;
		auto add = [&](const string& type, string name) {
			while (!is_c_name(name) || used.count(name)) name += "_";
			used.insert(name);
			parameters += (parameters.empty() ? "" : ", ") + type + " " + name;
		};
		for (auto param : types->parameters(it.procedure)) {
			AST_Type* type = types->type_of_declaration(param);
			auto& name = param->ident->name->value;
			if (types->is_basic(type, AST_Type_string)) add("const char*", name);
			else if (types->is_view(type)) {
				add((types->is_read_only_view(type) ? "const " : "") + header.type_name(((AST_Array*)type)->element) + "*", name);
				add("int64_t", name + "_count");
			}
			else add(header.type_name(type), name);
		}
		string result = "void", note;
		for (auto type : types->return_types(it.procedure)) {
			bool is_view = types->is_view(type);
			result = is_view ? header.type_name(((AST_Array*)type)->element) + "*" : types->is_basic(type, AST_Type_string) ? "char*" : header.type_name(type);
			if (is_view) add("int64_t*", "result_count");
			if (is_view || types->is_basic(type, AST_Type_string)) {
				note = "\t//it must be freed by " + free_name;
				returns_memory = true;
			}
		}
		declarations += result + " " + it.name + "(" + (parameters.empty() ? "void" : parameters) + ");" + note + "\n";
	}
	if (returns_memory) {
		for (auto& it : program.exports)
			if (it.name == free_name) return interpret->report_error(it.procedure->token, "Name '%s' is used for freeing of returned memory", free_name.c_str());
		declarations += "void " + free_name + "(void* address);\n";
		program.exports.push_back({ free_name, runtime_procedure("release"), NULL });
	}
	program.header = header.text(declarations);

	for (auto& it : program.exports) {
		it.index = (int)program.procedures.size();
		program.procedures.emplace_back();
		program.procedures[it.index].name = "export " + it.name;
	}
	build_procedures();
}

void BytecodeBuilder::build_export(const ExportedProcedure& exported) {
	auto& code = program.procedures[exported.index];
	vector<AST_Type*> parameters, returned;
	if (exported.procedure != NULL) {
		for (auto it : types->parameters(exported.procedure)) parameters.push_back(types->type_of_declaration(it));
		returned = types->return_types(exported.procedure);
	}
	else parameters.push_back(interpret->type_pointer);
	bool returns_view = !returned.empty() && types->is_view(returned[0]);
	bool returns_text = !returned.empty() && types->is_basic(returned[0], AST_Type_string);

	auto& kinds = code.callback_parameters;
	for (auto type : parameters) {
		kinds.push_back(types->is_view(type) ? KIND_POINTER : kind_of(type));
		if (types->is_view(type)) kinds.push_back(KIND_S64);
	}
	if (returns_view) kinds.push_back(KIND_POINTER);
	code.callback_returns = !returned.empty();
	if (!returned.empty() && !returns_view && !returns_text) code.callback_result = kind_of(returned[0]);
	code.parameter_count = (int)kinds.size();
	new_register(code.parameter_count);

	int stack = new_register();
	emit(OP_NATIVE, stack, -1, -1, NATIVE_STACK);
	int initialization = new_register();
	emit(OP_CALLBACK, initialization, -1, CALLBACK_VALUE, program.init_procedure);
	call_runtime("begin_call", { stack, initialization });

	vector<int> values;
	int next = 0;
	for (auto type : parameters) {
		if (!types->is_view(type) && !types->is_basic(type, AST_Type_string)) {
			values.push_back(next++);
			continue;
		}
		int place = new_register();
		emit(OP_LOCAL_ADDRESS, place, -1, -1, new_memory(16));
		if (types->is_view(type)) {
			emit_typed(TYPED_STORE, KIND_POINTER, place, next, -1, 0);
			emit_typed(TYPED_STORE, KIND_S64, place, next + 1, -1, VIEW_COUNT);
			next += 2;
		}
		else call_runtime("text_from_c", { place, next++ });
		values.push_back(place);
	}

	int first = new_register(max((int)values.size(), 1));
	for (size_t i = 0; i < values.size(); i++) emit(OP_MOVE, first + (int)i, values[i]);
	emit(OP_CALL, first, first, (int)values.size(), exported.called);
	copy_results(first, returned);
	int result = first;
	if (returns_text) result = call_runtime("text_to_c", { first });
	if (returns_view) result = call_runtime("list_to_c", { first, constant(types->size_of(((AST_Array*)returned[0])->element)), next });
	call_runtime("end_call", {});
	emit(OP_RETURN, -1, returned.empty() ? -1 : result, (int)returned.size());
}
