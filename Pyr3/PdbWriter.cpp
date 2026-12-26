#include "PdbWriter.h"
using namespace Pdb;

//Format is described in LLVM documentation (The PDB File Format). The file has more streams, every one is divided to blocks
static const size_t BLOCK = 4096;
enum Stream {
	STREAM_OLD, STREAM_INFO, STREAM_TYPES, STREAM_DEBUG, STREAM_IDS, STREAM_TYPES_HASH, STREAM_IDS_HASH, STREAM_NAMES,
	STREAM_MODULE, STREAM_GLOBALS, STREAM_PUBLICS, STREAM_REFERENCES, STREAM_SECTIONS,
	STREAM_VIEWS, STREAM_VIEWS_HEADER, STREAM_COUNT
};
static const int NO_STREAM = 0xFFFF;
static const size_t HASH_BUCKETS = 4096;

//How Visual Studio shows our types, it reads this file from PDB
static const string VIEWS_NAME = "pyr.natvis";
static const size_t VIEWS_OFFSET = 1;	//of the name in names
static const string VIEWS =
	"<?xml version='1.0' encoding='utf-8'?>\n"
	"<AutoVisualizer xmlns='http://schemas.microsoft.com/vstudio/debugger/natvis/2010'>\n"
	"<Type Name='string'><DisplayString>{data,[count]s8}</DisplayString><StringView>data,[count]s8</StringView></Type>\n"
	"<Type Name='view&lt;*&gt;'><DisplayString>{{ count={count} }}</DisplayString>"
	"<Expand><ArrayItems><Size>count</Size><ValuePointer>data</ValuePointer></ArrayItems></Expand></Type>\n"
	"</AutoVisualizer>\n";


//Order of names with the same hash, shorter are first and size of letters doesn't matter
static bool is_before(const string& a, const string& b) {
	if (a.size() != b.size()) return a.size() < b.size();
	bool is_ascii = true;
	for (char c : a + b) if (c < 0) is_ascii = false;
	for (size_t i = 0; i < a.size(); i++) {
		int first = (unsigned char)a[i], second = (unsigned char)b[i];
		if (is_ascii && first >= 'A' && first <= 'Z') first += 32;
		if (is_ascii && second >= 'A' && second <= 'Z') second += 32;
		if (first != second) return first < second;
	}
	return false;
}

//Symbol has its size at the start and is aligned to 4
static void add_symbol(string& symbols, int kind, const string& content) {
	size_t size = align(content.size() + 4, 4);
	size_t end = symbols.size() + size;
	add_number(symbols, size - 2, 2);
	add_number(symbols, kind, 2);
	symbols += content;
	fill_to(symbols, end);
}

//Debugger needs the path which works from any folder
static string full_path(const string& name) {
	HANDLE file = CreateFileW(fs::u8path(name).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE) return name;
	vector<wchar_t> buffer(32768);
	DWORD size = GetFinalPathNameByHandleW(file, buffer.data(), (DWORD)buffer.size(), 0);
	CloseHandle(file);
	string path = fs::path(wstring(buffer.data(), size)).u8string();
	if (path.compare(0, 8, "\\\\?\\UNC\\") == 0) return "\\\\" + path.substr(8);
	if (path.compare(0, 4, "\\\\?\\") == 0) return path.substr(4);
	return path;
}

PdbWriter::PdbWriter(const Program& program, const NativeImage& image) : program(program), image(image), types(program.types), names(1, 0) {
	names += VIEWS_NAME + '\0';
	types.add_procedure();
	add_number(symbols, 4, 4); //version
	string object, compiler;
	add_number(object, 0, 4);
	object += string("pyr") + '\0';
	add_symbol(symbols, 0x1101, object);
	add_number(compiler, 1, 4);		//language is C++, others have no expressions in Visual Studio
	add_number(compiler, 0xD0, 2);	//x64
	add_number(compiler, 0, 8);		//versions
	add_number(compiler, 0, 8);
	compiler += string("Pyr") + '\0';
	add_symbol(symbols, 0x113C, compiler);

	size_t place = 0;
	for (auto& function : image.functions) add_function(function, place);
	add_globals();
	types.finish();
}

bool PdbWriter::is_library(Token* token) const {
	return program.library_files.count(token->file_name) != 0 || program.runtime_files.count(token->file_name) != 0;
}

int PdbWriter::file_index(Token* token) {
	auto found = file_indexes.find(token->file_name);
	if (found != file_indexes.end()) return found->second;
	string path = full_path(token->file_name);
	int index = (int)(find(files.begin(), files.end(), path) - files.begin());
	if (index == (int)files.size()) {
		files.push_back(path);
		file_names.push_back(names.size());
		names += path + '\0';
	}
	return file_indexes[token->file_name] = index;
}

