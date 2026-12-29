#include "PeWriter.h"

static const size_t PAGE = 0x1000;
static const size_t FILE_BLOCK = 0x200;
static const uint64_t EXE_BASE = 0x140000000;
static const uint64_t LIBRARY_BASE = 0x180000000;

static size_t align(size_t value, size_t size) { return (value + size - 1) / size * size; }
static void add_number(string& text, uint64_t value, size_t size) { text.append((const char*)&value, size); }
template<class T> static void add_struct(string& text, const T& value) { text.append((const char*)&value, sizeof(value)); }

size_t PeWriter::next_address() {
	return parts.empty() ? PAGE : align(parts.back().address + parts.back().size, PAGE);
}

PeWriter::Part& PeWriter::add_part(const char* name, unsigned long flags, const string& content, size_t size) {
	size_t address = next_address();
	parts.push_back({ name, flags, content, max<size_t>(size, 1), address });
	return parts.back();
}

//Windows fills addresses of functions, here are places where they will be
string PeWriter::imports(const NativeImage& image, size_t address, vector<size_t>& functions) {
	map<string, vector<string>> libraries;
	auto library_name = [](const ForeignProcedure& it) {
		string name = it.library;
		for (auto& c : name) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
		return name.find('.') == string::npos ? name + ".dll" : name;
	};
	for (auto& it : image.imports) {
		auto& names = libraries[library_name(it)];
		if (find(names.begin(), names.end(), it.name) == names.end()) names.push_back(it.name);
	}

	size_t names_size = 0, table_size = 0;
	for (auto& library : libraries) {
		table_size += (library.second.size() + 1) * 8;
		for (auto& name : library.second) names_size += align(name.size() + 3, 2);
	}

	size_t directory_size = (libraries.size() + 1) * sizeof(IMAGE_IMPORT_DESCRIPTOR);
	size_t first_table = address + align(directory_size, 8);
	size_t name_address = first_table + table_size * 2;
	size_t library_address = name_address + names_size;

	string directory, table, names, library_names;
	map<pair<string, string>, size_t> places;
	for (auto& library : libraries) {
		IMAGE_IMPORT_DESCRIPTOR descriptor = {};
		descriptor.OriginalFirstThunk = (DWORD)(first_table + table.size());
		descriptor.FirstThunk = (DWORD)(first_table + table_size + table.size());
		descriptor.Name = (DWORD)(library_address + library_names.size());
		add_struct(directory, descriptor);
		library_names += library.first + '\0';

		for (auto& name : library.second) {
			places[{ library.first, name }] = first_table + table_size + table.size();
			add_number(table, name_address + names.size(), 8);
			add_number(names, 0, 2);
			names += name;
			names.append(align(name.size() + 3, 2) - name.size() - 2, 0);
		}
		add_number(table, 0, 8);
	}
	for (auto& it : image.imports) functions.push_back(places[{ library_name(it), it.name }]);

	directory.resize(align(directory_size, 8));
	return directory + table + table + names + library_names;
}

//How to return from the function, Windows needs it for errors
string PeWriter::unwind_info(const NativeFunction& function) {
	vector<uint16_t> codes;
	auto add = [&](int offset, int operation, int info) { codes.push_back((uint16_t)(offset | operation << 8 | info << 12)); };
	if (function.stack_size > 0) {
		int size = function.stack_size;
		if (size <= 128) add(function.prologue_size, 2, size / 8 - 1);
		else if (size < 512 * 1024) {
			add(function.prologue_size, 1, 0);
			codes.push_back((uint16_t)(size / 8));
		}
		else {
			add(function.prologue_size, 1, 1);
			codes.push_back((uint16_t)size);
			codes.push_back((uint16_t)(size >> 16));
		}
	}
	for (size_t i = function.pushes.size(); i > 0; i--) add(function.pushes[i - 1].first, 0, function.pushes[i - 1].second);

	string info;
	add_number(info, 1, 1);
	add_number(info, function.prologue_size, 1);
	add_number(info, codes.size(), 1);
	add_number(info, 0, 1);
	if (codes.size() % 2 != 0) codes.push_back(0);
	for (auto it : codes) add_number(info, it, 2);
	return info;
}

string PeWriter::function_table(const NativeImage& image, size_t code_address, size_t table_address) {
	string table, info;
	for (auto& function : image.functions) {
		add_number(table, code_address + function.start, 4);
		add_number(table, code_address + function.end, 4);
		add_number(table, table_address + image.functions.size() * 12 + info.size(), 4);
		info += unwind_info(function);
	}
	return table + info;
}

