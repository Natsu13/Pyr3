#include "DwarfWriter.h"
#include "X64Assembler.h"
#include "Arm64Assembler.h"
using namespace Pdb;

//Format is described in DWARF 4 standard. Info is a tree, every node starts with number of its kind from this table:
//number, tag, has it children, pairs of attribute and its form, 0, 0
enum Node {
	NODE_UNIT = 1, NODE_FUNCTION, NODE_PARAMETER, NODE_VARIABLE, NODE_BLOCK, NODE_BASE, NODE_POINTER, NODE_ADDRESS,
	NODE_STRUCT, NODE_UNION, NODE_MEMBER, NODE_ARRAY, NODE_COUNT, NODE_ENUM, NODE_ENUM_VALUE, NODE_PROCEDURE, NODE_PARAMETER_PLACES, NODE_VARIABLE_PLACES
};
static const unsigned char NODES[] = {
	1, 0x11, 1, 0x25, 0x08, 0x13, 0x0B, 0x03, 0x08, 0x11, 0x01, 0x12, 0x07, 0x10, 0x17, 0, 0,	//producer, language, name, start, size, lines
	2, 0x2E, 1, 0x03, 0x08, 0x11, 0x01, 0x12, 0x06, 0x40, 0x18, 0x3F, 0x19, 0x27, 0x19, 0, 0,	//name, start, size, frame, external, prototyped
	3, 0x05, 0, 0x03, 0x08, 0x49, 0x13, 0x02, 0x18, 0, 0,	//name, type, place
	4, 0x34, 0, 0x03, 0x08, 0x49, 0x13, 0x02, 0x18, 0, 0,
	5, 0x0B, 1, 0x11, 0x01, 0x12, 0x06, 0, 0,				//start, size
	6, 0x24, 0, 0x03, 0x08, 0x3E, 0x0B, 0x0B, 0x0B, 0, 0,	//name, encoding, size
	7, 0x0F, 0, 0x0B, 0x0B, 0x49, 0x13, 0, 0,				//size, type
	8, 0x0F, 0, 0x0B, 0x0B, 0, 0,							//size
	9, 0x13, 1, 0x03, 0x08, 0x0B, 0x0F, 0, 0,				//name, size
	10, 0x17, 1, 0x03, 0x08, 0x0B, 0x0F, 0, 0,
	11, 0x0D, 0, 0x03, 0x08, 0x49, 0x13, 0x38, 0x0F, 0, 0,	//name, type, offset
	12, 0x01, 1, 0x49, 0x13, 0, 0,							//type
	13, 0x21, 0, 0x37, 0x0F, 0, 0,							//count
	14, 0x04, 1, 0x03, 0x08, 0x0B, 0x0F, 0x49, 0x13, 0, 0,	//name, size, type
	15, 0x28, 0, 0x03, 0x08, 0x1C, 0x0D, 0, 0,				//name, value
	16, 0x15, 0, 0x27, 0x19, 0, 0,							//prototyped
	17, 0x05, 0, 0x03, 0x08, 0x49, 0x13, 0x02, 0x17, 0, 0,	//name, type, list of places
	18, 0x34, 0, 0x03, 0x08, 0x49, 0x13, 0x02, 0x17, 0, 0,
	0
};

//Types which are always there
enum { TYPE_S64, TYPE_CHAR, TYPE_CHARS, TYPE_TEXT };
enum { ENCODING_BOOL = 2, ENCODING_FLOAT = 4, ENCODING_SIGNED = 5, ENCODING_CHAR = 6, ENCODING_UNSIGNED = 7 };
enum { PLACE_ADDRESS = 0x03, PLACE_POINTED = 0x06, PLACE_RSP = 0x77, PLACE_ARM_STACK = 0x8F, PLACE_FRAME = 0x91, PLACE_REGISTER = 0x50, PLACE_AT_REGISTER = 0x70, PLACE_FAR_REGISTER = 0x90, PLACE_PART = 0x93, PLACE_VALUE = 0x9E };
//Debugger has other numbers of registers
static const int REGISTERS[] = { 0, 2, 1, 3, 7, 6, 4, 5, 8, 9, 10, 11, 12, 13, 14, 15 };
static const int RETURN_ADDRESS = 16;
static int debug_register(int reg, bool is_arm) {
	if (reg >= FLOATS) return reg - FLOATS + (is_arm ? 64 : 17);
	return is_arm ? Arm64Assembler::register_number((Reg)reg) : REGISTERS[reg];
}
static const int ARM_RETURN_ADDRESS = 30;
//Only with this start of the name uses gdb our lines to find where are parameters ready
static const string PRODUCER = "clang lines, Pyr";