void PdbWriter::add_function(const NativeFunction& function, size_t& place) {
	auto& places = image.places;
	while (place < places.size() && places[place].position < function.start) place++;
	int index = places[place].procedure;
	string name = function.start == image.entry ? "entry" : "callback";
	vector<Line> added;
	bool is_ours = true;
	if (index >= 0) {
		auto& info = program.procedures[index];
		name = info.name.empty() ? "procedure" : info.name;
		is_ours = info.procedure == NULL || !is_library(info.procedure->token);
		for (bool is_first = true; place < places.size() && places[place].position < function.end; place++, is_first = false) {
			auto& it = places[place];
			Token* token = is_first && info.procedure != NULL ? info.procedure->token : it.token;
			if (token == NULL || (is_ours && is_library(token))) continue; //inlined library belongs to our line before it
			Line line = { it.position - function.start, file_index(token), token->row, it.is_error };
			if (!added.empty() && added.back().position == line.position) added.pop_back();
			if (!added.empty() && added.back().file == line.file && added.back().row == line.row && added.back().is_error == line.is_error) continue;
			added.push_back(line);
		}
	}

	size_t start = symbols.size();
	string content;
	add_number(content, 0, 4);
	add_number(content, 0, 4);	//here will be the end
	add_number(content, 0, 4);
	add_number(content, function.end - function.start, 4);
	add_number(content, max(function.body, function.prologue_size), 4);
	add_number(content, function.end - function.start - 1, 4);
	add_number(content, PROCEDURE_TYPE, 4);
	add_number(content, function.start, 4);
	add_number(content, 1, 2);	//code is the first section
	add_number(content, 0, 1);
	content += name + '\0';
	add_symbol(symbols, 0x1110, content);
	add_variables(function, start, is_ours);
	set_number(symbols, start + 8, symbols.size(), 4);
	add_symbol(symbols, 6, "");

	string reference;
	add_number(reference, 0, 4);
	add_number(reference, start, 4);
	add_number(reference, 1, 2);	//module
	reference += name + '\0';
	globals.push_back({ name, references.size() });
	add_symbol(references, 0x1125, reference);
	if (!added.empty()) add_lines(function, added);
}

void PdbWriter::add_globals() {
	for (auto& it : program.globals) {
		if (it.name->value[0] == ' ') continue;
		string content;
		add_number(content, types.index_of(it.type), 4);
		add_number(content, image.globals + it.index, 4);
		add_number(content, SECTION_ZERO + 1, 2);
		content += it.name->value + '\0';
		globals.push_back({ it.name->value, references.size() });
		add_symbol(references, 0x110D, content);
	}
}

//Variable is visible only from the place where it has its value, so there are blocks inside of blocks
void PdbWriter::add_variables(const NativeFunction& function, size_t start, bool is_ours) {
	vector<NativeVariable> sorted;
	for (auto& it : function.variables)	//hidden ones have space in the name
		if (it.from < it.to && it.info->name->value[0] != ' ' && !(is_ours && is_library(it.info->name))) sorted.push_back(it);
	stable_sort(sorted.begin(), sorted.end(), [](const NativeVariable& a, const NativeVariable& b) { return a.from != b.from ? a.from < b.from : a.to > b.to; });

	struct Block { size_t from, to, symbol; };
	vector<Block> blocks = { { 0, function.end - function.start, start } };
	auto close = [&]() {
		set_number(symbols, blocks.back().symbol + 8, symbols.size(), 4);
		add_symbol(symbols, 6, "");
		blocks.pop_back();
	};
	for (auto& it : sorted) {
		while (blocks.back().to <= it.from) close();
		size_t to = min(it.to, blocks.back().to);
		if (blocks.back().from != it.from || blocks.back().to != to) {
			string block;
			add_number(block, blocks.back().symbol, 4);
			add_number(block, 0, 4);
			add_number(block, to - it.from, 4);
			add_number(block, function.start + it.from, 4);
			add_number(block, 1, 2);
			block += '\0';
			blocks.push_back({ it.from, to, symbols.size() });
			add_symbol(symbols, 0x1103, block);
		}
		string content;
		add_number(content, it.offset, 4);
		add_number(content, types.index_of(it.info->type), 4);
		add_number(content, 335, 2);	//rsp
		content += it.info->name->value + '\0';
		add_symbol(symbols, 0x1111, content);
	}
	while (blocks.size() > 1) close();
}

