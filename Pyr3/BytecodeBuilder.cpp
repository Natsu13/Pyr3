#include "BytecodeBuilder.h"
#include "ModuleResolver.h"
#include "BytecodeRunner.h"
#include "Target.h"
#include "Arm64Encoder.h"
#include "CodeManager.h"
#include "Copier.h"
#include "ImageGenerator.h"
#include "Utils.h"
#include <functional>

BytecodeBuilder::BytecodeBuilder(Interpret* interpret, TypeResolver* types) : KIND_POINTER(interpret->pointer_size == 8 ? KIND_U64 : KIND_U32) {
	this->interpret = interpret;
	this->types = types;
}

// ---------------------------------------------------------------- helpers

int BytecodeBuilder::emit(Bytecode_Instruction instruction, int r, int a, int b, long long imm) {
	ByteCode bc = { instruction, r, a, b, {}, caller != NULL ? caller : where };
	bc.imm._s64 = imm;
	program.code.push_back(bc);
	return (int)program.code.size() - 1;
}

int BytecodeBuilder::emit_typed(TypedInstruction instruction, ValueKind kind, int r, int a, int b, long long imm) {
	return emit(typed_instruction(instruction, kind), r, a, b, imm);
}

int BytecodeBuilder::new_register(int count) {
	int first = next_register;
	next_register += count;
	auto& procedure = program.procedures[current];
	procedure.register_count = max(procedure.register_count, next_register);
	return first;
}

int BytecodeBuilder::new_memory(int size) {
	int offset = next_memory;
	next_memory += (size + 7) & ~7;
	auto& procedure = program.procedures[current];
	procedure.memory_size = max(procedure.memory_size, next_memory);
	return offset;
}

int BytecodeBuilder::constant(long long value) {
	int reg = new_register();
	emit(OP_CONST, reg, -1, -1, value);
	return reg;
}

int BytecodeBuilder::constant_float(double number, AST_Type* type) {
	bool is_double = types->is_basic(type, AST_Type_f64);
	Register value;
	value._u64 = 0;
	if (is_double) value._double = number;
	else value._float = (float)number;
	int reg = new_register();
	emit(OP_CONST, reg, -1, is_double ? CONSTANT_DOUBLE : CONSTANT_FLOAT, value._s64);
	return reg;
}

int BytecodeBuilder::constant_string(const string& text) {
	int reg = new_register();
	emit(OP_CONST, reg, -1, CONSTANT_STRING, (long long)(uintptr_t)program.add_string(text));
	return reg;
}

int BytecodeBuilder::constant_type(AST_Type* type) {
	auto block = description_of(type);
	int reg = new_register();
	emit(OP_CONST, reg, -1, CONSTANT_DATA, (long long)(uintptr_t)block->bytes.data());
	return reg;
}

//Struct Type from prelude for this type, it's made only for used types and for types inside of them
DataBlock* BytecodeBuilder::description_of(AST_Type* type) {
	auto& same_key = descriptions[types->description_key(type)];
	for (auto& it : same_key) if (types->same_type(it.first, type)) return it.second;
	program.blocks.emplace_back();
	auto block = &program.blocks.back();
	block->bytes.assign(types->size_of(types->description()), 0);
	same_key.push_back({ type, block }); //the type can contain itself
	fill_description(block, type);
	return block;
}

void BytecodeBuilder::fill_description(DataBlock* block, AST_Type* type) {
	auto place_of = [&](size_t start, AST_Type* structure, const char* name) { return start + types->find_member(structure, name)->offset; };
	auto set_number = [](DataBlock* to, size_t offset, long long number, int size) { memcpy(&to->bytes[offset], &number, size); };
	auto set_text = [&](DataBlock* to, size_t offset, const string& text) {
		auto value = program.add_string(text);
		memcpy(&to->bytes[offset], &value, 8);
		to->places.push_back({ offset, value, NULL, 0 });
	};
	auto set_block = [](DataBlock* to, size_t offset, const DataBlock* target) {
		auto address = target->bytes.data();
		memcpy(&to->bytes[offset], &address, 8);
		to->places.push_back({ offset, NULL, target, 0 });
	};
	auto add_list = [&](const char* name, size_t count, AST_Type** element) {
		auto member = types->find_member(types->description(), name);
		*element = ((AST_Array*)types->type_of_declaration(member))->element;
		program.blocks.emplace_back();
		auto list = &program.blocks.back();
		list->bytes.assign(count * types->size_of(*element), 0);
		set_block(block, member->offset, list);
		set_number(block, member->offset + VIEW_COUNT, (long long)count, 8);
		return list;
	};

	static const char* kinds[] = { "BASIC", "POINTER", "STRUCT", "ARRAY", "ENUM", "UNION", "PROCEDURE", "VARIANT" };
	auto description = types->description();
	int size = types->size_of(type);
	set_text(block, place_of(0, description, "name"), types->type_to_string(type));
	auto kind = types->find_member(description, "kind");
	auto kind_type = types->type_of_declaration(kind);
	set_number(block, kind->offset, types->find_member(kind_type, kinds[type->kind])->enum_value, types->size_of(kind_type));
	set_number(block, place_of(0, description, "size"), size, 8);
	long long count = 0;
	AST_Type* element = NULL;
	if (type->kind == AST_TYPE_POINTER) element = ((AST_Pointer*)type)->point_type;
	if (type->kind == AST_TYPE_ARRAY) {
		element = ((AST_Array*)type)->element;
		count = max(((AST_Array*)type)->count, -1LL);
	}
	set_block(block, place_of(0, description, "element"), description_of(element != NULL ? element : interpret->type_void));
	set_number(block, place_of(0, description, "count"), count, 8);

	if (type->kind == AST_TYPE_STRUCT || type->kind == AST_TYPE_UNION || type->kind == AST_TYPE_VARIANT) {
		vector<AST_Declaration*> members;
		for (auto it : ((AST_Struct*)type)->members->expressions) if (types->has_value((AST_Declaration*)it, type)) members.push_back((AST_Declaration*)it);
		if (!members.empty()) {
			AST_Type* member;
			auto list = add_list("members", members.size(), &member);
			for (size_t i = 0; i < members.size(); i++) {
				size_t start = i * types->size_of(member);
				set_text(list, place_of(start, member, "name"), members[i]->ident->name->value);
				set_block(list, place_of(start, member, "type"), description_of(types->type_of_declaration(members[i])));
				set_number(list, place_of(start, member, "offset"), members[i]->offset, 8);
				set_block(list, place_of(start, member, "owner"), block);
			}
		}
	}
	if (types->is_enum(type)) {
		auto& values = (type->kind == AST_TYPE_ENUM ? ((AST_Enum*)type)->members : ((AST_Struct*)type)->members)->expressions;
		if (!values.empty()) {
			AST_Type* value;
			auto list = add_list("values", values.size(), &value);
			for (size_t i = 0; i < values.size(); i++) {
				size_t start = i * types->size_of(value);
				set_text(list, place_of(start, value, "name"), ((AST_Declaration*)values[i])->ident->name->value);
				set_number(list, place_of(start, value, "number"), ((AST_Declaration*)values[i])->enum_value, 8);
			}
		}
	}
}

int BytecodeBuilder::build_description_member(int description, const char* name) {
	auto member = types->find_member(types->description(), name);
	Place place;
	place.type = types->type_of_declaration(member);
	place.address = description;
	place.offset = member->offset;
	return load(place);
}

// ---------------------------------------------------------------- informations for debugers

void BytecodeBuilder::add_variable_info(AST_Declaration* declaration, AST_Type* type, const Variable& variable) {
	if (caller != NULL) return;
	int position = (int)program.code.size();
	auto& list = variable.storage == STORAGE_GLOBAL ? program.globals : program.procedures[current].variables;
	list.push_back({ declaration->ident->name, type, variable.storage == STORAGE_REGISTER, variable.index, position, position, -1, declaration, types->size_of(type) });
}

void BytecodeBuilder::set_variable_ready(AST_Declaration* declaration) {
	if (caller != NULL) return;
	for (auto list : { &program.globals, &program.procedures[current].variables }) {
		for (auto it = list->rbegin(); it != list->rend(); it++) {
			if (it->declaration != declaration) continue;
			it->ready = (int)program.code.size();
			return;
		}
	}
}

void BytecodeBuilder::close_variables(size_t first) {
	auto& list = program.procedures[current].variables;
	for (size_t i = first; i < list.size(); i++)
		if (list[i].to == -1) list[i].to = (int)program.code.size();
}

//Only once for more statements on the same line
void BytecodeBuilder::print_memory_on_line(Token* token) {
	if (token->row == last_line) return;
	last_line = token->row;
	if (memory_lines.count(token->row) && strcmp(token->file_name, main_file) == 0) {
		emit(OP_MEMORY, -1);
		used_lines.insert(token->row);
	}
}

// ---------------------------------------------------------------- runtime of exe

bool BytecodeBuilder::is_in_runtime(Token* token) {
	return token != NULL && program.runtime_files.count(token->file_name) != 0;
}

int BytecodeBuilder::runtime_procedure(const char* name) {
	for (auto it : runtime->expressions) {
		if (it->type != AST_DECLARATION || ((AST_Declaration*)it)->param_list != NULL || ((AST_Declaration*)it)->ident->name->value != name) continue;
		auto value = ((AST_Declaration*)it)->value;
		if (value != NULL && value->type == AST_PROCEDURE) return procedure_index((AST_Procedure*)value);
	}
	interpret->fail(runtime->token, "Procedure %s not found", name);
}

int BytecodeBuilder::call_runtime(const char* name, const vector<int>& arguments) {
	int count = (int)arguments.size();
	int first = new_register(max(count, 1));
	for (int i = 0; i < count; i++) emit(OP_MOVE, first + i, arguments[i]);
	emit(OP_CALL, first, first, count, runtime_procedure(name));
	return first;
}

//Runtime must be ready before the first code of the program
void BytecodeBuilder::build_startup() {
	for (auto it : runtime->expressions) if (it->token != NULL) program.runtime_files.insert(it->token->file_name);
	build_module(runtime);
	try {
		vector<int> values;
		for (int i = 0; i < NATIVE_COUNT; i++) {
			values.push_back(new_register());
			emit(OP_NATIVE, values.back(), -1, -1, i);
		}
		call_runtime("start", values);
		program.fail_procedure = runtime_procedure("fail");
		program.fail_index_procedure = runtime_procedure("fail_index");
		if (is_wasm(interpret->target)) program.trap_procedure = runtime_procedure("on_trap");
	}
	catch (CompileError&) {} //already reported
}

int BytecodeBuilder::build_string_from_c(int pointer) {
	if (runtime != NULL) return call_runtime("string_from_c", { pointer });
	int result = new_register();
	emit(OP_STRING_FROM_C, result, pointer);
	return result;
}

//Empty string for value without name
int BytecodeBuilder::build_enum_name(AST_Enum* type, int reg) {
	types->size_of(type); //values must be ready
	auto& procedure = enum_names[type];
	if (procedure == NULL) procedure = CodeManager(interpret).create_enum_name(type, prelude);
	int result = new_register();
	emit(OP_MOVE, result, reg);
	emit(OP_CALL, result, result, 1, procedure_index(procedure));
	return result;
}

ValueKind BytecodeBuilder::kind_of(AST_Type* type) {
	type = types->base_type(type);
	if (type->kind == AST_TYPE_DEFINITION) {
		switch (((AST_Type_Definition*)type)->internal_type) {
		case AST_Type_s8:		return KIND_S8;
		case AST_Type_s16:		return KIND_S16;
		case AST_Type_s32:		return KIND_S32;
		case AST_Type_s64:		return KIND_S64;
		case AST_Type_u8:
		case AST_Type_char:
		case AST_Type_bool:		return KIND_U8;
		case AST_Type_u16:		return KIND_U16;
		case AST_Type_rune:
		case AST_Type_u32:		return KIND_U32;
		case AST_Type_u64:		return KIND_U64;
		case AST_Type_float:	return KIND_F32;
		case AST_Type_f64:		return KIND_F64;
		}
	}
	return KIND_POINTER;
}

// ---------------------------------------------------------------- procedures

Program& BytecodeBuilder::build(const vector<AST_Block*>& modules) {
	program.procedures.emplace_back();
	program.procedures[0].name = "initialization";
	program.init_procedure = 0;
	main_file = modules[0]->token->file_name;

	//First we build everything except procedures, it fills the global variables
	current = 0;
	program.procedures[0].address = 0;
	prelude = modules[0]->scope;
	program.is_debug = interpret->is_debug;
	program.is_testing = interpret->is_testing;
	auto library_folder = Utils::exe_path() / "modules";
	for (auto module : modules) {
		const char* last = NULL;
		for (auto it : module->expressions) {
			if (it->token == NULL || it->token->file_name == last) continue;
			last = it->token->file_name;
			if (module == prelude || fs::u8path(last).parent_path() == library_folder) program.library_files.insert(last);
		}
	}
	if (interpret->target != NULL) {
		runtime = modules.back();
		build_startup();
	}
	build_module(prelude); //program is module of prelude
	close_variables(0);
	where = NULL;
	emit(OP_RETURN, -1, -1, 0);

	for (auto module : modules) {
		for (auto it : module->expressions) {
			if (it->type != AST_OPERATOR || ((AST_Operator*)it)->operation != TOKEN_KEYWORD_CAST) continue;
			try {
				types->check_conversion(module, (AST_Operator*)it);
			}
			catch (CompileError&) {} //already reported
		}
		if (module == prelude) continue;
		for (auto it : module->expressions)
			if (it->type == AST_OPERATOR && !(((AST_Operator*)it)->procedure->flags & (AST_PROCEDURE_FLAG_BLOCK | AST_PROCEDURE_FLAG_GENERIC))) procedure_index(((AST_Operator*)it)->procedure);
	}

	check_exports(modules);
	bool is_library = !interpret->library_name.empty();
	if (!is_library && !find_entry_points(modules[0])) return program;

	//Building of procedure can add next procedures
	build_procedures();
	if (is_library) add_exports();
	else if (runtime != NULL && interpret->get_error_count() < 20) { //everything what the program uses is known
		program.startup = { program.init_procedure, program.start_procedure };
		for (auto& it : program.foreigns) {
			if (_stricmp(it.library.substr(0, it.library.find('.')).c_str(), interpret->target->library) != 0) continue;
			program.startup.push_back(runtime_procedure(interpret->target->library_end));
			break;
		}
		program.startup.push_back(runtime_procedure("finish"));
		build_procedures();
	}

	if (interpret->get_error_count() == 0) check_copied();
	if (interpret->get_error_count() == 0) check_inlined();
	find_text_procedures();
	for (int line : memory_lines)
		if (!used_lines.count(line) && !interpret->isError()) interpret->report_warning(NULL, "Memory can't be printed, there is no code on line %d\n", line);

	return program;
}

void BytecodeBuilder::find_text_procedures() {
	if (program.join_procedure < 0) return;
	for (int i = 1; i < (int)program.procedures.size(); i++) {
		auto procedure = program.procedures[i].procedure;
		if (procedure == NULL || procedure->name == NULL || strcmp(procedure->token->file_name, prelude->token->file_name) != 0) continue;
		auto& name = program.procedures[i].name;
		if (name == "concat" && program.procedures[i].parameter_count == 2) program.concat_procedure = i;
		if (name == "concat" || name == "join" || name == "to_string") program.text_procedures.insert(i);
	}
}

//The program starts in procedure start in prelude, it calls main
bool BytecodeBuilder::find_entry_points(AST_Block* main_block) {
	auto find_procedure = [&](AST_Block* block, const char* name) {
		AST_Procedure* found = NULL;
		for (auto it : block->expressions) {
			if (it->type != AST_DECLARATION || ((AST_Declaration*)it)->ident->name->value != name) continue;
			auto value = ((AST_Declaration*)it)->value;
			if (value == NULL || value->type != AST_PROCEDURE) continue;
			if (found != NULL) interpret->fail(it->token, "Procedure %s is already defined", name);
			found = (AST_Procedure*)value;
			if (!types->parameters(found).empty()) interpret->fail(it->token, "Procedure %s can't have parameters", name);
		}
		if (found == NULL) interpret->fail(block->token, "Procedure %s not found", name);
		return procedure_index(found);
	};

	try {
		program.main_procedure = find_procedure(main_block, "main");
		program.start_procedure = find_procedure(prelude, "start");
	}
	catch (CompileError&) {
		return false;
	}
	return true;
}

int BytecodeBuilder::procedure_index(AST_Procedure* procedure) {
	auto found = procedure_indexes.find(procedure);
	if (found != procedure_indexes.end()) return found->second;

	int index = (int)program.procedures.size();
	program.procedures.emplace_back();
	program.procedures[index].procedure = procedure;
	program.procedures[index].name = procedure->name != NULL ? procedure->name->value : "operator";
	program.procedures[index].is_runtime = is_in_runtime(procedure->token);
	procedure_indexes[procedure] = index;
	return index;
}

//Code behind it never runs
static bool ends_with_jump(AST_Block* block) {
	if (block->expressions.empty()) return false;
	int type = block->expressions.back()->type;
	return type == AST_RETURN || type == AST_JUMP;
}

//Procedure with result must have return on every way. It's called when the body is finished, so there is no #if in blocks
void BytecodeBuilder::check_return(AST_Procedure* procedure, int errors) {
	if (interpret->get_error_count() != errors || always_ends(procedure->body)) return;
	if (procedure->name != NULL) interpret->report_error(procedure->name, "Procedure '%s' can end without return", procedure->name->value.c_str());
	else interpret->report_error(procedure->token, "Procedure can end without return");
}

//break of this loop, not of the loops inside
static bool has_break(AST_Expression* expression) {
	switch (expression->type) {
	case AST_BLOCK_CALL: return (((AST_BlockCall*)expression)->body->flags & AST_BLOCK_FLAG_BELOW) && has_break(((AST_BlockCall*)expression)->body);
	case AST_JUMP:	return ((AST_Jump*)expression)->is_break && ((AST_Jump*)expression)->name == NULL;
	case AST_BLOCK:
		for (auto it : ((AST_Block*)expression)->expressions) if (has_break(it)) return true;
		return false;
	case AST_CONDITION: {
		auto condition = (AST_Condition*)expression;
		return has_break(condition->body_pass) || (condition->body_fail != NULL && has_break(condition->body_fail));
	}
	}
	return false;
}

//Code behind it can't run. is_complete is for the last case of switch #complete, it doesn't need else
bool BytecodeBuilder::always_ends(AST_Expression* expression, bool is_complete) {
	long long value;
	switch (expression->type) {
	case AST_STORED: return ((AST_Stored*)expression)->kind == STORED_ERROR;
	case AST_RETURN:
	case AST_JUMP:	return true;
	case AST_BLOCK:
		for (auto it : ((AST_Block*)expression)->expressions) if (always_ends(it, expression->flags & AST_BLOCK_FLAG_COMPLETE)) return true;
		return false;
	case AST_CONDITION: {
		auto condition = (AST_Condition*)expression;
		if (condition->flags & AST_CONDITION_FLAG_STATIC) return true;
		if (!always_ends(condition->body_pass)) return false;
		return condition->body_fail != NULL ? always_ends(condition->body_fail, is_complete) : is_complete;
	}
	case AST_BLOCK_CALL: return (((AST_BlockCall*)expression)->body->flags & AST_BLOCK_FLAG_BELOW) && always_ends(((AST_BlockCall*)expression)->body);
	case AST_WHILE: //while true { }
		return types->const_int(((AST_While*)expression)->condition, &value) && value != 0 && !has_break(((AST_While*)expression)->block);
	case AST_UNARYOP: { //exit(1) and assert(false)
		auto call = (AST_Unary*)expression;
		if (call->operation != UNOP_CALL || call->left->type != AST_IDENT) return false;
		auto& name = ((AST_Ident*)call->left)->name->value;
		if (name == "exit" || name == "ExitProcess") return true;
		if (name != "assert" || call->arguments->expressions.empty()) return false;
		return types->const_int(call->arguments->expressions[0], &value) && value == 0;
	}
	}
	return false;
}

void BytecodeBuilder::build_procedures() {
	for (; built_procedures < (int)program.procedures.size() && interpret->get_error_count() < 20; built_procedures++) build_procedure(built_procedures);
}

void BytecodeBuilder::build_procedure(int index) {
	auto& code = program.procedures[index];
	auto procedure = code.procedure;

	current = index;
	next_register = 0;
	next_memory = 0;
	last_line = -1;
	where = procedure != NULL ? procedure->token : NULL;
	caller = NULL;
	is_stopped = false;
	code.address = (int)program.code.size();
	for (auto& it : program.exports) if (it.index == index && it.called != index) return build_export(it);

	try {
		if (procedure->body == NULL) interpret->fail(procedure->token, "Procedure '%s' has no body", code.name.c_str());

		auto params = types->parameters(procedure);
		code.parameter_count = (int)params.size();
		new_register(code.parameter_count); //caller fills these

		for (int i = 0; i < code.parameter_count; i++) {
			AST_Type* type = types->type_of_declaration(params[i]);
			code.is_address.push_back(types->is_aggregate(type));
			if (!types->is_aggregate(type) && !interpret->is_address_taken(params[i]->ident->name)) {
				variables[params[i]] = { STORAGE_REGISTER, i, current };
				add_variable_info(params[i], type, variables[params[i]]);
			}
			else {
				store(new_variable(params[i], type), i); //procedure has its own copy
				set_variable_ready(params[i]);
			}
		}
		types->return_types(procedure);
	}
	catch (CompileError&) {
		return;
	}

	types->expand_conditions(procedure->body);
	check_redefinition(procedure->body);
	scopes.assign(1, {});
	int errors = interpret->get_error_count();
	owned_by_block.clear();
	for (auto it : types->parameters(procedure)) own(it);
	build_statements(procedure->body);
	if (!ends_with_jump(procedure->body)) run_defers(0);
	scopes.clear();

	bool returns = procedure->returnType != NULL;
	try { returns = !types->return_types(procedure).empty(); }
	catch (CompileError&) {}

	if (returns) {
		check_return(procedure, errors);
		emit(OP_NO_RETURN, -1, -1, -1, index);
	}
	else {
		if (memory_at_end && index == program.main_procedure) emit(OP_MEMORY, -1);
		emit(OP_RETURN, -1, -1, 0);
	}
	close_variables(0);
}

