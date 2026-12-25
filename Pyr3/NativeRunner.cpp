#include "NativeRunner.h"
#include "PeWriter.h"

static const size_t PAGE = 0x1000;
static const size_t STACK_SIZE = 64 << 20;	//the same as in exe

//Code called by the program has no other way how to find them
static NativeRunner* runner = NULL;
static function<void()> before_exit;

static void on_missing(size_t index) { runner->report_missing(index); }

static void on_exit_process(UINT code) {
	if (code == 0) before_exit();
	fflush(stdout);
	ExitProcess(code);
}

//Error inside of system library, all others are solved by runtime of the program
static LONG WINAPI on_unhandled(EXCEPTION_POINTERS* info) {
	auto code = info->ExceptionRecord->ExceptionCode;
	if (code == EXCEPTION_STACK_OVERFLOW) runner->error("Stack overflow");
	if (code == EXCEPTION_ACCESS_VIOLATION) runner->error("Access to invalid memory");
	return EXCEPTION_CONTINUE_SEARCH;
}

//Text is behind the last output of the program, it was printed before the call. Line of the source code is behind the text of the place
void NativeRunner::error(const string& message) {
	auto place = *current_place;
	printf("\n%s", place->data);
	printf("runtime error: %s\n%s", message.c_str(), place->data + place->count + 1);
	fflush(stdout);
	ExitProcess(1);
}

void NativeRunner::report_missing(size_t index) {
	auto& foreign = image.imports[index];
	if (LoadLibraryA(foreign.library.c_str()) == NULL) error("Library '" + foreign.library + "' can't be loaded");
	error("Procedure '" + foreign.name + "' is not in library '" + foreign.library + "'");
}

uint64_t NativeRunner::get_foreign(size_t index) {
	auto& foreign = image.imports[index];
	if (before_exit && foreign.name == "ExitProcess") return (uint64_t)on_exit_process;
	HMODULE library = LoadLibraryA(foreign.library.c_str());	//system counts it, so repeated loading is cheap
	return library != NULL ? (uint64_t)GetProcAddress(library, foreign.name.c_str()) : 0;
}

void NativeRunner::run(function<void()> on_exit) {
	runner = this;
	before_exit = on_exit;

	size_t size = PAGE;
	auto add_part = [&](size_t part) {
		size_t address = size;
		size += (part + PAGE) / PAGE * PAGE;
		return address;
	};
	const size_t MISSING_SIZE = 32;		//code for one missing procedure
	size_t sections[4];
	sections[SECTION_CODE] = add_part(image.code.size());
	sections[SECTION_DATA] = add_part(image.data.size());
	sections[SECTION_ZERO] = add_part(image.zero_size);
	sections[SECTION_IMPORT] = add_part(image.imports.size() * 8);
	size_t missing_address = add_part(image.imports.size() * MISSING_SIZE);
	size_t table_address = size;
	string table = PeWriter::function_table(image, sections[SECTION_CODE], table_address);
	add_part(table.size());

	char* base = (char*)VirtualAlloc(NULL, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
	if (base == NULL) {
		printf("Not enough memory for the program\n");
		ExitProcess(1);
	}
	memcpy(base + sections[SECTION_CODE], image.code.data(), image.code.size());
	memcpy(base + sections[SECTION_DATA], image.data.data(), image.data.size());
	memcpy(base + table_address, table.data(), table.size());
	current_place = (const StringValue**)(base + sections[SECTION_DATA] + image.place_offset);

	for (auto& it : image.relocations) {
		char* place = base + sections[it.section] + it.offset;
		char* target = base + sections[it.target.section] + (it.target.section == SECTION_IMPORT ? it.target.offset * 8 : it.target.offset);
		int distance = (int)(target - (place + 4 + it.rest));
		if (it.absolute) memcpy(place, &target, 8);
		else memcpy(place, &distance, 4);
	}

	for (size_t i = 0; i < image.imports.size(); i++) {
		uint64_t address = get_foreign(i);
		if (address == 0) {	//error is reported only when the program really calls it:   mov rcx, index;   mov rax, on_missing;   jmp rax
			char* code = base + missing_address + i * MISSING_SIZE;
			int index = (int)i;
			uint64_t handler = (uint64_t)on_missing;
			memcpy(code, "\x48\xC7\xC1", 3);
			memcpy(code + 3, &index, 4);
			memcpy(code + 7, "\x48\xB8", 2);
			memcpy(code + 9, &handler, 8);
			memcpy(code + 17, "\xFF\xE0", 2);
			address = (uint64_t)code;
		}
		memcpy(base + sections[SECTION_IMPORT] + i * 8, &address, 8);
	}

	DWORD old;
	VirtualProtect(base + sections[SECTION_CODE], image.code.size(), PAGE_EXECUTE_READ, &old);
	VirtualProtect(base + missing_address, image.imports.size() * MISSING_SIZE + 1, PAGE_EXECUTE_READ, &old);
	RtlAddFunctionTable((RUNTIME_FUNCTION*)(base + table_address), (DWORD)image.functions.size(), (DWORD64)base);
	SetUnhandledExceptionFilter(on_unhandled);

	fflush(stdout);
	auto start = (LPTHREAD_START_ROUTINE)(base + sections[SECTION_CODE] + image.entry);
	HANDLE thread = CreateThread(NULL, STACK_SIZE, start, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
	if (thread != NULL) WaitForSingleObject(thread, INFINITE);
	else printf("Not enough memory for the program\n");
	ExitProcess(1);
}
