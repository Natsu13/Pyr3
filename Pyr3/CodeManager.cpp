#include "CodeManager.h"
#include "Lexer.h"
#include "Parser.h"
#include "Target.h"

//Only for prelude which doesn't define them, the normal ones are in prelude.pyr
static const pair<const char*, const char*> builtins[] = {
	{ "runtime", "runtime :: #runtime;" },
	{ "print", "print :: (value: $T) #caller { runtime.print(value); }" },
	{ "assert", "assert :: (condition: $T) #caller { if !condition { runtime.fail_here(\"Assert failed\"); } }" },
	{ "malloc", "malloc :: (size: s64) -> ptr #caller { return runtime.allocate(size); }" },
	{ "free", "free :: (address: ptr) #caller { runtime.release(address); }" },
	{ "System", "System :: enum { Windows; Linux; Web; }" },
	{ "Windows", "Windows :: System.Windows;" },
	{ "Linux", "Linux :: System.Linux;" },
	{ "Web", "Web :: System.Web;" },
	{ "Processor", "Processor :: enum { X64; ARM64; WASM; }" },
	{ "X64", "X64 :: Processor.X64;" },
	{ "ARM64", "ARM64 :: Processor.ARM64;" },
	{ "WASM", "WASM :: Processor.WASM;" },
	{ "Type", "Type :: struct #compiler { name: string; kind: Type_Kind; size: s64; element: Type; count: s64; members: Member[..]; values: Enum_Value[..]; }" },
	{ "Type_Kind", "Type_Kind :: enum { BASIC; POINTER; STRUCT; ARRAY; ENUM; UNION; PROCEDURE; VARIANT; }" },
	{ "Member", "Member :: struct { name: string; type: Type; offset: s64; owner: Type; }" },
	{ "Enum_Value", "Enum_Value :: struct { name: string; number: s64; }" },
};

const char* CodeManager::default_prelude() {
	return "program :: #program; start :: () { program.main(); }";
}

//Runtime for --memory, BytecodeRunner does it itself, so it knows about all the memory
const char* CodeManager::debug_runtime() {
	return "print :: (value: $T) #intrinsic; fail_here :: (message: string) #intrinsic;"
		"allocate :: (size: s64) -> ptr #intrinsic; release :: (address: ptr) #intrinsic;"
		"catch_text :: (address: s64) -> s64 #intrinsic; start_text :: () { catch_text(-1); }"
		"text_size :: () -> s64 { return catch_text(0); } end_text :: (to: *u8) { catch_text(cast(s64) to); }"
		//Allocator of the program isn't used there, only its copy
		"Memory :: struct { allocate: (state: ptr, size: s64) -> ptr; release: (state: ptr, address: ptr, size: s64); copy: (to: ptr, from: ptr, size: s64); state: ptr; enter: (state: ptr) -> *Memory; leave: (state: ptr); }"
		"OWN_HEADER_SIZE :: 32; current_memory: *Memory = 0; allocated_at: string; user_place :: () -> string { return allocated_at; }"
		"copy_own :: (to: ptr, from: ptr, size: s64) -> bool { memory := current_memory; if memory == 0 || memory.copy == 0 { return false; }"
		" current_memory = 0; memory.copy(to, from, size); current_memory = memory; return true; }"
		"Own_Memory :: struct { memory: *Memory; } own_memory_count := 0;"
		"start_memory :: (own: *Own_Memory, memory: *Memory) { own.memory = current_memory; current_memory = memory; }"
		"end_memory :: (own: *Own_Memory) { current_memory = own.memory; }"
		"start_print :: () { } end_print :: () { } start_threads :: () { }"
		//GarbageCollector frees nothing there and threads can't be used, so it's here only for their modules
		"HAS_STACK :: false; code_size := 0; is_threaded := false; globals_start := 0; globals_end := 0; first_stack := 0;"
		"Running_Thread :: struct { id: s64; handle: ptr; top: s64; bottom: s64; value: ptr; next: *Running_Thread; registers: s64[1]; } threads: *Running_Thread = 0;"
		"add_thread :: (it: *Running_Thread) { } begin_thread :: (it: *Running_Thread, top: s64) { } remove_thread :: (it: *Running_Thread) { }"
		"memory_place :: () -> **Memory { return &current_memory; } memory_for_thread :: () -> *Memory { return 0; } change_number :: (word: *s64, value: s64) { }"
		"swap :: (word: *s64, value: s64) -> s64 { return 0; } load :: (word: *s64) -> s64 { return *word; } wait_a_bit :: () { }"
		" thread_id :: () -> s64 { return 1; } lock :: (word: *s64) { } unlock :: (word: *s64) { }"
		"stop_threads :: () -> bool { return false; } continue_threads :: () { } save_registers :: (place: *s64) { }"
		"map_memory :: (size: s64) -> s64 { return 0; } unmap_memory :: (address: s64, size: s64) { } reserve_memory :: (address: s64, size: s64) -> bool { return false; }"
		"GUARD_SIZE :: 4096; map_guarded :: (size: s64) -> s64 { return 0; } hide_guarded :: (address: s64, size: s64) { } open_guarded :: (address: s64, size: s64) -> bool { return false; }"
		"explain_address: (address: s64, place: *string) -> string = 0;";
}