// ---------------------------------------------------------------- statements

void BytecodeBuilder::check_redefinition(AST_Block* block) {
	set<string> names;
	auto check = [&](AST_Declaration* declaration) {
		auto& name = declaration->ident->name->value;
		if (!names.insert(name).second) {
			interpret->report_error(declaration->token, "'%s' is already defined in this block", name.c_str());
			declaration->failed = true;
		}
	};

	for (auto it : block->expressions) {
		if (it->type != AST_DECLARATION) continue;
		auto declaration = (AST_Declaration*)it;
		if (declaration->param_list != NULL) {
			for (auto item : declaration->param_list->expressions) check((AST_Declaration*)item);
		}
		else if (declaration->value == NULL || declaration->value->type != AST_PROCEDURE) check(declaration); //procedures can be overloaded
	}
}

//Code outside of procedures runs only once, when the module is imported for the first time
void BytecodeBuilder::build_module(AST_Block* block) {
	if (!built_modules.insert(block).second) return;
	types->expand_conditions(block);
	check_redefinition(block);
	build_statements(block);
}

void BytecodeBuilder::build_block(AST_Block* block) {
	int saved_register = next_register;
	int saved_memory = next_memory;
	size_t saved_variables = program.procedures[current].variables.size();
	vector<AST_Declaration*> owned;
	owned.swap(owned_by_block);

	types->expand_conditions(block);
	check_redefinition(block);
	scopes.emplace_back();
	for (auto it : owned) own(it);
	int errors = interpret->get_error_count();
	build_statements(block);
	if ((block->flags & AST_BLOCK_FLAG_SWITCH) && interpret->get_error_count() == errors) check_cases(block);
	if (!ends_with_jump(block)) run_defers(scopes.size() - 1);
	scopes.pop_back();
	close_variables(saved_variables);

	next_register = saved_register;
	next_memory = saved_memory;
}

void BytecodeBuilder::build_statements(AST_Block* block) {
	for (auto it : block->expressions) {
		int saved_register = next_register;
		int saved_memory = next_memory;
		size_t saved_variables = program.procedures[current].variables.size();

		try {
			build_statement(it);
		}
		catch (CompileError&) { //continue with next statement, so we can report more errors at once
			if (it->type == AST_DECLARATION) ((AST_Declaration*)it)->failed = true;
		}
		if (is_stopped) return;

		if (it->type != AST_DECLARATION) {
			close_variables(saved_variables);
			next_register = saved_register;
			next_memory = saved_memory;
		}
	}
}

static bool has_effect(AST_Expression* expression) {
	if (expression->type == AST_UNARYOP) {
		int operation = ((AST_Unary*)expression)->operation;
		return operation == UNOP_CALL || operation == UNOP_INCREMENT || operation == UNOP_DECREMENT;
	}
	if (expression->type == AST_BINARY) return ((AST_Binary*)expression)->operation == BINOP_ASIGN || assigned_operation(((AST_Binary*)expression)->operation) != 0;
	return expression->type == AST_STORED;
}

void BytecodeBuilder::build_statement(AST_Expression* expression) {
	if (expression->token != NULL) {
		where = expression->token;
		bool is_code = expression->type != AST_DECLARATION || !(expression->flags & AST_DECLARATION_FLAG_CONSTANT);
		if (!memory_lines.empty() && caller == NULL && is_code && expression->type != AST_BLOCK) print_memory_on_line(where);
	}

	switch (expression->type) {
	case AST_BLOCK:			build_block((AST_Block*)expression); return;
	case AST_DECLARATION:	build_declaration((AST_Declaration*)expression); return;
	case AST_CONDITION:		build_condition((AST_Condition*)expression); return;
	case AST_WHILE:			build_while((AST_While*)expression); return;
	case AST_FOR:			build_for((AST_For*)expression); return;
	case AST_RETURN:		build_return((AST_Return*)expression); return;
	case AST_BLOCK_CALL:	build_block_call((AST_BlockCall*)expression); return;
	case AST_DEFER:			build_defer((AST_Defer*)expression); return;
	case AST_JUMP:			build_jump((AST_Jump*)expression); return;
	case AST_ASM:			build_asm((AST_Asm*)expression); return;
	case AST_STORED:
		if (((AST_Stored*)expression)->kind == STORED_ASSERT) build_assert((AST_Stored*)expression);
		else build_error((AST_Stored*)expression);
		return;
	case AST_OPERATOR:
	case AST_DIRECTIVE:		return;
	}
	if (expression->type == AST_UNARYOP) ((AST_Unary*)expression)->used_values = 0;
	auto block = types->find_block(expression);
	if (block != NULL) { build_given_block((AST_Unary*)expression, block); return; }
	build_expression(expression);
	if (!has_effect(expression)) interpret->fail(expression->token, "This does nothing, its value isn't used");
}

//#assert with #run, nothing from it is in the code. Also the values in its text can be from #run
void BytecodeBuilder::build_assert(AST_Stored* check) {
	auto value = (AST_Stored*)check->value;
	AST_Type* type = types->type_of(value->value);
	if (!types->is_integer(type) && !types->is_basic(type, AST_Type_bool)) interpret->fail(check->token, "Type '%s' can't be used as condition", types->type_to_string(type).c_str());
	add_run(value);

	auto error = (AST_Stored*)check->arguments[0];
	auto prepare = [&](AST_Expression*& it) {
		if (types->when_known(it) != 2) return;
		auto run = interpret->create<AST_Stored>(it->token, it->scope);
		run->value = it;
		add_run(run);
		it = run;
	};
	prepare(error->value);
	for (auto& it : error->arguments) prepare(it);
	asserts.push_back(check);
}

//Values of all #run are ready
void BytecodeBuilder::check_asserts() {
	for (auto check : asserts) {
		if (runs[((AST_Stored*)check->value)->index].number != 0) continue;
		auto error = (AST_Stored*)check->arguments[0];
		auto set_value = [&](AST_Expression* it) {
			if (it->type != AST_STORED || ((AST_Stored*)it)->index < 0) return;
			auto stored = (AST_Stored*)it;
			auto& run = runs[stored->index];
			stored->is_known = true;
			stored->number = run.number;
			if (run.kind != CONSTANT_STRING) return;
			auto text = (const StringValue*)(uintptr_t)run.number;
			if (text != NULL) stored->text.assign(text->data, (size_t)text->count);
		};
		set_value(error->value);
		for (auto it : error->arguments) set_value(it);
		try {
			build_error(error);
		}
		catch (CompileError&) {} //already reported
	}
}

//#compile_error is reported on the call which isn't in generic procedure, there was the type chosen
void BytecodeBuilder::build_error(AST_Stored* error) {
	string text = types->error_text(error);
	Token* place = error->token;
	for (auto it = types->procedure_around(error->scope); it != NULL; it = types->procedure_around(it->used_in != NULL ? it->used_in->body : NULL)) place = it->used_at;
	for (AST_Block* it = error->scope; it != NULL; it = it->scope) if (it->belongs_to_procedure != NULL) is_stopped = true;
	interpret->report_error(place, "%s", text.c_str());
	if (place != error->token) interpret->report_info(error->token, "#%s is here", TypeResolver::error_name(error));
	throw CompileError();
}

//Variables are copied to registers in one row, the changed ones are first and they are copied back
void BytecodeBuilder::build_asm(AST_Asm* code) {
	if (interpret->target == NULL) interpret->fail(code->token, "#asm can't be used with --memory");

	struct Used {
		AST_Declaration* declaration;
		AST_Ident* ident;
		bool is_address;
	};
	vector<Used> used;
	vector<AsmEncoder::Variable> names;
	vector<ValueKind> kinds;
	for (auto& instruction : code->code) for (auto& operand : instruction.operands) for (auto& it : operand.names) {
		long long number;
		if (!types->const_int(code->variables[it.first], &number))
			interpret->fail(code->variables[it.first]->token, "Only constant can be in address, load the variable to register first");
	}
	for (size_t i = 0; i < code->variables.size(); i++) {
		auto ident = (AST_Ident*)code->variables[i];
		auto& name = ident->name->value;
		AsmEncoder::Variable variable;
		AST_Type* type = types->type_of(ident);
		variable.is_number = types->const_int(ident, &variable.number);
		auto declaration = types->find_declaration(name, ident->scope);
		if (variable.is_number && !code->addresses[i]) {
			names.push_back(variable);
			continue;
		}
		if ((declaration->flags & (AST_DECLARATION_FLAG_CONSTANT | DECLARATION_IS_GENERIC_TYPE_DEFINTION)) || (declaration->value != NULL && declaration->value->type == AST_PROCEDURE))
			interpret->fail(ident->name, "'%s' can't be used in #asm, only variables and integer constants", name.c_str());
		if (!code->addresses[i] && types->is_aggregate(type))
			interpret->fail(ident->name, "'%s' of type '%s' is too big for register, use its address: %s, %s", name.c_str(), types->type_to_string(type).c_str(), is_arm(interpret->target) ? "adr x0" : "lea rax", name.c_str());

		for (size_t q = 0; q < used.size(); q++) {
			if (used[q].declaration != declaration) continue;
			if (used[q].is_address != code->addresses[i]) interpret->fail(ident->name, "'%s' is used with %s, so in this #asm work with it only by its address", name.c_str(), is_arm(interpret->target) ? "adr" : "lea");
			variable.slot = (int)q;
		}
		if (variable.slot < 0) {
			variable.slot = (int)used.size();
			used.push_back({ declaration, ident, code->addresses[i] });
			kinds.push_back(code->addresses[i] ? KIND_POINTER : kind_of(type));
		}
		variable.size = kind_size(kinds[variable.slot]);
		names.push_back(variable);
	}

	auto result = is_arm(interpret->target) ? Arm64Encoder(interpret, names).encode(code) : AsmEncoder(interpret, names).encode(code);
	vector<int> order;
	vector<int> positions(used.size());
	result.written.resize(used.size());
	for (bool written : { true, false }) {
		for (size_t i = 0; i < used.size(); i++) {
			if (result.written[i] != written) continue;
			positions[i] = (int)order.size();
			order.push_back((int)i);
			result.kinds.push_back(kinds[i]);
		}
		if (written) result.result_count = (int)order.size();
	}
	for (auto& it : result.places) it.slot = positions[it.slot];

	int count = (int)order.size();
	int first = new_register(max(count, 1));
	vector<Place> places;
	for (int i = 0; i < count; i++) {
		auto& it = used[order[i]];
		places.push_back(place_of(it.ident));
		int value = places[i].address;
		if (!it.is_address) value = load(places[i]);
		emit(OP_MOVE, first + i, value);
	}
	where = code->token;
	emit(OP_ASM, first, first, count, (long long)program.asms.size());
	for (int i = 0; i < result.result_count; i++) store(places[i], first + i);
	program.asms.push_back(result);
}

void BytecodeBuilder::build_declaration(AST_Declaration* declaration) {
	if (declaration->failed) throw CompileError();
	if (declaration->flags & DECLARATION_IS_GENERIC_TYPE_DEFINTION) return; //for type: membersof(Type)

	if (declaration->ident != NULL && declaration->ident->name->type == TOKEN_KEYWORD_SWITCH) types->type_of_declaration(declaration); //it changes the value to address
	auto value = declaration->value;

	if (declaration->param_list != NULL) {
		build_param_list(declaration);
		return;
	}

	if (value != NULL && value->type == AST_DIRECTIVE) {
		auto directive = (AST_Directive*)value;
		if (declaration->scope == prelude && directive->directive_type != AST_DIRECTIVE_TYPE_PROGRAM) prelude_modules.insert(directive->module);
		build_module(directive->module);
		return;
	}

	if (value != NULL && value->type == AST_PROCEDURE) {
		auto procedure = (AST_Procedure*)value;
		if (declaration->scope == prelude || (runtime != NULL && declaration->scope == runtime) || prelude_modules.count(declaration->scope)) return; //only used procedures are built
		if (procedure->body != NULL && !(procedure->flags & (AST_PROCEDURE_FLAG_GENERIC | AST_PROCEDURE_FLAG_BLOCK | AST_PROCEDURE_FLAG_EXPAND | AST_PROCEDURE_FLAG_INTRINSIC | AST_PROCEDURE_FLAG_FOREIGN)))
			procedure_index(procedure);
		return;
	}

	if (declaration->flags & AST_DECLARATION_FLAG_CONSTANT) { //constants are placed directly where they are used
		if (types->generic_struct(value) != NULL) return; //it's checked for the used types
		AST_Type* type = types->static_type(value);
		if (type != NULL) {
			types->size_of(type); //check of members
			return;
		}
		if (value->type == AST_IDENT) {
			auto target = types->find_declaration(((AST_Ident*)value)->name->value, value->scope);
			if (target != NULL && target->value != NULL && target->value->type == AST_PROCEDURE) return; //other name of procedure
		}
		type = types->type_of_declaration(declaration);
		if (!types->is_constant(value)) interpret->fail(value->token, "You must pass only constant values to constant declaration");
		if (types->can_convert_alone(types->type_of(value), type, value) == CONVERSION_NONE)
			interpret->fail(value->token, "Value can't be converted to '%s'", types->type_to_string(type).c_str());
		if (types->is_stored_list(value)) add_run((AST_Stored*)value); //values are checked also when nobody uses it
		if (program.with_variables) show_constant(declaration, type);
		return;
	}

	AST_Type* type = types->type_of_declaration(declaration);
	if (value != NULL) value = list_of(value, type);

	auto place = new_variable(declaration, type);
	auto variable = variables[declaration];
	variables.erase(declaration); //variable is not visible in its own value

	//temporary values are not needed after the declaration
	int saved_register = next_register;
	int saved_memory = next_memory;

	if (value != NULL && !(value->type == AST_BLOCK && (value->flags & AST_BLOCK_FLAG_LIST))) {
		check_view(value, type);
		store(place, build_value(value, type));
	}
	else if (types->is_aggregate(type)) {
		int address = load(place);
		emit(OP_ZERO, address, -1, -1, types->size_of(type));
		if (value != NULL) build_list((AST_Block*)value, type, address, 0);
		else if (types->has_defaults(type)) build_defaults(type, address, 0);
	}
	else {
		if (value != NULL) interpret->fail(value->token, "List of values can be used only for array or struct");
		if (types->is_basic(type, AST_Type_definition)) store(place, constant_type(interpret->type_void));
		else store(place, types->is_basic(type, AST_Type_string) ? constant_string("") : constant(0));
	}

	next_register = saved_register;
	next_memory = saved_memory;
	variables[declaration] = variable;
	set_variable_ready(declaration);
	own(declaration);
}

//Constant has no place in the program, so debugger gets copy of the value
void BytecodeBuilder::show_constant(AST_Declaration* declaration, AST_Type* type) {
	const int MAX_SIZE = 4096;	//the copy is on the stack
	if (caller != NULL || (declaration->scope->flags & AST_BLOCK_FLAG_MAIN_BLOCK) || types->size_of(type) > MAX_SIZE) return;
	auto place = new_variable(declaration, type);
	variables.erase(declaration);
	int saved_register = next_register;
	int saved_memory = next_memory;
	store(place, build_value(declaration->value, type));
	next_register = saved_register;
	next_memory = saved_memory;
	set_variable_ready(declaration);
}

// a, b := call();
void BytecodeBuilder::build_param_list(AST_Declaration* declaration) {
	auto& items = declaration->param_list->expressions;
	if (declaration->flags & AST_DECLARATION_FLAG_CONSTANT) interpret->fail(declaration->token, "More values can't be constant, use ':=' instead of '::'");

	vector<Place> places;
	vector<Variable> created;
	for (auto it : items) {
		auto item = (AST_Declaration*)it;
		places.push_back(new_variable(item, types->type_of_declaration(item)));
		created.push_back(variables[item]);
		variables.erase(item);
	}

	int saved_register = next_register;
	int saved_memory = next_memory;

	if (declaration->value->type == AST_PARAMLIST) {
		auto& values = ((AST_ParamList*)declaration->value)->expressions;
		for (size_t i = 0; i < values.size(); i++) {
			AST_Type* type = types->type_of_declaration((AST_Declaration*)items[i]);
			store(places[i], types->needs_copy(type) ? build_value(values[i], type) : build_expression(values[i]));
		}
	}
	else {
		if (declaration->value->type == AST_UNARYOP) ((AST_Unary*)declaration->value)->used_values = (int)items.size();
		stored_value = declaration->value;
		int first = build_expression(declaration->value);
		for (size_t i = 0; i < items.size(); i++) store(places[i], first + (int)i);
	}

	next_register = saved_register;
	next_memory = saved_memory;
	for (size_t i = 0; i < items.size(); i++) {
		variables[(AST_Declaration*)items[i]] = created[i];
		set_variable_ready((AST_Declaration*)items[i]);
		own((AST_Declaration*)items[i]);
	}
}

// { 1, 2, 3 } to memory which is already filled with zeros
void BytecodeBuilder::build_list(AST_Block* list, AST_Type* type, int address, long long offset) {
	auto& values = list->expressions;
	if (types->is_view(type)) {
		if (!values.empty()) interpret->fail(list->token, "'%s' has no memory for values, save them to array with size first", types->type_to_string(type).c_str());
		return;
	}
	Place place;
	place.address = address;
	if (type->kind == AST_TYPE_ARRAY) {
		long long count = ((AST_Array*)type)->count;
		if (!list->names.empty()) interpret->fail(list->names[0], "Values of array can't have names");
		if ((long long)values.size() > count) interpret->fail(list->token, "Too many values, '%s' has only %d", types->type_to_string(type).c_str(), (int)count);
		place.type = ((AST_Array*)type)->element;
		for (size_t i = 0; i < values.size(); i++) {
			place.offset = offset + (long long)i * types->size_of(place.type);
			build_member(place, values[i]);
		}
		if ((long long)values.size() < count && types->has_defaults(type)) build_defaults(type, address, offset, (long long)values.size());
		return;
	}
	if (type->kind != AST_TYPE_STRUCT) interpret->fail(list->token, "List of values can be used only for array or struct");

	vector<AST_Expression*> members;
	types->arrange_list(list, (AST_Struct*)type, members, true);
	for (size_t i = 0; i < members.size(); i++) {
		auto member = (AST_Declaration*)((AST_Struct*)type)->members->expressions[i];
		place.type = types->type_of_declaration(member);
		place.offset = offset + member->offset;
		if (members[i] != NULL) build_member(place, members[i]);
		else if (member->value != NULL) { SameLine line(this); build_member(place, member->value); }
		else if (types->has_defaults(place.type)) build_defaults(place.type, address, place.offset);
	}
}

//List in View { 1, 2 } can be built directly to the place, when it's place for the same type
AST_Expression* BytecodeBuilder::list_of(AST_Expression* value, AST_Type* type) {
	return types->is_typed_list(value) && types->same_type(types->type_of(value), type) ? ((AST_Cast*)value)->cast_expression : value;
}

void BytecodeBuilder::build_member(const Place& place, AST_Expression* value) {
	value = list_of(value, place.type);
	if (types->is_list(value)) return build_list((AST_Block*)value, place.type, place.address, place.offset);
	check_view(value, place.type);
	store(place, build_value(value, place.type));
}

void BytecodeBuilder::build_defaults(AST_Type* type, int address, long long offset, long long first) {
	if (type->kind == AST_TYPE_STRUCT) {
		for (auto it : ((AST_Struct*)type)->members->expressions) {
			auto member = (AST_Declaration*)it;
			Place place;
			place.type = types->type_of_declaration(member);
			place.address = address;
			place.offset = offset + member->offset;
			if (member->value != NULL) { SameLine line(this); build_member(place, member->value); }
			else if (types->has_defaults(place.type)) build_defaults(place.type, address, place.offset);
		}
		return;
	}

	//for position: first..count - 1 { }
	AST_Type* element = ((AST_Array*)type)->element;
	int size = types->size_of(element);
	int position = new_register();
	emit(OP_MOVE, position, constant(first));
	int start = (int)program.code.size();
	int pass = new_register();
	emit_typed(TYPED_LT, KIND_S64, pass, position, constant(((AST_Array*)type)->count));
	int jump_to_end = emit(OP_JUMP_IF_NOT, -1, pass);
	int place = new_register();
	emit(OP_OFFSET, place, address, constant(1), offset);
	emit(OP_OFFSET, place, place, position, size);
	build_defaults(element, place, 0);
	emit_typed(TYPED_ADD, KIND_S64, position, position, constant(1));
	emit(OP_JUMP, -1, -1, -1, start);
	set_jump(jump_to_end);
}

int BytecodeBuilder::build_variant(AST_Type* type, AST_Declaration* member, AST_Expression* value) {
	int size = types->size_of(type);
	Place place;
	place.type = ((AST_Struct*)type)->tag;
	place.address = new_register();
	emit(OP_LOCAL_ADDRESS, place.address, -1, -1, new_memory(size));
	emit(OP_ZERO, place.address, -1, -1, size);
	store(place, constant(member->enum_value));
	if (value != NULL) {
		Place inside = place;
		inside.type = types->type_of_declaration(member);
		inside.offset = member->offset;
		build_member(inside, value);
	}
	return place.address;
}

int BytecodeBuilder::load_tag(int address, AST_Type* type) {
	if (type->kind != AST_TYPE_VARIANT) return -1;
	types->size_of(type); //values must be ready
	Place place;
	place.type = ((AST_Struct*)type)->tag;
	place.address = address;
	return load(place);
}

int BytecodeBuilder::jump_if_other(int tag, AST_Declaration* member, AST_Type* type) {
	if (type->kind != AST_TYPE_VARIANT) return -1;
	return emit(OP_JUMP_IF_NOT, -1, build_operation(BINOP_ISEQUAL, tag, constant(member->enum_value), ((AST_Struct*)type)->tag));
}

