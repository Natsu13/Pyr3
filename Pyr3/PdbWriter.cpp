#include "PdbWriter.h"
#include "Assembler.h"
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

PdbWriter::PdbWriter(const Program& program, const NativeImage& image) : DebugWriter(program, image), types(program.types), names(1, 0) {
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

	for (auto& it : files) {
		file_names.push_back(names.size());
		names += it + '\0';
	}
	for (auto& function : functions) add_function(function);
	add_globals();
	types.finish();
}

void PdbWriter::add_function(const Function& function) {
	auto& native = *function.native;
	auto& name = function.name;
	size_t start = symbols.size();
	string content;
	add_number(content, 0, 4);
	add_number(content, 0, 4);	//here will be the end
	add_number(content, 0, 4);
	add_number(content, native.end - native.start, 4);
	add_number(content, function.body, 4);
	add_number(content, native.end - native.start - 1, 4);
	add_number(content, function.procedure != NULL ? types.add_procedure(function.procedure) : PROCEDURE_TYPE, 4);
	add_number(content, native.start, 4);
	add_number(content, 1, 2);	//code is the first section
	add_number(content, 0, 1);
	content += name + '\0';
	add_symbol(symbols, 0x1110, content);
	add_variables(function, start);
	set_number(symbols, start + 8, symbols.size(), 4);
	add_symbol(symbols, 6, "");

	string reference;
	add_number(reference, 0, 4);
	add_number(reference, start, 4);
	add_number(reference, 1, 2);	//module
	reference += name + '\0';
	globals.push_back({ name, references.size() });
	add_symbol(references, 0x1125, reference);
	if (!function.lines.empty()) add_lines(native, function.lines);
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

//Every part of register has its own number: 1, 2, 4 and 8 bytes
static int register_number(int reg, int size) {
	static const int SMALL[] = { 1, 2, 3, 4, 327, 326, 324, 325 };	//al, cl, dl, bl, spl, bpl, sil, dil
	if (reg >= FLOATS) return (reg < FLOATS + 8 ? 154 : 252 - 8) + reg - FLOATS;
	if (reg >= R8) return (size == 1 ? 344 : size == 2 ? 352 : size == 4 ? 360 : 336) + reg - R8;
	if (size == 1) return SMALL[reg];
	static const int WHOLE[] = { 328, 330, 331, 329, 335, 334, 332, 333 };
	return size == 2 ? 9 + reg : size == 4 ? 17 + reg : WHOLE[reg];
}

//One record is only for less than 64 KB of code
void PdbWriter::add_place(const NativePlace& place, int size, size_t address) {
	const size_t MAX_SIZE = 0xF000;
	bool is_part = place.size > 0;
	if (place.kind == PLACE_NUMBER || place.offset >= 4096) return;	//there is no record for them
	for (size_t from = place.from; from < place.to; from += MAX_SIZE) {
		string content;
		if (place.kind == PLACE_IN_REGISTER) {
			add_number(content, register_number((int)place.value, is_part ? place.size : size), 2);
			add_number(content, 0, 2);
			if (is_part) add_number(content, place.offset, 4);
		}
		else {
			add_number(content, 335, 2);	//rsp
			add_number(content, is_part ? 1 | place.offset << 4 : 0, 2);
			add_number(content, place.value, 4);
		}
		add_number(content, address + from, 4);
		add_number(content, 1, 2);
		add_number(content, min(place.to - from, MAX_SIZE), 2);
		add_symbol(symbols, place.kind == PLACE_ON_STACK ? 0x1145 : is_part ? 0x1143 : 0x1141, content);
	}
}

void PdbWriter::add_variable(const NativeVariable& variable, size_t address, bool is_parameter) {
	string content;
	if (program.follows_variables) {
		bool is_known = false;
		for (auto& it : variable.places) is_known |= it.kind != PLACE_NUMBER;
		add_number(content, types.index_of(variable.info->type), 4);
		add_number(content, (is_parameter ? 1 : 0) | (is_known ? 0 : 0x100), 2);	//0x100 is optimized away
		content += variable.info->name->value + '\0';
		add_symbol(symbols, 0x113E, content);
		for (auto& it : variable.places) add_place(it, variable.info->size, address);
		return;
	}
	add_number(content, variable.offset, 4);
	add_number(content, types.index_of(variable.info->type), 4);
	add_number(content, 335, 2);	//rsp
	content += variable.info->name->value + '\0';
	add_symbol(symbols, 0x1111, content);
}

//Parts of code where are all bytes of the variable known
vector<PdbWriter::Constant> PdbWriter::constants_of(const NativeVariable& variable) {
	vector<Constant> result;
	size_t size = variable.info->size;
	vector<size_t> cuts;
	for (auto& it : variable.places) {
		if (it.kind != PLACE_NUMBER) continue;
		cuts.push_back(it.from);
		cuts.push_back(it.to);
	}
	sort(cuts.begin(), cuts.end());
	for (size_t i = 0; i + 1 < cuts.size(); i++) {
		if (cuts[i] == cuts[i + 1]) continue;
		string bytes(size, 0);
		size_t known = 0;
		for (auto& it : variable.places) {
			if (it.kind != PLACE_NUMBER || it.from > cuts[i] || it.to <= cuts[i]) continue;
			size_t count = it.size == 0 ? size : it.size;
			for (size_t k = 0; k < count && k < 8 && it.offset + k < size; k++, known++) bytes[it.offset + k] = (char)(it.value >> k * 8);
		}
		if (known != size) continue;
		auto place = constant_places.insert({ bytes, constants.size() });
		if (place.second) constants += bytes;
		size_t offset = place.first->second;
		if (!result.empty() && result.back().to == cuts[i] && result.back().offset == offset) result.back().to = cuts[i + 1];
		else result.push_back({ cuts[i], cuts[i + 1], offset });
	}
	return result;
}

void PdbWriter::add_constant(const NativeVariable& variable, size_t offset) {
	string content;
	add_number(content, types.index_of(variable.info->type), 4);
	constant_symbols.push_back(symbols.size() + 8);
	add_number(content, offset, 4);
	add_number(content, 0, 2);
	content += variable.info->name->value + '\0';
	add_symbol(symbols, 0x110C, content);
}

void PdbWriter::place_constants(size_t section, size_t offset) {
	for (size_t it : constant_symbols) {
		size_t place = 0;
		for (int i = 3; i >= 0; i--) place = place << 8 | (unsigned char)symbols[it + i];
		set_number(symbols, it, place + offset, 4);
		set_number(symbols, it + 4, section, 2);
	}
}

void PdbWriter::open_block(size_t parent, size_t from, size_t to) {
	string block;
	add_number(block, parent, 4);
	add_number(block, 0, 4);
	add_number(block, to - from, 4);
	add_number(block, from, 4);
	add_number(block, 1, 2);
	block += '\0';
	add_symbol(symbols, 0x1103, block);
}

void PdbWriter::close_block(size_t block) {
	set_number(symbols, block + 8, symbols.size(), 4);
	add_symbol(symbols, 6, "");
}

//Variable is visible only from the place where it has its value, so there are blocks inside of blocks
void PdbWriter::add_variables(const Function& function, size_t start) {
	size_t address = function.native->start;
	auto variables = function.parameters; //Visual Studio stops also before they are ready
	variables.insert(variables.end(), function.variables.begin(), function.variables.end());
	struct Block { size_t from, to, symbol; };
	vector<Block> blocks = { { 0, function.native->end - address, start } };
	//Variable which is constant only somewhere is there static and elsewhere normal, so the code is divided to more blocks
	struct Mixed { const NativeVariable* variable; vector<Constant> constants; };
	vector<Mixed> mixed;
	size_t position = 0;
	auto divide = [&](size_t end) {
		size_t used = 0;
		for (auto& it : mixed) if (it.variable->to > position) mixed[used++] = it;
		mixed.resize(used);
		while (position < end && !mixed.empty()) {
			size_t to = end;
			auto cut = [&](size_t place) { if (place > position && place < to) to = place; };
			for (auto& it : mixed) {
				cut(it.variable->to);
				for (auto& constant : it.constants) { cut(constant.from); cut(constant.to); }
			}
			size_t block = symbols.size();
			open_block(blocks.back().symbol, address + position, address + to);
			for (auto& it : mixed) {
				if (it.variable->to <= position) continue;
				const Constant* known = NULL;
				for (auto& constant : it.constants) if (constant.from <= position && constant.to > position) known = &constant;
				if (known != NULL) { add_constant(*it.variable, known->offset); continue; }
				auto part = *it.variable;
				part.places.clear();
				for (auto place : it.variable->places) {
					place.from = max(place.from, position);
					place.to = min(place.to, to);
					if (place.from < place.to) part.places.push_back(place);
				}
				add_variable(part, address, false);
			}
			close_block(block);
			position = to;
		}
		position = max(position, end);
	};
	auto close = [&]() {
		divide(blocks.back().to);
		close_block(blocks.back().symbol);
		blocks.pop_back();
	};
	size_t number = 0;
	for (auto& it : variables) {
		while (blocks.back().to <= it.from) close();
		size_t to = min(it.to, blocks.back().to);
		if (blocks.back().from != it.from || blocks.back().to != to) {
			divide(it.from);
			size_t block = symbols.size();
			open_block(blocks.back().symbol, address + it.from, address + to);
			blocks.push_back({ it.from, to, block });
		}
		bool is_parameter = number++ < function.parameters.size();
		vector<Constant> known;
		if (program.follows_variables && !is_parameter) known = constants_of(it);
		if (known.empty()) add_variable(it, address, is_parameter);
		else if (known.size() == 1 && known[0].from <= it.from && known[0].to >= to) add_constant(it, known[0].offset);
		else mixed.push_back({ &it, known });
	}
	while (blocks.size() > 1) close();
	divide(blocks.back().to);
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