static void add_unsigned(string& text, uint64_t value) {
	do {
		text += (char)((value & 127) | (value > 127 ? 128 : 0));
		value >>= 7;
	} while (value != 0);
}

static void add_signed(string& text, long long value) {
	while (value < -64 || value > 63) {
		text += (char)((value & 127) | 128);
		value >>= 7;
	}
	text += (char)(value & 127);
}

//Program is usually run in WSL, there are disks of Windows in /mnt
static string linux_path(string path) {
	for (char& c : path) if (c == '\\') c = '/';
	if (path.size() < 2 || path[1] != ':') return path;
	char disk = path[0] >= 'A' && path[0] <= 'Z' ? path[0] + 32 : path[0];
	return string("/mnt/") + disk + path.substr(2);
}

DwarfWriter::DwarfWriter(const Program& program, const NativeImage& image) : DebugWriter(program, image), types(program.types), names(program.types) {
	for (auto name : { "s64", "char", "char data", "string content" }) {
		type_indexes[name] = used_types.size();
		used_types.push_back({ name, NULL });
	}
}

// ---------------------------------------------------------------- types

void DwarfWriter::use_type(size_t index) {
	type_uses.push_back({ info.size(), index });
	add_number(info, 0, 4);
}

void DwarfWriter::use_type(AST_Type* type) {
	if (types->is_basic(type, AST_Type_definition)) type = types->make_pointer(types->description());
	string name = names.text_of(type);
	auto found = type_indexes.find(name);
	if (found == type_indexes.end()) {
		found = type_indexes.insert({ name, used_types.size() }).first;
		used_types.push_back({ name, type });
	}
	use_type(found->second);
}

bool DwarfWriter::is_text(AST_Type* type) const {
	return types->is_basic(type, AST_Type_string);
}

//Content of type is behind the procedures, types used in it are added to the list
void DwarfWriter::add_types() {
	vector<size_t> places;
	for (size_t i = 0; i < used_types.size(); i++) {
		places.push_back(info.size());
		auto it = used_types[i];
		add_type(it.first, it.second);
	}
	for (auto& it : type_uses) set_number(info, it.first, places[it.second], 4);
}

