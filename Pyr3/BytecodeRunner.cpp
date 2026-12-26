#include "BytecodeRunner.h"
#include <intrin.h>
#include <type_traits>
#include <utility>

//System needs real address of function, so there is prepared function for every callback
static const int MAX_CALLBACKS = 16;
struct Callback {
	BytecodeRunner* runner;
	int procedure;
};
static Callback callbacks[MAX_CALLBACKS];

BytecodeRunner::BytecodeRunner(const Program& program, TypeResolver* types) : program(program), types(types) {
	registers = (Register*)calloc(REGISTER_COUNT, sizeof(Register));
	memory = (char*)calloc(1, MEMORY_SIZE);
	if (registers == NULL || memory == NULL) {
		printf("Not enough memory for the program\n");
		exit(1);
	}
	globals.resize(program.globals_size / sizeof(uint64_t) + 1);
	foreigns.resize(program.foreigns.size());
}

BytecodeRunner::~BytecodeRunner() {
	for (auto& it : allocated) free(it.second.address);
	for (auto& it : blocks) free((void*)it.first);
	for (auto& it : thunks) if (it.code != NULL) VirtualFree(it.code, 0, MEM_RELEASE);
	for (auto& it : callbacks) if (it.runner == this) it.runner = NULL;
	free(registers);
	free(memory);
}

// ---------------------------------------------------------------- errors

void BytecodeRunner::error(const char* message, ...) {
	char buffer[1024];
	va_list args;
	va_start(args, message);
	vsnprintf(buffer, sizeof(buffer), message, args);
	va_end(args);
	error_at(place(), buffer);
}

void BytecodeRunner::error_at(Token* token, const char* message) {
	if (is_run) flush();
	print_report("runtime error", token, message, true);
	if (memory_debug) print_memory();
	if (is_run) printf("\nCan't run because #run failed\n");

	//Error can be deep in callback from the system, we can't throw exception through it
	fflush(stdout);
	_exit(1);
}

//Output of the program, between start_text and end_text it's caught for format
void BytecodeRunner::write(const char* format, ...) {
	va_list args;
	va_start(args, format);
	if (is_catching) {
		va_list copy;
		va_copy(copy, args);
		string text((size_t)vsnprintf(NULL, 0, format, copy) + 1, 0);
		va_end(copy);
		vsnprintf(&text[0], text.size(), format, args);
		caught.append(text.data(), text.size() - 1); //without zero at the end, it can be also character of the text
	}
	else vprintf(format, args);
	va_end(args);
}

void BytecodeRunner::print_memory() {
	if (!frames.empty() && current != NULL) frames.back().address = (int)(current - program.code.data()) + 1;
	MemoryDebuger(program, types, (const char*)globals.data(), frames, allocated).print(current != NULL ? current->token : NULL);
}

int BytecodeRunner::report_exception(unsigned int code) {
	if (code == EXCEPTION_STACK_OVERFLOW) return EXCEPTION_EXECUTE_HANDLER; //there is no place for printing yet
	if (code == EXCEPTION_ACCESS_VIOLATION) error("Access to invalid memory");
	return EXCEPTION_CONTINUE_SEARCH;
}

//Function with __try can't have objects with destructors
template<class F>
static void run_guarded(BytecodeRunner* runner, F function) {
	__try {
		function();
	}
	__except (runner->report_exception(GetExceptionCode())) {
		runner->error("Stack overflow");
	}
}

// ---------------------------------------------------------------- #run

void BytecodeRunner::evaluate(Token* first, int count, function<void(int)> value) {
	is_run = true;
	run_token = first;
	on_run = value;
	find_services();
	run_guarded(this, [&]() {
		call(program.init_procedure);
		for (int i = 0; i < count; i++) on_run(i);
		flush();
	});
}

Token* BytecodeRunner::change_run(Token* token) {
	Token* last = run_token;
	run_token = token;
	return last;
}

//Result is behind the used registers, struct and array stay in the memory of the finished procedure until the next call
Register BytecodeRunner::call(int procedure) {
	auto saved = current;
	auto saved_called = called;
	size_t until = frames.size();
	if (!push_frame(procedure, 0)) error("Stack overflow");
	Register* window = frames.back().registers;
	execute(until);
	current = saved;
	called = saved_called;
	return window[0];
}

