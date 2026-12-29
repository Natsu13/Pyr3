#include "ImageGenerator.h"

bool is_system_call(const ForeignProcedure& foreign) { return foreign.library.compare(0, 8, "syscall ") == 0; }
bool is_wasm_instruction(const ForeignProcedure& foreign) { return foreign.library.compare(0, 5, "wasm ") == 0; }
bool is_linked_only(const ForeignProcedure& foreign) { return foreign.library.compare(0, 7, "linked ") == 0; }
static bool is_instruction(const ForeignProcedure& foreign) { return is_system_call(foreign) || is_wasm_instruction(foreign); }

ImageGenerator::ImageGenerator(const Program& program, bool is_direct_run)
	: program(program), is_direct_run(is_direct_run), with_colors(is_direct_run && use_color_texts()) {}

void ImageGenerator::prepare() {
	int count = (int)program.procedures.size();
	set<int> starts;
	for (auto& procedure : program.procedures) starts.insert(procedure.address);
	ends.resize(count);
	for (int i = 0; i < count; i++) {
		auto next = starts.upper_bound(program.procedures[i].address);
		ends[i] = next == starts.end() ? (int)program.code.size() : *next;

		int returned = 0;
		for (int q = program.procedures[i].address; q < ends[i]; q++)
			if (program.code[q].instruction == OP_RETURN) returned = max(returned, program.code[q].b);
		results.push_back(returned);
	}

	find_used();
	globals = zero_memory(program.globals_size);
	image.globals = globals.offset;
	auto empty = add_string("");
	image.data.append(8, 0);
	current_place = { SECTION_DATA, image.data.size() - 8 };
	image.relocations.push_back({ SECTION_DATA, current_place.offset, empty, true, 0 });
	image.place_offset = current_place.offset;
}

//Compiler checks all procedures, but the exe needs only some of them
void ImageGenerator::find_used() {
	used.assign(ends.size(), false);
	imports.assign(program.foreigns.size(), -1);
	vector<int> waiting = program.startup;
	for (auto& it : program.exports) waiting.push_back(it.index);
	waiting.push_back(program.fail_procedure);
	if (program.trap_procedure >= 0) waiting.push_back(program.trap_procedure);
	while (!waiting.empty()) {
		int index = waiting.back();
		waiting.pop_back();
		if (used[index]) continue;
		used[index] = true;

		for (int i = program.procedures[index].address; i < ends[index]; i++) {
			auto& bc = program.code[i];
			auto target = (int)bc.imm._s64;
			if (bc.instruction == OP_CALL || bc.instruction == OP_CALLBACK) waiting.push_back(target);
			if (bc.instruction == OP_CHECK_INDEX) waiting.push_back(program.fail_index_procedure);
			if (bc.instruction == OP_CALL_FOREIGN && imports[target] < 0 && !is_instruction(program.foreigns[target])) {
				imports[target] = (int)image.imports.size();
				image.imports.push_back(program.foreigns[target]);
			}
		}
	}

	if (all_of(image.imports.begin(), image.imports.end(), is_linked_only)) {
		image.imports.clear();
		imports.assign(program.foreigns.size(), -1);
	}
	for (auto& it : image.imports) if (is_linked_only(it)) it.library = it.library.substr(7);
}

// ---------------------------------------------------------------- data

Symbol ImageGenerator::zero_memory(size_t size) {
	Symbol symbol = { SECTION_ZERO, image.zero_size };
	image.zero_size += (size + 15) / 16 * 16;
	return symbol;
}

//StringValue with its text
Symbol ImageGenerator::add_string(const string& text, size_t size) {
	auto found = strings.find(text);
	if (found != strings.end()) return found->second;

	Symbol characters = { SECTION_DATA, image.data.size() };
	image.data += text;
	image.data.append(8 - text.size() % 8, 0); //always at least one zero for C

	Symbol symbol = { SECTION_DATA, image.data.size() };
	long long count = (long long)size;
	image.data.append(8, 0);
	image.data.append((const char*)&count, 8);
	image.relocations.push_back({ SECTION_DATA, symbol.offset, characters, true, 0 });
	strings[text] = symbol;
	return symbol;
}

Symbol ImageGenerator::add_block(const DataBlock* block) {
	auto found = blocks.find(block);
	if (found != blocks.end()) return found->second;

	//Blocks can have addresses of each other
	vector<const DataBlock*> added;
	auto place_block = [&](const DataBlock* it) {
		auto known = blocks.find(it);
		if (known != blocks.end()) return known->second;
		Symbol symbol = { SECTION_DATA, image.data.size() };
		string bytes = it->bytes;
		for (auto& place : it->places) bytes.replace(place.offset, 8, 8, 0); //address is written by relocation
		image.data += bytes;
		image.data.append((8 - bytes.size() % 8) % 8, 0);
		blocks[it] = symbol;
		added.push_back(it);
		return symbol;
	};
	Symbol first = place_block(block);
	for (size_t i = 0; i < added.size(); i++) {
		auto it = added[i];
		size_t start = blocks[it].offset;
		for (auto& place : it->places) {
			Symbol target = place.text != NULL ? add_string(string(place.text->data, (size_t)place.text->count)) : place_block(place.block);
			target.offset += place.inside;
			image.relocations.push_back({ SECTION_DATA, start + place.offset, target, true, 0 });
		}
	}
	return first;
}

Symbol ImageGenerator::place_of(Token* token) {
	if (token == NULL || program.runtime_files.count(token->file_name) != 0) return add_string("");
	string place = place_text(token);
	if (!is_direct_run && !program.is_testing) return add_string(place);
	if (with_colors) place = "\x1b[97m" + place + "\x1b[91m";
	return add_string(place + '\0' + (with_colors ? "\x1b[0m" : "") + marked_text(token, with_colors), place.size());	//runtime prints the code with error
}

bool ImageGenerator::is_library(Token* token) {
	return token != NULL && (program.library_files.count(token->file_name) != 0 || program.runtime_files.count(token->file_name) != 0);
}
