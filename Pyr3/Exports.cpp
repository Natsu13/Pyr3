#include "BytecodeBuilder.h"
#include "CodeManager.h"
#include "Utils.h"
#include "Target.h"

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
		case AST_Type_rune:		return "uint32_t";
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

//The same for JavaScript. Types are described for library.js, for the editor are they in comments
class ScriptWriter {
private:
	TypeResolver* types;
	HeaderWriter header;
	map<AST_Type*, string> structs;
	string constants;

	bool is_known_struct(AST_Type* type) { return type->kind == AST_TYPE_STRUCT && header.can_be_in_c(type); }

	//Number in the memory
	string number_type(AST_Type* type) {
		if (type->kind != AST_TYPE_DEFINITION) return "ptr";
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
		case AST_Type_float:	return "f32";
		case AST_Type_f64:		return "f64";
		}
		return "ptr";
	}

	string value_type(AST_Type* type) {
		type = types->base_type(type);
		if (types->is_fixed_array(type)) return "{ of: " + value_type(((AST_Array*)type)->element) + ", count: " + to_string(((AST_Array*)type)->count) + " }";
		if (type->kind != AST_TYPE_STRUCT) return "'" + number_type(type) + "'";
		auto found = structs.find(type);
		if (found != structs.end()) return found->second;

		int size = types->size_of(type);
		string members;
		for (auto it : ((AST_Struct*)type)->members->expressions) {
			auto member = (AST_Declaration*)it;
			members += (members.empty() ? "" : ", ") + ("['" + member->ident->name->value) + "', " + value_type(types->type_of_declaration(member)) + ", " + to_string(member->offset) + "]";
		}
		string name = "$" + to_string(structs.size());
		constants += "const " + name + " = { size: " + to_string(size) + ", members: [" + members + "] };\n";
		return structs[type] = name;
	}

	string value_hint(AST_Type* type, bool is_parameter) {
		type = types->base_type(type);
		if (types->is_fixed_array(type)) return "Array<" + value_hint(((AST_Array*)type)->element, is_parameter) + ">";
		if (type->kind == AST_TYPE_STRUCT) {
			string members;
			for (auto it : ((AST_Struct*)type)->members->expressions) {
				auto member = (AST_Declaration*)it;
				members += (members.empty() ? "" : ", ") + member->ident->name->value + ": " + value_hint(types->type_of_declaration(member), is_parameter);
			}
			return "{ " + members + " }";
		}
		string name = number_type(type);
		if (name == "bool") return "boolean";
		if (name == "char" || name == "rune") return is_parameter ? "string | number" : "string";
		if (name == "ptr") return is_parameter ? "number | bigint | null" : "number | bigint";
		return name == "s64" || name == "u64" ? "number | bigint" : "number";
	}