int BytecodeBuilder::build_list_value(AST_Block* list, AST_Type* type) {
	where = list->token;
	bool is_view = types->is_view(type);
	AST_Type* memory = is_view && !list->expressions.empty() ? types->make_array(((AST_Array*)type)->element, (long long)list->expressions.size()) : type;
	if (!types->is_aggregate(memory) || memory->kind == AST_TYPE_UNION || memory->kind == AST_TYPE_VARIANT) interpret->fail(list->token, "List of values can be used only for array or struct");

	int size = types->size_of(memory);
	int address = new_register();
	emit(OP_LOCAL_ADDRESS, address, -1, -1, new_memory(size));
	emit(OP_ZERO, address, -1, -1, size);
	build_list(list, memory, address, 0);
	return memory != type ? build_view(address, memory) : address;
}

//membersof(Color) as value
int BytecodeBuilder::build_enum_values(AST_Array* type) {
	int size = types->size_of(type->element);
	int address = new_register();
	emit(OP_LOCAL_ADDRESS, address, -1, -1, new_memory(types->size_of(type)));
	Place place;
	place.type = type->element;
	place.address = address;
	for (auto it : ((AST_Enum*)type->element)->members->expressions) {
		store(place, constant(((AST_Declaration*)it)->enum_value));
		place.offset += size;
	}
	return address;
}

//Branches are converted directly to the type, so 0.1 for f64 has the full precision
int BytecodeBuilder::build_choice(AST_Condition* condition, AST_Type* type) {
	int result = new_register();
	int jump_to_else = emit(OP_JUMP_IF_NOT, -1, build_truth(condition->condition));
	emit(OP_MOVE, result, build_value(condition->body_pass, type));
	int jump_to_end = emit(OP_JUMP, -1);
	set_jump(jump_to_else);
	emit(OP_MOVE, result, build_value(condition->body_fail, type));
	set_jump(jump_to_end);
	return result;
}

//Both ends are included as in for, so a[2..1] is empty
int BytecodeBuilder::build_part(AST_Array* index) {
	auto range = (AST_Range*)index->size;
	AST_Type* type = types->type_of(index->point_to);
	bool is_text = types->is_basic(type, AST_Type_string);
	bool is_view = types->is_view(type) || is_text; //string points to the same memory
	for (auto it : { range->from, range->to })
		if (it != NULL && !types->is_integer(types->type_of(it))) interpret->fail(it->token, "Index must be integer");

	long long first = 0, last = 0;
	if (types->is_fixed_array(type)) {
		long long count = ((AST_Array*)type)->count;
		bool is_known = (range->from == NULL || types->const_int(range->from, &first)) && (range->to == NULL || types->const_int(range->to, &last));
		if (range->to == NULL) last = count - 1;
		if (is_known && first <= last && (first < 0 || last >= count))
			interpret->fail(range->token, "Index %lld is out of array with %lld elements", first < 0 ? first : last, count);
	}

	int whole = new_register();
	emit(OP_MOVE, whole, build_expression(index->point_to));
	int from = new_register();
	emit(OP_MOVE, from, range->from != NULL ? build_value(range->from, interpret->type_s64) : constant(0));
	int count = -1;
	if (is_view) {
		count = new_register();
		emit_typed(TYPED_LOAD, KIND_S64, count, whole, -1, is_text ? (long long)offsetof(StringValue, count) : VIEW_COUNT);
	}
	else if (types->is_fixed_array(type)) count = constant(((AST_Array*)type)->count);

	int to = new_register();
	if (range->to != NULL) emit(OP_MOVE, to, build_value(range->to, interpret->type_s64));
	else emit_typed(TYPED_SUB, KIND_S64, to, count, constant(1));
	where = index->token;

	int size = new_register();
	emit(OP_MOVE, size, constant(0));
	int pass = new_register();
	emit_typed(TYPED_LE, KIND_S64, pass, from, to);
	int jump_to_end = emit(OP_JUMP_IF_NOT, -1, pass);
	if (count >= 0) {
		bool in_register = is_view;
		long long known = is_text ? 0 : is_view ? 1 : ((AST_Array*)type)->count;
		check_index(from, in_register ? count : -1, known);
		check_index(to, in_register ? count : -1, known);
	}
	emit_typed(TYPED_SUB, KIND_S64, size, to, from);
	emit_typed(TYPED_ADD, KIND_S64, size, size, constant(1));
	set_jump(jump_to_end);

	int data = whole;
	if (is_view) {
		data = new_register();
		emit_typed(TYPED_LOAD, KIND_POINTER, data, whole);
	}
	int start = new_register();
	emit(OP_OFFSET, start, data, from, types->size_of(((AST_Array*)types->type_of(index))->element));
	int view = new_register();
	emit(OP_LOCAL_ADDRESS, view, -1, -1, new_memory(VIEW_SIZE));
	emit_typed(TYPED_STORE, KIND_POINTER, view, start);
	emit_typed(TYPED_STORE, KIND_S64, view, size, -1, VIEW_COUNT);
	return view;
}

//The same value can't be in switch twice, the second one would never run
void BytecodeBuilder::check_cases(AST_Block* block) {
	set<string> used;
	vector<pair<long long, long long>> ranges;	//constants from all cases
	AST_Type* type = types->type_of_declaration((AST_Declaration*)block->expressions[0]);
	auto variant = types->variant_type(type); //enum with values
	if (variant != NULL) type = variant->tag;
	bool is_enum = type->kind == AST_TYPE_ENUM;
	types->size_of(type); //values of the enum must be ready
	bool is_signed = types->is_signed(type);
	auto is_inside = [&](long long value, const pair<long long, long long>& range) {
		if (is_signed) return range.first <= value && value <= range.second;
		return (unsigned long long)range.first <= (unsigned long long)value && (unsigned long long)value <= (unsigned long long)range.second;
	};
	//Number without name would never be there, it must be written as cast(Color) 10
	auto add_range = [&](AST_Expression* value, long long from, long long to) {
		ranges.push_back({ from, to });
		if (!is_enum || types->type_of(value)->kind == AST_TYPE_ENUM) return;
		for (auto member : ((AST_Enum*)type)->members->expressions) if (is_inside(((AST_Declaration*)member)->enum_value, ranges.back())) return;
		string text = to_string(from) + (from == to ? "" : ".." + to_string(to));
		interpret->report_error(value->token, "'%s' is not value of the enum", text.c_str());
	};
	auto fail_case = [&](AST_Expression* value) {
		interpret->report_error(value->token, "Only name of the value can be in this case, for example .%s", ((AST_Declaration*)variant->members->expressions[0])->ident->name->value.c_str());
	};
	function<void(AST_Expression*)> check = [&](AST_Expression* condition) {
		auto binary = (AST_Binary*)condition;
		if (binary->operation == BINOP_LOGIC_OR) {
			check(binary->left);
			check(binary->right);
		}
		if (binary->operation == BINOP_LOGIC_AND && variant != NULL) return fail_case(((AST_Binary*)binary->left)->right);
		if (binary->operation == BINOP_LOGIC_AND) { //range
			long long from, to;
			if (types->const_int(((AST_Binary*)binary->left)->right, &from) && types->const_int(((AST_Binary*)binary->right)->right, &to)) add_range(((AST_Binary*)binary->left)->right, from, to);
		}
		if (binary->operation != BINOP_ISEQUAL) return;

		auto value = binary->right;
		long long number;
		string key;
		auto tested = types->tested_variant(binary);
		if (tested != NULL) {
			key = to_string(tested->enum_value);
			ranges.push_back({ tested->enum_value, tested->enum_value });
		}
		else if (variant != NULL) return fail_case(value);
		else if (value->type == AST_LITERAL && ((AST_Literal*)value)->value_type == LITERAL_STRING) key = "\"" + ((AST_Literal*)value)->string_value;
		else if (types->is_integer(types->type_of(value)) && types->const_int(value, &number)) {
			key = to_string(number);
			add_range(value, number, number);
		}
		else return;
		if (!used.insert(key).second) interpret->report_error(binary->token, "This value is already in the switch");
	};

	//case .Circle, .Square size { }, both must have the same type
	function<void(AST_Binary*, AST_Declaration*)> check_same = [&](AST_Binary* binary, AST_Declaration* first) {
		if (binary->operation == BINOP_LOGIC_OR) {
			check_same((AST_Binary*)binary->left, first);
			check_same((AST_Binary*)binary->right, first);
			return;
		}
		auto member = types->tested_variant(binary);
		if (member == NULL || (member->assigmet_type != NULL && types->same_type(types->type_of_declaration(member), types->type_of_declaration(first)))) return;
		interpret->report_error(binary->token, "'%s' and '%s' have different types of value, so they can't have one variable", first->ident->name->value.c_str(), member->ident->name->value.c_str());
	};
	auto check_variable = [&](AST_Condition* condition) {
		auto& body = ((AST_Block*)condition->body_pass)->expressions;
		if (variant == NULL || body.empty() || body[0]->type != AST_DECLARATION) return;
		auto value = ((AST_Declaration*)body[0])->value;
		if (value != NULL && value->type == AST_UNARYOP && ((AST_Unary*)value)->operation == UNOP_REF) value = ((AST_Unary*)value)->left;
		if (value == NULL || value->type != AST_BINARY || !(value->flags & BINOP_FLAG_PAYLOAD)) return;
		check_same((AST_Binary*)condition->condition, types->find_member(variant, ((AST_Ident*)((AST_Binary*)value)->right)->name->value));
	};

	auto it = block->expressions.size() > 1 ? block->expressions[1] : NULL;
	while (it != NULL && it->type == AST_CONDITION) {
		check(((AST_Condition*)it)->condition);
		check_variable((AST_Condition*)it);
		it = ((AST_Condition*)it)->body_fail;
	}

	if (!(block->flags & AST_BLOCK_FLAG_COMPLETE)) return;
	if (!is_enum) interpret->fail(block->token, "#complete can be used only with enum, this is '%s'", types->type_to_string(type).c_str());

	string missing;
	for (auto member : ((AST_Enum*)type)->members->expressions) {
		long long value = ((AST_Declaration*)member)->enum_value;
		bool is_used = any_of(ranges.begin(), ranges.end(), [&](auto& range) { return is_inside(value, range); });
		if (!is_used) missing += (missing.empty() ? "" : ", ") + ((AST_Declaration*)member)->ident->name->value;
	}
	if (!missing.empty()) interpret->fail(block->token, "Switch doesn't have all values of the enum, missing: %s", missing.c_str());
}

void BytecodeBuilder::build_condition(AST_Condition* condition) {
	if (condition->flags & AST_CONDITION_FLAG_STATIC) { //only when it isn't directly in block: if x #if y { }
		auto branch = types->static_branch(condition);
		if (branch != NULL) build_block(branch);
		return;
	}

	int jump_to_else = emit(OP_JUMP_IF_NOT, -1, build_truth(condition->condition));

	auto build_branch = [&](AST_Expression* body) {
		if (body->type == AST_BLOCK) build_block((AST_Block*)body);
		else {
			scopes.emplace_back(); //if x defer y;
			build_statement(body);
			run_defers(scopes.size() - 1);
			scopes.pop_back();
		}
	};

	build_branch(condition->body_pass);
	if (condition->body_fail == NULL) {
		set_jump(jump_to_else);
		return;
	}

	int jump_to_end = emit(OP_JUMP, -1);
	set_jump(jump_to_else);
	build_branch(condition->body_fail);
	set_jump(jump_to_end);
}

void BytecodeBuilder::build_defer(AST_Defer* defer) {
	if (scopes.empty()) interpret->fail(defer->token, "defer can be used only in block");
	Deferred deferred = { defer->body, expansion };

	//Only check, here must be everything what it uses already declared. The code is placed to all ends of the block later
	int errors = interpret->get_error_count();
	size_t saved_code = program.code.size();
	size_t saved_variables = program.procedures[current].variables.size();
	int saved_line = last_line;
	build_deferred(deferred);
	program.code.resize(saved_code);
	program.procedures[current].variables.resize(saved_variables);
	last_line = saved_line;
	if (interpret->get_error_count() == errors) scopes.back().push_back(deferred);
}

void BytecodeBuilder::build_deferred(const Deferred& deferred) {
	if (deferred.owned != NULL) {
		if (find(returned_owners.begin(), returned_owners.end(), deferred.owned) != returned_owners.end()) return;
		auto place = place_of_variable(deferred.owned, deferred.owned->token);
		build_free(load(place), place.type);
		return;
	}
	auto saved_expansion = expansion;
	auto saved_defer_expansion = defer_expansion;
	bool saved_in_defer = in_defer;
	Token* saved_where = where;
	vector<shared_ptr<Loop>> saved_loops;
	saved_loops.swap(loops); //it can't jump out
	in_defer = true;
	expansion = defer_expansion = deferred.expansion;
	build_block(deferred.body);
	saved_loops.swap(loops);
	in_defer = saved_in_defer;
	defer_expansion = saved_defer_expansion;
	expansion = saved_expansion;
	where = saved_where;
}

//The last one is first
void BytecodeBuilder::run_defers(size_t first_scope) {
	for (size_t i = scopes.size(); i > first_scope; i--) {
		auto deferred = scopes[i - 1]; //building can add next scopes
		for (auto it = deferred.rbegin(); it != deferred.rend(); it++) build_deferred(*it);
	}
}

//for i: 0..5 { } is ended by break i
static bool is_loop_named(AST_Block* body, const string& name) {
	auto header = body->belongs_to_for != NULL ? body->belongs_to_for->header : body->belongs_to_header;
	if (header == NULL) return false;
	for (auto it : header->expressions) if (((AST_Declaration*)it)->ident->name->value == name) return true;
	return false;
}

void BytecodeBuilder::build_jump(AST_Jump* jump) {
	if (loops.empty()) interpret->fail(jump->token, "'%s' can be used only in loop", jump->is_break ? "break" : "continue");
	size_t index = loops.size();
	if (jump->name != NULL) {
		while (index > 0 && !is_loop_named(loops[index - 1]->body, jump->name->value)) index--;
		if (index == 0) interpret->fail(jump->name, "'%s' is not variable of any loop around", jump->name->value.c_str());
	}
	auto& loop = *loops[index - 1];
	run_defers(jump->is_break ? loop.break_scope : loop.continue_scope);
	int instruction = emit(OP_JUMP, -1);
	(jump->is_break ? loop.breaks : loop.continues).push_back(instruction);
}

BytecodeBuilder::Loop BytecodeBuilder::build_loop_body(AST_Block* block, size_t break_scope) {
	auto loop = make_shared<Loop>(Loop{ {}, {}, block, break_scope, scopes.size() });
	loops.push_back(loop);
	build_block(block);
	loops.pop_back();
	return *loop;
}

void BytecodeBuilder::build_while(AST_While* ast_while) {
	int start = (int)program.code.size();
	int jump_to_end = emit(OP_JUMP_IF_NOT, -1, build_truth(ast_while->condition));
	auto loop = build_loop_body(ast_while->block, scopes.size());
	set_jumps(loop.continues);
	emit(OP_JUMP, -1, -1, -1, start);
	set_jump(jump_to_end);
	set_jumps(loop.breaks);
}

//Through own type by operator for, its body is placed here as procedure with #block
void BytecodeBuilder::build_own_for(AST_For* ast_for, AST_Type* type) {
	auto original = types->find_own_for(ast_for, type);
	for (auto it = expansion; it != NULL && it->call != NULL; it = it->caller)
		if (it->procedure == original) interpret->fail(ast_for->token, "Operator for can't use itself");
	if (ast_for->header != NULL) for (auto it : ast_for->header->expressions) types->type_of_declaration((AST_Declaration*)it);

	auto procedure = Copier(interpret).copy_procedure(original);
	auto block = (AST_Declaration*)procedure->header->expressions[1];
	auto header = interpret->create<AST_Block>(ast_for->token, ast_for->scope);
	for (size_t i = 0; i < block->block_parameters->expressions.size(); i++) {
		if (ast_for->header != NULL && i < ast_for->header->expressions.size()) {
			header->expressions.push_back(ast_for->header->expressions[i]);
			continue;
		}
		auto declaration = interpret->create<AST_Declaration>(ast_for->token, header);
		declaration->ident = interpret->create<AST_Ident>(ast_for->token, header);
		declaration->ident->name = interpret->arena.make<Token>();
		*declaration->ident->name = *ast_for->token;
		declaration->ident->name->value = " value";
		header->expressions.push_back(declaration);
	}
	ast_for->block->belongs_to_header = header;

	auto parameter = types->parameters(procedure).front();
	AST_Type* need = types->type_of_declaration(parameter);
	if (types->same_type(need, type)) build_parameter(parameter, need, ast_for->each);
	else {
		if (types->is_pointer(need) && types->is_read_only(ast_for->each)) interpret->fail(ast_for->each->token, "This memory is only for reading");
		int address = build_expression(ast_for->each); //value of struct is its address
		if (!types->is_pointer(need)) { //for it: &list, but the operator has its own copy
			if (ast_for->each->token != NULL) where = ast_for->each->token;
			address = copy_owned(address, need);
		}
		store(new_variable(parameter, need), address);
		set_variable_ready(parameter);
	}

	auto call = interpret->create<AST_BlockCall>(ast_for->token, ast_for->scope);
	call->body = ast_for->block;
	place_procedure(call, original, procedure, block);
}

//It isn't loop, every member has its own copy of the body
void BytecodeBuilder::build_members_for(AST_For* ast_for) {
	bool is_type, is_pointer;
	auto type = types->type_in_membersof(ast_for->each, &is_type, &is_pointer);
	if (type->kind == AST_TYPE_ENUM) { //values of the enum, also for variable
		if (ast_for->flags & AST_FOR_FLAG_ADDRESS) interpret->fail(ast_for->value->token, "'for *' can't be used for enum");
		build_block(Copier(interpret).copy_members_for(ast_for, type, {}, false));
		return;
	}
	bool is_variant = type->kind == AST_TYPE_VARIANT;
	if (is_variant && !is_type) interpret->fail(ast_for->each->token, "Data of enum can be read only in switch, 'membersof' in 'for' needs its type");
	bool is_address = !is_type && !is_pointer && types->has_address(((AST_TypeSizeOf*)ast_for->each)->of);
	if ((ast_for->flags & AST_FOR_FLAG_ADDRESS) && !is_pointer && !is_address)
		interpret->fail(ast_for->value->token, "'for *' needs variable in 'membersof'");
	vector<AST_Type*> member_types;
	if (is_type) for (auto it : ((AST_Struct*)type)->members->expressions)
		member_types.push_back(types->has_value((AST_Declaration*)it, type) ? types->type_of_declaration((AST_Declaration*)it) : interpret->type_void);
	if (is_type && member_types.empty()) return;
	build_block(Copier(interpret).copy_members_for(ast_for, type, member_types, is_address));
}

void BytecodeBuilder::build_for(AST_For* ast_for) {
	types->set_list_in_for(ast_for);
	if (ast_for->each->type == AST_TYPESIZEOF && (ast_for->each->flags & AST_TYPESIZEOF_IS_MEMBERSOF)) return build_members_for(ast_for);
	if (ast_for->each->type != AST_RANGE && types->enum_in_for(ast_for->each) == NULL) {
		AST_Type* each_type = types->type_of(ast_for->each);
		if (each_type->kind != AST_TYPE_ARRAY || types->is_text_part(each_type)) return build_own_for(ast_for, each_type);
	}
	auto one = [&]() { return constant(1); };
	bool is_reversed = ast_for->flags & AST_FOR_FLAG_REVERSED;
	auto increment = [&](const Place& place) {
		int value = load(place);
		int result = new_register();
		emit_typed(is_reversed ? TYPED_SUB : TYPED_ADD, KIND_S64, result, value, one());
		store(place, result);
	};

	Place key;
	if (ast_for->key != NULL) key = new_variable(ast_for->key, interpret->type_s64);
	else {
		key.type = interpret->type_s64;
		key.reg = new_register();
	}

	if (ast_for->each->type == AST_RANGE) {
		auto range = (AST_Range*)ast_for->each;
		Place value;
		if (ast_for->flags & AST_FOR_FLAG_ADDRESS) interpret->fail(ast_for->value->token, "'for *' can be used only for array");
		if (ast_for->value != NULL) value = new_variable(ast_for->value, interpret->type_s64);
		else {
			value.type = interpret->type_s64;
			value.reg = new_register();
		}

		int end; //the loop goes from value to this one
		if (is_reversed) {
			end = new_register();
			emit(OP_MOVE, end, build_value(range->from, interpret->type_s64));
			store(value, build_value(range->to, interpret->type_s64));
			if (ast_for->key != NULL) {
				int count = new_register();
				emit_typed(TYPED_SUB, KIND_S64, count, load(value), end);
				store(key, count);
			}
		}
		else {
			store(value, build_value(range->from, interpret->type_s64));
			end = new_register();
			emit(OP_MOVE, end, build_value(range->to, interpret->type_s64));
			store(key, constant(0));
		}

		int start = (int)program.code.size();
		int pass = new_register();
		if (is_reversed) emit_typed(TYPED_LE, KIND_S64, pass, end, load(value));
		else emit_typed(TYPED_LE, KIND_S64, pass, load(value), end); //the end of range is included
		int jump_to_end = emit(OP_JUMP_IF_NOT, -1, pass);

		auto loop = build_loop_body(ast_for->block, scopes.size());
		set_jumps(loop.continues);
		increment(value);
		if (ast_for->key != NULL) increment(key);
		emit(OP_JUMP, -1, -1, -1, start);
		set_jump(jump_to_end);
		set_jumps(loop.breaks);
		return;
	}

	auto ast_enum = types->enum_in_for(ast_for->each);
	AST_Type* type = ast_enum != NULL ? NULL : types->type_of(ast_for->each);

	AST_Type* element_type = ast_enum != NULL ? ast_enum : ((AST_Array*)type)->element;
	Place value;
	bool is_address = ast_for->flags & AST_FOR_FLAG_ADDRESS;
	if (is_address && ast_enum != NULL) interpret->fail(ast_for->value->token, "'for *' can be used only for array");
	if (is_address && (types->is_read_only_view(type) || (types->is_fixed_array(type) && types->is_read_only(ast_for->each))))
		interpret->fail(ast_for->value->token, "This memory is only for reading");
	if (ast_for->value != NULL) value = new_variable(ast_for->value, is_address ? types->make_pointer(element_type) : element_type);

	int address = -1;
	int count;
	bool in_row = true; //values of the enum are 3, 4, 5...
	if (ast_enum != NULL) {
		auto& members = ast_enum->members->expressions;
		auto number = [&](size_t i) { return ((AST_Declaration*)members[i])->enum_value; };
		count = constant((long long)members.size());
		for (size_t i = 1; i < members.size(); i++) if (number(i) - 1 != number(i - 1)) in_row = false;

		if (ast_for->value != NULL && !in_row) { //they are read from table
			address = new_register();
			emit(OP_LOCAL_ADDRESS, address, -1, -1, new_memory((int)members.size() * 8));
			for (size_t i = 0; i < members.size(); i++) emit_typed(TYPED_STORE, KIND_S64, address, constant(number(i)), -1, (long long)i * 8);
		}
		else if (ast_for->value != NULL) address = constant(members.empty() ? 0 : number(0));
	}
	else {
		address = build_expression(ast_for->each);
		if (types->is_view(type)) { //the loop goes through the elements which were there at the start
			int view = address;
			address = new_register();
			count = new_register();
			emit_typed(TYPED_LOAD, KIND_POINTER, address, view);
			emit_typed(TYPED_LOAD, KIND_S64, count, view, -1, VIEW_COUNT);
		}
		else count = constant(((AST_Array*)type)->count);
	}
	if (is_reversed) {
		int last = new_register();
		emit_typed(TYPED_SUB, KIND_S64, last, count, one());
		store(key, last);
	}
	else store(key, constant(0));

	int start = (int)program.code.size();
	int pass = new_register();
	int index = load(key);
	if (is_reversed) emit_typed(TYPED_LE, KIND_S64, pass, constant(0), index);
	else emit_typed(TYPED_LT, KIND_S64, pass, index, count);
	int jump_to_end = emit(OP_JUMP_IF_NOT, -1, pass);

	if (ast_for->value != NULL) {
		int result = new_register();
		if (ast_enum == NULL) {
			Place element;
			element.type = element_type;
			element.address = result;
			emit(OP_OFFSET, element.address, address, index, types->size_of(element_type));
			store(value, is_address ? result : copy_owned(load(element), element_type));
		}
		else if (in_row) {
			emit_typed(TYPED_ADD, KIND_S64, result, address, index);
			store(value, result);
		}
		else {
			emit(OP_OFFSET, result, address, index, 8);
			emit_typed(TYPED_LOAD, KIND_S64, result, result);
			store(value, result);
		}
	}
	if (ast_for->value != NULL) owned_by_block.push_back(ast_for->value);
	auto loop = build_loop_body(ast_for->block, scopes.size());
	set_jumps(loop.continues);
	increment(key);
	emit(OP_JUMP, -1, -1, -1, start);
	set_jump(jump_to_end);
	set_jumps(loop.breaks);
}