void DwarfWriter::add_type(const string& name, AST_Type* type) {
	auto add_base = [&](const string& name, int encoding, int size) {
		info += (char)NODE_BASE + name + '\0' + (char)encoding + (char)size;
	};
	auto add_pointer = [&]() { info += string(1, (char)NODE_POINTER) + (char)8; };
	auto add_struct = [&](int kind, const string& name, int size) {
		info += (char)kind + name + '\0';
		add_unsigned(info, size);
	};
	auto start_member = [&](const string& name) { info += (char)NODE_MEMBER + name + '\0'; };
	auto add_count = [&]() {
		start_member("count");
		use_type((size_t)TYPE_S64);
		add_unsigned(info, VIEW_COUNT);
		info += '\0';
	};

	if (type == NULL) {
		size_t index = type_indexes[name];
		if (index == TYPE_S64) add_base(name, ENCODING_SIGNED, 8);
		else if (index == TYPE_CHAR) add_base(name, ENCODING_CHAR, 1);
		else if (index == TYPE_CHARS) { add_pointer(); use_type((size_t)TYPE_CHAR); }
		else {
			add_struct(NODE_STRUCT, "string", VIEW_SIZE);
			start_member("data");
			use_type((size_t)TYPE_CHARS);
			add_unsigned(info, 0);
			add_count();
		}
		return;
	}

	int size = types->size_of(type);
	switch (type->kind) {
	case AST_TYPE_STRUCT: case AST_TYPE_UNION: case AST_TYPE_VARIANT: {
		auto structure = (AST_Struct*)type;
		add_struct(type->kind == AST_TYPE_UNION ? NODE_UNION : NODE_STRUCT, name, size);
		if (type->kind == AST_TYPE_VARIANT) {
			start_member("tag");
			use_type(structure->tag);
			add_unsigned(info, 0);
		}
		for (auto it : structure->members->expressions) {
			auto member = (AST_Declaration*)it;
			if (!TypeResolver::has_value(member, type)) continue;
			start_member(member->ident->name->value);
			use_type(types->type_of_declaration(member));
			add_unsigned(info, member->offset);
		}
		info += '\0';
		return;
	}
	case AST_TYPE_ENUM:
		add_struct(NODE_ENUM, name, size);
		use_type(types->base_type(type));
		for (auto it : ((AST_Enum*)type)->members->expressions) {
			auto member = (AST_Declaration*)it;
			info += (char)NODE_ENUM_VALUE + member->ident->name->value + '\0';
			add_signed(info, member->enum_value);
		}
		info += '\0';
		return;
	case AST_TYPE_PROCEDURE:
		add_pointer();
		add_number(info, info.size() + 4, 4);
		info += (char)NODE_PROCEDURE;
		return;
	case AST_TYPE_POINTER: {
		auto target = ((AST_Pointer*)type)->point_type;
		if (target == NULL) break;
		add_pointer();
		use_type(target);
		return;
	}
	case AST_TYPE_ARRAY: {
		auto array = (AST_Array*)type;
		if (array->count >= 0) {
			info += (char)NODE_ARRAY;
			use_type(array->element);
			info += (char)NODE_COUNT;
			add_unsigned(info, array->count);
			info += '\0';
			return;
		}
		add_struct(NODE_STRUCT, name, size);
		start_member("data");
		size_t place = info.size();
		add_number(info, 0, 4);
		add_unsigned(info, 0);
		add_count();
		set_number(info, place, info.size(), 4); //pointer is right behind the struct
		add_pointer();
		use_type(array->element);
		return;
	}
	default:
		if (is_text(type)) {
			add_pointer();
			use_type((size_t)TYPE_TEXT);
			return;
		}
		if (types->is_basic(type, AST_Type_pointer)) break;
		if (types->is_basic(type, AST_Type_bool)) add_base(name, ENCODING_BOOL, size);
		else if (types->is_float(type)) add_base(name, ENCODING_FLOAT, size);
		else add_base(name, types->is_signed(type) ? ENCODING_SIGNED : ENCODING_UNSIGNED, size);
		return;
	}
	info += string(1, (char)NODE_ADDRESS) + (char)8;
}

// ---------------------------------------------------------------- procedures and variables

//Value of string is address of its content, debugger shows the content directly
void DwarfWriter::add_variable(int kind, const string& name, AST_Type* type, const string& place) {
	info += (char)kind + name + '\0';
	if (is_text(type)) use_type((size_t)TYPE_TEXT);
	else use_type(type);
	add_unsigned(info, place.size() + is_text(type));
	info += place;
	if (is_text(type)) info += (char)PLACE_POINTED;
}

string DwarfWriter::place_of(const NativePlace& place, const NativeVariable& variable) const {
	string result;
	bool is_whole_text = place.size == 0 && is_text(variable.info->type);
	if (place.kind == PLACE_IN_REGISTER) {
		int reg = debug_register((int)place.value, image.is_arm);
		if (reg > 31) {
			result += (char)PLACE_FAR_REGISTER;
			add_unsigned(result, reg);
			return result;
		}
		result += (char)((is_whole_text ? PLACE_AT_REGISTER : PLACE_REGISTER) + reg);
		if (is_whole_text) result += '\0';
	}
	else if (place.kind == PLACE_ON_STACK) {
		result += (char)PLACE_FRAME;
		add_signed(result, place.value);
		if (is_whole_text) result += (char)PLACE_POINTED;
	}
	else {
		int size = place.size > 0 ? place.size : variable.info->size;
		result += (char)PLACE_VALUE;
		add_unsigned(result, size);
		add_number(result, place.value, size);
	}
	return result;
}

