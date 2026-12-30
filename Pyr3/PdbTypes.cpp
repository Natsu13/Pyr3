#include "PdbTypes.h"
using namespace Pdb;

const size_t MAX_RECORD = 0xF000;

//Types known by every debugger, pointer to some of them has own number
enum PdbBasic {
	PDB_VOID = 0x03, PDB_S8 = 0x68, PDB_S16 = 0x11, PDB_S32 = 0x74, PDB_S64 = 0x13, PDB_U8 = 0x69, PDB_U16 = 0x21, PDB_U32 = 0x75, PDB_U64 = 0x23,
	PDB_CHAR = 0x70, PDB_RUNE = 0x7B, PDB_BOOL = 0x30, PDB_F32 = 0x40, PDB_F64 = 0x41, PDB_POINTER = 0x600
};

uint32_t Pdb::checksum(const string& text) {
	uint32_t result = 0;
	for (unsigned char c : text) {
		result ^= c;
		for (int i = 0; i < 8; i++) result = result & 1 ? result >> 1 ^ 0xEDB88320 : result >> 1;
	}
	return result;
}

uint32_t Pdb::name_hash(const string& name) {
	uint32_t result = 0;
	size_t i = 0;
	auto add = [&](size_t size) {
		uint32_t part = 0;
		memcpy(&part, &name[i], size);
		result ^= part;
		i += size;
	};
	while (i + 4 <= name.size()) add(4);
	if (i + 2 <= name.size()) add(2);
	if (i < name.size()) add(1);
	result |= 0x20202020;
	result ^= result >> 11;
	return result ^ result >> 16;
}

//Bigger numbers have mark before them
static void add_value(string& text, long long value) {
	if (value < 0 || value >= 0x8000) add_number(text, 0x8009, 2);
	add_number(text, value, value < 0 || value >= 0x8000 ? 8 : 2);
}

static void align_record(string& text, size_t before) {
	while ((text.size() + before) % 4 != 0) text += (char)(0xF0 | (4 - (text.size() + before) % 4));
}

//The same record is there only once. Structs with content are searched by name
int PdbTypes::add(const string& content, const string& name) {
	string record = content;
	align_record(record, 2);
	auto found = known.find(record);
	if (found != known.end()) return found->second;

	int index = 0x1000 + count;
	known[record] = index;
	string size;
	add_number(size, record.size(), 2);
	record = size + record;

	const size_t PART = 8192;	//the debugger wants offset for every part
	if (count == 0 || (records.size() + record.size()) / PART > records.size() / PART) {
		add_number(offsets, index, 4);
		add_number(offsets, records.size(), 4);
	}
	add_number(hashes, (name.empty() ? checksum(record) : name_hash(name)) % 0x3FFFF, 4);
	records += record;
	count++;
	return index;
}

int PdbTypes::add_procedure(int result, const vector<int>& arguments) {
	string content, procedure;
	add_number(content, 0x1201, 2);
	add_number(content, arguments.size(), 4);
	for (int it : arguments) add_number(content, it, 4);
	int list = add(content);
	add_number(procedure, 0x1008, 2);
	add_number(procedure, result, 4);
	add_number(procedure, 0, 2);
	add_number(procedure, arguments.size(), 2);
	add_number(procedure, list, 4);
	return add(procedure);
}

int PdbTypes::pointer_to(int type) {
	if (type < 0x100) return PDB_POINTER | type;
	string content;
	add_number(content, 0x1002, 2);
	add_number(content, type, 4);
	add_number(content, 0x1000C, 4);	//64 bits
	return add(content);
}

static void add_member(string& fields, const string& name, int type, int offset) {
	add_number(fields, 0x150D, 2);
	add_number(fields, 3, 2);	//public
	add_number(fields, type, 4);
	add_value(fields, offset);
	fields += name + '\0';
	align_record(fields, 0);
}