void BytecodeBuilder::build_parameter(AST_Declaration* parameter, AST_Type* type, AST_Expression* value) {
	int reg = build_argument(parameter, type, value);
	parameter->inferred_type = type;
	store(new_variable(parameter, type), reg);
	set_variable_ready(parameter);
}

//Content of the procedure and of the block is placed directly here. Names are found by the place where they are written,
//so the procedure can't see variables of the caller and the block sees only its parameters from the procedure
void BytecodeBuilder::build_block_call(AST_BlockCall* block_call) {
	auto call = block_call->call;
	auto original = types->resolve_call(call);
	for (auto it = expansion; it != NULL && it->call != NULL; it = it->caller)
		if (it->procedure == original) interpret->fail(call->token, "Procedure '%s' with #block can't call itself", original->name->value.c_str());

	auto procedure = Copier(interpret).copy_procedure(original); //every call has its own variables
	auto block = (AST_Declaration*)NULL;
	for (auto it : procedure->header->expressions) if (it->flags & AST_DECLARATION_FLAG_BLOCK) block = (AST_Declaration*)it;

	auto& names = block_call->names;
	auto& parameters = block->block_parameters->expressions;
	if (names.size() > parameters.size())
		interpret->fail(names[parameters.size()], "Block of '%s' has only %d parameters", original->name->value.c_str(), (int)parameters.size());

	auto header = interpret->create<AST_Block>(block_call->token, block_call->scope);
	set<string> used;
	for (size_t i = 0; i < parameters.size(); i++) {
		auto declaration = interpret->create<AST_Declaration>(block_call->token, header);
		declaration->ident = interpret->create<AST_Ident>(block_call->token, header);
		declaration->ident->name = i < names.size() ? names[i] : ((AST_Declaration*)parameters[i])->ident->name;
		if (!used.insert(declaration->ident->name->value).second)
			interpret->fail(block_call->token, "Block has two parameters '%s'", declaration->ident->name->value.c_str());
		header->expressions.push_back(declaration);
	}
	block_call->body->belongs_to_header = header;

	auto params = types->parameters(procedure);
	for (size_t i = 0; i < params.size(); i++)
		build_parameter(params[i], types->type_of_declaration(params[i]), call->values[i]);

	place_procedure(block_call, original, procedure, block);
}

//Body of the procedure with #block, parameters are already set
void BytecodeBuilder::place_procedure(AST_BlockCall* block_call, AST_Procedure* original, AST_Procedure* procedure, AST_Declaration* block) {
	Expansion inside = { block_call, original, expansion, current, scopes.size() };
	inside.loops = loops;
	expansions[block] = &inside;
	expansion = &inside;
	vector<shared_ptr<Loop>> saved_loops;
	saved_loops.swap(loops); //break can't end loop of the caller
	owned_by_block = types->parameters(procedure);
	build_block(procedure->body);
	saved_loops.swap(loops);
	expansion = inside.caller;
	expansions.erase(block);
	set_jumps(inside.ends);
}

// block(i);
void BytecodeBuilder::build_given_block(AST_Unary* call, AST_Declaration* parameter) {
	auto found = expansions.find(parameter);
	if (found == expansions.end() || found->second->procedure_index != current)
		interpret->fail(call->token, "Block can be called only directly in its procedure");
	auto inside = found->second;

	auto& parameters = parameter->block_parameters->expressions;
	auto& arguments = call->arguments->expressions;
	if (!call->names.empty()) interpret->fail(call->names[0], "Arguments of block can't have names");
	if (arguments.size() != parameters.size())
		interpret->fail(call->token, "Block needs %d arguments but got %d", (int)parameters.size(), (int)arguments.size());
	auto body = inside->call->body;
	for (size_t i = 0; i < parameters.size(); i++)
		build_parameter((AST_Declaration*)body->belongs_to_header->expressions[i], types->type_of_declaration((AST_Declaration*)parameters[i]), arguments[i]);

	auto saved_expansion = expansion;
	vector<shared_ptr<Loop>> saved_loops = inside->loops;
	saved_loops.swap(loops);
	expansion = inside->caller;
	for (auto it : body->belongs_to_header->expressions) owned_by_block.push_back((AST_Declaration*)it);
	if (body->flags & AST_BLOCK_FLAG_BELOW) {
		build_block(body);
		expansion = saved_expansion;
		saved_loops.swap(loops);
		return;
	}
	auto loop = build_loop_body(body, inside->scope);
	expansion = saved_expansion;
	saved_loops.swap(loops);
	set_jumps(loop.continues);
	inside->ends.insert(inside->ends.end(), loop.breaks.begin(), loop.breaks.end());
}

void BytecodeBuilder::build_return(AST_Return* ast_return) {
	if (in_defer && expansion == defer_expansion) interpret->fail(ast_return->token, "return can't be used in defer");
	bool is_inlined = expansion != NULL && expansion->call == NULL;
	if (expansion != NULL && !is_inlined) { //it's written in procedure with #block, only that one ends
		if (ast_return->value != NULL) interpret->fail(ast_return->token, "Procedure with #block can't return value");
		run_defers(expansion->scope);
		expansion->ends.push_back(emit(OP_JUMP, -1));
		return;
	}
	auto procedure = is_inlined ? expansion->procedure : program.procedures[current].procedure;
	size_t first_scope = is_inlined ? expansion->scope : 0;
	if (procedure == NULL) interpret->fail(ast_return->token, "Return can be used only in procedure");
	auto wanted = types->return_types(procedure);

	vector<AST_Expression*> values;
	if (ast_return->value != NULL && ast_return->value->type == AST_PARAMLIST) values = ((AST_ParamList*)ast_return->value)->expressions;
	else if (ast_return->value != NULL) values.push_back(ast_return->value);

	//return f(); gives all values of the other procedure
	vector<AST_Type*> returned;
	if (wanted.size() > 1 && values.size() == 1 && values[0]->type == AST_UNARYOP && ((AST_Unary*)values[0])->operation == UNOP_CALL) {
		types->type_of(values[0]); //value of enum with data isn't call anymore
		if (((AST_Unary*)values[0])->operation == UNOP_CALL) returned = types->return_types(types->resolve_call((AST_Unary*)values[0]));
	}
	size_t count = returned.empty() ? values.size() : returned.size();
	if (count != wanted.size())
		interpret->fail(ast_return->token, "Procedure returns %d values but return has %d", (int)wanted.size(), (int)count);

	int given = -1;
	if (!returned.empty()) {
		((AST_Unary*)values[0])->used_values = (int)count;
		stored_value = values[0];
		given = build_expression(values[0]);
	}
	int first = is_inlined ? expansion->results : new_register((int)count);
	bool has_defers = any_of(scopes.begin() + first_scope, scopes.end(), [](auto& it) { return !it.empty(); });
	vector<AST_Declaration*> moved;
	for (size_t i = 0; i < count; i++) {
		int value;
		auto variable = returned.empty() ? owned_variable(values[i], first_scope) : NULL;
		if (returned.empty()) check_view(values[i], wanted[i], true);
		if (returned.empty()) check_returned_address(values[i], wanted[i]);
		if (!returned.empty()) value = convert_returned(given + (int)i, returned[i], wanted[i], values[0]->token);
		else if (variable != NULL && types->same_type(types->type_of(values[i]), wanted[i]) && find(moved.begin(), moved.end(), variable) == moved.end()) { //the caller will own it
			moved.push_back(variable);
			value = build_expression(values[i]);
		}
		else value = build_value(values[i], wanted[i]);
		if ((has_defers || is_inlined) && types->is_aggregate(wanted[i])) { //defer or the caller can change the original
			int copy = new_register();
			int size = types->size_of(wanted[i]);
			emit(OP_LOCAL_ADDRESS, copy, -1, -1, is_inlined ? expansion->result_memory[i] : new_memory(size));
			emit(OP_COPY, copy, value, -1, size);
			value = copy;
		}
		emit(OP_MOVE, first + (int)i, value);
	}
	size_t saved_count = returned_owners.size();
	returned_owners.insert(returned_owners.end(), moved.begin(), moved.end());
	run_defers(first_scope);
	returned_owners.resize(saved_count);
	if (is_inlined) {
		expansion->ends.push_back(emit(OP_JUMP, -1));
		return;
	}
	where = ast_return->token;
	if (memory_at_end && current == program.main_procedure) emit(OP_MEMORY, -1);
	emit(OP_RETURN, -1, first, (int)count);
}

// ---------------------------------------------------------------- operator free and =

static AST_Unary* make_unary(Interpret* interpret, int operation, AST_Expression* left, Token* token) {
	auto unary = interpret->create<AST_Unary>(token, left->scope);
	unary->operation = operation;
	unary->left = left;
	return unary;
}

//Global variables live to the end of the program
void BytecodeBuilder::own(AST_Declaration* declaration) {
	auto variable = variables.find(declaration);
	if (scopes.empty() || variable == variables.end() || variable->second.storage == STORAGE_GLOBAL) return;
	if (types->needs_free(types->type_of_declaration(declaration))) scopes.back().push_back({ NULL, NULL, declaration });
}

//Local variable in return x;
AST_Declaration* BytecodeBuilder::owned_variable(AST_Expression* expression, size_t first_scope) {
	if (expression->type != AST_IDENT) return NULL;
	auto declaration = types->find_declaration(((AST_Ident*)expression)->name->value, expression->scope);
	for (size_t i = first_scope; i < scopes.size(); i++)
		for (auto& it : scopes[i]) if (it.owned != NULL && it.owned == declaration) return declaration;
	return NULL;
}

//Value which isn't in any variable
bool BytecodeBuilder::is_new_value(AST_Expression* expression) {
	switch (expression->type) {
	case AST_IDENT:		return expression->flags & AST_IDENT_FLAG_NEW_VALUE;
	case AST_UNARYOP:	return ((AST_Unary*)expression)->operation == UNOP_CALL || ((AST_Unary*)expression)->operation == UNOP_VARIANT;
	case AST_CONDITION:	return true;
	case AST_BINARY: {
		int operation = ((AST_Binary*)expression)->operation;
		if (types->find_variant(expression) != NULL) return true;
		return operation != BINOP_ASIGN && operation != '.' && assigned_operation(operation) == 0;
	}
	case AST_CAST:
		return types->is_typed_list(expression) || types->find_conversion(types->type_of(((AST_Cast*)expression)->cast_expression), types->type_of(expression), true) != NULL;
	case AST_TYPE: { //operator []
		if (!(expression->flags & ARRAY_IDENT)) return false; //s64
		auto kind = types->type_of(((AST_Array*)expression)->point_to)->kind;
		return kind == AST_TYPE_STRUCT || kind == AST_TYPE_UNION;
	}
	}
	return false;
}

void BytecodeBuilder::check_owner(AST_Expression* expression, AST_Type* type) {
	if (!types->has_owners) return;
	if (expression->type == AST_STORED && types->needs_free(type))
		interpret->fail(expression->token, "Value of %s can't be '%s', it has operator free", types->stored_name((AST_Stored*)expression), types->type_to_string(type).c_str());
	bool is_stored = expression == stored_value;
	stored_value = NULL;
	if (is_stored || !is_new_value(expression) || (expression->type == AST_UNARYOP && ((AST_Unary*)expression)->operation == UNOP_CALL && ((AST_Unary*)expression)->used_values == 0)) return;
	if (types->needs_free(type)) interpret->fail(expression->token, "Save this value to variable first, nothing would free it here");
}

//x := f(); when f returns more values
int BytecodeBuilder::free_unused(AST_Unary* call, AST_Procedure* procedure, int first) {
	if (!types->has_owners) return first;
	auto returned = types->return_types(procedure);
	for (size_t i = call->used_values; i < returned.size(); i++) if (types->needs_free(returned[i])) build_free(first + (int)i, returned[i]);
	return first;
}

void BytecodeBuilder::call_owner(AST_Procedure* procedure, int first, int second) {
	int count = second < 0 ? 1 : 2;
	int arguments = new_register(count);
	emit(OP_MOVE, arguments, first);
	if (count == 2) emit(OP_MOVE, arguments + 1, second);
	build_call(procedure, arguments, count);
}
int BytecodeBuilder::member_address(int address, AST_Declaration* member) {
	Place place;
	place.type = types->type_of_declaration(member);
	place.address = address;
	place.offset = member->offset;
	return load(place);
}

void BytecodeBuilder::build_free(int address, AST_Type* type) {
	if (types->is_fixed_array(type)) return build_elements((AST_Array*)type, address, -1);
	auto own_free = types->find_owner(type, OPERATOR_FREE);
	if (own_free != NULL) call_owner(own_free, address);
	int tag = load_tag(address, type);
	auto& members = ((AST_Struct*)type)->members->expressions;
	for (size_t i = members.size(); i > 0; i--) {
		auto member = (AST_Declaration*)members[i - 1];
		if (!types->has_value(member, type)) continue;
		AST_Type* member_type = types->type_of_declaration(member);
		if (!types->needs_free(member_type)) continue;
		int jump = jump_if_other(tag, member, type);
		build_free(member_address(address, member), member_type);
		if (jump >= 0) set_jump(jump);
	}
}

int BytecodeBuilder::copy_owned(int value, AST_Type* type) {
	if (!types->needs_copy(type)) return value;
	int size = types->size_of(type);
	int to = new_register();
	emit(OP_LOCAL_ADDRESS, to, -1, -1, new_memory(size));
	emit(OP_ZERO, to, -1, -1, size);
	build_copy(to, value, type);
	return to;
}

//Memory in to has only zeros
void BytecodeBuilder::build_copy(int to, int from, AST_Type* type) {
	if (types->is_fixed_array(type)) return build_elements((AST_Array*)type, to, from);
	auto own_copy = types->find_owner(type, OPERATOR_COPY);
	if (own_copy != NULL) return call_owner(own_copy, to, from);
	if (types->find_owner(type, OPERATOR_FREE) != NULL)
		interpret->fail(where, "'%s' can't be copied, use its address, take(&value) or add operator =", types->type_to_string(type).c_str());

	emit(OP_COPY, to, from, -1, types->size_of(type));
	int tag = load_tag(from, type);
	for (auto it : ((AST_Struct*)type)->members->expressions) {
		auto member = (AST_Declaration*)it;
		if (!types->has_value(member, type)) continue;
		AST_Type* member_type = types->type_of_declaration(member);
		if (!types->needs_copy(member_type)) continue;
		int jump = jump_if_other(tag, member, type);
		int target = member_address(to, member);
		emit(OP_ZERO, target, -1, -1, types->size_of(member_type));
		build_copy(target, member_address(from, member), member_type);
		if (jump >= 0) set_jump(jump);
	}
}

//Frees all elements of s64[3], or copies them when from isn't -1
void BytecodeBuilder::build_elements(AST_Array* type, int address, int from) {
	int size = types->size_of(type->element);
	int index = new_register();
	emit(OP_MOVE, index, constant(type->count));
	int start = (int)program.code.size();
	int pass = new_register();
	emit_typed(TYPED_LT, KIND_S64, pass, constant(0), index);
	int jump_to_end = emit(OP_JUMP_IF_NOT, -1, pass);
	emit_typed(TYPED_SUB, KIND_S64, index, index, constant(1));
	int element = new_register();
	emit(OP_OFFSET, element, address, index, size);
	if (from < 0) build_free(element, type->element);
	else {
		int source = new_register();
		emit(OP_OFFSET, source, from, index, size);
		build_copy(element, source, type->element);
	}
	emit(OP_JUMP, -1, -1, -1, start);
	set_jump(jump_to_end);
}

// ---------------------------------------------------------------- #run and #embed

int BytecodeBuilder::build_stored(AST_Stored* stored) {
	if (stored->kind == STORED_RUN) {
		add_run(stored);
		return build_run(stored->index);
	}

	if (stored->index < 0) {
		auto& name = ((AST_Literal*)stored->value)->string_value;
		string content;
		error_code error;
		auto path = fs::u8path(stored->token->file_name).parent_path() / fs::u8path(name);
		if (!fs::is_regular_file(path, error) || !Utils::load_file(path, content)) interpret->fail(stored->value->token, "File '%s' can't be opened", name.c_str());

		Embedded file;
		if (stored->kind == STORED_TEXT) file.text = program.add_string(content);
		else {
			long long count = (long long)content.size();
			program.blocks.emplace_back();
			auto& view = program.blocks.back();
			view.bytes.assign(VIEW_SIZE, 0);
			memcpy(&view.bytes[VIEW_COUNT], &count, 8);
			if (count > 0) {
				program.blocks.push_back({ content });
				auto address = program.blocks.back().bytes.data();
				memcpy(&view.bytes[0], &address, sizeof(address));
				view.places.push_back({ 0, NULL, &program.blocks.back(), 0 });
			}
			file.block = &view;
		}
		stored->index = (int)embedded.size();
		embedded.push_back(file);
	}

	auto& file = embedded[stored->index];
	int reg = new_register();
	if (file.text != NULL) emit(OP_CONST, reg, -1, CONSTANT_STRING, (long long)(uintptr_t)file.text);
	else emit(OP_CONST, reg, -1, CONSTANT_DATA, (long long)(uintptr_t)file.block->bytes.data());
	return reg;
}

void BytecodeBuilder::add_run(AST_Stored* stored) {
	if (stored->index >= 0) return;
	Token* token = stored->token;
	string key = to_string(token->row) + ":" + to_string(token->column) + ":" + token->file_name + "|" + types->type_to_string(types->type_of(stored));
	key += "|" + to_string(run_counts[key]++); //every copy of the procedure has its own value
	stored->index = (int)runs.size();
	runs.push_back({ stored, key });
}

int BytecodeBuilder::build_run(int index) {
	int reg = new_register();
	int use = emit(OP_CONST, reg, -1, CONSTANT_RUN, index);
	runs[index].uses.push_back(use);
	return reg;
}

//Procedures with the expressions are built behind the program, BytecodeRunner runs them and then they are removed again.
//Globals are initialized before it, but main isn't called
void BytecodeBuilder::evaluate_runs() {
	size_t code_count = program.code.size(), foreign_count = program.foreigns.size(), asm_count = program.asms.size();
	size_t procedure_count = program.procedures.size(), run_count = runs.size();
	int globals_size = program.globals_size;

	for (size_t i = 0; i < runs.size(); i++) { //next #run can be in the procedures
		AST_Stored* node = runs[i].node;
		auto procedure = interpret->create<AST_Procedure>(node->token, node->scope);
		procedure->name = interpret->arena.make<Token>();
		*procedure->name = *node->token;
		procedure->name->value = "#run";
		procedure->returnType = types->type_of(node);
		procedure->header = interpret->create<AST_Block>(node->token, node->scope);
		procedure->body = interpret->create<AST_Block>(node->token, node->scope);
		auto result = interpret->create<AST_Return>(node->token, procedure->body);
		result->value = node->value;
		procedure->body->expressions.push_back(result);
		runs[i].procedure = procedure_index(procedure);
		build_procedures();
	}
	if (interpret->isError()) return;

	BytecodeRunner local(program, types);
	runner = &local;
	local.evaluate(runs[0].node->token, (int)run_count, [this](int index) { evaluate_run(index); });
	runner = NULL;

	program.code.resize(code_count);
	program.foreigns.resize(foreign_count);
	program.asms.resize(asm_count);
	program.procedures.resize(procedure_count);
	program.globals_size = globals_size;
	program.text_joins.erase(program.text_joins.lower_bound((int)code_count), program.text_joins.end());
	runs.resize(run_count);
	if (!interpret->isError()) check_asserts();
}