void PdbWriter::add_lines(const NativeFunction& function, const vector<Line>& added) {
	string content;
	add_number(content, function.start, 4);
	add_number(content, 1, 2);
	add_number(content, 0, 2);
	add_number(content, function.end - function.start, 4);
	for (size_t i = 0; i < added.size();) { //lines from one file are together
		size_t end = i;
		while (end < added.size() && added[end].file == added[i].file) end++;
		add_number(content, added[i].file * 8, 4);
		add_number(content, end - i, 4);
		add_number(content, 12 + (end - i) * 8, 4);
		for (; i < end; i++) {
			add_number(content, added[i].position, 4);
			add_number(content, (uint32_t)added[i].row | (added[i].is_error ? 0 : 0x80000000), 4);
		}
	}
	add_number(lines, 0xF2, 4);
	add_number(lines, content.size(), 4);
	lines += content;
}

string PdbWriter::identity(const string& code, const string& data) const {
	string result;
	for (auto it : { &code, &data, &lines, &symbols }) add_number(result, checksum(*it), 4);
	return result;
}

string PdbWriter::types_stream(const PdbTypes& types, int hash_stream) const {
	string stream;
	add_number(stream, 20040203, 4);
	add_number(stream, 56, 4);
	add_number(stream, 0x1000, 4);
	add_number(stream, 0x1000 + types.count, 4);
	add_number(stream, types.records.size(), 4);
	add_number(stream, hash_stream, 2);
	add_number(stream, NO_STREAM, 2);
	add_number(stream, 4, 4);
	add_number(stream, 0x3FFFF, 4);
	add_number(stream, 0, 4);						//hashes of all types
	add_number(stream, types.hashes.size(), 4);
	add_number(stream, types.hashes.size(), 4);		//where are types in the stream
	add_number(stream, types.offsets.size(), 4);
	add_number(stream, types.hashes.size() + types.offsets.size(), 4);	//changes, there are none
	add_number(stream, 0, 4);
	return stream + types.records;
}

//Texts with table for searching by hash
string PdbWriter::names_stream(const string& text, const vector<size_t>& offsets) const {
	size_t count = (offsets.size() + 1) * 5 / 4;
	vector<size_t> table(count);
	for (size_t offset : offsets) {
		size_t slot = name_hash(text.c_str() + offset) % count;
		while (slot == 0 || table[slot] != 0) slot = (slot + 1) % count;
		table[slot] = offset;
	}
	string stream;
	add_number(stream, 0xEFFEEFFE, 4);
	add_number(stream, 1, 4);
	add_number(stream, text.size(), 4);
	stream += text;
	add_number(stream, count, 4);
	for (size_t it : table) add_number(stream, it, 4);
	add_number(stream, offsets.size(), 4);
	return stream;
}

string PdbWriter::info_stream(const string& identity) const {
	const pair<string, int> named[] = { { "/names", STREAM_NAMES }, { "/src/files/" + VIEWS_NAME, STREAM_VIEWS }, { "/src/headerblock", STREAM_VIEWS_HEADER } };
	const size_t SLOTS = 8;
	pair<size_t, int> slots[SLOTS] = {};	//offset of name and stream
	string texts;
	for (auto& it : named) {
		size_t slot = (name_hash(it.first) & 0xFFFF) % SLOTS;
		while (slots[slot].second != 0) slot = (slot + 1) % SLOTS;
		slots[slot] = { texts.size(), it.second };
		texts += it.first + '\0';
	}

	string stream;
	add_number(stream, 20000404, 4);
	stream += identity.substr(0, 4);
	add_number(stream, 1, 4);
	stream += identity;
	add_number(stream, texts.size(), 4);
	stream += texts;
	add_number(stream, 3, 4);	//hash table
	add_number(stream, SLOTS, 4);
	add_number(stream, 1, 4);
	int used = 0;
	for (size_t i = 0; i < SLOTS; i++) if (slots[i].second != 0) used |= 1 << i;
	add_number(stream, used, 4);
	add_number(stream, 0, 4);
	for (auto& it : slots) {
		if (it.second == 0) continue;
		add_number(stream, it.first, 4);
		add_number(stream, it.second, 4);
	}
	add_number(stream, 20140508, 4);
	return stream;
}