//List of places by position in the code. When the variable has more parts, all of them are together
void DwarfWriter::add_places(const NativeVariable& variable, size_t start) {
	vector<size_t> positions;
	for (auto& it : variable.places) {
		positions.push_back(it.from);
		positions.push_back(it.to);
	}
	sort(positions.begin(), positions.end());
	positions.erase(unique(positions.begin(), positions.end()), positions.end());

	size_t from = 0, to = 0;
	string last;
	auto close = [&]() {
		if (last.empty()) return;
		add_number(places, start + from, 8);
		add_number(places, start + to, 8);
		add_number(places, last.size(), 2);
		places += last;
	};
	for (size_t i = 0; i + 1 < positions.size(); i++) {
		string text;
		vector<const NativePlace*> parts;
		for (auto& it : variable.places) {
			if (it.from > positions[i] || it.to < positions[i + 1]) continue;
			if (it.size == 0) text = place_of(it, variable);
			else parts.push_back(&it);
		}
		if (text.empty()) {
			stable_sort(parts.begin(), parts.end(), [](const NativePlace* a, const NativePlace* b) { return a->offset < b->offset; });
			int end = 0;
			for (auto it : parts) {
				if (it->offset < end) continue;
				if (it->offset > end) { text += (char)PLACE_PART; add_unsigned(text, it->offset - end); }	//unknown part
				text += place_of(*it, variable) + (char)PLACE_PART;
				add_unsigned(text, it->size);
				end = it->offset + it->size;
			}
		}
		if (text != last || to != positions[i]) {
			close();
			from = positions[i];
			last = text;
		}
		to = positions[i + 1];
	}
	close();
	add_number(places, 0, 8);
	add_number(places, 0, 8);
}

void DwarfWriter::add_local(int kind, const NativeVariable& variable, size_t start) {
	if (program.follows_variables) {
		info += (char)(kind == NODE_PARAMETER ? NODE_PARAMETER_PLACES : NODE_VARIABLE_PLACES) + variable.info->name->value + '\0';
		if (is_text(variable.info->type)) use_type((size_t)TYPE_TEXT);
		else use_type(variable.info->type);
		add_number(info, places.size(), 4);
		add_places(variable, start);
		return;
	}
	string place(1, (char)PLACE_FRAME);
	add_signed(place, variable.offset);
	add_variable(kind, variable.info->name->value, variable.info->type, place);
}

//Variable is visible only from the place where it has its value, so there are blocks inside of blocks
void DwarfWriter::add_function(const Function& function, size_t address) {
	size_t size = function.native->end - function.native->start;
	info += (char)NODE_FUNCTION + function.name + '\0';
	add_number(info, address, 8);
	add_number(info, size, 4);
	info += string(1, (char)2) + (char)(image.is_arm ? PLACE_ARM_STACK : PLACE_RSP) + '\0';
	for (auto& it : function.parameters) add_local(NODE_PARAMETER, it, function.native->start);

	vector<pair<size_t, size_t>> blocks = { { 0, size } };
	for (auto& it : function.variables) {
		for (; blocks.back().second <= it.from; blocks.pop_back()) info += '\0';
		pair<size_t, size_t> block = { it.from, min(it.to, blocks.back().second) };
		if (block != blocks.back()) {
			info += (char)NODE_BLOCK;
			add_number(info, address + block.first, 8);
			add_number(info, block.second - block.first, 4);
			blocks.push_back(block);
		}
		add_local(NODE_VARIABLE, it, function.native->start);
	}
	info.append(blocks.size(), 0);
}

// ---------------------------------------------------------------- lines

enum { LINE_COPY = 1, LINE_ADVANCE = 2, LINE_ROW = 3, LINE_FILE = 4, LINE_STATEMENT = 6, LINE_BODY = 10, LINE_END = 1, LINE_ADDRESS = 2 };