//Called by the runner for every #run and also when the code comes to its value sooner
void BytecodeBuilder::evaluate_run(int index) {
	auto& run = runs[index];
	if (run.is_ready) return;
	if (run.is_running) runner->error_at(run.node->token, types->is_stored_list(run.node) ? "Value of constant needs itself" : "Value of #run needs itself");
	run.is_running = true;
	Token* last = runner->change_run(run.node->token);

	AST_Type* type = types->type_of(run.node);
	Register result = runner->call(run.procedure);
	bool is_block = types->is_aggregate(type);
	int size = types->size_of(type);
	DataBlock value;
	value.bytes.assign(max(size, 8), 0);
	DataBlock* block = &value;
	if (is_block) {
		program.blocks.push_back(value);
		block = &program.blocks.back();
	}
	copy_value(is_block ? to_address(result) : (const char*)&result, type, *block, 0);
	for (size_t i = 0; i < copied.size(); i++) {
		auto it = copied[i];
		size_t element = types->size_of(it.type);
		if (types->is_flat(it.type) && !types->is_aggregate(it.type)) memcpy(&it.block->bytes[0], it.from, (size_t)it.count * element);
		else for (long long q = 0; q < it.count; q++) copy_value(it.from + q * element, it.type, *it.block, (size_t)q * element);
	}
	copied.clear();
	copied_blocks.clear();

	memcpy(&run.number, block->bytes.data(), 8);
	if (is_block) {
		run.kind = CONSTANT_DATA;
		run.number = (long long)(uintptr_t)block->bytes.data();
	}
	else if (types->is_basic(type, AST_Type_string)) run.kind = CONSTANT_STRING;
	else if (type->kind == AST_TYPE_POINTER || types->is_basic(type, AST_Type_definition)) run.kind = run.number == 0 ? CONSTANT_NUMBER : CONSTANT_DATA;
	else if (types->is_float(type)) run.kind = types->is_basic(type, AST_Type_f64) ? CONSTANT_DOUBLE : CONSTANT_FLOAT;
	else if (types->is_signed(type)) {
		int unused = 64 - size * 8;
		run.number = (long long)((unsigned long long)run.number << unused) >> unused;
	}
	set_uses(run);
	run.is_ready = true;
	runner->change_run(last);
}

void BytecodeBuilder::set_uses(const Run& run) {
	for (int it : run.uses) {
		program.code[it].b = run.kind;
		program.code[it].imm._s64 = run.number;
	}
}

//Unused bytes between members stay zero, so the exe is always the same
void BytecodeBuilder::copy_flat(const char* from, AST_Type* type, char* to) {
	if (type->kind == AST_TYPE_STRUCT) {
		for (auto it : ((AST_Struct*)type)->members->expressions) {
			auto member = (AST_Declaration*)it;
			copy_flat(from + member->offset, types->type_of_declaration(member), to + member->offset);
		}
	}
	else if (types->is_fixed_array(type) && types->is_aggregate(((AST_Array*)type)->element)) {
		AST_Type* element = ((AST_Array*)type)->element;
		size_t size = types->size_of(element);
		for (long long i = 0; i < ((AST_Array*)type)->count; i++) copy_flat(from + i * size, element, to + i * size);
	}
	else memcpy(to, from, types->size_of(type));
}

//The same elements are copied only once, so pointers to them stay the same as they were
DataBlock* BytecodeBuilder::copy_block(const char* from, AST_Type* type, long long count) {
	auto& block = copied_blocks[make_tuple(from, type, count)];
	if (block != NULL) return block;
	program.blocks.emplace_back();
	block = &program.blocks.back();
	block->bytes.assign((size_t)count * types->size_of(type), 0);
	copied.push_back({ from, type, count, block });
	return block;
}

void BytecodeBuilder::copy_value(const char* from, AST_Type* type, DataBlock& block, size_t offset) {
	if (types->is_flat(type)) {
		copy_flat(from, type, &block.bytes[offset]);
		return;
	}
	auto add_place = [&](const DataBlock* target, size_t inside) {
		const char* address = target->bytes.data() + inside;
		memcpy(&block.bytes[offset], &address, 8);
		block.places.push_back({ offset, NULL, target, inside });
	};
	if (type->kind == AST_TYPE_STRUCT) {
		for (auto it : ((AST_Struct*)type)->members->expressions) {
			auto member = (AST_Declaration*)it;
			copy_value(from + member->offset, types->type_of_declaration(member), block, offset + member->offset);
		}
		return;
	}
	if (type->kind == AST_TYPE_VARIANT) { //only the value which is there
		auto variant = (AST_Struct*)type;
		int size = types->size_of(variant->tag);
		long long number = 0;
		memcpy(&number, from, size);
		copy_flat(from, variant->tag, &block.bytes[offset]);
		long long bits = size == 8 ? -1 : (1LL << size * 8) - 1;
		for (auto it : variant->members->expressions) {
			auto member = (AST_Declaration*)it;
			if (member->assigmet_type != NULL && (member->enum_value & bits) == number) copy_value(from + member->offset, types->type_of_declaration(member), block, offset + member->offset);
		}
		return;
	}
	if (types->is_fixed_array(type)) {
		AST_Type* element = ((AST_Array*)type)->element;
		size_t size = types->size_of(element);
		for (long long i = 0; i < ((AST_Array*)type)->count; i++) copy_value(from + i * size, element, block, offset + (size_t)i * size);
		return;
	}

	const char* address;
	memcpy(&address, from, 8);
	if (types->is_basic(type, AST_Type_string)) {
		auto value = (const StringValue*)address;
		bool is_empty = value == NULL || value->count <= 0;
		auto text = program.add_string(is_empty ? "" : string(value->data, (size_t)value->count));
		memcpy(&block.bytes[offset], &text, 8);
		block.places.push_back({ offset, text, NULL, 0 });
		return;
	}
	if (type->kind == AST_TYPE_ARRAY) {
		long long count;
		memcpy(&count, from + VIEW_COUNT, 8);
		if (count <= 0) return;
		memcpy(&block.bytes[offset + VIEW_COUNT], &count, 8);
		add_place(copy_block(address, ((AST_Array*)type)->element, count), 0);
		return;
	}

	if (address == NULL) return;
	if (types->is_basic(type, AST_Type_definition)) {
		auto description = program.find_block(address);
		add_place(description, address - description->bytes.data());
		return;
	}

	//Pointer, size of the memory is known only when it's from malloc
	AST_Type* pointed = ((AST_Pointer*)type)->point_type;
	const char* start;
	size_t size;
	if (runner->find_memory(address, start, size)) {
		add_place(copy_block(start, pointed, (long long)(size / max(types->size_of(pointed), 1))), address - start);
		return;
	}
	auto known = program.find_block(address); //value of other #run
	if (known == NULL) runner->end("Pointer in value of #run must have address from malloc");
	add_place(known, address - known->bytes.data());
}

//Both programs are from the same source code, so #run in them have the same keys
void BytecodeBuilder::take_values(BytecodeBuilder& other) {
	map<string, const Run*> values;
	for (auto& it : other.runs) values[it.key] = &it;

	//The same type must have the same description also in the values
	map<const DataBlock*, const DataBlock*> replaced;
	for (auto& it : other.descriptions) {
		auto& own = descriptions[it.first];
		for (size_t i = 0; i < it.second.size(); i++) {
			if (i < own.size()) replaced[it.second[i].second] = own[i].second;
			else own.push_back(it.second[i]);
		}
	}
	for (auto& block : other.program.blocks) for (auto& it : block.places) {
		auto found = replaced.find(it.block);
		if (it.block == NULL || found == replaced.end()) continue;
		it.block = found->second;
		const char* address = it.block->bytes.data() + it.inside;
		memcpy(&block.bytes[it.offset], &address, 8);
	}
	program.blocks.splice(program.blocks.end(), other.program.blocks);
	for (auto& it : runs) {
		auto found = values.find(it.key);
		if (found == values.end()) {
			interpret->report_error(it.node->token, "Value of #run is missing, this code isn't for this system");
			continue;
		}
		it.kind = found->second->kind;
		it.number = found->second->number;
		for (auto& same : replaced) if (it.kind == CONSTANT_DATA && it.number == (long long)(uintptr_t)same.first->bytes.data()) {
			it.number = (long long)(uintptr_t)same.second->bytes.data();
			break;
		}
		set_uses(it);
	}
}

// ---------------------------------------------------------------- variables and memory

BytecodeBuilder::Place BytecodeBuilder::new_variable(AST_Declaration* declaration, AST_Type* type) {
	Variable variable = { STORAGE_REGISTER, 0, current };

	bool is_global = declaration->scope->flags & AST_BLOCK_FLAG_MAIN_BLOCK;
	if (is_global && declaration->belongs_to_for == NULL) {
		variable.storage = STORAGE_GLOBAL;
		variable.index = program.globals_size;
		program.globals_size += (types->size_of(type) + 7) & ~7;
	}
	else if (types->is_aggregate(type) || interpret->is_address_taken(declaration->ident->name)) {
		variable.storage = STORAGE_LOCAL;
		variable.index = new_memory(types->size_of(type));
	}
	else variable.index = new_register();

	variables[declaration] = variable;
	add_variable_info(declaration, type, variable);
	declaration->inferred_type = type;
	return place_of_variable(declaration, declaration->token);
}

BytecodeBuilder::Place BytecodeBuilder::place_of_variable(AST_Declaration* declaration, Token* token) {
	const char* name = declaration->ident->name->value.c_str();
	if (declaration->failed || (declaration->belongs_to != NULL && declaration->belongs_to->failed)) throw CompileError();

	auto found = variables.find(declaration);
	if (found == variables.end()) interpret->fail(token, "'%s' is used before its declaration", name);
	auto& variable = found->second;
	if (variable.storage != STORAGE_GLOBAL && variable.procedure != current)
		interpret->fail(token, "'%s' is variable of other procedure", name);

	Place place;
	place.type = types->type_of_declaration(declaration);
	if (variable.storage == STORAGE_REGISTER) {
		place.reg = variable.index;
		return place;
	}
	place.address = new_register();
	emit(variable.storage == STORAGE_LOCAL ? OP_LOCAL_ADDRESS : OP_GLOBAL_ADDRESS, place.address, -1, -1, variable.index);
	return place;
}

BytecodeBuilder::Place BytecodeBuilder::place_of(AST_Expression* expression) {
	if (expression->type == AST_IDENT) {
		auto name = ((AST_Ident*)expression)->name;
		types->type_of(expression); //reports unknown identifier
		auto declaration = types->find_declaration(name->value, expression->scope);
		if ((declaration->flags & (AST_DECLARATION_FLAG_CONSTANT | DECLARATION_IS_GENERIC_TYPE_DEFINTION)) || types->is_type_pattern(declaration->assigmet_type)
			|| (declaration->value != NULL && declaration->value->type == AST_PROCEDURE))
			interpret->fail(name, "'%s' is constant", name->value.c_str());
		return place_of_variable(declaration, name);
	}
	types->type_of(expression);
	if (types->is_read_only(expression)) interpret->fail(expression->token, "This memory is only for reading");
	if (expression->type == AST_BINARY && ((AST_Binary*)expression)->operation == BINOP_DOT) return place_of_member((AST_Binary*)expression);
	if (expression->type == AST_TYPE && (expression->flags & ARRAY_IDENT)) return place_of_index((AST_Array*)expression);
	if (expression->type == AST_UNARYOP && ((AST_Unary*)expression)->operation == UNOP_DEF) {
		Place place;
		place.type = types->type_of(expression);
		place.address = build_expression(((AST_Unary*)expression)->left);
		return place;
	}
	interpret->fail(expression->token, "This is not variable");
}

//Value from operator [] is only copy, so for list[0].x = 5; is used address from operator [] *. Without it the change would be lost,
//which is error when it's changed directly. Procedure which gets the address can only read it
AST_Expression* BytecodeBuilder::with_place(AST_Expression* expression, bool is_changed) {
	bool is_member = expression->type == AST_BINARY && ((AST_Binary*)expression)->operation == BINOP_DOT;
	bool is_index = expression->type == AST_TYPE && (expression->flags & ARRAY_IDENT) && ((AST_Array*)expression)->size->type != AST_RANGE;
	if (is_member || (is_index && types->type_of(((AST_Array*)expression)->point_to)->kind != AST_TYPE_STRUCT)) {
		AST_Expression* inside = is_member ? ((AST_Binary*)expression)->left : ((AST_Array*)expression)->point_to;
		AST_Expression* first = inside; //names of modules have no type
		while (first->type == AST_BINARY && ((AST_Binary*)first)->operation == BINOP_DOT) first = ((AST_Binary*)first)->left;
		if (first->type == AST_IDENT) return expression;
		AST_Type* type = types->type_of(inside);
		if (types->is_pointer(type) || !types->is_aggregate(type) || (is_index && types->is_view(type))) return expression;
		auto changed = with_place(inside, is_changed);
		if (changed == inside) return expression;
		if (is_member) {
			auto member = interpret->create<AST_Binary>(expression->token, expression->scope);
			member->operation = BINOP_DOT;
			member->left = changed;
			member->right = ((AST_Binary*)expression)->right;
			return member;
		}
		auto index = interpret->create<AST_Array>(expression->token, expression->scope);
		index->flags |= ARRAY_IDENT;
		index->point_to = changed;
		index->size = ((AST_Array*)expression)->size;
		return index;
	}

	if (is_index) {
		auto index = (AST_Array*)expression;
		auto procedure = types->find_setter(index, OPERATOR_INDEX_PLACE);
		auto object = procedure != NULL ? with_place(index->point_to, is_changed) : NULL;
		if (object != NULL && types->is_variable(object)) {
			where = index->token;
			int address = new_register();
			emit(OP_MOVE, address, build_call_procedure(procedure, { make_unary(interpret, UNOP_REF, object, index->token), index->size }));
			return make_unary(interpret, UNOP_DEF, hidden_variable(types->make_pointer(types->type_of(index)), address, index->token, index->scope), index->token);
		}
	}
	bool is_call = expression->type == AST_UNARYOP && ((AST_Unary*)expression)->operation == UNOP_CALL;
	if (is_changed && (is_index || is_call)) interpret->fail(expression->token, "This value is only copy, so the change would be lost");
	return expression;
}

//Token of own index when the expression is its value or part of it
Token* BytecodeBuilder::copied_index(AST_Expression* expression) {
	bool is_member = expression->type == AST_BINARY && ((AST_Binary*)expression)->operation == BINOP_DOT;
	bool is_index = expression->type == AST_TYPE && (expression->flags & ARRAY_IDENT) && ((AST_Array*)expression)->size->type != AST_RANGE;
	if (!is_member && !is_index) return NULL;
	AST_Expression* inside = is_member ? ((AST_Binary*)expression)->left : ((AST_Array*)expression)->point_to;
	AST_Expression* first = inside; //names of modules have no type
	while (first->type == AST_BINARY && ((AST_Binary*)first)->operation == BINOP_DOT) first = ((AST_Binary*)first)->left;
	if (is_member && first->type == AST_IDENT) return NULL;
	AST_Type* type = types->type_of(inside);
	if (is_index && type->kind == AST_TYPE_STRUCT) return expression->token;
	if (types->is_pointer(type) || !types->is_aggregate(type) || types->is_view(type)) return NULL;
	return copied_index(inside);
}

//Says if the procedure writes to the address in the register, also through other procedures. It goes only through the code as it's written,
//so when the address is saved somewhere it isn't known
bool BytecodeBuilder::changes_memory(int procedure, int reg, int position) {
	int end = procedure + 1 < (int)program.procedures.size() ? program.procedures[procedure + 1].address : (int)program.code.size();
	set<int> addresses = { reg };
	for (int i = position; i < end && !addresses.empty(); i++) {
		auto it = program.code[i];
		int typed = it.instruction < OP_ADD_S8 ? -1 : (it.instruction - OP_ADD_S8) % TYPED_COUNT;
		if (typed == TYPED_STORE || it.instruction == OP_COPY || it.instruction == OP_ZERO) {
			if (addresses.count(it.r)) return true;
			continue;
		}
		if (it.instruction == OP_CALL) {
			for (int q = 0; q < it.b; q++) {
				if (!addresses.count(it.a + q)) continue;
				int called = (int)it.imm._s64;
				auto known = changed_parameters.insert({ { called, q }, false }); //false is also for recursion
				if (known.second && changes_memory(called, q, program.procedures[called].address)) changed_parameters[{ called, q }] = true;
				if (changed_parameters[{ called, q }]) return true;
			}
		}
		if (it.instruction == OP_CALL || it.instruction == OP_CALL_VALUE || it.instruction == OP_CALL_FOREIGN || it.instruction == OP_ASM) { //results and arguments are behind used registers
			addresses.erase(addresses.lower_bound(it.r), addresses.end());
			continue;
		}
		if ((it.instruction == OP_MOVE || it.instruction == OP_OFFSET) && addresses.count(it.a)) addresses.insert(it.r);
		else addresses.erase(it.r);
	}
	return false;
}

void BytecodeBuilder::check_copied() {
	set<Token*> reported; //generic procedures are here more times
	for (auto& it : index_copies)
		if (changes_memory(it.procedure, it.reg, it.position) && reported.insert(it.token).second)
			interpret->report_error(it.token, "This value is only copy, so the change would be lost");
}

BytecodeBuilder::Place BytecodeBuilder::place_of_member(AST_Binary* binary) {
	Place place;
	place.type = types->type_of(binary);

	AST_Type* type = types->type_of(binary->left);
	if (type->kind == AST_TYPE_POINTER) type = ((AST_Pointer*)type)->point_type;
	if (types->is_basic(type, AST_Type_definition)) type = types->description();
	if (types->is_view(type)) {
		place.address = build_expression(binary->left);
		place.offset = ((AST_Ident*)binary->right)->name->value == "count" ? VIEW_COUNT : 0;
		return place;
	}
	if (type->kind != AST_TYPE_STRUCT && type->kind != AST_TYPE_UNION && !(binary->flags & BINOP_FLAG_PAYLOAD))
		interpret->fail(binary->token, "Member '%s' can't be changed", ((AST_Ident*)binary->right)->name->value.c_str());

	place.address = build_expression(binary->left); //pointer or address of struct
	place.offset = types->find_member(type, ((AST_Ident*)binary->right)->name->value)->offset;
	return place;
}

BytecodeBuilder::Place BytecodeBuilder::place_of_index(AST_Array* index) {
	Place place;
	place.type = types->type_of(index);

	AST_Type* type = types->type_of(index->point_to);
	if (index->size->type == AST_RANGE) interpret->fail(index->token, "Part of array can't be changed at once");
	if (type->kind != AST_TYPE_ARRAY && type->kind != AST_TYPE_POINTER)
		interpret->fail(index->token, "Element of '%s' can't be changed", types->type_to_string(type).c_str());
	if (!types->is_integer(types->type_of(index->size))) interpret->fail(index->size->token, "Index must be integer");

	int address = build_expression(index->point_to);
	int size = types->size_of(place.type);

	long long number;
	bool is_const = types->const_int(index->size, &number);
	if (types->is_view(type)) {
		if (is_const && number < 0) interpret->fail(index->size->token, "Index %lld is out of array", number);
		address = keep_value(address, index->size);
		int position = build_expression(index->size);
		if (check_indexes && !is_in_runtime(where)) {
			int count = new_register();
			emit_typed(TYPED_LOAD, KIND_S64, count, address, -1, VIEW_COUNT);
			check_index(position, count, 1);
		}
		int data = new_register();
		emit_typed(TYPED_LOAD, KIND_POINTER, data, address);
		place.address = data;
		if (is_const) place.offset = number * size;
		else {
			place.address = new_register();
			emit(OP_OFFSET, place.address, data, position, size);
		}
		return place;
	}
	if (is_const) {
		if (types->is_aggregate(type) && (number < 0 || number >= ((AST_Array*)type)->count))
			interpret->fail(index->size->token, "Index %lld is out of array with %lld elements", number, ((AST_Array*)type)->count);
		place.address = address;
		place.offset = number * size;
		return place;
	}

	address = keep_value(address, index->size);
	int position = build_expression(index->size);
	if (types->is_aggregate(type)) check_index(position, -1, ((AST_Array*)type)->count);
	place.address = new_register();
	emit(OP_OFFSET, place.address, address, position, size);
	return place;
}

int BytecodeBuilder::build_view(int address, AST_Type* array) {
	int view = new_register();
	emit(OP_LOCAL_ADDRESS, view, -1, -1, new_memory(VIEW_SIZE));
	emit_typed(TYPED_STORE, KIND_POINTER, view, address);
	emit_typed(TYPED_STORE, KIND_S64, view, constant(((AST_Array*)array)->count), -1, VIEW_COUNT);
	return view;
}

bool BytecodeBuilder::is_short_lived(AST_Expression* expression, bool with_locals) {
	if (expression->type == AST_IDENT) {
		auto declaration = types->find_declaration(((AST_Ident*)expression)->name->value, expression->scope);
		return with_locals && !(declaration->scope->flags & AST_BLOCK_FLAG_MAIN_BLOCK);
	}
	if (expression->type == AST_STORED || (expression->type == AST_UNARYOP && ((AST_Unary*)expression)->operation == UNOP_DEF)) return false;

	AST_Expression* inside = NULL;
	if (expression->type == AST_BINARY && ((AST_Binary*)expression)->operation == BINOP_DOT) inside = ((AST_Binary*)expression)->left;
	else if (expression->type == AST_TYPE && (expression->flags & ARRAY_IDENT)) {
		inside = ((AST_Array*)expression)->point_to;
		AST_Type* type = types->type_of(inside);
		if (types->is_aggregate(type) && type->kind != AST_TYPE_ARRAY) return true; //value from operator []
	}
	if (inside == NULL) return true;
	AST_Type* type = types->type_of(inside);
	return !types->is_pointer(type) && !types->is_view(type) && is_short_lived(inside, with_locals);
}