//List of files inside of PDB
string PdbWriter::views_header() {
	const size_t SIZE = 64 + 20 + 4 + 40;
	string stream;
	add_number(stream, 19980827, 4);
	add_number(stream, SIZE, 4);
	add_number(stream, 0, 8);
	add_number(stream, 1, 4);
	fill_to(stream, 64);
	add_number(stream, 1, 4);	//hash table with one file
	add_number(stream, 2, 4);
	add_number(stream, 1, 4);
	add_number(stream, 1 << (name_hash(VIEWS_NAME) & 0xFFFF) % 2, 4);
	add_number(stream, 0, 4);
	add_number(stream, VIEWS_OFFSET, 4);
	add_number(stream, 40, 4);
	add_number(stream, 19980827, 4);
	add_number(stream, checksum(VIEWS), 4);
	add_number(stream, VIEWS.size(), 4);
	for (int i = 0; i < 3; i++) add_number(stream, VIEWS_OFFSET, 4);
	fill_to(stream, SIZE);
	return stream;
}

//Header of debug information, there is one module with everything
string PdbWriter::module_info(const string& sections) const {
	auto add_code_section = [&](string& to) {
		add_number(to, 1, 4);
		add_number(to, 0, 4);
		add_number(to, image.code.size(), 4);
		add_number(to, 0x60000020, 4);
		add_number(to, 0, 4);
		add_number(to, 0, 8);
	};
	string module;
	add_number(module, 0, 4);
	add_code_section(module);
	add_number(module, 0, 2);
	add_number(module, STREAM_MODULE, 2);
	add_number(module, symbols.size(), 4);
	add_number(module, 0, 4);
	add_number(module, 8 + files.size() * 8 + lines.size(), 4);
	add_number(module, files.size(), 4);
	add_number(module, 0, 4);
	add_number(module, 0, 8);
	module += string("pyr") + '\0' + "pyr" + '\0';
	fill_to(module, align(module.size(), 4));

	string contributions;
	add_number(contributions, 0xF12EBA2D, 4);
	add_code_section(contributions);

	string section_map;
	size_t count = sections.size() / 40;
	add_number(section_map, count + 1, 2);
	add_number(section_map, count + 1, 2);
	for (size_t i = 0; i <= count; i++) {
		uint32_t size = 0xFFFFFFFF, rights = 0;
		if (i < count) {
			memcpy(&size, &sections[i * 40 + 8], 4);
			memcpy(&rights, &sections[i * 40 + 36], 4);
		}
		//Reading, writing and execution are the highest bits of the section
		int flags = i == count ? 0x208 : 0x108 | (rights >> 30 & 1) | (rights >> 31) << 1 | (rights >> 29 & 1) << 2;
		add_number(section_map, flags, 2);
		add_number(section_map, 0, 4);
		add_number(section_map, i + 1, 2);
		add_number(section_map, 0xFFFFFFFF, 4);
		add_number(section_map, 0, 4);
		add_number(section_map, size, 4);
	}

	string sources, source_names;
	add_number(sources, 1, 2);
	add_number(sources, files.size(), 2);
	add_number(sources, 0, 2);
	add_number(sources, files.size(), 2);
	for (auto& it : files) {
		add_number(sources, source_names.size(), 4);
		source_names += it + '\0';
	}
	sources += source_names;
	fill_to(sources, align(sources.size(), 4));

	string edited = names_stream(string(1, 0), {});
	fill_to(edited, align(edited.size(), 4));
	string other;
	for (int i = 0; i < 11; i++) add_number(other, i == 5 ? STREAM_SECTIONS : NO_STREAM, 2);

	string stream;
	add_number(stream, 0xFFFFFFFF, 4);
	add_number(stream, 19990903, 4);
	add_number(stream, 1, 4);
	add_number(stream, STREAM_GLOBALS, 2);
	add_number(stream, 0x8E00, 2);			//version 14
	add_number(stream, STREAM_PUBLICS, 2);
	add_number(stream, 0, 2);
	add_number(stream, STREAM_REFERENCES, 2);
	add_number(stream, 0, 2);
	add_number(stream, module.size(), 4);
	add_number(stream, contributions.size(), 4);
	add_number(stream, section_map.size(), 4);
	add_number(stream, sources.size(), 4);
	add_number(stream, 0, 8);
	add_number(stream, other.size(), 4);
	add_number(stream, edited.size(), 4);
	add_number(stream, 0, 2);
	add_number(stream, 0x8664, 2);
	add_number(stream, 0, 4);
	return stream + module + contributions + section_map + sources + edited + other;
}