string DwarfWriter::file_table() const {
	string table;
	for (int it : { 1, 1, 1, -3, 12, 13 }) table += (char)it;				//size of instruction, instructions together, is statement, short instructions are not used
	for (int it : { 0, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1 }) table += (char)it;	//how many numbers are behind the instruction
	table += '\0';	//folders
	for (auto& it : files) table += linux_path(it) + '\0' + string(3, 0);
	return table + '\0';
}

void DwarfWriter::add_lines(const Function& function, size_t address) {
	if (function.lines.empty()) return;
	lines += string(1, 0) + (char)9 + (char)LINE_ADDRESS;
	add_number(lines, address, 8);
	size_t position = 0, body = function.body;
	int file = 0, row = 1;
	bool is_error = false, has_body = false;
	auto add = [&](size_t next, const Line& line) {
		if (next != position) { lines += (char)LINE_ADVANCE; add_unsigned(lines, next - position); }
		if (line.file != file) { lines += (char)LINE_FILE; add_unsigned(lines, line.file + 1); }
		if (line.row != row) { lines += (char)LINE_ROW; add_signed(lines, line.row - row); }
		if (line.is_error != is_error) lines += (char)LINE_STATEMENT;
		if (next == body) { lines += (char)LINE_BODY; has_body = true; }
		lines += (char)LINE_COPY;
		position = next;
		file = line.file;
		row = line.row;
		is_error = line.is_error;
	};
	for (size_t i = 0; i < function.lines.size(); i++) {
		auto& line = function.lines[i];
		if (!has_body && i > 0 && position < body && line.position > body) add(body, function.lines[i - 1]);	//the whole beginning is on one line
		add(line.position, line);
	}
	if (!has_body && position < body) add(body, function.lines.back());
	lines += (char)LINE_ADVANCE;
	add_unsigned(lines, function.native->end - function.native->start - position);
	lines += string(1, 0) + (char)1 + (char)LINE_END;
}

// ---------------------------------------------------------------- frames

enum { FRAME_ADVANCE = 0x40, FRAME_REGISTER = 0x80, FRAME_ADVANCE_FAR = 4, FRAME_FAR_REGISTER = 5, FRAME_UNKNOWN = 7, FRAME_START = 12, FRAME_SIZE = 14, FRAME_RESTORE = 0xC0 };

//Size is at the start and everything is aligned to 8
static string frame_record(string content) {
	string record;
	content.resize(align(content.size() + 4, 8) - 4);
	add_number(record, content.size(), 4);
	return record + content;
}

//How to find who called the procedure from any its place
void DwarfWriter::add_frame(const NativeFunction& function, size_t address) {
	string content;
	add_number(content, 0, 4);
	add_number(content, address, 8);
	add_number(content, function.end - function.start, 8);
	size_t position = 0;
	auto set_size = [&](size_t next, int size) {
		if (next - position < 64) content += (char)(FRAME_ADVANCE | (next - position));
		else { content += (char)FRAME_ADVANCE_FAR; add_number(content, next - position, 4); }
		content += (char)FRAME_SIZE;
		add_unsigned(content, size);
		position = next;
	};
	auto save_floats = [&]() {
		for (auto& it : function.saved_floats) {
			content += (char)(FRAME_ADVANCE | (it.position - position));
			position = it.position;
			content += (char)FRAME_FAR_REGISTER;
			add_unsigned(content, debug_register(FLOATS + it.reg, image.is_arm));
			add_unsigned(content, (function.stack_size + 8 * function.pushes.size() + 8 - it.offset) / 8);
		}
	};
	if (function.start == image.entry) { //nobody called it
		content += (char)FRAME_UNKNOWN;
		add_unsigned(content, image.is_arm ? ARM_RETURN_ADDRESS : RETURN_ADDRESS);
	}
	if (image.is_arm) {
		//Return address is in x30 until it's stored. Saved registers are under it
		auto save = [&](size_t i) {
			content += (char)(FRAME_REGISTER | Arm64Assembler::register_number((Reg)function.pushes[i].second));
			add_unsigned(content, function.pushes.size() - i + 1);
		};
		auto save_link = [&]() { content += string(1, (char)(FRAME_REGISTER | ARM_RETURN_ADDRESS)) + (char)1; };
		if (function.open_offset > 0) {
			set_size(function.link_offset, 16);
			save_link();
			if (function.open_offset > function.link_offset) set_size(function.open_offset, function.stack_size + 8 * (int)function.pushes.size() + 8);
		}
		for (size_t i = 0; i < function.pushes.size(); i++) {
			if (function.pushes[i].first > (int)position) content += (char)(FRAME_ADVANCE | (function.pushes[i].first - position));
			position = function.pushes[i].first;
			save(i);
		}
		save_floats();
		bool is_closed = false;
		for (auto& it : function.stack_changes) {
			set_size(it.first, it.second);
			if (it.second == 0) {
				content += (char)(FRAME_RESTORE | ARM_RETURN_ADDRESS);
				for (auto& push : function.pushes) content += (char)(FRAME_RESTORE | Arm64Assembler::register_number((Reg)push.second));
			}
			else if (is_closed) {
				save_link();
				for (size_t i = 0; i < function.pushes.size(); i++) save(i);
			}
			is_closed = it.second == 0;
		}
		frames += frame_record(content);
		return;
	}
	int size = 8;
	for (auto& it : function.pushes) {
		size += 8;
		set_size(it.first, size);
		content += (char)(FRAME_REGISTER | REGISTERS[it.second]);
		add_unsigned(content, size / 8);
	}
	if (function.stack_size > 0) set_size(function.open_offset, size + function.stack_size);
	save_floats();
	for (auto& it : function.stack_changes) set_size(it.first, it.second);
	frames += frame_record(content);
}