static string struct_record(int kind, int members, int flags, int fields, int size, const string& name) {
	string content;
	add_number(content, kind, 2);
	add_number(content, members, 2);
	add_number(content, flags, 2);
	add_number(content, fields, 4);
	if (kind == 0x1505) add_number(content, 0, 8);
	add_value(content, size);
	return content + name + '\0';
}

//Address and count: string and s64[]
int PdbTypes::add_view(const string& name, int data) {
	string fields;
	add_number(fields, 0x1203, 2);
	string members;
	add_member(members, "data", data, 0);
	add_member(members, "count", PDB_S64, VIEW_COUNT);
	int list = add(fields + members);
	return add(struct_record(0x1505, 2, 0, list, VIEW_SIZE, name), name);
}

string TypeNames::name_of(AST_Type* type) {
	auto found = names.find(type);
	if (found != names.end()) return found->second;
	string name = type->name != NULL ? type->name->name->value : type->kind == AST_TYPE_UNION ? "union" : type->kind == AST_TYPE_STRUCT ? "struct" : "enum";
	int count = ++used_names[name];
	if (count > 1) name += "$" + to_string(count);
	return names[type] = name;
}

string TypeNames::text_of(AST_Type* type) {
	switch (type->kind) {
	case AST_TYPE_STRUCT: case AST_TYPE_UNION: case AST_TYPE_VARIANT: case AST_TYPE_ENUM:	return name_of(type);
	case AST_TYPE_PROCEDURE:	return "procedure";
	case AST_TYPE_POINTER:		return ((AST_Pointer*)type)->point_type == NULL ? "ptr" : text_of(((AST_Pointer*)type)->point_type) + "*";
	case AST_TYPE_ARRAY: {
		auto array = (AST_Array*)type;
		if (array->count < 0) return "view<" + text_of(array->element) + ">";
		return text_of(array->element) + "[" + to_string(array->count) + "]";
	}
	}
	return types->type_to_string(type);
}

int PdbTypes::forward(AST_Type* type) {
	auto found = forwards.find(type);
	if (found != forwards.end()) return found->second;
	waiting.push_back(type);
	return forwards[type] = add(struct_record(type->kind == AST_TYPE_UNION ? 0x1506 : 0x1505, 0, 0x80, 0, 0, names.name_of(type)));
}

int PdbTypes::behind_pointer(AST_Type* type) {
	bool is_struct = type->kind == AST_TYPE_STRUCT || type->kind == AST_TYPE_UNION || type->kind == AST_TYPE_VARIANT;
	return is_struct ? forward(type) : index_of(type);
}

//Struct can have member with procedure which gets the same struct, so only its name is here. Array is pointer as in C++
int PdbTypes::passed(AST_Type* type) {
	if (type->kind == AST_TYPE_ARRAY && ((AST_Array*)type)->count >= 0) return pointer_to(passed(((AST_Array*)type)->element));
	return behind_pointer(type);
}

int PdbTypes::add_procedure(AST_Procedure* procedure) {
	vector<int> arguments;
	for (auto it : types->parameters(procedure)) arguments.push_back(passed(types->type_of_declaration(it)));
	auto returned = types->return_types(procedure);
	int result = PDB_VOID;
	if (returned.size() == 1) result = passed(returned[0]);
	else if (returned.size() > 1) { //C++ has only one, so they are in the name
		string name;
		for (auto it : returned) name += (name.empty() ? "(" : ", ") + names.text_of(it);
		result = add(struct_record(0x1505, 0, 0x80, 0, 0, name + ")"));
	}
	return add_procedure(result, arguments);
}