void BytecodeRunner::find_services() {
	static const map<string, Service> names = { { "start", RUN_START }, { "write_output", RUN_WRITE }, { "get_memory", RUN_GET_MEMORY },
		{ "return_memory", RUN_RETURN_MEMORY }, { "exit_program", RUN_EXIT }, { "fail", RUN_FAIL }, { "fail_here", RUN_FAIL_HERE },
		{ "fail_with_number", RUN_FAIL_NUMBER } };
	static const StringValue empty = { "", 0 };
	no_place = &empty;
	services.assign(program.procedures.size(), RUN_NONE);
	for (size_t i = 0; i < services.size(); i++) {
		auto& it = program.procedures[i];
		if (!it.is_runtime) continue;
		auto found = names.find(it.name);
		if (found != names.end()) services[i] = found->second;
		if (it.name == "remember") remember_procedure = (int)i;
		if (it.name == "flush") flush_procedure = (int)i;
	}
}

void BytecodeRunner::call_service(Service service, Register* v, const ByteCode* bc) {
	const Register* arguments = v + bc->a;
	auto text = [&](int index) {
		auto value = (const StringValue*)to_address(arguments[index]);
		return value != NULL ? string(value->data, (size_t)value->count) : string();
	};
	switch (service) {
	case RUN_WRITE: {
		const char* data = to_address(arguments[0]);
		long long rest = arguments[1]._s64;
		fflush(stdout);
		while (rest > 0) {
			DWORD written = 0;
			if (!WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), data, (DWORD)min(rest, 1LL << 28), &written, NULL) || written == 0) break;
			data += written;
			rest -= written;
		}
		break;
	}
	case RUN_GET_MEMORY: {
		char* block = arguments[0]._u64 <= SIZE_MAX / 2 ? (char*)calloc(1, max((size_t)arguments[0]._u64, (size_t)1)) : NULL;
		if (block != NULL) blocks[block] = (size_t)arguments[0]._u64;
		v[bc->r]._u64 = (uintptr_t)block;
		break;
	}
	case RUN_RETURN_MEMORY:
		if (blocks.erase(to_address(arguments[0])) != 0) free(to_address(arguments[0]));
		break;
	case RUN_EXIT:			exit_run((int)arguments[0]._s64);
	case RUN_FAIL:			error("%s", text(1).c_str());
	case RUN_FAIL_HERE:		error("%s", text(0).c_str());
	case RUN_FAIL_NUMBER:	error("%s%lld%s", text(0).c_str(), arguments[1]._s64, text(2).c_str());
	default: break;
	}
}

//Block of runtime starts with its size and mark, see HEADER_SIZE in runtime.pyr
bool BytecodeRunner::find_memory(const char* address, const char*& start, size_t& size) {
	const size_t HEADER_SIZE = 16;
	auto found = blocks.upper_bound(address);
	if (found != blocks.begin()) {
		--found;
		start = found->first + HEADER_SIZE;
		if (found->second >= HEADER_SIZE && address >= start) {
			size = found->second - HEADER_SIZE;
			if (address == start || address < start + size) return true;
		}
	}
	for (auto& it : allocated) { //with --memory
		start = it.second.address;
		size = it.second.size;
		if (address == start || (address > start && address < start + size)) return true;
	}
	return false;
}

//Text which the program printed is still in its buffer
void BytecodeRunner::flush() {
	if (is_ending || flush_procedure < 0) return;
	is_ending = true; //when it fails again
	frames.clear();
	call(flush_procedure);
	is_ending = false;
}

//Instructions of runtime have no place for the user, there it's the call of it
Token* BytecodeRunner::place() {
	if (current == NULL) return run_token;
	if (current->token != NULL && program.runtime_files.count(current->token->file_name) == 0) return current->token;
	return is_run ? called : current->token;
}

void BytecodeRunner::end(const char* message) {
	flush();
	print_report("error", run_token, message, true);
	printf("\nCan't run because error occured\n");
	fflush(stdout);
	_exit(1);
}

