#pragma once
#include "Bytecode.h"
#include "TypeResolver.h"
#include "MemoryDebuger.h"

class BytecodeRunner
{
private:
	function<void(int)> on_run;		//code came to value of #run which isn't ready
	static const int REGISTER_COUNT = 1 << 22;
	static const int MEMORY_SIZE = 1 << 25;
	static const int MAX_ARGUMENTS = 32;	//of foreign procedure

	//Runtime of the program needs these from the system, #run gets them from the compiler
	enum Service : char { RUN_NONE, RUN_START, RUN_WRITE, RUN_GET_MEMORY, RUN_RETURN_MEMORY, RUN_EXIT, RUN_FAIL, RUN_FAIL_HERE, RUN_FAIL_NUMBER };

	const Program& program;
	TypeResolver* types;

	//Size of these never changes, so the program can have pointers to them
	Register* registers;	//zeros from calloc, system adds the memory only when it's really used
	char* memory;
	vector<uint64_t> globals;

	vector<Frame> frames;
	vector<FARPROC> foreigns;
	map<int, AllocatedBlock> allocated;		//key is number of malloc
	unordered_map<const char*, int> block_numbers;
	int malloc_count = 0;
	deque<StringValue> strings;	//strings returned by foreign procedures
	const ByteCode* current = NULL;
	bool memory_debug = false;

	//Only for #run
	bool is_run = false;
	bool is_catching = false;	//output goes to this text
	string caught;
	void write(const char* format, ...);
	bool is_ending = false;
	Token* run_token = NULL;
	Token* called = NULL;					//where was runtime or foreign procedure called
	vector<Service> services;				//for every procedure
	int remember_procedure = -1;
	int flush_procedure = -1;
	const StringValue* no_place = NULL;		//runtime reads it, but errors are reported here
	map<const char*, size_t> blocks;		//memory given to runtime
	struct AsmThunk {
		char* code = NULL;
		size_t start = 0;
	};
	vector<AsmThunk> thunks;

	bool push_frame(int procedure, int result);
	void execute(size_t until);
	void run_program();

	FARPROC get_foreign(int index);
	Register call_foreign(int index, const Register* arguments);
	uintptr_t get_callback(int procedure);
	void message_loop();
	void find_services();
	void call_service(Service service, Register* v, const ByteCode* bc);
	void execute_asm(int index, const Register* arguments, Register* results);
	void flush();
	Token* place();
	[[noreturn]] void exit_run(int code);
	void print_memory();
public:
	BytecodeRunner(const Program& program, TypeResolver* types);
	~BytecodeRunner();
	void run();
	//Initialization and then value for every #run, which uses the methods below
	void evaluate(Token* first, int count, function<void(int)> value);
	Token* change_run(Token* token);			//returns the last one
	Register call(int procedure);
	bool find_memory(const char* address, const char*& start, size_t& size);	//block from malloc with this address
	[[noreturn]] void end(const char* message);	//error of compilation
	void enable_memory_debug() { memory_debug = true; }	//memory is printed also after runtime error

	[[noreturn]] void error(const char* message, ...);
	[[noreturn]] void error_at(Token* token, const char* message);
	int report_exception(unsigned int code);
	void report_asm_exception(const EXCEPTION_POINTERS* info);
	intptr_t call_from_native(int procedure, const uintptr_t* arguments);
};
