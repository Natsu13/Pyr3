#include "MemoryDebuger.h"
#include "Utils.h"

const int MAX_ITEMS = 16;	//printed elements of array
const int MAX_BYTES = 64;	//printed bytes of malloc block
const int MAX_FRAMES = 10;
const int MAX_BLOCKS = 20;

//Pointer can have any value, so memory must be read carefully
static bool read_memory(const void* address, void* output, size_t size) {
	SIZE_T count = 0;
	return address != NULL && ReadProcessMemory(GetCurrentProcess(), address, output, size, &count) && count == size;
}

static string place_of(Token* token) {
	if (token == NULL) return "end";
	return fs::u8path(token->file_name).filename().u8string() + ":" + to_string(token->row);
}

static string pointer_to_text(const void* pointer) {
	char buffer[32];
	snprintf(buffer, sizeof(buffer), "%p", pointer);
	return buffer;
}

int MemoryDebuger::position_of(size_t frame) {
	return frames[frame].address - 1; //address is always the next instruction
}

//Name of variable or malloc block where the pointer points
string MemoryDebuger::address_to_string(const char* address) {
	auto inside = [&](const char* start, long long size) { return address >= start && address < start + size; };
	auto offset = [&](const char* start) { return address == start ? string() : " + " + to_string(address - start); };

	for (auto& [number, block] : allocated)
		if (inside(block.address, (long long)block.size)) return "malloc #" + to_string(number) + offset(block.address);
	for (auto& it : program.globals) {
		const char* start = globals + it.index;
		if (inside(start, types->size_of(it.type))) return "&" + it.name->value + offset(start);
	}
	for (size_t i = frames.size(); i > 0; i--) {
		int position = position_of(i - 1);
		for (auto& it : frames[i - 1].procedure->variables) {
			const char* start = frames[i - 1].memory + it.index;
			if (!it.in_register && position >= it.ready && position < it.to && inside(start, types->size_of(it.type)))
				return "&" + it.name->value + offset(start);
		}
	}
	return "";
}

static string text_to_string(const char* data, long long size) {
	char buffer[60];
	size_t count = (size_t)min(size, (long long)sizeof(buffer));
	if (count > 0 && !read_memory(data, buffer, count)) return "invalid string " + pointer_to_text(data);
	string output = Utils::quote(buffer, count, count);
	return (size_t)size > count ? output + "... (" + to_string(size) + ")" : output;
}

string MemoryDebuger::value_to_string(AST_Type* type, const char* address, int depth) {
	if (type->kind == AST_TYPE_VARIANT) { //Circle(2.5)
		auto variant = (AST_Struct*)type;
		int size = types->size_of(variant);
		size = types->size_of(variant->tag);
		long long number = 0;
		if (!read_memory(address, &number, (size_t)size)) return "?";
		long long bits = size == 8 ? -1 : (1LL << size * 8) - 1;
		for (auto it : variant->members->expressions) {
			auto member = (AST_Declaration*)it;
			if ((member->enum_value & bits) != number) continue;
			if (member->assigmet_type == NULL) return member->ident->name->value;
			return member->ident->name->value + "(" + (depth > 4 ? "..." : value_to_string(types->type_of_declaration(member), address + member->offset, depth + 1)) + ")";
		}
		return value_to_string(variant->tag, address, depth);
	}
	if (types->is_aggregate(type)) {
		if (depth > 4) return "{ ... }";
		string text = "{ ";
		if (type->kind == AST_TYPE_ARRAY) {
			auto array = (AST_Array*)type;
			long long count = array->count;
			if (types->is_view(type)) {
				struct { const char* data; alignas(8) long long count; } view;
				if (!read_memory(address, &view, sizeof(view))) return "?";
				if (view.count < 0) return "invalid array";
				address = view.data;
				count = view.count;
				if (types->is_text_part(type)) return text_to_string(address, count);
			}
			for (long long i = 0; i < count && i < MAX_ITEMS; i++)
				text += (i > 0 ? ", " : "") + value_to_string(array->element, address + i * types->size_of(array->element), depth + 1);
			if (count > MAX_ITEMS) text += ", ...";
		}
		else {
			bool first = true;
			for (auto it : ((AST_Struct*)type)->members->expressions) {
				auto member = (AST_Declaration*)it;
				text += (first ? "" : ", ") + member->ident->name->value + " = "
					+ value_to_string(types->type_of_declaration(member), address + member->offset, depth + 1);
				first = false;
			}
		}
		return text + " }";
	}

	int size = types->size_of(type);
	Register value;
	value._u64 = 0;
	if (!read_memory(address, &value, (size_t)size)) return "?";

	if (types->is_float(type)) {
		char buffer[32];
		if (size == 4) snprintf(buffer, sizeof(buffer), "%.7g", value._float);
		else snprintf(buffer, sizeof(buffer), "%.15g", value._double);
		return buffer;
	}
	if (types->is_basic(type, AST_Type_bool)) return value._u64 != 0 ? "true" : "false";
	if (types->is_basic(type, AST_Type_char)) {
		char letter = (char)value._u64;
		return to_string(value._u64) + " " + Utils::quote(&letter, letter != 0, 1);
	}
	if (types->is_basic(type, AST_Type_rune)) {
		string letter = Utils::letter((unsigned int)value._u64);
		return to_string(value._u64) + " " + Utils::quote(letter.c_str(), value._u64 != 0 ? letter.size() : 0, letter.size());
	}
	if (types->is_basic(type, AST_Type_definition)) {
		if (value._u64 == 0) return "void";
		const char* text;
		StringValue name;
		int offset = types->find_member(types->description(), "name")->offset;
		if (!read_memory(to_address(value) + offset, &text, sizeof(text)) || !read_memory(text, &name, sizeof(name))) return "invalid type";
		string output((size_t)min(max(name.count, 0LL), 60LL), 0);
		return output.empty() || read_memory(name.data, &output[0], output.size()) ? output : "invalid type";
	}

	if (types->is_basic(type, AST_Type_string)) {
		StringValue text;
		if (value._u64 == 0) return "\"\"";
		if (!read_memory(to_address(value), &text, sizeof(text)) || text.count < 0) return "invalid string " + pointer_to_text(to_address(value));
		return text_to_string(text.data, text.count);
	}

	if (types->is_integer(type)) {
		int bits = 64 - size * 8;
		if (types->is_signed(type)) value._s64 = (int64_t)(value._u64 << bits) >> bits;
		string number = types->is_signed(type) ? to_string(value._s64) : to_string(value._u64);
		if (type->kind == AST_TYPE_ENUM) {
			for (auto it : ((AST_Enum*)type)->members->expressions)
				if (((AST_Declaration*)it)->enum_value == value._s64) return ((AST_Declaration*)it)->ident->name->value + " (" + number + ")";
		}
		return number;
	}

	if (type->kind == AST_TYPE_PROCEDURE)
		return value._u64 == 0 || value._u64 > program.procedures.size() ? "null" : "procedure " + program.procedures[(size_t)value._u64 - 1].name;

	//pointers
	const char* target = to_address(value);
	if (target == NULL) return "null";
	string text = pointer_to_text(target);
	string name = address_to_string(target);
	if (!name.empty()) text += " " + name;

	AST_Type* pointed = type->kind == AST_TYPE_POINTER ? ((AST_Pointer*)type)->point_type : NULL;
	if (pointed != NULL && !types->is_basic(pointed, AST_Type_void) && depth < 2) {
		vector<char> copy((size_t)types->size_of(pointed) + 1);
		text += read_memory(target, copy.data(), copy.size() - 1)
			? " -> " + value_to_string(pointed, copy.data(), depth + 1) : " -> invalid memory";
	}
	return text;
}