//Names of procedures for other programs, it's in the library
string PeWriter::exports(const NativeImage& image, size_t code_address, size_t address, const string& name) {
	size_t count = image.exports.size();
	size_t names_address = address + sizeof(IMAGE_EXPORT_DIRECTORY) + count * 10;
	IMAGE_EXPORT_DIRECTORY directory = {};
	directory.Name = (DWORD)names_address;
	directory.Base = 1;
	directory.NumberOfFunctions = directory.NumberOfNames = (DWORD)count;
	directory.AddressOfFunctions = (DWORD)(address + sizeof(directory));
	directory.AddressOfNames = (DWORD)(directory.AddressOfFunctions + count * 4);
	directory.AddressOfNameOrdinals = (DWORD)(directory.AddressOfNames + count * 4);

	string functions, places, numbers, names = name + '\0';
	for (size_t i = 0; i < count; i++) {
		add_number(functions, code_address + image.exports[i].second, 4);
		add_number(places, names_address + names.size(), 4);
		add_number(numbers, i, 2);
		names += image.exports[i].first + '\0';
	}
	string content;
	add_struct(content, directory);
	return content + functions + places + numbers + names;
}

bool PeWriter::write(const NativeImage& image, const fs::path& file, bool without_console, PdbWriter* pdb) {
	const unsigned long READ = IMAGE_SCN_MEM_READ | IMAGE_SCN_CNT_INITIALIZED_DATA;
	size_t sections[4] = {};
	parts.reserve(9);
	sections[SECTION_CODE] = add_part(".text", IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_EXECUTE | IMAGE_SCN_CNT_CODE, image.code, image.code.size()).address;
	sections[SECTION_DATA] = add_part(".data", READ | IMAGE_SCN_MEM_WRITE, image.data, image.data.size()).address;
	sections[SECTION_ZERO] = add_part(".bss", IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE | IMAGE_SCN_CNT_UNINITIALIZED_DATA, "", image.zero_size).address;

	vector<size_t> functions;
	string imported = imports(image, next_address(), functions);
	size_t import_address = add_part(".idata", READ | IMAGE_SCN_MEM_WRITE, imported, imported.size()).address;

	const bool is_library = !image.exports.empty();
	const uint64_t BASE = is_library ? LIBRARY_BASE : EXE_BASE;
	string exported;
	size_t export_address = next_address();
	if (is_library) {
		exported = exports(image, sections[SECTION_CODE], export_address, file.filename().u8string());
		add_part(".edata", READ, exported, exported.size());
	}

	size_t table_address = next_address();
	string table = function_table(image, sections[SECTION_CODE], table_address);
	add_part(".pdata", READ, table, table.size());

	//Addresses in code and data. The absolute ones are changed by Windows when it loads the program somewhere else
	map<size_t, vector<size_t>> pages;
	for (auto& it : image.relocations) {
		auto& content = parts[it.section].content; //code and data are the first two
		size_t place = sections[it.section] + it.offset;
		size_t target = it.target.section == SECTION_IMPORT ? functions[it.target.offset] : sections[it.target.section] + it.target.offset;
		if (it.absolute) {
			uint64_t address = BASE + target;
			memcpy(&content[it.offset], &address, 8);
			pages[place / PAGE * PAGE].push_back(place % PAGE);
		}
		else {
			int distance = (int)((long long)target - (long long)(place + 4 + it.rest));
			memcpy(&content[it.offset], &distance, 4);
		}
	}
	string relocations;
	for (auto& page : pages) {
		if (page.second.size() % 2 != 0) page.second.push_back((size_t)-1);
		add_number(relocations, page.first, 4);
		add_number(relocations, 8 + page.second.size() * 2, 4);
		for (size_t it : page.second) add_number(relocations, it == (size_t)-1 ? 0 : IMAGE_REL_BASED_DIR64 << 12 | it, 2);
	}
	size_t relocation_address = add_part(".reloc", READ | IMAGE_SCN_MEM_DISCARDABLE, relocations, relocations.size()).address;

	//Where is the file for debugger
	fs::path pdb_file = file;
	pdb_file.replace_extension(".pdb");
	string identity;
	size_t debug_address = 0;
	const size_t DEBUG_SIZE = sizeof(IMAGE_DEBUG_DIRECTORY);
	if (pdb != NULL) {
		identity = pdb->identity(parts[SECTION_CODE].content, parts[SECTION_DATA].content);
		string link = "RSDS" + identity;
		add_number(link, 1, 4);
		link += pdb_file.filename().u8string() + '\0';

		size_t position = align(sizeof(IMAGE_DOS_HEADER) + sizeof(IMAGE_NT_HEADERS64) + (parts.size() + 1) * sizeof(IMAGE_SECTION_HEADER), FILE_BLOCK);
		for (auto& part : parts) position += align(part.content.size(), FILE_BLOCK);
		debug_address = next_address();
		IMAGE_DEBUG_DIRECTORY directory = {};
		directory.Type = IMAGE_DEBUG_TYPE_CODEVIEW;
		directory.SizeOfData = (DWORD)link.size();
		directory.AddressOfRawData = (DWORD)(debug_address + DEBUG_SIZE);
		directory.PointerToRawData = (DWORD)(position + DEBUG_SIZE);
		string content;
		add_struct(content, directory);
		content += link;
		add_part(".debug", READ, content, content.size());
	}

	IMAGE_DOS_HEADER dos = {};
	dos.e_magic = IMAGE_DOS_SIGNATURE;
	dos.e_lfanew = sizeof(dos);

	IMAGE_NT_HEADERS64 header = {};
	header.Signature = IMAGE_NT_SIGNATURE;
	header.FileHeader.Machine = IMAGE_FILE_MACHINE_AMD64;
	header.FileHeader.NumberOfSections = (WORD)parts.size();
	header.FileHeader.SizeOfOptionalHeader = sizeof(header.OptionalHeader);
	header.FileHeader.Characteristics = IMAGE_FILE_EXECUTABLE_IMAGE | IMAGE_FILE_LARGE_ADDRESS_AWARE | (is_library ? IMAGE_FILE_DLL : 0);

	size_t headers_size = align(sizeof(dos) + sizeof(header) + parts.size() * sizeof(IMAGE_SECTION_HEADER), FILE_BLOCK);
	auto& optional = header.OptionalHeader;
	optional.Magic = IMAGE_NT_OPTIONAL_HDR64_MAGIC;
	optional.AddressOfEntryPoint = is_library ? 0 : (DWORD)(sections[SECTION_CODE] + image.entry);
	optional.BaseOfCode = (DWORD)sections[SECTION_CODE];
	optional.ImageBase = BASE;
	optional.SectionAlignment = (DWORD)PAGE;
	optional.FileAlignment = (DWORD)FILE_BLOCK;
	optional.MajorOperatingSystemVersion = 6;
	optional.MajorSubsystemVersion = 6;
	optional.SizeOfImage = (DWORD)next_address();
	optional.SizeOfHeaders = (DWORD)headers_size;
	optional.Subsystem = without_console ? IMAGE_SUBSYSTEM_WINDOWS_GUI : IMAGE_SUBSYSTEM_WINDOWS_CUI;
	optional.DllCharacteristics = IMAGE_DLLCHARACTERISTICS_DYNAMIC_BASE | IMAGE_DLLCHARACTERISTICS_HIGH_ENTROPY_VA
		| IMAGE_DLLCHARACTERISTICS_NX_COMPAT | (is_library ? 0 : IMAGE_DLLCHARACTERISTICS_TERMINAL_SERVER_AWARE);
	optional.SizeOfStackReserve = 64 << 20; //for deep recursion
	optional.SizeOfStackCommit = PAGE;
	optional.SizeOfHeapReserve = 1 << 20;
	optional.SizeOfHeapCommit = PAGE;
	optional.NumberOfRvaAndSizes = IMAGE_NUMBEROF_DIRECTORY_ENTRIES;
	if (is_library) optional.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT] = { (DWORD)export_address, (DWORD)exported.size() };
	optional.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT] = { (DWORD)import_address, (DWORD)imported.size() };
	optional.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION] = { (DWORD)table_address, (DWORD)(image.functions.size() * 12) };
	optional.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC] = { (DWORD)relocation_address, (DWORD)relocations.size() };
	if (pdb != NULL) optional.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG] = { (DWORD)debug_address, (DWORD)DEBUG_SIZE };

	string headers, content;
	for (auto& part : parts) {
		IMAGE_SECTION_HEADER section = {};
		memcpy(section.Name, part.name, min(strlen(part.name), sizeof(section.Name))); //strncpy_s would fill the rest in debug build
		section.Misc.VirtualSize = (DWORD)part.size;
		section.VirtualAddress = (DWORD)part.address;
		section.Characteristics = part.flags;
		if (!part.content.empty()) {
			section.PointerToRawData = (DWORD)(headers_size + content.size());
			section.SizeOfRawData = (DWORD)align(part.content.size(), FILE_BLOCK);
			content += part.content;
			content.resize(align(content.size(), FILE_BLOCK));
		}
		add_struct(headers, section);
	}

	if (pdb != NULL && !pdb->write(pdb_file, identity, headers)) return false;

	string exe;
	add_struct(exe, dos);
	add_struct(exe, header);
	exe += headers;
	exe.resize(headers_size);
	exe += content;

	ofstream output(file, ios::binary | ios::trunc);
	output.write(exe.data(), (streamsize)exe.size());
	output.close();
	return !output.fail();
}