//s64[] doesn't own its elements, so it can't stay longer than they
void BytecodeBuilder::check_view(AST_Expression* value, AST_Type* type, bool is_return) {
	if (!types->is_view(type)) return;
	if (types->is_list(value)) {
		if (((AST_Block*)value)->expressions.empty()) return;
		interpret->fail(value->token, "'%s' has no memory for values, save them to array with size first", types->type_to_string(type).c_str());
	}
	if (value->type == AST_CONDITION) {
		check_view(((AST_Condition*)value)->body_pass, type, is_return);
		check_view(((AST_Condition*)value)->body_fail, type, is_return);
		return;
	}
	while ((value->type == AST_CAST && !types->is_typed_list(value)) || (value->type == AST_TYPE && (value->flags & ARRAY_IDENT) && ((AST_Array*)value)->size->type == AST_RANGE))
		value = value->type == AST_CAST ? ((AST_Cast*)value)->cast_expression : ((AST_Array*)value)->point_to;
	if (!types->is_fixed_array(types->type_of(value)) || !is_short_lived(value, is_return)) return;
	interpret->fail(value->token, is_return ? "This array ends with the procedure, so it can't be returned as '%s'"
		: "This array is only temporary, save it to variable before it's used as '%s'", types->type_to_string(type).c_str());
}

//Variable of the procedure where the place is, NULL when it's elsewhere
AST_Ident* BytecodeBuilder::local_variable(AST_Expression* place) {
	while (place->type != AST_IDENT) {
		AST_Expression* inside = NULL;
		if (place->type == AST_BINARY && ((AST_Binary*)place)->operation == BINOP_DOT) inside = ((AST_Binary*)place)->left;
		else if (place->type == AST_TYPE && (place->flags & ARRAY_IDENT)) inside = ((AST_Array*)place)->point_to;
		if (inside == NULL) return NULL;
		AST_Type* type = types->type_of(inside);
		if (place->type == AST_TYPE ? !types->is_fixed_array(type) : (!types->is_aggregate(type) || types->is_view(type))) return NULL;
		place = inside;
	}
	if (place->flags & AST_IDENT_FLAG_MODULE) return NULL; //also @name, it's from the procedure which called this one
	auto declaration = types->find_declaration(((AST_Ident*)place)->name->value, place->scope);
	if (declaration == NULL || (declaration->flags & AST_DECLARATION_FLAG_CONSTANT) || (declaration->scope->flags & AST_BLOCK_FLAG_MAIN_BLOCK)) return NULL;
	return (AST_Ident*)place;
}

//return &x; only when it's written directly there, nobody follows where the address goes
void BytecodeBuilder::check_returned_address(AST_Expression* value, AST_Type* type) {
	if (!types->is_pointer(type)) return;
	if (value->type == AST_CONDITION) {
		check_returned_address(((AST_Condition*)value)->body_pass, type);
		check_returned_address(((AST_Condition*)value)->body_fail, type);
		return;
	}
	while (value->type == AST_CAST && !types->is_typed_list(value)) value = ((AST_Cast*)value)->cast_expression;
	AST_Expression* place = value;
	if (value->type == AST_UNARYOP && ((AST_Unary*)value)->operation == UNOP_REF) place = ((AST_Unary*)value)->left;
	else if (types->is_list(value) || !types->is_fixed_array(types->type_of(value))) return;
	auto variable = local_variable(place);
	if (variable != NULL) interpret->fail(value->token, "'%s' ends with the procedure, so its address can't be returned", variable->name->value.c_str());
}

//Count is in register for string (known_count is 0) and s64[] (known_count is 1), for s64[3] it's always known
void BytecodeBuilder::check_index(int index, int count, long long known_count) {
	if (check_indexes && !is_in_runtime(where)) emit(OP_CHECK_INDEX, -1, index, count, known_count);
}

int BytecodeBuilder::load(const Place& place) {
	if (place.reg >= 0) return place.reg;
	if (types->is_aggregate(place.type) && place.offset == 0) return place.address;

	int result = new_register();
	if (types->is_aggregate(place.type)) emit(OP_OFFSET, result, place.address, constant(1), place.offset);
	else emit_typed(TYPED_LOAD, kind_of(place.type), result, place.address, -1, place.offset);
	return result;
}

void BytecodeBuilder::store(const Place& place, int value) {
	if (place.reg >= 0) emit(OP_MOVE, place.reg, value);
	else if (types->is_aggregate(place.type)) emit(OP_COPY, load(place), value, -1, types->size_of(place.type));
	else emit_typed(TYPED_STORE, kind_of(place.type), place.address, value, -1, place.offset);
}

// ---------------------------------------------------------------- expressions

int BytecodeBuilder::build_expression(AST_Expression* expression) {
	if (expression->token != NULL) where = expression->token;

	AST_Type* type = types->type_of(expression);
	if (types->is_basic(type, AST_Type_definition)) {
		AST_Type* value = types->static_type(expression);
		if (value != NULL) {
			return constant_type(value);
		}
	}
	check_owner(expression, type);

	switch (expression->type) {
	case AST_LITERAL: {
		auto literal = (AST_Literal*)expression;
		if (literal->value_type == LITERAL_STRING) return constant_string(literal->string_value);
		if (literal->value_type == LITERAL_FLOAT) return constant_float(literal->float_value, type);
		return constant(literal->integer_value);
	}
	case AST_IDENT:		return build_ident((AST_Ident*)expression);
	case AST_PROCEDURE:
		if (expression->flags & AST_PROCEDURE_FLAG_C_CALL) return build_callback((AST_Procedure*)expression, expression->token);
		return build_procedure_value((AST_Procedure*)expression);
	case AST_BINARY:	return build_binary((AST_Binary*)expression);
	case AST_UNARYOP:	return build_unary((AST_Unary*)expression);
	case AST_CONDITION:	return build_choice((AST_Condition*)expression, type);
	case AST_STORED:	return build_stored((AST_Stored*)expression);
	case AST_TYPESIZEOF: {
		if (expression->flags & AST_TYPESIZEOF_IS_MEMBERSOF) {
			bool is_type, is_pointer;
			AST_Type* of = types->type_in_membersof(expression, &is_type, &is_pointer);
			if (of->kind == AST_TYPE_STRUCT) return build_description_member(constant_type(of), "members");
			return build_enum_values((AST_Array*)type);
		}
		long long size;
		types->const_int(expression, &size);
		return constant(size);
	}
	case AST_CAST: {
		auto cast = (AST_Cast*)expression;
		if (types->is_list(cast->cast_expression)) return build_list_value((AST_Block*)cast->cast_expression, type);
		double number;
		if (types->is_basic(type, AST_Type_f64) && types->const_float(cast->cast_expression, &number)) return constant_float(number, type);
		auto conversion = types->find_conversion(types->type_of(cast->cast_expression), type, true);
		if (conversion != NULL) return build_call_procedure(conversion->procedure, { cast->cast_expression });
		AST_Type* from = types->type_of(cast->cast_expression);
		if (types->is_view(type) && !types->is_read_only_view(type) && (types->is_read_only_view(from) || (types->is_fixed_array(from) && types->is_read_only(cast->cast_expression))))
			interpret->fail(cast->token, "This memory is only for reading, so it can't be used as '%s'", types->type_to_string(type).c_str());
		int value = build_expression(cast->cast_expression);
		where = cast->token;
		return convert(value, types->type_of(cast->cast_expression), type, true);
	}
	case AST_TYPE: {
		auto index = (AST_Array*)expression;
		AST_Type* left = types->type_of(index->point_to);
		if (index->size->type == AST_RANGE) return build_part(index);

		if (types->is_basic(left, AST_Type_string)) {
			if (!types->is_integer(types->type_of(index->size))) interpret->fail(index->size->token, "Index must be integer");
			int text = keep_value(build_expression(index->point_to), index->size);
			int position = build_expression(index->size);
			int count = new_register();
			if (check_indexes) emit_typed(TYPED_LOAD, KIND_S64, count, text, -1, offsetof(StringValue, count));
			check_index(position, count);
			int address = new_register();
			emit_typed(TYPED_LOAD, KIND_POINTER, address, text, -1, offsetof(StringValue, data));
			emit(OP_OFFSET, address, address, position, 1);
			emit_typed(TYPED_LOAD, KIND_U8, address, address);
			return address;
		}
		if (left->kind == AST_TYPE_ARRAY || left->kind == AST_TYPE_POINTER) return load(place_of_index(index));
		auto found = types->find_operator(TOKEN_EMPTY_INDEX, index->point_to, index->size, index->token);
		AST_Expression* object = index->point_to;
		if (!types->is_pointer(left) && types->is_pointer(types->type_of_declaration(types->parameters(found->procedure)[0])))
			object = make_unary(interpret, UNOP_REF, object, index->token);
		where = index->token;
		return build_call_procedure(found->procedure, { object, index->size });
	}
	}
	interpret->fail(expression->token, "This can't be used as value");
}

const char* BytecodeBuilder::copy_hint(AST_Type* from, AST_Type* to) { return types->is_text_part(from) && types->is_basic(to, AST_Type_string) ? ", text.copy() makes string from char[..]" : ""; }

int BytecodeBuilder::build_value(AST_Expression* expression, AST_Type* type, bool is_foreign) {
	if (types->is_list(expression)) return build_list_value((AST_Block*)expression, type);
	types->set_short(expression, type);
	if (expression->type == AST_CONDITION) {
		types->type_of(expression); //reports different types of branches
		where = expression->token;
		return build_choice((AST_Condition*)expression, type);
	}
	if (types->is_procedure(type)) {
		auto procedure = types->procedure_value(expression, type);
		if (procedure != NULL) return build_procedure_value(procedure);
	}
	double constant_number;
	if (types->is_basic(type, AST_Type_f64) && types->const_float(expression, &constant_number)) return constant_float(constant_number, type);

	AST_Type* from = types->type_of(expression);
	if (types->is_basic(type, AST_Type_float) && types->is_basic(from, AST_Type_f64) && types->can_convert_alone(from, type, expression) != CONVERSION_NONE) {
		types->const_float(expression, &constant_number);
		return constant_float(constant_number, type);
	}
	if (types->can_convert_alone(from, type, expression, is_foreign) == CONVERSION_NONE) {
		auto conversion = types->find_conversion(from, type, false);
		if (conversion != NULL) {
			if (expression->token != NULL) where = expression->token;
			return build_call_procedure(conversion->procedure, { expression });
		}
	}

	bool is_same = types->same_type(from, type);
	if (is_same) stored_value = expression;
	int value = build_expression(expression);
	if (types->is_basic(from, AST_Type_void)) interpret->fail(expression->token, "This has no value");
	if (is_same) {
		if (is_foreign || is_new_value(expression)) return value;
		if (expression->token != NULL) where = expression->token;
		return copy_owned(value, type);
	}

	bool allowed = types->can_convert_alone(from, type, expression, is_foreign) != CONVERSION_NONE;

	//assigment can make number smaller, but constant must always fit
	long long number;
	if (!allowed && types->is_integer(from) && types->is_integer(type) && type->kind != AST_TYPE_ENUM
		&& !types->is_basic(type, AST_Type_bool) && !types->const_int(expression, &number)) allowed = true;

	if (!allowed) {
		if (from->kind == AST_TYPE_ARRAY && (types->is_view(type) || types->is_pointer(type)) && types->can_cast_alone(types->make_array(((AST_Array*)from)->element, 1), type))
			interpret->fail(expression->token, "This memory is only for reading, so it can't be used as '%s'", types->type_to_string(type).c_str());
		if (types->is_integer(from) && types->is_integer(type) && types->const_int(expression, &number))
			interpret->fail(expression->token, "Number %lld can't be converted to '%s'", number, types->type_to_string(type).c_str());
		interpret->fail(expression->token, "Type '%s' can't be converted to '%s'%s", types->type_to_string(from).c_str(), types->type_to_string(type).c_str(), copy_hint(from, type));
	}

	return convert(value, from, type, false);
}

//One of more values from the call
int BytecodeBuilder::convert_returned(int reg, AST_Type* from, AST_Type* to, Token* token) {
	if (types->can_convert(from, to, NULL) == CONVERSION_NONE)
		interpret->fail(token, "Type '%s' can't be converted to '%s'%s", types->type_to_string(from).c_str(), types->type_to_string(to).c_str(), copy_hint(from, to));
	if (types->is_view(to) && types->is_fixed_array(from))
		interpret->fail(token, "This array is only temporary, save it to variable before it's used as '%s'", types->type_to_string(to).c_str());
	auto conversion = types->can_convert_alone(from, to, NULL) == CONVERSION_NONE ? types->find_conversion(from, to, false) : NULL;
	if (conversion == NULL) return convert(reg, from, to, false);
	int value = convert(reg, from, types->type_of_declaration(types->parameters(conversion->procedure).front()), false);
	int converted = new_register();
	emit(OP_MOVE, converted, value);
	return build_call(conversion->procedure, converted, 1);
}

int BytecodeBuilder::convert(int reg, AST_Type* from, AST_Type* to, bool is_cast) {
	if (types->same_type(from, to)) return reg;

	if (types->is_text_part(to) && types->is_basic(from, AST_Type_string)) return reg;
	if (types->is_view(to) && types->is_fixed_array(from)) return build_view(reg, from);
	if (types->is_read_only_view(to) && types->is_view(from) && types->can_cast_alone(from, to)) return reg;
	if (types->is_view(from) && types->is_pointer(to)) {
		int data = new_register();
		emit_typed(TYPED_LOAD, KIND_POINTER, data, reg);
		return data;
	}

	bool from_int = types->is_integer(from);
	bool to_int = types->is_integer(to);
	bool from_float = types->is_float(from);
	bool to_float = types->is_float(to);
	bool from_pointer = types->is_pointer(from);
	bool to_pointer = types->is_pointer(to);

	if (from_pointer && to_pointer) return reg;
	if ((types->is_procedure(from) && to_pointer) || (types->is_procedure(to) && (from_pointer || from_int))) return reg; //number can be only 0
	if (types->is_aggregate(from) && (to_pointer || types->is_aggregate(to)) && !is_cast) return reg;
	if (from->kind == AST_TYPE_ARRAY && to_pointer) return reg; //value of array is its address
	if (from_pointer && types->is_aggregate(to) && !is_cast) return reg;

	if (from_pointer && types->is_basic(to, AST_Type_string)) return build_string_from_c(reg);
	int result = new_register();

	if (types->is_basic(from, AST_Type_string) && to_pointer) {
		emit_typed(TYPED_LOAD, KIND_POINTER, result, reg, -1, offsetof(StringValue, data));
		return result;
	}

	if (types->is_basic(to, AST_Type_bool) && (from_int || from_float || from_pointer)) {
		emit_typed(TYPED_NE, kind_of(from), result, reg, constant(0));
		return result;
	}
	if (from_int && to_float) {
		if (kind_of(from) == KIND_U64) emit(kind_of(to) == KIND_F32 ? OP_U64_TO_F32 : OP_U64_TO_F64, result, reg);
		else emit_typed(TYPED_FROM_INT, kind_of(to), result, reg);
		return result;
	}
	if (from_float && (to_int || to_float)) {
		emit_typed(kind_of(from) == KIND_F32 ? TYPED_FROM_F32 : TYPED_FROM_F64, kind_of(to), result, reg);
		return result;
	}
	if ((from_int || from_pointer) && (to_int || to_pointer)) {
		emit_typed(TYPED_FROM_INT, kind_of(to), result, reg);
		return result;
	}

	interpret->fail(where, "Type '%s' can't be converted to '%s'%s", types->type_to_string(from).c_str(), types->type_to_string(to).c_str(), copy_hint(from, to));
}

int BytecodeBuilder::build_truth(AST_Expression* expression) {
	int value = build_expression(expression);
	AST_Type* type = types->type_of(expression);
	if (types->is_basic(type, AST_Type_bool)) return value;
	if (!types->is_integer(type) && !types->is_pointer(type) && !types->is_float(type) && !types->is_procedure(type))
		interpret->fail(expression->token, "Type '%s' can't be used as condition", types->type_to_string(type).c_str());

	int result = new_register();
	emit_typed(TYPED_NE, kind_of(type), result, value, constant(0));
	return result;
}

//Value can be in register of variable, so next expression could change it: x + x++
int BytecodeBuilder::keep_value(int reg, AST_Expression* next) {
	if (next->type == AST_LITERAL || next->type == AST_IDENT) return reg;
	int copy = new_register();
	emit(OP_MOVE, copy, reg);
	return copy;
}

//Address for system, it calls the procedure as C
int BytecodeBuilder::build_callback(AST_Procedure* procedure, Token* token) {
	if (types->parameters(procedure).size() != 4)
		interpret->fail(token, "Procedure with #c_call must have four parameters like window procedure");
	vector<ValueKind> kinds;
	for (auto param : types->parameters(procedure)) {
		AST_Type* type = types->type_of_declaration(param);
		if (!types->is_integer(type) && !types->is_pointer(type)) interpret->fail(param->token, "Parameter of #c_call can be only number or pointer");
		kinds.push_back(kind_of(type));
	}
	int index = procedure_index(procedure);
	program.procedures[index].callback_parameters = kinds;
	program.procedures[index].callback_returns = !types->return_types(procedure).empty();
	int result = new_register();
	emit(OP_CALLBACK, result, -1, -1, index);
	return result;
}

//f: (s64) -> s64 = add;
int BytecodeBuilder::build_procedure_value(AST_Procedure* procedure) {
	int result = new_register();
	emit(OP_CALLBACK, result, -1, CALLBACK_VALUE, procedure_index(procedure));
	return result;
}

int BytecodeBuilder::build_ident(AST_Ident* ident) {
	auto declaration = types->find_declaration(ident->name->value, ident->scope);

	if (declaration->value != NULL && declaration->value->type == AST_PROCEDURE) {
		auto procedure = (AST_Procedure*)declaration->value;
		if (procedure->flags & AST_PROCEDURE_FLAG_C_CALL) return build_callback(procedure, ident->name);
		return build_procedure_value(types->procedure_value(ident, NULL));
	}

	if (declaration->flags & AST_DECLARATION_FLAG_CONSTANT) {
		long long number;
		types->const_int(ident, &number); //reports a: s64 : a;
	}
	if (declaration->flags & AST_DECLARATION_FLAG_CONSTANT) {
		SameLine line(this);
		return build_value(declaration->value, types->type_of_declaration(declaration));
	}

	return load(place_of(ident));
}

//Other prelude doesn't have to have join, then + is only normal operator
AST_Procedure* BytecodeBuilder::find_join(AST_Operator* op) {
	if (op->operation != BINOP_PLUS || find(prelude->expressions.begin(), prelude->expressions.end(), op) == prelude->expressions.end()) return NULL;
	for (auto it : types->parameters(op->procedure)) if (!types->is_text(types->type_of_declaration(it))) return NULL;

	for (auto it : prelude->expressions) {
		if (it->type != AST_DECLARATION || ((AST_Declaration*)it)->param_list != NULL || ((AST_Declaration*)it)->ident->name->value != "join") continue;
		auto value = ((AST_Declaration*)it)->value;
		if (value == NULL || value->type != AST_PROCEDURE) continue;
		auto procedure = (AST_Procedure*)value;
		if (procedure->flags != 0 || procedure->body == NULL) continue;
		auto params = types->parameters(procedure);
		auto returned = types->return_types(procedure);
		if (params.size() != 2 || returned.size() != 1 || !types->is_basic(returned[0], AST_Type_string)) continue;
		AST_Type* list = types->type_of_declaration(params[0]);
		if (list->kind != AST_TYPE_POINTER || !types->is_basic(((AST_Pointer*)list)->point_type, AST_Type_string)) continue;
		if (types->is_basic(types->type_of_declaration(params[1]), AST_Type_s64)) return procedure;
	}
	return NULL;
}

void BytecodeBuilder::collect_texts(AST_Expression* expression, AST_Operator* op, vector<AST_Expression*>& parts) {
	auto binary = (AST_Binary*)expression;
	auto found = expression->type == AST_BINARY && binary->operation == BINOP_PLUS ? types->find_operator(BINOP_PLUS, binary->left, binary->right, binary->token) : NULL;
	if (found == NULL || (found != op && find_join(found) == NULL)) { //there is one for string and one for char[..]
		parts.push_back(expression);
		return;
	}
	collect_texts(binary->left, op, parts);
	collect_texts(binary->right, op, parts);
}

// a + b + c is one call with all texts, texts written in the code next to each other are joined already now
int BytecodeBuilder::build_join(AST_Binary* binary, AST_Operator* op) {
	auto join = find_join(op);
	if (join == NULL) return -1;
	vector<AST_Expression*> parts;
	collect_texts(binary, op, parts);

	auto is_text = [](AST_Expression* it) { return it->type == AST_LITERAL && ((AST_Literal*)it)->value_type == LITERAL_STRING; };
	int count = 0;
	for (size_t i = 0; i < parts.size(); i++) if (i == 0 || !is_text(parts[i]) || !is_text(parts[i - 1])) count++;
	program.join_procedure = procedure_index(join); //optimizer can need it also for two texts
	if (parts.size() == 2 && count == 2) return -1;

	int size = types->size_of(interpret->type_string);
	int list = -1;
	if (count > 1) {
		list = new_register();
		emit(OP_LOCAL_ADDRESS, list, -1, -1, new_memory(count * size));
	}
	int index = 0;
	for (size_t i = 0; i < parts.size(); i++) {
		int value;
		if (is_text(parts[i])) {
			string text = ((AST_Literal*)parts[i])->string_value;
			while (i + 1 < parts.size() && is_text(parts[i + 1])) text += ((AST_Literal*)parts[++i])->string_value;
			value = constant_string(text);
			if (count == 1) return value;
		}
		else if (types->is_text_part(types->type_of(parts[i]))) value = build_expression(parts[i]);
		else value = build_value(parts[i], interpret->type_string);
		emit_typed(TYPED_STORE, kind_of(interpret->type_string), list, value, -1, (long long)index++ * size);
	}

	where = binary->token;
	int first = new_register(2);
	emit(OP_MOVE, first, list);
	emit(OP_MOVE, first + 1, constant(count));
	int result = build_call(join, first, 2);
	program.text_joins.insert((int)program.code.size() - 1);
	return result;
}