void MemoryDebuger::print_variable(const VariableInfo& variable, const string& place, const char* address) {
	printf("  %-6s %-14s %-16s = %s\n", place.c_str(), variable.name->value.c_str(),
		types->type_to_string(variable.type).c_str(), value_to_string(variable.type, address, 0).c_str());
}

void MemoryDebuger::print_blocks() {
	size_t total = 0;
	for (auto& it : allocated) total += it.second.size;
	printf("Malloc: %d blocks, %lld bytes\n", (int)allocated.size(), (long long)total);

	int printed = 0;
	for (auto& [number, block] : allocated) {
		if (printed++ == MAX_BLOCKS) break;
		printf("  #%-5d %p, %lld bytes, %s\n", number, block.address, (long long)block.size, place_of(block.token).c_str());

		size_t count = min(block.size, (size_t)MAX_BYTES);
		for (size_t row = 0; row < count; row += 16) {
			printf("    %4d:", (int)row);
			for (size_t q = row; q < row + 16; q++) {
				if (q < count) printf(" %02X", (unsigned char)block.address[q]);
				else printf("   ");
			}
			printf("  ");
			for (size_t q = row; q < row + 16 && q < count; q++)
				putchar(block.address[q] >= 32 && block.address[q] < 127 ? block.address[q] : '.');
			printf("\n");
		}
		if (block.size > count) printf("    ... %lld more bytes\n", (long long)(block.size - count));
	}
	if (allocated.size() > MAX_BLOCKS) printf("  ... %d more blocks\n", (int)allocated.size() - MAX_BLOCKS);
}

void MemoryDebuger::print(Token* where) {
	printf("\n---------- memory at %s ----------\n", place_of(where).c_str());

	//The deepest procedure is first, v is register and + is offset in memory
	for (size_t i = frames.size(); i > 0; i--) {
		if (frames.size() - i == MAX_FRAMES) {
			printf("... %d more procedures\n", (int)i);
			break;
		}
		auto& frame = frames[i - 1];
		int position = position_of(i - 1);
		printf("%s, %s\n", frame.procedure->name.c_str(), place_of(program.code[position].token).c_str());

		for (auto& it : frame.procedure->variables) {
			if (position < it.ready || position >= it.to) continue;
			if (it.in_register) print_variable(it, "v" + to_string(it.index), (const char*)&frame.registers[it.index]);
			else print_variable(it, "+" + to_string(it.index), frame.memory + it.index);
		}
	}

	//Variables of the runtime are always the last ones
	auto is_runtime = [](const VariableInfo& it) { return string(it.name->file_name) == "builtins"; };
	int size = program.globals_size;
	for (auto& it : program.globals) if (is_runtime(it)) size = min(size, it.index);
	printf("Globals: %d bytes\n", size);
	for (auto& it : program.globals) if (!is_runtime(it)) print_variable(it, "+" + to_string(it.index), globals + it.index);

	print_blocks();
	printf("----------\n");
}
