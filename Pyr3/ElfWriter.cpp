#include "ElfWriter.h"

static const size_t PAGE = 0x1000;
static const size_t ARM_PAGE = 0x10000;	//the biggest one which the system can have
static const size_t PROGRAM_BASE = 0x400000;	//program is always at the same address, library can be anywhere and its addresses start by zero

struct ElfHeader {
	unsigned char identification[16];
	uint16_t type, machine;
	uint32_t version;
	uint64_t entry, program_headers, section_headers;
	uint32_t flags;
	uint16_t size, program_header_size, program_header_count, section_header_size, section_header_count, section_names;
};
struct ElfProgramHeader {
	uint32_t type, flags;
	uint64_t offset, address, physical_address, file_size, memory_size, align;
};
struct ElfSectionHeader {
	uint32_t name, type;
	uint64_t flags, address, offset, size;
	uint32_t link, info;
	uint64_t align, entry_size;
};
struct ElfSymbol {
	uint32_t name;
	unsigned char info, other;
	uint16_t section;
	uint64_t value, size;
};
struct ElfRelocation {
	uint64_t offset, info;
	int64_t addend;
};
static_assert(sizeof(ElfHeader) == 64 && sizeof(ElfProgramHeader) == 56 && sizeof(ElfSectionHeader) == 64 && sizeof(ElfSymbol) == 24 && sizeof(ElfRelocation) == 24, "Wrong size of ELF structures");

enum { LOAD = 1, DYNAMIC = 2, INTERPRETER = 3, GNU_STACK = 0x6474E551 };
enum { EXECUTE = 1, WRITE = 2, READ = 4 };

static size_t align(size_t value, size_t size) { return (value + size - 1) / size * size; }
template<class T> static void add_struct(string& text, const T& value) { text.append((const char*)&value, sizeof(value)); }

//Tables for system loader: which libraries and procedures are needed and what is in this library
void ElfWriter::add_dynamic(const NativeImage& image, string& data, size_t code_address, size_t data_address, size_t& interpreter, size_t& interpreter_size) {
	const bool is_library = !image.exports.empty();
	const string loader = image.is_arm ? "/lib/ld-linux-aarch64.so.1" : "/lib64/ld-linux-x86-64.so.2";
	const int slot_type = image.is_arm ? 1025 : 6;	//GLOB_DAT
	auto start = [&]() {
		data.resize(align(data.size(), 8));
		return data.size();
	};

	string names(1, 0);
	auto add_name = [&](const string& name) {
		size_t offset = names.size();
		names += name + '\0';
		return offset;
	};

	vector<pair<uint64_t, uint64_t>> dynamic;
	set<string> libraries;
	for (auto& it : image.imports)
		if (libraries.insert(it.library).second) dynamic.push_back({ 1, add_name(it.library) }); //NEEDED

	slots = start();
	data.append(image.imports.size() * 8, 0);

	symbols = start();
	add_struct(data, ElfSymbol{});
	for (auto& it : image.imports) {
		ElfSymbol symbol = {};
		symbol.name = (uint32_t)add_name(it.name);
		symbol.info = 1 << 4 | 2; //global function
		add_struct(data, symbol);
	}
	for (auto& it : image.exports)
		add_struct(data, ElfSymbol{ (uint32_t)add_name(it.first), 1 << 4 | 2, 0, 1, code_address + it.second, 0 });	//the first section is code

	//Addresses in data are changed by the loader when it knows where the library is, they are filled in write
	relocations = start();
	size_t absolute_count = 0;
	if (is_library) for (auto& it : image.relocations) if (it.absolute) absolute_count++;
	data.append(absolute_count * sizeof(ElfRelocation), 0);
	for (size_t i = 0; i < image.imports.size(); i++)
		add_struct(data, ElfRelocation{ data_address + slots + i * 8, (uint64_t)(i + 1) << 32 | slot_type, 0 });

	//Everything is in one list, only library has something to search there
	hash = start();
	uint32_t count = (uint32_t)(image.imports.size() + image.exports.size()) + 1;
	for (uint32_t it : { 1u, count, count > 1 ? 1u : 0u }) add_struct(data, it);
	for (uint32_t i = 0; i < count; i++) add_struct(data, i > 0 && i + 1 < count ? i + 1 : 0u);

	text = start();
	data += names;
	text_size = names.size();
	if (!is_library) {
		interpreter = start();
		interpreter_size = loader.size() + 1;
		data += loader + '\0';
	}

	dynamic.push_back({ 4, data_address + hash });			//HASH
	dynamic.push_back({ 5, data_address + text });			//STRTAB
	dynamic.push_back({ 6, data_address + symbols });		//SYMTAB
	dynamic.push_back({ 7, data_address + relocations });	//RELA
	dynamic.push_back({ 8, (absolute_count + image.imports.size()) * sizeof(ElfRelocation) });
	dynamic.push_back({ 9, sizeof(ElfRelocation) });
	dynamic.push_back({ 10, names.size() });
	dynamic.push_back({ 11, sizeof(ElfSymbol) });
	dynamic.push_back({ 24, 0 });							//BIND_NOW
	if (!is_library) dynamic.push_back({ 21, 0 });			//DEBUG, debugger finds there loaded libraries
	dynamic.push_back({ 0, 0 });

	table = start();
	for (auto& it : dynamic) add_struct(data, it);
}