void BytecodeRunner::exit_run(int code) {
	if (code == 0) end("Value of #run is missing, the program ended sooner");
	flush();
	printf("\nCan't run because #run failed\n");
	fflush(stdout);
	_exit(1);
}

static BytecodeRunner* asm_runner = NULL;
static LONG CALLBACK on_asm_exception(EXCEPTION_POINTERS* info) {
	if (asm_runner != NULL) asm_runner->report_asm_exception(info);
	return EXCEPTION_CONTINUE_SEARCH;
}

//System can't go through the code to our __except, it doesn't know its stack
void BytecodeRunner::report_asm_exception(const EXCEPTION_POINTERS* info) {
	auto& source = program.asms[(size_t)current->imm._s64];
	auto& thunk = thunks[(size_t)current->imm._s64];
	size_t position = (size_t)(info->ContextRecord->Rip - (uintptr_t)thunk.code);
	if (position < thunk.start || position >= thunk.start + source.code.size()) return;
	ByteCode failed = *current;
	for (auto& it : source.lines) if (it.first <= position - thunk.start) failed.token = it.second;
	current = &failed;
	auto code = info->ExceptionRecord->ExceptionCode;
	if (code == EXCEPTION_ACCESS_VIOLATION) error("Access to invalid memory");
	exit_run((int)code);
}