//Bytes in UTF-8, wrong number is written as 0xFFFD, which has 3
int BytecodeBuilder::build_letter_count(int letter) {
	int count = constant(4);
	auto subtract = [&](int smaller, int bigger) {
		int is_less = new_register(), result = new_register();
		emit_typed(TYPED_LE, KIND_S64, is_less, smaller, bigger);
		emit_typed(TYPED_SUB, KIND_S64, result, count, is_less);
		count = result;
	};
	for (long long last : { 0x7F, 0x7FF, 0xFFFF }) subtract(letter, constant(last));
	subtract(constant(0x110000), letter);
	return count;
}

int BytecodeBuilder::build_binary(AST_Binary* binary) {
	if (binary->operation == BINOP_ASIGN || assigned_operation(binary->operation) != 0) return build_assigment(binary);
	switch (binary->operation) {
	case BINOP_LOGIC_AND:
	case BINOP_LOGIC_OR:
		return build_logic(binary);
	case BINOP_DOT: {
		long long enum_count;
		if (types->is_known_count(binary, &enum_count) || types->is_type_question(binary, &enum_count)) return constant(enum_count);
		auto member = types->find_enum_member(binary);
		if (member != NULL) {
			AST_Type* type = types->static_type(binary->left);
			return type->kind == AST_TYPE_VARIANT ? build_variant(type, member, NULL) : constant(member->enum_value);
		}

		AST_Type* type = types->type_of(binary->left);
		auto& name = ((AST_Ident*)binary->right)->name->value;
		if (types->is_letter(type)) {
			long long count;
			if (types->const_int(binary, &count)) return constant(count);
			int letter = build_expression(binary->left);
			return types->is_basic(type, AST_Type_char) ? constant(1) : build_letter_count(convert(letter, type, interpret->type_s64, true));
		}
		if (type->kind == AST_TYPE_ENUM) {
			long long number;
			if (types->const_int(binary->left, &number)) {
				types->size_of(type);
				for (auto it : ((AST_Enum*)type)->members->expressions)
					if (((AST_Declaration*)it)->enum_value == number) return constant_string(((AST_Declaration*)it)->ident->name->value);
			}
			return build_enum_name((AST_Enum*)type, build_expression(binary->left));
		}
		if (type->kind == AST_TYPE_VARIANT && name == "name" && !(binary->flags & BINOP_FLAG_PAYLOAD)) return build_enum_name(((AST_Struct*)type)->tag, load_tag(build_expression(binary->left), type));
		if (types->is_basic(type, AST_Type_definition) && name == "name") {
			AST_Type* known = types->static_type(binary->left);
			if (known != NULL) return constant_string(types->type_to_string(known)); //without the whole description
		}
		if (types->is_basic(type, AST_Type_string)) {
			int text = build_expression(binary->left);
			int result = new_register();
			if (name == "data") emit_typed(TYPED_LOAD, KIND_POINTER, result, text, -1, offsetof(StringValue, data));
			else emit_typed(TYPED_LOAD, KIND_S64, result, text, -1, offsetof(StringValue, count));
			return result;
		}
		if (types->is_fixed_array(type))
			return name == "data" ? build_expression(binary->left) : constant(((AST_Array*)type)->count);
		return load(place_of_member(binary));
	}
	}

	auto variant = types->tested_variant(binary);
	if (variant != NULL) {
		AST_Type* type = types->variant_type(types->type_of(binary->left));
		int tag = load_tag(build_expression(binary->left), type);
		where = binary->token;
		return build_operation(binary->operation, tag, constant(variant->enum_value), ((AST_Struct*)type)->tag);
	}

	auto op = types->find_operator(binary->operation, binary->left, binary->right, binary->token);
	if (op != NULL) {
		int text = build_join(binary, op);
		return text >= 0 ? text : build_call_procedure(op->procedure, { binary->left, binary->right });
	}

	AST_Type* left_type = types->type_of(binary->left);
	AST_Type* right_type = types->type_of(binary->right);

	//comparing of types is known already now
	AST_Type* left_static = types->static_type(binary->left);
	AST_Type* right_static = types->static_type(binary->right);
	if (left_static != NULL && right_static != NULL)
		return constant(types->same_type(left_static, right_static) == (binary->operation == BINOP_ISEQUAL));

	if (binary->operation == BINOP_SHIFT_LEFT || binary->operation == BINOP_SHIFT_RIGHT) {
		AST_Type* type = types->type_of(binary);
		long long count;
		if (types->const_int(binary->right, &count) && (count < 0 || count > 63)) interpret->fail(binary->token, "Shift must be from 0 to 63");
		int left = keep_value(build_expression(binary->left), binary->right);
		int right = build_expression(binary->right);
		where = binary->token;
		return build_operation(binary->operation, left, right, type);
	}

	if (types->is_compared_struct(binary)) {
		types->type_of(binary); //checks members
		int left = keep_value(build_expression(binary->left), binary->right);
		int right = build_expression(binary->right);
		where = binary->token;
		return build_compare(left, right, left_type, binary->operation == BINOP_ISEQUAL);
	}

	AST_Type* common = types->common_type(binary->left, binary->right, binary->token);
	if (types->is_basic(common, AST_Type_f64)) { //number in the code must have the full precision
		int left = keep_value(build_value(binary->left, common), binary->right);
		int right = build_value(binary->right, common);
		where = binary->token;
		return build_operation(binary->operation, left, right, common);
	}

	int left = keep_value(build_expression(binary->left), binary->right);
	int right = build_expression(binary->right);
	where = binary->token;

	bool is_sum = binary->operation == BINOP_PLUS || binary->operation == BINOP_MINUS;
	if (is_sum && (types->is_pointer(left_type) || types->is_pointer(right_type))) { //pointer moves by elements
		if (types->is_pointer(right_type)) {
			swap(left, right);
			swap(left_type, right_type);
		}
		int size = 1;
		if (left_type->kind == AST_TYPE_POINTER) size = max(1, types->size_of(((AST_Pointer*)left_type)->point_type));
		int result = new_register();
		emit(OP_OFFSET, result, left, right, binary->operation == BINOP_PLUS ? size : -size);
		return result;
	}

	if ((types->is_basic(common, AST_Type_bool) || types->is_letter(common)) && types->is_basic(types->type_of(binary), AST_Type_s64)) common = interpret->type_s64;
	left = convert(left, left_type, common, true);
	right = convert(right, right_type, common, true);
	return build_operation(binary->operation, left, right, common);
}

int BytecodeBuilder::build_compare(int left, int right, AST_Type* type, bool is_equal) {
	int result = new_register();
	vector<int> differences;
	compare_parts(left, right, type, differences);
	emit(OP_MOVE, result, constant(is_equal));
	int jump_to_end = emit(OP_JUMP, -1);
	set_jumps(differences);
	emit(OP_MOVE, result, constant(!is_equal));
	set_jump(jump_to_end);
	return result;
}

//Jumps away with the first difference. Values of structs and arrays are addresses
void BytecodeBuilder::compare_parts(int left, int right, AST_Type* type, vector<int>& differences) {
	if (!types->is_aggregate(type) || types->is_text_part(type)) {
		differences.push_back(emit(OP_JUMP_IF_NOT, -1, build_operation(BINOP_ISEQUAL, left, right, type)));
		return;
	}
	Place a, b;
	if (types->is_fixed_array(type)) {
		a.type = b.type = ((AST_Array*)type)->element;
		int position = new_register();
		emit(OP_MOVE, position, constant(0));
		int start = (int)program.code.size();
		int pass = new_register();
		emit_typed(TYPED_LT, KIND_S64, pass, position, constant(((AST_Array*)type)->count));
		int jump_to_end = emit(OP_JUMP_IF_NOT, -1, pass);
		a.address = new_register();
		b.address = new_register();
		emit(OP_OFFSET, a.address, left, position, types->size_of(a.type));
		emit(OP_OFFSET, b.address, right, position, types->size_of(b.type));
		int left_element = load(a);
		int right_element = load(b);
		compare_parts(left_element, right_element, a.type, differences);
		emit_typed(TYPED_ADD, KIND_S64, position, position, constant(1));
		emit(OP_JUMP, -1, -1, -1, start);
		set_jump(jump_to_end);
		return;
	}
	for (auto it : ((AST_Struct*)type)->members->expressions) {
		auto member = (AST_Declaration*)it;
		a.type = b.type = types->type_of_declaration(member);
		a.address = left;
		b.address = right;
		a.offset = b.offset = member->offset;
		int left_member = load(a);
		int right_member = load(b);
		auto own = types->is_aggregate(a.type) ? types->find_own_compare(a.type) : NULL;
		if (own == NULL) {
			compare_parts(left_member, right_member, a.type, differences);
			continue;
		}
		int first = new_register(2);
		emit(OP_MOVE, first, left_member);
		emit(OP_MOVE, first + 1, right_member);
		differences.push_back(emit(OP_JUMP_IF_NOT, -1, build_call(own, first, 2)));
	}
}

int BytecodeBuilder::build_operation(int operation, int left, int right, AST_Type* type) {
	int result = new_register();

	if (types->is_text(type)) {
		if (runtime != NULL) result = call_runtime("string_equal", { left, right });
		else emit(OP_STRING_EQ, result, left, right);
		if (operation == BINOP_ISNOTEQUAL) emit(OP_NOT, result, result);
		return result;
	}

	TypedInstruction instruction = TYPED_ADD;
	switch (operation) {
	case BINOP_PLUS:			instruction = TYPED_ADD; break;
	case BINOP_MINUS:			instruction = TYPED_SUB; break;
	case BINOP_TIMES:			instruction = TYPED_MUL; break;
	case BINOP_DIV:				instruction = TYPED_DIV; break;
	case BINOP_MOD:				instruction = TYPED_MOD; break;
	case BINOP_BITWISE_AND:		instruction = TYPED_BIT_AND; break;
	case BINOP_BITWISE_OR:		instruction = TYPED_BIT_OR; break;
	case BINOP_BITWISE_XOR:		instruction = TYPED_BIT_XOR; break;
	case BINOP_SHIFT_LEFT:		instruction = TYPED_SHIFT_LEFT; break;
	case BINOP_SHIFT_RIGHT:		instruction = TYPED_SHIFT_RIGHT; break;
	case BINOP_ISEQUAL:			instruction = TYPED_EQ; break;
	case BINOP_ISNOTEQUAL:		instruction = TYPED_NE; break;
	case BINOP_LESS:			instruction = TYPED_LT; break;
	case BINOP_LESSEQUAL:		instruction = TYPED_LE; break;
	case BINOP_GREATER:			instruction = TYPED_LT; swap(left, right); break; // a > b is b < a
	case BINOP_GREATEREQUAL:	instruction = TYPED_LE; swap(left, right); break;
	default: interpret->fail(where, "Unknown binary operation");
	}
	emit_typed(instruction, kind_of(type), result, left, right);
	return result;
}

//Variable which can't be seen from the program, returns node with its value
AST_Ident* BytecodeBuilder::hidden_variable(AST_Type* type, int reg, Token* token, AST_Block* scope) {
	auto block = interpret->create<AST_Block>(token, scope);
	auto declaration = interpret->create<AST_Declaration>(token, block);
	auto ident = interpret->create<AST_Ident>(token, block);
	ident->name = interpret->arena.make<Token>();
	*ident->name = *token;
	ident->name->value = " value";
	declaration->ident = ident;
	declaration->inferred_type = type;
	block->expressions.push_back(declaration);
	if (types->is_aggregate(type)) store(new_variable(declaration, type), reg);
	else {
		variables[declaration] = { STORAGE_REGISTER, reg, current };
		add_variable_info(declaration, type, variables[declaration]);
	}
	set_variable_ready(declaration);
	return ident;
}


// numbers[0] = 5; by operator []=
int BytecodeBuilder::build_own_set(AST_Array* index, AST_Procedure* setter, AST_Expression* value) {
	auto params = types->parameters(setter);
	AST_Expression* object = index->point_to;
	if (types->is_pointer(types->type_of_declaration(params[0]))) object = make_unary(interpret, UNOP_REF, object, index->token);
	check_view(value, types->type_of_declaration(params[2]));
	where = index->token;
	return build_call_procedure(setter, { object, index->size, value });
}

// numbers[0] += 5; is numbers[0] = numbers[0] + 5; but the array and the index are computed only once
int BytecodeBuilder::build_own_change(AST_Array* index, AST_Procedure* setter, int operation, AST_Expression* right, Token* token) {
	auto object = index->point_to;
	int address = new_register();
	emit(OP_MOVE, address, build_unary(make_unary(interpret, UNOP_REF, object, index->token)));
	AST_Type* key_type = types->type_of_declaration(types->parameters(setter)[1]);
	int key = build_value(index->size, key_type);
	if (!types->is_aggregate(key_type)) {
		int kept = new_register();
		emit(OP_MOVE, kept, key);
		key = kept;
	}

	auto element = interpret->create<AST_Array>(index->token, index->scope);
	element->flags |= ARRAY_IDENT;
	element->point_to = make_unary(interpret, UNOP_DEF, hidden_variable(types->make_pointer(types->type_of(object)), address, index->token, index->scope), index->token);
	element->size = hidden_variable(key_type, key, index->token, index->scope);
	auto value = interpret->create<AST_Binary>(token, index->scope);
	value->operation = operation;
	value->left = element;
	value->right = right;
	return build_own_set(element, setter, value);
}

int BytecodeBuilder::build_assigment(AST_Binary* binary) {
	if (binary->left->type == AST_PARAMLIST) { // a, b = b, a;
		auto& targets = ((AST_ParamList*)binary->left)->expressions;
		int first;

		if (binary->right->type == AST_PARAMLIST) {
			auto& values = ((AST_ParamList*)binary->right)->expressions;
			if (values.size() != targets.size()) interpret->fail(binary->token, "Expected %d values but got %d", (int)targets.size(), (int)values.size());

			first = new_register((int)values.size());
			for (size_t i = 0; i < values.size(); i++) {
				AST_Type* type = types->type_of(targets[i]);
				check_view(values[i], type);
				int value = build_value(values[i], type);
				if (types->is_aggregate(type)) { //value is only address, target could be overwritten by the previous one
					int copy = new_register();
					int size = types->size_of(type);
					emit(OP_LOCAL_ADDRESS, copy, -1, -1, new_memory(size));
					emit(OP_COPY, copy, value, -1, size);
					value = copy;
				}
				emit(OP_MOVE, first + (int)i, value);
			}
		}
		else {
			if (binary->right->type != AST_UNARYOP || ((AST_Unary*)binary->right)->operation != UNOP_CALL)
				interpret->fail(binary->token, "Expected %d values", (int)targets.size());
			auto returned = types->return_types(types->resolve_call((AST_Unary*)binary->right));
			if (returned.size() < targets.size())
				interpret->fail(binary->token, "Expected %d values but got %d", (int)targets.size(), (int)returned.size());
			((AST_Unary*)binary->right)->used_values = (int)targets.size();
			stored_value = binary->right;
			first = build_expression(binary->right);
			for (size_t i = 0; i < targets.size(); i++) {
				AST_Type* type = types->type_of(targets[i]);
				int converted = convert_returned(first + (int)i, returned[i], type, targets[i]->token);
				if (converted != first + (int)i) emit(OP_MOVE, first + (int)i, converted);
			}
		}

		for (size_t i = 0; i < targets.size(); i++) {
			auto setter = types->find_setter(targets[i]);
			if (setter != NULL) {
				auto hidden = hidden_variable(types->type_of(targets[i]), first + (int)i, targets[i]->token, binary->scope);
				hidden->flags |= AST_IDENT_FLAG_NEW_VALUE;
				build_own_set((AST_Array*)targets[i], setter, hidden);
				continue;
			}
			auto place = place_of(with_place(targets[i], true));
			if (types->needs_free(place.type)) build_free(load(place), place.type);
			store(place, first + (int)i);
		}
		return first;
	}
	auto setter = types->find_setter(binary->left);
	if (setter != NULL) {
		if (binary->operation == BINOP_ASIGN) return build_own_set((AST_Array*)binary->left, setter, binary->right);
		return build_own_change((AST_Array*)binary->left, setter, assigned_operation(binary->operation), binary->right, binary->token);
	}

	AST_Type* type = types->type_of(binary->left);

	if (binary->operation == BINOP_ASIGN) {
		check_view(binary->right, type);
		int value = keep_value(build_value(binary->right, type), binary->left);
		auto place = place_of(with_place(binary->left, true));
		if (types->needs_free(type)) build_free(load(place), type);
		store(place, value);
		return value;
	}

	int operation = assigned_operation(binary->operation);
	types->set_short(binary->right, type);
	if (types->find_operator(operation, binary->left, binary->right, binary->token) != NULL) { //a += b is a = a + b, but the place is computed only once
		auto target = binary->left;
		if (target->type != AST_IDENT) {
			target = with_place(target, true);
			int address = new_register();
			emit(OP_MOVE, address, build_unary(make_unary(interpret, UNOP_REF, target, binary->token)));
			target = make_unary(interpret, UNOP_DEF, hidden_variable(types->make_pointer(type), address, binary->token, binary->scope), binary->token);
		}
		auto value = interpret->create<AST_Binary>(binary->token, binary->scope);
		value->operation = operation;
		value->left = target;
		value->right = binary->right;
		auto assigment = interpret->create<AST_Binary>(binary->token, binary->scope);
		assigment->operation = BINOP_ASIGN;
		assigment->left = target;
		assigment->right = value;
		return build_assigment(assigment);
	}
	AST_Type* right_type = types->type_of(binary->right);
	if (types->is_basic(type, AST_Type_f64) && types->can_convert(right_type, type, binary->right) != CONVERSION_NONE) right_type = type;
	int right = keep_value(build_value(binary->right, right_type), binary->left);
	auto place = place_of(with_place(binary->left, true));
	where = binary->token;
	int value = load(place);

	if (types->is_pointer(type) && types->is_integer(right_type) && (operation == BINOP_PLUS || operation == BINOP_MINUS)) {
		int size = type->kind == AST_TYPE_POINTER ? max(1, types->size_of(((AST_Pointer*)type)->point_type)) : 1;
		int result = new_register();
		emit(OP_OFFSET, result, value, right, operation == BINOP_PLUS ? size : -size);
		store(place, result);
		return result;
	}

	if (operation == BINOP_SHIFT_LEFT || operation == BINOP_SHIFT_RIGHT) {
		if (!types->is_integer(type) || !types->is_integer(right_type) || types->is_basic(type, AST_Type_bool) || type->kind == AST_TYPE_ENUM)
			interpret->fail(binary->token, "This operator can't be used with '%s'", types->type_to_string(type).c_str());
		long long count;
		if (types->const_int(binary->right, &count) && (count < 0 || count > 63)) interpret->fail(binary->token, "Shift must be from 0 to 63");
		int result = build_operation(operation, value, right, type);
		store(place, result);
		return result;
	}

	AST_Type* common = types->common_type(binary->left, binary->right, binary->token);
	bool is_bitwise = operation == BINOP_BITWISE_AND || operation == BINOP_BITWISE_OR || operation == BINOP_BITWISE_XOR;
	if (is_bitwise && types->is_integer(type) && types->same_type(type, right_type)) { //also bool and enum
		int result = build_operation(operation, value, right, type);
		store(place, result);
		return result;
	}
	bool is_number = types->is_integer(common) || types->is_float(common);
	if (!is_number || types->is_basic(type, AST_Type_bool) || type->kind == AST_TYPE_ENUM)
		interpret->fail(binary->token, "This operator can't be used with '%s'", types->type_to_string(type).c_str());
	if (types->is_float(common) && (is_bitwise || operation == BINOP_MOD)) interpret->fail(binary->token, "This operator can't be used with '%s'", types->type_to_string(common).c_str());
	if (types->is_float(common) && !types->same_type(common, type))
		interpret->fail(binary->token, "Type '%s' can't be converted to '%s'", types->type_to_string(common).c_str(), types->type_to_string(type).c_str());

	value = convert(value, type, common, true);
	right = convert(right, right_type, common, true);
	int result = build_operation(operation, value, right, common);
	result = convert(result, common, type, true);
	store(place, result);
	return result;
}

//Right side is executed only when it's needed
int BytecodeBuilder::build_logic(AST_Binary* binary) {
	int result = new_register();
	emit(OP_MOVE, result, build_truth(binary->left));
	int jump = emit(binary->operation == BINOP_LOGIC_AND ? OP_JUMP_IF_NOT : OP_JUMP_IF, -1, result);
	emit(OP_MOVE, result, build_truth(binary->right));
	set_jump(jump);
	return result;
}

int BytecodeBuilder::build_unary(AST_Unary* unary) {
	AST_Type* type = types->type_of(unary);

	switch (unary->operation) {
	case UNOP_CALL:	return build_call(unary);
	case UNOP_VARIANT: return build_variant(type, types->find_variant(unary->left), unary->arguments->expressions[0]);
	case UNOP_DEF:	return load(place_of(unary));
	case UNOP_REF: {
		auto object = with_place(unary->left, false);
		Token* index = copied_index(object);
		if (index != NULL && (unary->flags & UNOP_FLAG_RECEIVER) && object->type == AST_TYPE && types->type_of(((AST_Array*)object)->point_to)->kind == AST_TYPE_STRUCT) {
			int address = build_expression(object);
			index_copies.push_back({ current, address, (int)program.code.size(), index });
			return address;
		}
		auto place = place_of(object);
		if (index != NULL) index_copies.push_back({ current, place.address, (int)program.code.size(), index });
		if (place.offset == 0) return place.address;
		int result = new_register();
		emit(OP_OFFSET, result, place.address, constant(1), place.offset);
		return result;
	}
	case UNOP_NOT: {
		int value = build_truth(unary->left);
		int result = new_register();
		emit(OP_NOT, result, value);
		return result;
	}
	case UNOP_BITWISE_NOT: {
		int value = build_expression(unary->left);
		int result = new_register();
		emit_typed(TYPED_BIT_XOR, kind_of(type), result, value, constant(types->all_bits(type)));
		return result;
	}
	case UNOP_MINUS: {
		int value = build_expression(unary->left);
		int result = new_register();
		emit_typed(TYPED_SUB, kind_of(type), result, constant(0), value);
		return result;
	}
	}

	//++ and --
	auto setter = types->find_setter(unary->left);
	if (setter != NULL) {
		auto one = interpret->create<AST_Literal>(unary->token, unary->scope);
		one->value_type = LITERAL_NUMBER;
		one->integer_value = 1;
		return build_own_change((AST_Array*)unary->left, setter, unary->operation == UNOP_INCREMENT ? BINOP_PLUS : BINOP_MINUS, one, unary->token);
	}
	auto place = place_of(with_place(unary->left, true));
	int value = load(place);
	int old = value;
	if (!unary->isPreppend && place.reg >= 0) {
		old = new_register();
		emit(OP_MOVE, old, value);
	}
	int one = convert(constant(1), interpret->type_s64, type, true);
	int result = new_register();
	emit_typed(unary->operation == UNOP_INCREMENT ? TYPED_ADD : TYPED_SUB, kind_of(type), result, value, one);
	store(place, result);
	return unary->isPreppend ? result : old;
}