//Only debuggers read sections, system doesn't need them. Library has always some, linker finds there its procedures
void ElfWriter::add_sections(string& content, DwarfWriter* dwarf, bool is_library, const size_t* addresses, size_t code_size, size_t data_offset, size_t data_size, size_t zero_size) {
	enum { PROGRAM = 1, NAMES = 3, RELOCATIONS = 4, HASH = 5, TABLE = 6, ZERO = 8, SYMBOLS = 11 };
	const size_t BASE = is_library ? 0 : PROGRAM_BASE;
	enum { WRITABLE = 1, LOADED = 2, EXECUTABLE = 4 };
	string names(1, 0);
	vector<ElfSectionHeader> headers(1);
	auto add = [&](const string& name, uint32_t type, uint64_t flags, size_t address, size_t offset, size_t size, size_t alignment) {
		headers.push_back({ (uint32_t)names.size(), type, flags, address, offset, size, 0, 0, alignment, 0 });
		names += name + '\0';
	};
	add(".text", PROGRAM, LOADED | EXECUTABLE, addresses[SECTION_CODE], addresses[SECTION_CODE] - BASE, code_size, 16);
	add(".data", PROGRAM, LOADED | WRITABLE, addresses[SECTION_DATA], data_offset, is_library ? symbols : data_size, 16);
	add(".bss", ZERO, LOADED | WRITABLE, addresses[SECTION_ZERO], data_offset + data_size, zero_size, 16);
	if (is_library) { //.text is 1, that's in symbols too
		auto add_table = [&](const string& name, uint32_t type, size_t from, size_t to, uint32_t link, uint32_t info, size_t entry_size) {
			add(name, type, type == TABLE ? LOADED | WRITABLE : LOADED, addresses[SECTION_DATA] + from, data_offset + from, to - from, 8);
			headers.back().link = link;
			headers.back().info = info;
			headers.back().entry_size = entry_size;
		};
		const uint32_t SYMBOLS_INDEX = 4, NAMES_INDEX = 5;
		add_table(".dynsym", SYMBOLS, symbols, relocations, NAMES_INDEX, 1, sizeof(ElfSymbol));	//only the first one is local
		add_table(".dynstr", NAMES, text, text + text_size, 0, 0, 0);
		add_table(".rela.dyn", RELOCATIONS, relocations, hash, SYMBOLS_INDEX, 0, sizeof(ElfRelocation));
		add_table(".hash", HASH, hash, text, SYMBOLS_INDEX, 0, 4);
		add_table(".dynamic", TABLE, table, data_size, NAMES_INDEX, 0, 16);
	}
	if (dwarf != NULL) for (auto& it : dwarf->sections(addresses[SECTION_CODE], addresses[SECTION_ZERO])) {
		add(it.first, PROGRAM, 0, 0, content.size(), it.second.size(), 1);
		content += it.second;
	}
	add(".shstrtab", NAMES, 0, 0, content.size(), 0, 1);
	headers.back().size = names.size();
	content += names;
	content.resize(align(content.size(), 8));

	ElfHeader header;
	memcpy(&header, content.data(), sizeof(header));
	header.section_headers = content.size();
	header.section_header_count = (uint16_t)headers.size();
	header.section_names = (uint16_t)headers.size() - 1;
	memcpy(&content[0], &header, sizeof(header));
	for (auto& it : headers) add_struct(content, it);
}

//Address is divided to page for adrp and place in it for add
static void set_arm_address(char* place, uint64_t address, uint64_t target) {
	unsigned code[2];
	memcpy(code, place, 8);
	long long pages = (long long)(target >> 12) - (long long)(address >> 12);
	code[0] |= (unsigned)(pages & 3) << 29 | (unsigned)(pages >> 2 & 0x7FFFF) << 5;
	code[1] |= (unsigned)(target & 0xFFF) << 10;
	memcpy(place, code, 8);
}