//The code expects variables on the stack, so there is small procedure around it. It gets address of the variables in rcx
void BytecodeRunner::execute_asm(int index, const Register* arguments, Register* results) {
	auto& source = program.asms[(size_t)index];
	int count = (int)source.kinds.size();
	if (thunks.empty()) thunks.resize(program.asms.size());
	auto& thunk = thunks[(size_t)index];
	if (thunk.code == NULL) {
		string code;
		auto add = [&](const char* bytes, size_t size) { code.append(bytes, size); };
		auto add_offset = [&](int offset) { code.append((const char*)&offset, 4); };
		const int VARIABLES = 32;	//place for arguments of procedures called from the code is before them
		int address_offset = VARIABLES + 8 * count;
		int size = (address_offset + 8 + 15) / 16 * 16 + 8;	//8 pushes and return address before it

		add("\x53\x55\x56\x57\x41\x54\x41\x55\x41\x56\x41\x57", 12);	//push rbx, rbp, rsi, rdi, r12 - r15
		add("\x48\x81\xEC", 3); add_offset(size);								//sub rsp, size
		add("\x48\x89\x8C\x24", 4); add_offset(address_offset);				//mov [rsp + address_offset], rcx
		for (int i = 0; i < count; i++) {
			add("\x48\x8B\x81", 3); add_offset(8 * i);							//mov rax, [rcx + 8 * i]
			add("\x48\x89\x84\x24", 4); add_offset(VARIABLES + 8 * i);			//mov [rsp + ...], rax
		}
		thunk.start = code.size();
		code += source.code;
		for (auto& it : source.places) {
			int offset = VARIABLES + 8 * it.slot + it.depth;
			memcpy(&code[thunk.start + it.offset], &offset, 4);
		}
		add("\x48\x8B\x8C\x24", 4); add_offset(address_offset);
		for (int i = 0; i < count; i++) {
			add("\x48\x8B\x84\x24", 4); add_offset(VARIABLES + 8 * i);
			add("\x48\x89\x81", 3); add_offset(8 * i);
		}
		add("\x48\x81\xC4", 3); add_offset(size);
		add("\x41\x5F\x41\x5E\x41\x5D\x41\x5C\x5F\x5E\x5D\x5B\xC3", 13);

		thunk.code = (char*)VirtualAlloc(NULL, code.size(), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
		if (thunk.code == NULL) error("Not enough memory for #asm");
		memcpy(thunk.code, code.data(), code.size());
		DWORD old;
		VirtualProtect(thunk.code, code.size(), PAGE_EXECUTE_READ, &old);
		static void* handler = AddVectoredExceptionHandler(1, on_asm_exception);
		(void)handler;
	}

	vector<uint64_t> values(count + 1);
	for (int i = 0; i < count; i++) values[i] = arguments[i]._u64;
	asm_runner = this;
	((void(*)(uint64_t*))thunk.code)(values.data());
	asm_runner = NULL;
	for (int i = 0; i < source.result_count; i++) {
		uint64_t value = values[i];
		switch (source.kinds[i]) {
		case KIND_S8:	value = (uint64_t)(int64_t)(int8_t)value; break;
		case KIND_S16:	value = (uint64_t)(int64_t)(int16_t)value; break;
		case KIND_S32:	value = (uint64_t)(int64_t)(int32_t)value; break;
		case KIND_U8:	value = (uint8_t)value; break;
		case KIND_U16:	value = (uint16_t)value; break;
		case KIND_U32: case KIND_F32: value = (uint32_t)value; break;
		default: break;
		}
		results[i]._u64 = value;
	}
}

// ---------------------------------------------------------------- running

void BytecodeRunner::run() {
	run_guarded(this, [this]() { run_program(); });
}

void BytecodeRunner::run_program() {
	push_frame(program.init_procedure, 0);
	execute(0);

	push_frame(program.start_procedure, 0);
	execute(0);

	fflush(stdout);
	message_loop();
}

static int64_t to_s64(float value) { return _mm_cvttss_si64(_mm_set_ss(value)); }
static int64_t to_s64(double value) { return _mm_cvttsd_si64(_mm_set_sd(value)); }

//Every procedure has its own window in registers and memory right behind the caller
bool BytecodeRunner::push_frame(int index, int result) {
	auto procedure = &program.procedures[index];
	Register* first_register = registers;
	char* first_memory = memory;
	if (!frames.empty()) {
		first_register = frames.back().registers + frames.back().procedure->register_count;
		first_memory = frames.back().memory + frames.back().procedure->memory_size;
	}

	//main and callbacks have results behind their registers
	if (first_register + procedure->register_count + 16 > registers + REGISTER_COUNT
		|| first_memory + procedure->memory_size > memory + MEMORY_SIZE) return false;

	frames.push_back({ procedure, procedure->address, first_register, first_memory, result });
	return true;
}

//The same as in machine code also for numbers which are out of the type
template<class T, class F>
static T from_float(F value) {
	const F limit = (F)9223372036854775808.0;
	if (is_same<T, uint64_t>::value && value >= limit) return (T)((uint64_t)to_s64(value - limit) ^ (1ULL << 63));
	return (T)to_s64(value);
}

void BytecodeRunner::execute(size_t until) {
	const ByteCode* code = program.code.data();
	const ByteCode* next = code + frames.back().address;
	Register* v = frames.back().registers;

#define R v[bc->r]
#define A v[bc->a]
#define B v[bc->b]
#define IMM bc->imm._s64

	while (true) {
		const ByteCode* bc = next++;
		current = bc;

		switch (bc->instruction) {
		case OP_CONST:
			if (bc->b == CONSTANT_RUN) on_run((int)IMM); //it changes the instruction
			R = bc->imm;
			break;
		case OP_MOVE:			R = A; break;
		case OP_NOT:			R._u64 = A._u64 == 0; break;
		case OP_U64_TO_F32: {
			float value = (float)A._u64;
			R._u64 = 0;
			R._float = value;
			break;
		}
		case OP_U64_TO_F64:		R._double = (double)A._u64; break;
		case OP_STRING_EQ: {
			auto left = (const StringValue*)to_address(A);
			auto right = (const StringValue*)to_address(B);
			long long left_count = left != NULL ? left->count : 0;
			long long right_count = right != NULL ? right->count : 0;
			R._u64 = left_count == right_count && (left_count == 0 || memcmp(left->data, right->data, (size_t)left_count) == 0);
			break;
		}
		case OP_STRING_FROM_C: {
			const char* text = to_address(A);
			if (text == NULL) text = "";
			strings.push_back({ text, (long long)strlen(text) });
			R._u64 = (uintptr_t)&strings.back();
			break;
		}
		case OP_LOCAL_ADDRESS:	R._u64 = (uintptr_t)(frames.back().memory + IMM); break;
		case OP_GLOBAL_ADDRESS:	R._u64 = (uintptr_t)((char*)globals.data() + IMM); break;
		case OP_OFFSET:			R._u64 = (uintptr_t)(A._u64 + B._u64 * bc->imm._u64); break;
		case OP_ZERO:			memset(to_address(R), 0, (size_t)IMM); break;
		case OP_COPY:			memmove(to_address(R), to_address(A), (size_t)IMM); break;
		case OP_JUMP:			next = code + IMM; break;
		case OP_JUMP_IF:		if (A._u64 != 0) next = code + IMM; break;
		case OP_JUMP_IF_NOT:	if (A._u64 == 0) next = code + IMM; break;
		case OP_CALL: {
			frames.back().address = (int)(next - code);
			const Register* arguments = v + bc->a;
			int procedure = (int)IMM;
			if (is_run && program.procedures[procedure].is_runtime) {
				if (!frames.back().procedure->is_runtime) called = bc->token;
				auto service = services[procedure];
				if (service == RUN_START) procedure = remember_procedure;
				else if (service != RUN_NONE) {
					call_service(service, v, bc);
					break;
				}
			}
			if (!push_frame(procedure, bc->r)) error("Stack overflow");
			v = frames.back().registers;
			for (int i = 0; i < bc->b; i++) v[i] = arguments[i];
			next = code + frames.back().address;
			break;
		}
		case OP_CALL_VALUE: {
			const Register* arguments = v + bc->a;
			auto called = arguments[bc->b - 1]._u64;	//index + 1
			if (called == 0 || called > program.procedures.size()) error("Called procedure is not set");
			frames.back().address = (int)(next - code);
			if (!push_frame((int)called - 1, bc->r)) error("Stack overflow");
			v = frames.back().registers;
			for (int i = 0; i < bc->b - 1; i++) v[i] = arguments[i];
			next = code + frames.back().address;
			break;
		}
		case OP_RETURN: {
			const Register* results = v + bc->a;
			int result = frames.back().result;
			frames.pop_back();

			//Results for native code are at the beginning of the finished window
			Register* target = frames.size() == until ? v : frames.back().registers + result;
			for (int i = 0; i < bc->b; i++) target[i] = results[i];
			if (frames.size() == until) return;

			v = frames.back().registers;
			next = code + frames.back().address;
			break;
		}
		case OP_NO_RETURN:		error("Procedure '%s' ended without return", program.procedures[(size_t)IMM].name.c_str());
		case OP_CALL_FOREIGN: {
			frames.back().address = (int)(next - code);
			if (is_run && !frames.back().procedure->is_runtime) called = bc->token;
			Register result = call_foreign((int)IMM, v + bc->a);
			current = bc;
			R = result;
			break;
		}
		case OP_CALLBACK:		R._u64 = bc->b == CALLBACK_VALUE ? IMM + 1 : get_callback((int)IMM); break;
		case OP_ASM:			execute_asm((int)IMM, v + bc->a, v + bc->r); break;
		case OP_NATIVE:			R._u64 = IMM == NATIVE_PLACE ? (uintptr_t)&no_place : 0; break;
		case OP_MEMORY:			if (!is_run) print_memory(); break;
		case OP_MALLOC: {
			long long size = A._s64;
			if (size < 0 || (unsigned long long)size > SIZE_MAX / 2) error("Invalid size %lld for malloc", size);
			void* block = calloc(1, size == 0 ? 1 : (size_t)size);
			if (block == NULL) error("Not enough memory for %lld bytes", size);
			allocated[++malloc_count] = { (char*)block, (size_t)size, bc->token };
			block_numbers[(const char*)block] = malloc_count;
			R._u64 = (uintptr_t)block;
			break;
		}
		case OP_FREE: {
			if (A._u64 == 0) break;
			auto found = block_numbers.find(to_address(A));
			if (found == block_numbers.end()) error("Invalid pointer for free");
			free(to_address(A));
			allocated.erase(found->second);
			block_numbers.erase(found);
			break;
		}
		case OP_CHECK_INDEX: {
			long long count = bc->b >= 0 ? B._s64 : IMM;
			if (A._u64 >= (uint64_t)count) error(bc->b >= 0 && IMM == 0 ? "Index %lld is out of string with %lld characters" : "Index %lld is out of array with %lld elements", A._s64, count);
			break;
		}
		case OP_FAIL:			error("%s", ((const StringValue*)to_address(A))->data); break;
		case OP_PRINT_BOOL:		write(A._u64 != 0 ? "true" : "false"); break;
		case OP_PRINT_CHAR:		write("%c", (int)A._u64); break;
		case OP_PRINT_POINTER:	write("%p", to_address(A)); break;
		case OP_PRINT_TYPE: {
			auto type = (const StringValue*)to_address(A);
			write("%s", type != NULL ? type->data : "void");
			break;
		}
		case OP_PRINT_STRING: {
			auto text = (const StringValue*)to_address(A);
			if (text == NULL || text->count <= 0) break;
			if (is_catching) caught.append(text->data, (size_t)text->count);
			else fwrite(text->data, 1, (size_t)text->count, stdout);
			break;
		}
		case OP_CATCH_TEXT: { //-1 starts it, 0 is size of the text, address ends it and copies the text there
			long long size = (long long)caught.size();
			is_catching = A._s64 == -1 || A._s64 == 0;
			if (A._s64 == -1) caught.clear();
			else if (A._s64 != 0) memcpy(to_address(A), caught.data(), caught.size());
			R._s64 = size;
			break;
		}

#define INTEGER_INSTRUCTIONS(KIND, T, FIELD, FORMAT) \
		case OP_ADD_##KIND:			R.FIELD = (T)(A._u64 + B._u64); break; \
		case OP_SUB_##KIND:			R.FIELD = (T)(A._u64 - B._u64); break; \
		case OP_MUL_##KIND:			R.FIELD = (T)(A._u64 * B._u64); break; \
		case OP_DIV_##KIND: \
			if (B._u64 == 0) error("Division by zero"); \
			if (is_signed<T>::value && B._s64 == -1) R.FIELD = (T)(0 - A._u64); \
			else R.FIELD = (T)(A.FIELD / B.FIELD); \
			break; \
		case OP_MOD_##KIND: \
			if (B._u64 == 0) error("Division by zero"); \
			if (is_signed<T>::value && B._s64 == -1) R.FIELD = 0; \
			else R.FIELD = (T)(A.FIELD % B.FIELD); \
			break; \
		case OP_BIT_AND_##KIND:		R._u64 = A._u64 & B._u64; break; \
		case OP_BIT_OR_##KIND:		R._u64 = A._u64 | B._u64; break; \
		case OP_BIT_XOR_##KIND:		R._u64 = A._u64 ^ B._u64; break; \
		case OP_SHIFT_LEFT_##KIND:	R.FIELD = (T)(A._u64 << (B._u64 & 63)); break; \
		case OP_SHIFT_RIGHT_##KIND:	R.FIELD = (T)(A.FIELD >> (B._u64 & 63)); break; \
		case OP_EQ_##KIND:			R._u64 = A._u64 == B._u64; break; \
		case OP_NE_##KIND:			R._u64 = A._u64 != B._u64; break; \
		case OP_LT_##KIND:			R._u64 = A.FIELD < B.FIELD; break; \
		case OP_LE_##KIND:			R._u64 = A.FIELD <= B.FIELD; break; \
		case OP_LOAD_##KIND: { \
			T value; \
			memcpy(&value, to_address(A) + IMM, sizeof(T)); \
			R.FIELD = value; \
			break; \
		} \
		case OP_STORE_##KIND: { \
			T value = (T)A.FIELD; \
			memcpy(to_address(R) + IMM, &value, sizeof(T)); \
			break; \
		} \
		case OP_FROM_INT_##KIND:	R.FIELD = (T)A._u64; break; \
		case OP_FROM_F32_##KIND:	R.FIELD = from_float<T>(A._float); break; \
		case OP_FROM_F64_##KIND:	R.FIELD = from_float<T>(A._double); break; \
		case OP_PRINT_##KIND:		write(FORMAT, A.FIELD); break;

		INTEGER_INSTRUCTIONS(S8,  int8_t,   _s64, "%lld")
		INTEGER_INSTRUCTIONS(S16, int16_t,  _s64, "%lld")
		INTEGER_INSTRUCTIONS(S32, int32_t,  _s64, "%lld")
		INTEGER_INSTRUCTIONS(S64, int64_t,  _s64, "%lld")
		INTEGER_INSTRUCTIONS(U8,  uint8_t,  _u64, "%llu")
		INTEGER_INSTRUCTIONS(U16, uint16_t, _u64, "%llu")
		INTEGER_INSTRUCTIONS(U32, uint32_t, _u64, "%llu")
		INTEGER_INSTRUCTIONS(U64, uint64_t, _u64, "%llu")

#define SET_FLOAT(EXPRESSION) { float number = (EXPRESSION); R._u64 = 0; R._float = number; break; }
		case OP_ADD_F32:		SET_FLOAT(A._float + B._float)
		case OP_SUB_F32:		SET_FLOAT(A._float - B._float)
		case OP_MUL_F32:		SET_FLOAT(A._float * B._float)
		case OP_DIV_F32:		SET_FLOAT(A._float / B._float)
		case OP_FROM_INT_F32:	SET_FLOAT((float)A._s64)
		case OP_FROM_F32_F32:	R = A; break;
		case OP_FROM_F64_F32:	SET_FLOAT((float)A._double)
		case OP_EQ_F32:			R._u64 = A._float == B._float; break;
		case OP_NE_F32:			R._u64 = A._float != B._float; break;
		case OP_LT_F32:			R._u64 = A._float < B._float; break;
		case OP_LE_F32:			R._u64 = A._float <= B._float; break;
		case OP_LOAD_F32: {
			float value;
			memcpy(&value, to_address(A) + IMM, sizeof(value));
			SET_FLOAT(value)
		}
		case OP_STORE_F32:		memcpy(to_address(R) + IMM, &A._float, sizeof(float)); break;
		case OP_PRINT_F32:		write("%.7g", A._float); break;

		case OP_ADD_F64:		R._double = A._double + B._double; break;
		case OP_SUB_F64:		R._double = A._double - B._double; break;
		case OP_MUL_F64:		R._double = A._double * B._double; break;
		case OP_DIV_F64:		R._double = A._double / B._double; break;
		case OP_FROM_INT_F64:	R._double = (double)A._s64; break;
		case OP_FROM_F32_F64:	R._double = A._float; break;
		case OP_EQ_F64:			R._u64 = A._double == B._double; break;
		case OP_NE_F64:			R._u64 = A._double != B._double; break;
		case OP_LT_F64:			R._u64 = A._double < B._double; break;
		case OP_LE_F64:			R._u64 = A._double <= B._double; break;
		case OP_LOAD_F64:		memcpy(&R._double, to_address(A) + IMM, sizeof(double)); break;
		case OP_STORE_F64:		memcpy(to_address(R) + IMM, &A._double, sizeof(double)); break;
		case OP_PRINT_F64:		write("%.15g", A._double); break;

		default: error("Unknown instruction %s", InstructionNames[bc->instruction]);
		}
	}