int PdbTypes::add_struct(AST_Type* type) {
	auto found = structs.find(type);
	if (found != structs.end()) return found->second;
	int size = types->size_of(type);
	auto structure = (AST_Struct*)type;
	string fields;
	add_number(fields, 0x1203, 2);
	string members;
	int count = 0;
	auto add_one = [&](const string& name, int index, int offset) {
		if (members.size() > MAX_RECORD) return;
		add_member(members, name, index, offset);
		count++;
	};
	if (type->kind == AST_TYPE_VARIANT) add_one("tag", index_of(structure->tag), 0);
	for (auto it : structure->members->expressions) {
		auto member = (AST_Declaration*)it;
		if (!TypeResolver::has_value(member, type)) continue;
		int index = index_of(types->type_of_declaration(member));
		add_one(member->ident->name->value, index, member->offset);
	}
	int list = add(fields + members);
	string name = names.name_of(type);
	return structs[type] = add(struct_record(type->kind == AST_TYPE_UNION ? 0x1506 : 0x1505, count, 0, list, size, name), name);
}

int PdbTypes::add_enum(AST_Enum* type) {
	auto found = structs.find(type);
	if (found != structs.end()) return found->second;
	types->size_of(type); //values must be ready
	string fields;
	add_number(fields, 0x1203, 2);
	string members;
	int count = 0;
	for (auto it : type->members->expressions) {
		if (members.size() > MAX_RECORD) break;
		auto member = (AST_Declaration*)it;
		add_number(members, 0x1502, 2);
		add_number(members, 3, 2);
		add_value(members, member->enum_value);
		members += member->ident->name->value + '\0';
		align_record(members, 0);
		count++;
	}
	int list = add(fields + members);
	string name = names.name_of(type);
	string content;
	add_number(content, 0x1507, 2);
	add_number(content, count, 2);
	add_number(content, 0, 2);
	add_number(content, index_of(types->base_type(type)), 4);
	add_number(content, list, 4);
	content += name + '\0';
	return structs[type] = add(content, name);
}

int PdbTypes::index_of(AST_Type* type) {
	switch (type->kind) {
	case AST_TYPE_STRUCT: case AST_TYPE_UNION: case AST_TYPE_VARIANT:	return add_struct(type);
	case AST_TYPE_ENUM:			return add_enum((AST_Enum*)type);
	case AST_TYPE_PROCEDURE:	return pointer_to(add_procedure(((AST_ProcedureType*)type)->shape));
	case AST_TYPE_POINTER: {
		auto target = ((AST_Pointer*)type)->point_type;
		return pointer_to(target == NULL ? PDB_VOID : behind_pointer(target));
	}
	case AST_TYPE_ARRAY: {
		auto array = (AST_Array*)type;
		if (array->count < 0) {
			int data = pointer_to(behind_pointer(array->element));
			return add_view(names.text_of(type), data);
		}
		string content;
		int element = index_of(array->element);
		add_number(content, 0x1503, 2);
		add_number(content, element, 4);
		add_number(content, PDB_U64, 4);
		add_value(content, types->size_of(type));
		content += '\0';
		return add(content);
	}
	}
	switch (((AST_Type_Definition*)type)->internal_type) {
	case AST_Type_s8:		return PDB_S8;
	case AST_Type_s16:		return PDB_S16;
	case AST_Type_s32:		return PDB_S32;
	case AST_Type_s64:		return PDB_S64;
	case AST_Type_u8:		return PDB_U8;
	case AST_Type_u16:		return PDB_U16;
	case AST_Type_u32:		return PDB_U32;
	case AST_Type_u64:		return PDB_U64;
	case AST_Type_char:		return PDB_CHAR;
	case AST_Type_rune:		return PDB_RUNE;
	case AST_Type_bool:		return PDB_BOOL;
	case AST_Type_float:	return PDB_F32;
	case AST_Type_f64:		return PDB_F64;
	case AST_Type_pointer:	return PDB_POINTER | PDB_VOID;
	case AST_Type_definition:	return pointer_to(behind_pointer(types->description()));
	case AST_Type_string:	return pointer_to(add_view("string", PDB_POINTER | PDB_CHAR));
	}
	return PDB_VOID;
}

void PdbTypes::finish() {
	for (size_t i = 0; i < waiting.size(); i++) add_struct(waiting[i]);
}