// ---------------------------------------------------------------- calls

int BytecodeBuilder::build_call(AST_Unary* call) {
	auto procedure = types->resolve_call(call);
	if (call->is_value_call) return build_value_call(call);
	for (size_t i = call->used_values; i < procedure->must.size(); i++) {
		if (procedure->must[i]) interpret->fail(call->token, "Value %d of '%s' must be used, it's marked by #must", (int)i + 1, procedure->name->value.c_str());
	}
	if (procedure->flags & (AST_PROCEDURE_FLAG_INTRINSIC | AST_PROCEDURE_FLAG_COMPILER)) return build_intrinsic(procedure, call->arguments->expressions[0]);
	check_format(call);
	return free_unused(call, procedure, build_call_procedure(procedure, call->values, call));
}

//Copy of default value has the same token
bool BytecodeBuilder::is_default(AST_Declaration* parameter, AST_Expression* value) {
	return parameter->default_value != NULL && value->token == parameter->default_value->token;
}

int BytecodeBuilder::build_argument(AST_Declaration* parameter, AST_Type* type, AST_Expression* value, bool is_foreign) {
	if (!is_default(parameter, value)) return build_value(value, type, is_foreign);
	SameLine line(this);
	return build_value(value, type, is_foreign);
}

//Address of the procedure is behind the arguments
int BytecodeBuilder::build_value_call(AST_Unary* call) {
	Token* call_token = where;
	auto params = types->parameters(call->procedure);
	auto returned = types->return_types(call->procedure);
	int count = (int)params.size();

	int address = new_register();
	emit(OP_MOVE, address, build_expression(call->left));
	int first = new_register(max(count + 1, (int)returned.size()));
	for (int i = 0; i < count; i++) emit(OP_MOVE, first + i, build_argument(params[i], types->type_of_declaration(params[i]), call->values[i]));
	emit(OP_MOVE, first + count, address);
	where = call_token;
	emit(OP_CALL_VALUE, first, first, count + 1, (long long)returned.size());
	return free_unused(call, call->procedure, copy_results(first, returned));
}

//Recursion can't be placed whole, so the inner call is normal
bool BytecodeBuilder::can_be_inlined(AST_Procedure* procedure) {
	if (!(procedure->flags & AST_PROCEDURE_FLAG_INLINE) || program.procedures[current].procedure == procedure) return false;
	for (auto it = expansion; it != NULL; it = it->caller) if (it->procedure == procedure) return false;
	return true;
}

void BytecodeBuilder::add_inlined(AST_Procedure* procedure, int size) {
	if (procedure->name == NULL || (procedure->flags & (AST_PROCEDURE_FLAG_CALLER | AST_PROCEDURE_FLAG_EXPAND | AST_PROCEDURE_FLAG_BLOCK))) return; //these must be placed
	for (auto& it : inlined) {
		if (it.procedure != procedure) continue;
		it.count++;
		it.size = max(it.size, size);
		return;
	}
	inlined.push_back({ procedure, 1, size });
}

//Long procedure placed more times only makes the program bigger
void BytecodeBuilder::check_inlined() {
	const int LARGEST_INLINE = 60;
	set<Token*> known; //copies of generic procedure
	for (auto& it : inlined) {
		if (it.count < 2 || it.size <= LARGEST_INLINE || program.library_files.count(it.procedure->token->file_name) || !known.insert(it.procedure->name).second) continue;
		interpret->report_warning(it.procedure->name, "'%s' with #inline is big (%d instructions) and it's placed %d times, without #inline the program would be smaller",
			it.procedure->name->value.c_str(), it.size, it.count);
	}
}

//Body of the procedure is placed directly here, return jumps behind it
int BytecodeBuilder::build_inline_call(AST_Procedure* original, const vector<AST_Expression*>& arguments, AST_Unary* call) {
	Token* call_token = where;
	Copier copier(interpret);
	if (call != NULL && (original->flags & AST_PROCEDURE_FLAG_CALLER)) copier.place = types->place_of(call);
	if (original->flags & AST_PROCEDURE_FLAG_EXPAND) copier.call_scope = call->scope;
	auto procedure = copier.copy_procedure(original); //every call has its own variables
	bool has_module = false;
	for (auto it : copier.outer_names) {
		auto found = types->find_declaration(it->name->value, call->scope);
		if (found == NULL)
			interpret->fail(call_token, "'%s' needs '%s' in the place where it's called", original->name->value.c_str(), it->name->value.c_str());
		has_module |= found->value != NULL && found->value->type == AST_DIRECTIVE;
	}
	if (has_module) ModuleResolver(interpret, types).resolve(procedure); //@Module.name
	auto params = types->parameters(procedure);
	auto returned = types->return_types(original);
	size_t saved_variables = program.procedures[current].variables.size();

	Expansion inside = { NULL, original, expansion, current, scopes.size() };
	inside.results = new_register(max((int)returned.size(), 1));
	for (auto type : returned) inside.result_memory.push_back(types->is_aggregate(type) ? new_memory(types->size_of(type)) : 0);

	//structs are copied after all arguments are known, the same as in normal call
	Token* saved_caller = caller;
	vector<int> values;
	vector<Place> places;
	for (size_t i = 0; i < params.size(); i++) {
		AST_Type* type = types->type_of_declaration(params[i]);
		caller = saved_caller;
		values.push_back(build_argument(params[i], type, arguments[i]));
		if (caller == NULL && (procedure->flags & AST_PROCEDURE_FLAG_CALLER)) caller = call_token;

		auto& name = params[i]->ident->name->value;
		if (!types->is_aggregate(type) && !interpret->is_address_taken(params[i]->ident->name) && !interpret->changed_names.count(name) && !(procedure->flags & AST_PROCEDURE_FLAG_EXPAND)) { //value doesn't have to be copied
			for (size_t q = i + 1; q < arguments.size(); q++) values[i] = keep_value(values[i], arguments[q]);
			variables[params[i]] = { STORAGE_REGISTER, values[i], current };
			add_variable_info(params[i], type, variables[params[i]]);
			params[i]->inferred_type = type;
			places.push_back(place_of_variable(params[i], params[i]->token));
			continue;
		}
		places.push_back(new_variable(params[i], type));
		if (!types->is_aggregate(type)) store(places[i], values[i]);
	}
	for (size_t i = 0; i < params.size(); i++) {
		if (types->is_aggregate(places[i].type)) store(places[i], values[i]);
		set_variable_ready(params[i]);
	}

	if (caller == NULL && (procedure->flags & AST_PROCEDURE_FLAG_CALLER)) caller = call_token;
	expansion = &inside;
	vector<shared_ptr<Loop>> saved_loops;
	saved_loops.swap(loops); //break can't end loop of the caller
	int errors = interpret->get_error_count();
	owned_by_block = params;
	size_t body_start = program.code.size();
	build_block(procedure->body);
	add_inlined(original, (int)(program.code.size() - body_start));
	saved_loops.swap(loops);
	expansion = inside.caller;
	caller = saved_caller;
	where = call_token;
	if (!returned.empty()) check_return(procedure, errors);

	if (!returned.empty() && !ends_with_jump(procedure->body))
		emit(OP_NO_RETURN, -1, -1, -1, (original->flags & AST_PROCEDURE_FLAG_EXPAND) ? current : procedure_index(original));
	set_jumps(inside.ends);
	close_variables(saved_variables);
	next_register = inside.results + max((int)returned.size(), 1);
	return inside.results;
}

int BytecodeBuilder::build_call_procedure(AST_Procedure* procedure, const vector<AST_Expression*>& arguments, AST_Unary* call) {
	if (can_be_inlined(procedure)) return build_inline_call(procedure, arguments, call);
	if (procedure->flags & AST_PROCEDURE_FLAG_EXPAND) interpret->fail(where, "Procedure '%s' with #expand can't call itself", procedure->name->value.c_str());

	Token* call_token = where;
	bool is_foreign = procedure->flags & AST_PROCEDURE_FLAG_FOREIGN;
	auto params = types->parameters(procedure);
	auto returned = types->return_types(procedure);
	int count = (int)arguments.size();

	//arguments must be in registers next to each other
	int first = new_register(max(max(count, (int)returned.size()), (int)is_foreign));	//the system always returns something
	for (int i = 0; i < count; i++) {
		int value = build_argument(params[i], types->type_of_declaration(params[i]), arguments[i], is_foreign);
		if (is_foreign && types->is_basic(types->type_of_declaration(params[i]), AST_Type_string)) { //system library knows only char*
			int data = new_register();
			emit_typed(TYPED_LOAD, KIND_POINTER, data, value, -1, offsetof(StringValue, data));
			value = data;
		}
		emit(OP_MOVE, first + i, value);
	}
	where = call_token;

	if (is_foreign) {
		if (returned.size() > 1) interpret->fail(procedure->token, "Foreign procedure can return only one value");
		if (count > 12) interpret->fail(procedure->token, "Foreign procedure can have at most 12 parameters");
		if (!returned.empty() && types->is_aggregate(returned[0]))
			interpret->fail(procedure->token, "Foreign procedure can return only number, pointer or string");

		auto library = procedure->foreign_library_expression;
		if (library->type == AST_IDENT) {
			auto declaration = types->find_declaration(((AST_Ident*)library)->name->value, library->scope);
			if (declaration != NULL && (declaration->flags & AST_DECLARATION_FLAG_CONSTANT) && declaration->value != NULL) library = declaration->value;
		}
		if (library->type != AST_LITERAL || ((AST_Literal*)library)->value_type != LITERAL_STRING)
			interpret->fail(procedure->token, "Name of foreign library must be constant string");

		vector<ValueKind> kinds;
		for (auto param : params) {
			AST_Type* type = types->type_of_declaration(param);
			if (types->is_view(type)) interpret->fail(param->token, "Foreign procedure can't have parameter '%s', use pointer", types->type_to_string(type).c_str());
			kinds.push_back(types->is_aggregate(type) ? KIND_POINTER : kind_of(type));
		}
		program.foreigns.push_back({ ((AST_Literal*)library)->string_value, procedure->name->value, kinds, returned.empty() ? KIND_S64 : kind_of(returned[0]), !returned.empty() });
		if (runtime != NULL && !is_in_runtime(where) && !is_wasm_instruction(program.foreigns.back())) call_runtime("flush", {}); //foreign procedure can print or wait
		emit(OP_CALL_FOREIGN, first, first, count, (long long)program.foreigns.size() - 1);
		if (returned.empty()) return first;

		AST_Type* type = returned[0];
		if (types->is_basic(type, AST_Type_string)) emit(OP_MOVE, first, build_string_from_c(first));
		else if (types->is_basic(type, AST_Type_bool)) emit_typed(TYPED_NE, KIND_S32, first, first, constant(0));
		else if (!types->is_float(type)) emit_typed(TYPED_FROM_INT, kind_of(type), first, first);
		return first;
	}

	return build_call(procedure, first, count);
}

int BytecodeBuilder::build_call(AST_Procedure* procedure, int first, int count) {
	auto returned = types->return_types(procedure);
	emit(OP_CALL, first, first, count, procedure_index(procedure));
	return copy_results(first, returned);
}

//Returned struct is still in memory of the called procedure, next call would overwrite it
int BytecodeBuilder::copy_results(int first, const vector<AST_Type*>& returned) {
	for (size_t i = 0; i < returned.size(); i++) {
		if (!types->is_aggregate(returned[i])) continue;
		int size = types->size_of(returned[i]);
		int copy = new_register();
		emit(OP_LOCAL_ADDRESS, copy, -1, -1, new_memory(size));
		emit(OP_COPY, copy, first + (int)i, -1, size);
		emit(OP_MOVE, first + (int)i, copy);
	}
	return first;
}

int BytecodeBuilder::build_intrinsic(AST_Procedure* procedure, AST_Expression* argument) {
	auto& name = procedure->name->value;

	if (name == "print" || name == "print_content") { //the second one is for struct and array in runtime.pyr
		int value = build_expression(argument);
		print_value(value, types->type_of(argument));
		return new_register();
	}
	if (name == "fail_here") {
		emit(OP_FAIL, -1, build_expression(argument));
		return new_register();
	}
	if (name == "allocate") {
		int size = build_expression(argument);
		int result = new_register();
		emit(OP_MALLOC, result, size);
		return result;
	}

	if (name == "catch_text") {
		int value = build_expression(argument);
		int result = new_register();
		emit(OP_CATCH_TEXT, result, value);
		return result;
	}
	if (name == "release") {
		emit(OP_FREE, -1, build_expression(argument));
		return new_register();
	}

	interpret->fail(where, "Unknown intrinsic procedure '%s'", name.c_str());
}

//Text without quotes from the compiler: names of members and brackets
void BytecodeBuilder::print_text(const string& text) {
	print_basic(constant_string(text), interpret->type_string);
}

void BytecodeBuilder::print_value(int value, AST_Type* type) {
	if (types->is_text_part(type)) return print_basic(value, interpret->type_string);
	if (!types->is_aggregate(type) || type->kind == AST_TYPE_UNION) return print_basic(value, type);

	int saved_register = next_register;
	Place place;
	auto print_inside = [&]() {
		bool is_text = types->is_text(place.type);
		if (is_text) print_text("\"");
		print_value(load(place), place.type);
		if (is_text) print_text("\"");
	};

	if (type->kind == AST_TYPE_VARIANT) { //Circle(2.5)
		if (find(printed_types.begin(), printed_types.end(), type) != printed_types.end()) return print_text("{...}");
		printed_types.push_back(type);
		int tag = load_tag(value, type);
		vector<int> jumps;
		for (auto it : ((AST_Struct*)type)->members->expressions) {
			auto member = (AST_Declaration*)it;
			if (member->assigmet_type == NULL) continue;
			int jump = jump_if_other(tag, member, type);
			print_text(member->ident->name->value + "(");
			int inside_register = next_register;
			place.type = types->type_of_declaration(member);
			place.address = value;
			place.offset = member->offset;
			print_inside();
			next_register = inside_register;
			print_text(")");
			jumps.push_back(emit(OP_JUMP, -1));
			set_jump(jump);
		}
		print_basic(tag, ((AST_Struct*)type)->tag);
		for (auto it : jumps) set_jump(it);
		printed_types.pop_back();
		next_register = saved_register;
		return;
	}
	if (type->kind == AST_TYPE_STRUCT) {
		if (find(printed_types.begin(), printed_types.end(), type) != printed_types.end()) return print_text("{...}");
		printed_types.push_back(type);
		types->size_of(type);
		string text = "{ ";
		for (auto it : ((AST_Struct*)type)->members->expressions) {
			auto member = (AST_Declaration*)it;
			print_text(text + member->ident->name->value + " = ");
			int inside_register = next_register;
			place.type = types->type_of_declaration(member);
			place.address = value;
			place.offset = member->offset;
			print_inside();
			next_register = inside_register;
			text = ", ";
		}
		print_text(((AST_Struct*)type)->members->expressions.empty() ? "{ }" : " }");
		printed_types.pop_back();
		next_register = saved_register;
		return;
	}

	int data = value;
	int count;
	if (types->is_view(type)) {
		data = new_register();
		count = new_register();
		emit_typed(TYPED_LOAD, KIND_POINTER, data, value);
		emit_typed(TYPED_LOAD, KIND_S64, count, value, -1, VIEW_COUNT);
	}
	else count = constant(((AST_Array*)type)->count);

	print_text("[");
	int position = new_register();
	emit(OP_MOVE, position, constant(0));
	int start = (int)program.code.size();
	int pass = new_register();
	emit_typed(TYPED_LT, KIND_S64, pass, position, count);
	int jump_to_end = emit(OP_JUMP_IF_NOT, -1, pass);
	int jump_to_value = emit(OP_JUMP_IF_NOT, -1, position);
	print_text(", ");
	set_jump(jump_to_value);
	place.type = ((AST_Array*)type)->element;
	place.address = new_register();
	emit(OP_OFFSET, place.address, data, position, types->size_of(place.type));
	print_inside();
	emit_typed(TYPED_ADD, KIND_S64, position, position, constant(1));
	emit(OP_JUMP, -1, -1, -1, start);
	set_jump(jump_to_end);
	print_text("]");
	next_register = saved_register;
}

void BytecodeBuilder::print_basic(int value, AST_Type* type) {
	if (type->kind == AST_TYPE_ENUM) { //value without name is printed as number
		int name = build_enum_name((AST_Enum*)type, value);
		int count = new_register();
		emit_typed(TYPED_LOAD, KIND_S64, count, name, -1, offsetof(StringValue, count));
		int jump_to_number = emit(OP_JUMP_IF_NOT, -1, count);
		print_basic(name, interpret->type_string);
		int jump_to_end = emit(OP_JUMP, -1);
		set_jump(jump_to_number);
		print_basic(value, types->base_type(type));
		set_jump(jump_to_end);
		return;
	}

	if (types->is_basic(type, AST_Type_definition)) { //it's 0 in struct where nothing was set
		int jump_to_end = emit(OP_JUMP_IF_NOT, -1, value);
		print_basic(build_description_member(value, "name"), interpret->type_string);
		set_jump(jump_to_end);
		return;
	}

	bool is_text = types->is_basic(type, AST_Type_string);
	if (runtime != NULL) {
		if (is_text) call_runtime("print_string", { value });
		else if (types->is_basic(type, AST_Type_bool)) call_runtime("print_bool", { value });
		else if (types->is_basic(type, AST_Type_char)) call_runtime("print_char", { value });
		else if (types->is_basic(type, AST_Type_rune)) call_runtime("print_rune", { value });
		else if (types->is_basic(type, AST_Type_float)) call_runtime("print_float", { value });
		else if (types->is_basic(type, AST_Type_f64)) call_runtime("print_f64", { value });
		else if (!types->is_integer(type)) call_runtime("print_pointer", { value });
		else if (types->is_signed(type)) call_runtime("print_signed", { convert(value, type, interpret->type_s64, true) });
		else call_runtime("print_unsigned", { convert(value, type, interpret->type_u64, true) });
	}
	else if (is_text) emit(OP_PRINT_STRING, -1, value);
	else if (types->is_basic(type, AST_Type_bool)) emit(OP_PRINT_BOOL, -1, value);
	else if (types->is_letter(type)) emit(OP_PRINT_CHAR, -1, value, -1, types->is_basic(type, AST_Type_rune));
	else if (types->is_integer(type) || types->is_float(type)) emit_typed(TYPED_PRINT, kind_of(type), -1, value);
	else emit(OP_PRINT_POINTER, -1, value);
}

// ---------------------------------------------------------------- print("%d", x)

//The same rules as in modules/format.pyr, which reads the text when the program runs. Here is only the text written directly in the call
void BytecodeBuilder::check_format(AST_Unary* call) {
	auto name = call->procedure->name;
	if (name == NULL || strcmp(name->file_name, prelude->token->file_name) != 0 || (name->value != "print" && name->value != "println" && name->value != "format")) return;
	if (call->values.empty() || !types->is_basic(types->type_of(call->values[0]), AST_Type_string)) return;
	if (types->parameters(call->procedure).front()->ident->name->value != (name->value == "format" ? "text" : "format")) return;
	auto expression = call->values[0];
	for (int i = 0; i < 100 && expression->type == AST_IDENT; i++) {
		auto declaration = types->find_declaration(((AST_Ident*)expression)->name->value, expression->scope);
		if (declaration == NULL || declaration->value == NULL || !(declaration->flags & AST_DECLARATION_FLAG_CONSTANT)) return;
		expression = declaration->value;
	}
	if (expression->type != AST_LITERAL) return;
	auto& format = ((AST_Literal*)expression)->string_value;
	Token* token = call->values[0]->token;

	auto is_in = [](char letter, const char* letters) { return letter != 0 && strchr(letters, letter) != NULL; };
	size_t used = 1;
	size_t i = 0;
	while (i < format.size()) {
		if (format[i] != '%') { i++; continue; }
		if (i + 1 < format.size() && format[i + 1] == '%') { i += 2; continue; }

		size_t start = i++;
		auto skip = [&](const char* letters) { while (i < format.size() && is_in(format[i], letters)) i++; };
		skip("-+0");
		skip("0123456789");
		if (i < format.size() && format[i] == '.') { i++; skip("0123456789"); }
		skip("lhz");
		if (i >= format.size() || !is_in(format[i], "diuxXbcsfpv")) {
			size_t end = start + 1;
			while (end + 1 < format.size() && !(is_in(format[end], "%") || (isalpha((unsigned char)format[end]) && !is_in(format[end], "hl")))) end++;
			interpret->fail(token, "Unknown '%s' in the text, for %% itself write %%%%", format.substr(start, end - start + 1).c_str());
		}
		char letter = format[i++];
		string place = format.substr(start, i - start);
		if (used >= call->values.size()) interpret->fail(token, "Value for '%s' is missing", place.c_str());

		AST_Type* type = types->type_of(call->values[used]);
		bool is_number = types->is_integer(type) && !types->is_basic(type, AST_Type_bool);
		bool is_right = letter == 's' || letter == 'v'
			|| (letter == 'f' && types->is_float(type))
			|| (letter == 'c' && is_number && type->kind != AST_TYPE_ENUM)
			|| (letter == 'p' && types->is_pointer(type))
			|| (is_in(letter, "diuxXb") && is_number);
		if (!is_right) interpret->fail(call->values[used]->token, "Value for '%s' is '%s'", place.c_str(), types->type_to_string(type).c_str());
		used++;
	}
	if (used < call->values.size()) interpret->fail(call->values[used]->token, "There are more values than places with %% in the text");
}