vector<pair<string, string>> DwarfWriter::sections(size_t code, size_t zero) {
	string start;
	add_number(start, 0xFFFFFFFF, 4);
	start += string(1, 3) + '\0';		//version
	add_unsigned(start, 1);
	add_signed(start, -8);				//places of registers are divided by it
	add_unsigned(start, image.is_arm ? ARM_RETURN_ADDRESS : RETURN_ADDRESS);
	start += (char)FRAME_START;
	add_unsigned(start, image.is_arm ? Arm64Assembler::STACK : REGISTERS[RSP]);
	add_unsigned(start, image.is_arm ? 0 : 8);
	if (!image.is_arm) {
		start += (char)(FRAME_REGISTER | RETURN_ADDRESS);
		add_unsigned(start, 1);
	}
	frames = frame_record(start);

	string table = file_table();
	add_number(lines, 0, 4);			//here will be the size
	add_number(lines, 4, 2);			//version
	add_number(lines, table.size(), 4);
	lines += table;

	string main_file;
	for (auto& it : functions) if (main_file.empty() && it.is_ours && !it.lines.empty()) main_file = linux_path(files[it.lines[0].file]);
	add_number(info, 0, 4);				//here will be the size
	add_number(info, 4, 2);				//version
	add_number(info, 0, 4);				//table of kinds
	info += 8;							//size of address
	info += (char)NODE_UNIT + PRODUCER + '\0' + (char)0x0C; //language is C99, others have no expressions in gdb
	info += main_file + '\0';
	add_number(info, code, 8);
	add_number(info, image.code.size(), 8);
	add_number(info, 0, 4);				//table of lines

	for (auto& it : functions) {
		size_t address = code + it.native->start;
		add_function(it, address);
		add_lines(it, address);
		add_frame(*it.native, address);
	}
	for (auto& it : program.globals) {
		if (it.name->value[0] == ' ') continue;
		string place(1, (char)PLACE_ADDRESS);
		add_number(place, zero + image.globals + it.index, 8);
		add_variable(NODE_VARIABLE, it.name->value, it.type, place);
	}
	add_types();
	info += '\0';
	set_number(info, 0, info.size() - 4, 4);
	set_number(lines, 0, lines.size() - 4, 4);
	vector<pair<string, string>> result = { { ".debug_abbrev", string((const char*)NODES, sizeof(NODES)) }, { ".debug_info", info }, { ".debug_line", lines }, { ".debug_frame", frames } };
	if (!places.empty()) result.push_back({ ".debug_loc", places });
	return result;
}