#undef R
#undef A
#undef B
#undef IMM
}

// ---------------------------------------------------------------- system libraries

FARPROC BytecodeRunner::get_foreign(int index) {
	if (foreigns[index] != NULL) return foreigns[index];

	auto& foreign = program.foreigns[index];
	HMODULE library = LoadLibraryA(foreign.library.c_str()); //system counts it, so repeated loading is cheap
	if (library == NULL) error("Library '%s' can't be loaded", foreign.library.c_str());

	foreigns[index] = GetProcAddress(library, foreign.name.c_str());
	if (foreigns[index] == NULL) error("Procedure '%s' is not in library '%s'", foreign.name.c_str(), foreign.library.c_str());
	return foreigns[index];
}

template<class T, size_t>
using ForeignArgument = T;

template<size_t... I>
static uint64_t call_with(FARPROC function, const Register* arguments, index_sequence<I...>) {
	return ((uint64_t(*)(ForeignArgument<uint64_t, I>...))function)(arguments[I]._u64...);
}

//System wants floats in other registers than numbers. Double for procedure with ... goes to both of them, so it's right for everything
template<class T, size_t... I>
static T call_with_floats(FARPROC function, const Register* arguments, index_sequence<I...>) {
	return ((T(*)(...))function)(arguments[I]._double...);
}