CodeManager::CodeManager(Interpret* interpret) {
	this->interpret = interpret;
}

void CodeManager::add_builtins(AST_Block* block) {
	set<string> declared;
	for (auto it : block->expressions)
		if (it->type == AST_DECLARATION && ((AST_Declaration*)it)->param_list == NULL) declared.insert(((AST_Declaration*)it)->ident->name->value);

	string code;
	for (auto& it : builtins) if (!declared.count(it.first)) code += it.second;
	//Only compiler knows this value
	if (!declared.count("OS")) code += string("OS :: System.") + (interpret->target != NULL ? interpret->target->system : "Windows") + ";";
	if (!declared.count("ARCH")) code += string("ARCH :: Processor.") + (interpret->target != NULL ? interpret->target->processor : "X64") + ";";
	if (!declared.count("FIRST_ARGUMENT")) code += "FIRST_ARGUMENT :: " + to_string(interpret->first_argument) + ";";
	if (!declared.count("IS_DIRECT_RUN")) code += string("IS_DIRECT_RUN :: ") + (interpret->is_direct_run ? "true;" : "false;");
	if (!declared.count("IS_TEST")) code += string("IS_TEST :: ") + (interpret->is_testing ? "true;" : "false;");
	if (!declared.count("IS_LIBRARY")) code += string("IS_LIBRARY :: ") + (interpret->library_name.empty() ? "false;" : "true;");
	if (!declared.count("IS_DEBUG")) code += string("IS_DEBUG :: ") + (interpret->is_debug ? "true;" : "false;");
	if (!declared.count("IS_MEMORY_RUN")) code += string("IS_MEMORY_RUN :: ") + (interpret->target == NULL ? "true;" : "false;");

	Lexer lexer(interpret, "builtins", code);
	lexer.lex();
	Parser(interpret, &lexer).parse(block);
}

AST_Procedure* CodeManager::create_enum_name(AST_Enum* type, AST_Block* scope) {
	string code = "enum_name :: (value: s64) -> string {";
	for (auto it : type->members->expressions) {
		auto member = (AST_Declaration*)it;
		code += " if value == " + to_string(member->enum_value) + " { return \"" + member->ident->name->value + "\"; }";
	}
	code += " return \"\"; }";

	Lexer lexer(interpret, "builtins", code);
	lexer.lex();
	auto block = Parser(interpret, &lexer).parse();
	block->scope = scope;
	auto procedure = (AST_Procedure*)((AST_Declaration*)block->expressions[0])->value;
	((AST_Declaration*)procedure->header->expressions[0])->assigmet_type = type;
	return procedure;
}