//Symbols by hash of name
string PdbWriter::hash_table(const vector<pair<string, size_t>>& symbols) const {
	vector<vector<int>> buckets(HASH_BUCKETS);
	for (int i = 0; i < (int)symbols.size(); i++) buckets[name_hash(symbols[i].first) % HASH_BUCKETS].push_back(i);

	string records, bitmap((HASH_BUCKETS + 32) / 32 * 4, 0), starts;
	for (size_t i = 0; i < HASH_BUCKETS; i++) {
		auto& bucket = buckets[i];
		if (bucket.empty()) continue;
		stable_sort(bucket.begin(), bucket.end(), [&](int a, int b) { return is_before(symbols[a].first, symbols[b].first); });
		bitmap[i / 8] |= 1 << i % 8;
		add_number(starts, records.size() / 8 * 12, 4); //record has 12 bytes in memory of the debugger
		for (int it : bucket) {
			add_number(records, symbols[it].second + 1, 4);
			add_number(records, 1, 4);
		}
	}
	string table;
	add_number(table, 0xFFFFFFFF, 4);
	add_number(table, 0xF12F091A, 4);
	add_number(table, records.size(), 4);
	add_number(table, bitmap.size() + starts.size(), 4);
	return table + records + bitmap + starts;
}

string PdbWriter::file_content() const {
	string content(3 * BLOCK, 0);
	auto add_blocks = [&](const string& stream) {
		vector<size_t> blocks;
		for (size_t start = 0; start < stream.size(); start += BLOCK) {
			while (content.size() / BLOCK % BLOCK == 1 || content.size() / BLOCK % BLOCK == 2) content.resize(content.size() + BLOCK); //maps of free blocks
			blocks.push_back(content.size() / BLOCK);
			content += stream.substr(start, BLOCK);
			content.resize(align(content.size(), BLOCK));
		}
		return blocks;
	};

	string directory, directory_blocks;
	add_number(directory, streams.size(), 4);
	for (auto& it : streams) add_number(directory, it.size(), 4);
	for (auto& it : streams) for (size_t block : add_blocks(it)) add_number(directory, block, 4);
	for (size_t block : add_blocks(directory)) add_number(directory_blocks, block, 4);
	size_t map_block = add_blocks(directory_blocks)[0];

	string header = string("Microsoft C/C++ MSF 7.00\r\n\x1A") + "DS";
	fill_to(header, 32);
	size_t count = content.size() / BLOCK;
	add_number(header, BLOCK, 4);
	add_number(header, 1, 4);
	add_number(header, count, 4);
	add_number(header, directory.size(), 4);
	add_number(header, 0, 4);
	add_number(header, map_block, 4);
	content.replace(0, header.size(), header);

	//Free blocks have 1, both maps are in the file but only the first one is used
	for (size_t block = 1; block < count; block += BLOCK)
		for (size_t i = block * BLOCK; i < min(block + 2, count) * BLOCK; i++) content[i] = (char)0xFF;
	for (size_t i = 0; i < count; i++) content[(1 + i / 8 / BLOCK * BLOCK) * BLOCK + i / 8 % BLOCK] &= ~(1 << i % 8);
	return content;
}

bool PdbWriter::write(const fs::path& file, const string& identity, const string& sections) {
	streams.assign(STREAM_COUNT, "");
	streams[STREAM_INFO] = info_stream(identity);

	PdbTypes ids(NULL);	//procedures would be here, but they have only one type
	streams[STREAM_TYPES] = types_stream(types, STREAM_TYPES_HASH);
	streams[STREAM_TYPES_HASH] = types.hashes + types.offsets;
	streams[STREAM_IDS] = types_stream(ids, STREAM_IDS_HASH);
	streams[STREAM_VIEWS] = VIEWS;
	streams[STREAM_VIEWS_HEADER] = views_header();

	auto all_names = file_names;
	all_names.insert(all_names.begin(), VIEWS_OFFSET);
	streams[STREAM_NAMES] = names_stream(names, all_names);
	streams[STREAM_DEBUG] = module_info(sections);

	string& module = streams[STREAM_MODULE];
	module = symbols;
	add_number(module, 0xF4, 4);
	add_number(module, files.size() * 8, 4);
	for (size_t it : file_names) {
		add_number(module, it, 4);
		add_number(module, 0, 4);	//without hash of the file
	}
	module += lines;
	add_number(module, 0, 4);

	streams[STREAM_GLOBALS] = hash_table(globals);
	string publics = hash_table({});
	string& stream = streams[STREAM_PUBLICS];
	add_number(stream, publics.size(), 4);
	fill_to(stream, 28);
	stream += publics;
	streams[STREAM_REFERENCES] = references;
	streams[STREAM_SECTIONS] = sections;

	string content = file_content();
	ofstream output(file, ios::binary | ios::trunc);
	output.write(content.data(), (streamsize)content.size());
	output.close();
	return !output.fail();
}