template<size_t COUNT>
static Register call_with_count(FARPROC function, const Register* arguments, const ForeignProcedure& foreign) {
	if constexpr (COUNT > 0) if (foreign.parameters.size() < COUNT) return call_with_count<COUNT - 1>(function, arguments, foreign);
	Register result;
	auto indexes = make_index_sequence<COUNT>();
	if (is_float_kind(foreign.result)) result._double = call_with_floats<double>(function, arguments, indexes);
	else if (foreign.has_floats()) result._u64 = call_with_floats<uint64_t>(function, arguments, indexes);
	else result._u64 = call_with(function, arguments, indexes);
	if (foreign.result == KIND_F32) result._u64 = (uint32_t)result._u64;
	return result;
}

Register BytecodeRunner::call_foreign(int index, const Register* arguments) {
	auto function = get_foreign(index);
	auto& foreign = program.foreigns[index];
	if (is_run && (foreign.name == "ExitProcess" || foreign.name == "exit" || foreign.name == "_exit")) exit_run((int)arguments[0]._s64);
	if (foreign.parameters.size() > MAX_ARGUMENTS) error("Procedure '%s' has too many arguments", foreign.name.c_str());
	fflush(stdout);
	return call_with_count<MAX_ARGUMENTS>(function, arguments, foreign);
}

