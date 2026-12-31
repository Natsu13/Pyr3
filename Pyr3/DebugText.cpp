#include "DebugText.h"
#include "Arm64Assembler.h"

DebugText::DebugText(const Program& program, const NativeImage& image) : DebugWriter(program, image), types(program.types), names(program.types) {}

void DebugText::add(const char* kind, const vector<long long>& numbers, const string& name) {
	text += kind;
	for (auto it : numbers) text += ' ' + to_string(it);
	if (!name.empty()) text += ' ' + name;
	text += '\n';
}

long long DebugText::use_type(AST_Type* type) {
	if (types->is_basic(type, AST_Type_definition)) type = types->make_pointer(types->description());
	string name = names.text_of(type);
	auto found = type_indexes.find(name);
	if (found == type_indexes.end()) {
		found = type_indexes.insert({ name, used_types.size() }).first;
		used_types.push_back({ name, type });
	}
	return (long long)found->second;
}

//As the processor calls them, floats are from FLOATS
int DebugText::number_of(int reg) const { return reg >= FLOATS || !image.is_arm ? reg : Arm64Assembler::register_number((Reg)reg); }

//Size of the frame is with the address of return, so it says from every place where the procedure was called. On ARM64 it's 0 when the address is only in register
void DebugText::add_function(const Function& function, size_t address) {
	auto& native = *function.native;
	add("function", { (long long)(address + native.start), (long long)(address + native.end), function.body, function.is_ours }, function.name);
	if (image.is_arm) {
		if (native.open_offset > 0) add("frame", { native.link_offset, 16 });
		if (native.open_offset > native.link_offset) add("frame", { native.open_offset, native.stack_size + 8 * (long long)native.pushes.size() + 8 });
	}
	else {
		int size = 8;
		for (auto& it : native.pushes) add("frame", { it.first, size += 8 });
		if (native.stack_size > 0) add("frame", { native.open_offset, size + native.stack_size });
	}
	for (auto& it : native.stack_changes) add("frame", { it.first, it.second });
	if (program.follows_variables) { //behind which instruction is the register stored and how far under the end of the frame
		int count = (int)native.pushes.size();
		for (int i = 0; i < count; i++) add("saved", { native.pushes[i].first, number_of(native.pushes[i].second), 8 * (image.is_arm ? count - i + 1 : i + 2) });
		for (auto& it : native.saved_floats) add("saved", { it.position, FLOATS + it.reg, native.stack_size + 8 * count + 8 - it.offset });
	}
	for (auto& it : function.lines) add("line", { (long long)it.position, it.file, it.row, it.is_error });
	for (bool is_parameter : { true, false }) {
		for (auto& it : is_parameter ? function.parameters : function.variables) {
			add("variable", { it.offset, (long long)it.from, (long long)it.to, use_type(it.info->type), is_parameter }, it.info->name->value);
			for (auto& place : it.places)
				add("place", { place.offset, place.size, place.kind, place.kind == PLACE_IN_REGISTER ? number_of((int)place.value) : place.value, (long long)place.from, (long long)place.to });
		}
	}
}

//Kind, size and what is inside: type and count
void DebugText::add_type(const string& name, AST_Type* type) {
	int size = types->size_of(type);
	auto start = [&](const char* kind, long long inside = -1, long long count = 0) { add((string("type ") + kind).c_str(), { size, inside, count }, name); };
	switch (type->kind) {
	case AST_TYPE_STRUCT: case AST_TYPE_UNION: case AST_TYPE_VARIANT: {
		auto structure = (AST_Struct*)type;
		if (type->kind == AST_TYPE_VARIANT) start("variant", use_type(structure->tag));
		else start(type->kind == AST_TYPE_UNION ? "union" : "struct");
		for (auto it : structure->members->expressions) {
			auto member = (AST_Declaration*)it;
			if (TypeResolver::has_value(member, type)) add("member", { member->offset, use_type(types->type_of_declaration(member)) }, member->ident->name->value);
		}
		return;
	}
	case AST_TYPE_ENUM:
		start("enum", use_type(types->base_type(type)));
		for (auto it : ((AST_Enum*)type)->members->expressions) add("value", { ((AST_Declaration*)it)->enum_value }, ((AST_Declaration*)it)->ident->name->value);
		return;
	case AST_TYPE_PROCEDURE: start("address"); return;
	case AST_TYPE_POINTER: {
		auto target = ((AST_Pointer*)type)->point_type;
		if (target != NULL) start("pointer", use_type(target));
		else start("address");
		return;
	}
	case AST_TYPE_ARRAY: {
		auto array = (AST_Array*)type;
		if (array->count >= 0) start("array", use_type(array->element), array->count);
		else start("view", use_type(array->element));
		return;
	}
	default:
		if (types->is_basic(type, AST_Type_string)) start("text");
		else if (types->is_basic(type, AST_Type_pointer)) start("address");
		else if (types->is_basic(type, AST_Type_bool)) start("bool");
		else if (types->is_float(type)) start("float");
		else start(types->is_signed(type) ? "signed" : "unsigned");
	}
}

bool DebugText::write(const fs::path& file, size_t code, size_t zero) {
	for (auto& it : files) add("file", {}, it);
	for (auto& it : functions) add_function(it, code);
	for (auto& it : program.globals) {
		if (it.name->value[0] != ' ') add("global", { (long long)(zero + image.globals + it.index), use_type(it.type), !is_library(it.name) }, it.name->value);
	}
	for (size_t i = 0; i < used_types.size(); i++) {
		auto it = used_types[i];
		add_type(it.first, it.second);
	}
	ofstream output(file, ios::binary | ios::trunc);
	output.write(text.data(), (streamsize)text.size());
	output.close();
	return !output.fail();
}