public:
	ScriptWriter(TypeResolver* types) : types(types), header(types) {}

	string parameter_type(AST_Type* type) {
		if (types->is_basic(type, AST_Type_string)) return "'string'";
		if (types->is_view(type)) return "{ list: " + value_type(((AST_Array*)type)->element) + (types->is_read_only_view(type) ? " }" : ", is_changed: true }");
		if (type->kind == AST_TYPE_POINTER && is_known_struct(((AST_Pointer*)type)->point_type)) return "{ pointer: " + value_type(((AST_Pointer*)type)->point_type) + " }";
		return value_type(type);
	}
	string parameter_hint(AST_Type* type) {
		if (types->is_basic(type, AST_Type_string)) return "string";
		if (types->is_view(type)) return "ArrayLike<" + value_hint(((AST_Array*)type)->element, true) + ">";
		if (type->kind == AST_TYPE_POINTER && is_known_struct(((AST_Pointer*)type)->point_type)) return value_hint(((AST_Pointer*)type)->point_type, true) + " | " + value_hint(type, true);
		return value_hint(type, true);
	}

	//Returned pointer is only number, nobody knows who owns the memory
	string result_type(AST_Type* type) {
		if (types->is_basic(type, AST_Type_string)) return "'string'";
		return types->is_view(type) ? "{ list: " + value_type(((AST_Array*)type)->element) + " }" : value_type(type);
	}
	string result_hint(AST_Type* type) {
		static const map<string, string> lists = {
			{ "s8", "Int8Array" }, { "s16", "Int16Array" }, { "s32", "Int32Array" }, { "u8", "Uint8Array" }, { "u16", "Uint16Array" }, { "u32", "Uint32Array" },
			{ "f32", "Float32Array" }, { "f64", "Float64Array" }
		};
		if (types->is_basic(type, AST_Type_string)) return "string";
		if (!types->is_view(type)) return value_hint(type, false);
		AST_Type* element = types->base_type(((AST_Array*)type)->element);
		auto found = element->kind == AST_TYPE_DEFINITION ? lists.find(number_type(element)) : lists.end();
		return found != lists.end() ? found->second : "Array<" + value_hint(element, false) + ">";
	}

	//Names inside have $, so they can't be the same as something from JavaScript
	string text(const vector<ExportedProcedure>& exports) {
		string procedures, names;
		for (auto& it : exports) {
			string parameters, hints;
			set<string> used;
			for (auto param : types->parameters(it.procedure)) {
				AST_Type* type = types->type_of_declaration(param);
				string name = param->ident->name->value;
				while (!is_c_name(name) || used.count(name)) name += "_";
				used.insert(name);
				parameters += (parameters.empty() ? "" : ", ") + ("['" + name) + "', " + parameter_type(type) + "]";
				hints += (hints.empty() ? "" : ", ") + name + ": " + parameter_hint(type);
			}
			auto returned = types->return_types(it.procedure);
			procedures += "/** @type {(" + hints + ") => " + (returned.empty() ? "void" : result_hint(returned[0])) + "} */\n";
			procedures += "const $" + it.name + " = procedure('" + it.name + "', [" + parameters + "]" + (returned.empty() ? "" : ", " + result_type(returned[0])) + ");\n";
			names += (names.empty() ? "" : ", ") + ("$" + it.name) + " as " + it.name;
		}
		return constants + (constants.empty() ? "" : "\n") + procedures + "\nexport { " + names + " };";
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
	if (is_wasm(interpret->target)) {
		program.header = ScriptWriter(types).text(program.exports);
		for (auto& it : program.exports) add_export_procedure(it);
		//JavaScript copies everything to the memory of the program and back
		for (auto name : { "allocate", "release" }) {
			int index = runtime_procedure(name == string("allocate") ? "allocate_for_c" : name);
			program.exports.push_back({ name, index, NULL, index });
		}
		program.startup = { program.init_procedure, runtime_procedure("flush") };
		build_procedures();
		return;
	}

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

	for (auto& it : program.exports) add_export_procedure(it);
	build_procedures();
}

void BytecodeBuilder::add_export_procedure(ExportedProcedure& exported) {
	exported.index = (int)program.procedures.size();
	program.procedures.emplace_back();
	program.procedures[exported.index].name = "export " + exported.name;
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
	bool with_counts = is_wasm(interpret->target);	//text from JavaScript has count as arrays
	auto has_count = [&](AST_Type* type) { return types->is_view(type) || (with_counts && types->is_basic(type, AST_Type_string)); };

	auto& kinds = code.callback_parameters;
	for (auto type : parameters) {
		kinds.push_back(has_count(type) ? KIND_POINTER : kind_of(type));
		if (has_count(type)) kinds.push_back(KIND_S64);
	}
	if (returns_view || (returns_text && with_counts)) kinds.push_back(KIND_POINTER);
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
		if (has_count(type)) {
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
	if (returns_text) result = call_runtime("text_to_c", { first, with_counts ? next : constant(0) });
	if (returns_view) result = call_runtime("list_to_c", { first, constant(types->size_of(((AST_Array*)returned[0])->element)), next });
	call_runtime("end_call", {});
	emit(OP_RETURN, -1, returned.empty() ? -1 : result, (int)returned.size());
}