template<size_t INDEX>
static intptr_t __stdcall native_callback(uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) {
	uintptr_t arguments[] = { a, b, c, d };
	return callbacks[INDEX].runner->call_from_native(callbacks[INDEX].procedure, arguments);
}

typedef intptr_t(__stdcall* NativeCallback)(uintptr_t, uintptr_t, uintptr_t, uintptr_t);

template<size_t... I>
static NativeCallback get_native_callback(size_t index, index_sequence<I...>) {
	static const NativeCallback functions[] = { native_callback<I>... };
	return functions[index];
}

uintptr_t BytecodeRunner::get_callback(int procedure) {
	for (int i = 0; i < MAX_CALLBACKS; i++) {
		if (callbacks[i].runner == NULL) callbacks[i] = { this, procedure };
		if (callbacks[i].runner == this && callbacks[i].procedure == procedure)
			return (uintptr_t)get_native_callback((size_t)i, make_index_sequence<MAX_CALLBACKS>());
	}
	error("Too many procedures with #c_call");
}

intptr_t BytecodeRunner::call_from_native(int index, const uintptr_t* arguments) {
	auto saved = current;
	size_t until = frames.size();
	if (!push_frame(index, 0)) error("Stack overflow");

	Register* window = frames.back().registers;
	auto& kinds = program.procedures[index].callback_parameters;
	for (size_t i = 0; i < kinds.size(); i++) {
		window[i]._u64 = arguments[i];
		//extend number to 64 bits
		static const int sizes[] = { 8, 16, 32, 64 };
		int bits = 64 - sizes[kinds[i] % 4];
		if (kinds[i] <= KIND_S64) window[i]._s64 = (int64_t)(window[i]._u64 << bits) >> bits;
		else window[i]._u64 = (window[i]._u64 << bits) >> bits;
	}

	execute(until);
	current = saved;
	return program.procedures[index].callback_returns ? (intptr_t)window[0]._s64 : 0;
}

//When the program opened window, wait until user closes it
void BytecodeRunner::message_loop() {
	auto has_window = []() {
		bool found = false;
		EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM result) -> BOOL {
			if (IsWindowVisible(window)) *(bool*)result = true;
			return TRUE;
		}, (LPARAM)&found);
		return found;
	};

	MSG message;
	while (has_window() && GetMessage(&message, NULL, 0, 0) > 0) {
		TranslateMessage(&message);
		DispatchMessage(&message);
	}
}