bool ElfWriter::write(NativeImage image, const fs::path& file, DwarfWriter* dwarf) {
	const size_t page = image.is_arm ? ARM_PAGE : PAGE;
	const bool is_library = !image.exports.empty();
	const size_t BASE = is_library ? 0 : PROGRAM_BASE;
	bool is_dynamic = is_library || !image.imports.empty();
	size_t header_count = is_library ? 4 : is_dynamic ? 5 : 3;
	size_t code_offset = align(sizeof(ElfHeader) + header_count * sizeof(ElfProgramHeader), 16);
	size_t code_end = code_offset + image.code.size();

	//The same page of file can be in memory twice, so nothing must be aligned in the file
	size_t data_offset = align(code_end, 16);
	size_t data_address = align(BASE + code_end, page) + data_offset % page;

	size_t interpreter = 0, interpreter_size = 0;
	string data = image.data;
	if (is_dynamic) add_dynamic(image, data, BASE + code_offset, data_address, interpreter, interpreter_size);
	size_t zero_address = align(data_address + data.size(), 16);

	size_t sections[4] = {};
	sections[SECTION_CODE] = BASE + code_offset;
	sections[SECTION_DATA] = data_address;
	sections[SECTION_ZERO] = zero_address;
	this->code_address = sections[SECTION_CODE];
	this->zero_address = zero_address;
	size_t next_absolute = relocations;
	for (auto& it : image.relocations) {
		auto& content = it.section == SECTION_CODE ? image.code : data;
		uint64_t target = it.target.section == SECTION_IMPORT ? data_address + slots + it.target.offset * 8 : sections[it.target.section] + it.target.offset;
		if (it.absolute) {
			memcpy(&content[it.offset], &target, 8);
			if (!is_library) continue;
			ElfRelocation relocation = { sections[it.section] + it.offset, image.is_arm ? 1027u : 8u, (int64_t)target };	//RELATIVE
			memcpy(&data[next_absolute], &relocation, sizeof(relocation));
			next_absolute += sizeof(relocation);
		}
		else if (image.is_arm) set_arm_address(&content[it.offset], sections[it.section] + it.offset, target);
		else {
			int distance = (int)((long long)target - (long long)(sections[it.section] + it.offset + 4 + it.rest));
			memcpy(&content[it.offset], &distance, 4);
		}
	}

	ElfHeader header = { { 0x7F, 'E', 'L', 'F', 2, 1, 1 } };
	header.type = is_library ? 3 : 2;		//it can be loaded anywhere or only at its address
	header.machine = image.is_arm ? 183 : 62;	//ARM64 or x64
	header.version = 1;
	if (!is_library) header.entry = sections[SECTION_CODE] + image.entry;
	header.program_headers = sizeof(ElfHeader);
	header.size = sizeof(ElfHeader);
	header.program_header_size = sizeof(ElfProgramHeader);
	header.program_header_count = (uint16_t)header_count;
	header.section_header_size = 64;

	string content;
	add_struct(content, header);
	auto add_header = [&](uint32_t type, uint32_t flags, size_t offset, size_t address, size_t file_size, size_t memory_size, size_t alignment) {
		add_struct(content, ElfProgramHeader{ type, flags, offset, address, address, file_size, memory_size, alignment });
	};
	if (is_dynamic && !is_library) add_header(INTERPRETER, READ, data_offset + interpreter, data_address + interpreter, interpreter_size, interpreter_size, 1);
	add_header(LOAD, READ | EXECUTE, 0, BASE, code_end, code_end, page);
	add_header(LOAD, READ | WRITE, data_offset, data_address, data.size(), zero_address + image.zero_size - data_address, page);
	if (is_dynamic) add_header(DYNAMIC, READ | WRITE, data_offset + table, data_address + table, data.size() - table, data.size() - table, 8);
	add_header(GNU_STACK, READ | WRITE, 0, 0, 0, 0, 16);

	content.resize(code_offset);
	content += image.code;
	content.resize(data_offset);
	content += data;
	if (dwarf != NULL || is_library) add_sections(content, dwarf, is_library, sections, image.code.size(), data_offset, data.size(), image.zero_size);

	ofstream output(file, ios::binary | ios::trunc);
	output.write(content.data(), (streamsize)content.size());
	output.close();
	return !output.fail();
}
