#include "Headers.h"
#include "Utils.h"
#include "Interpret.h"
#include "Lexer.h"
#include "Parser.h"
#include "TypeResolver.h"
#include "DirectiveResolver.h"
#include "ModuleResolver.h"
#include "BytecodeBuilder.h"
#include "BytecodeOptimizer.h"
#include "BytecodeDebuger.h"
#include "BytecodeRunner.h"
#include "NativeRunner.h"
#include "Target.h"
#include <chrono>
#include <memory>

static void print_help() {
	printf("Usage: Pyr3 [options] file.pyr [arguments of the program]\n\n"
		"  --build             create file.exe instead of run, --build=name.exe for other name\n"
		"  --target=name       platform for --build, default is windows-x64\n"
		"  --no-console        built exe is without console window\n"
		"  --prelude=file.pyr  start with this file, it runs the program, default is prelude.pyr next to the exe\n"
		"  --no-prelude        only print, assert, malloc and free are defined\n"
		"  --no-checks         indexes of arrays and strings are not checked\n"
		"  --no-optimize       bytecode stays as it was made, without BytecodeOptimizer\n"
		"  --time              print time of compilation and run\n"
		"  --bytecode          print bytecode before run\n"
		"  --tokens            print only tokens of the file, nothing runs\n"
		"  --memory            print variables and memory at the end or after runtime error\n"
		"  --memory=12         the same always before line 12\n");
}

static int build_exe(const Program& program, const Target* target, const fs::path& source, const string& name, bool without_console) {
	fs::path exe = name.empty() ? source.stem() : fs::path(name);
	string extension = target->extension;
	if (!extension.empty() && _stricmp(exe.extension().u8string().c_str(), extension.c_str()) != 0) exe += extension;

	error_code error;
	if (fs::equivalent(exe, Utils::exe_file(), error) || !target->build(program, exe, without_console)) {
		printf("File '%s' can't be written\n", exe.u8string().c_str());
		return 2;
	}
	printf("%s created\n", exe.u8string().c_str());
	return 0;
}

//Same format has compiler/tokens.pyr, so both lexers can be compared
static void print_token(Token* token) {
	unsigned long long bits;
	memcpy(&bits, &token->number_value_f, sizeof(bits));
	printf("%d,%d %llu %llu %d %d %lld %llu %llu:", token->row, token->column, (unsigned long long)token->position, (unsigned long long)token->length,
		token->type, token->number_flags, token->number_value_i, bits, (unsigned long long)token->value.size());
	fwrite(token->value.data(), 1, token->value.size(), stdout);
	printf("\n");
}

static double miliseconds_since(chrono::steady_clock::time_point start) {
	return chrono::duration<double, milli>(chrono::steady_clock::now() - start).count();
}

//Compiler is recursive, so source code can be nested only until there is place on the stack
template<class F>
static void run_guarded(F function) {
	__try {
		function();
	}
	__except (GetExceptionCode() == EXCEPTION_STACK_OVERFLOW ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
		printf("\nerror: Source code is nested too much\n");
		fflush(stdout);
		_exit(1);
	}
}

//Everything from source code to bytecode
struct Compilation {
	Interpret interpret;
	TypeResolver type_resolver;
	BytecodeBuilder builder;
	Lexer lexer;
	Program* program = NULL;

	Compilation(const Target* target, bool is_direct_run, const string& name, const string& code)
		: interpret(target, is_direct_run), type_resolver(&interpret), builder(&interpret, &type_resolver), lexer(&interpret, name, code) {}

	void compile(const fs::path& path, const fs::path& prelude, bool only_tokens) {
		run_guarded([&]() {
			try {
				lexer.lex();
				if (only_tokens) return;

				AST_Block* main_block = Parser(&interpret, &lexer).parse();
				DirectiveResolver directive_resolver(&interpret);
				auto modules = directive_resolver.resolve(main_block, path, prelude);

				type_resolver.set_modules(modules);
				ModuleResolver module_resolver(&interpret, &type_resolver);
				module_resolver.expand_conditions(modules);
				directive_resolver.add_empty_main();
				module_resolver.resolve(modules);
				program = &builder.build(modules);
			}
			catch (CompileError&) {} //already reported
		});
	}
};

int main(int argc, char* argv[])
{
	SetConsoleOutputCP(CP_UTF8);

	const char* file_name = NULL;
	bool print_time = false;
	bool print_bytecode = false;
	bool print_tokens = false;
	bool print_memory = false;
	bool use_prelude = true;
	bool use_checks = true;
	bool optimize = true;
	bool build = false;
	bool without_console = false;
	string build_name;
	const Target* target = find_target("");
	string prelude_name;
	vector<int> memory_lines;

	int first_argument = argc;
	for (int i = 1; i < argc; i++) {
		string argument = argv[i];
		if (argument == "--time") print_time = true;
		else if (argument == "--bytecode") print_bytecode = true;
		else if (argument == "--tokens") print_tokens = true;
		else if (argument == "--build") build = true;
		else if (argument.compare(0, 8, "--build=") == 0) {
			build = true;
			build_name = argument.substr(8);
		}
		else if (argument.compare(0, 9, "--target=") == 0) {
			target = find_target(argument.substr(9));
			if (target == NULL) {
				printf("Unknown target, possible are:\n%s", target_names().c_str());
				return 2;
			}
		}
		else if (argument == "--no-console") without_console = true;
		else if (argument == "--no-checks") use_checks = false;
		else if (argument == "--no-optimize") optimize = false;
		else if (argument == "--no-prelude") use_prelude = false;
		else if (argument.compare(0, 10, "--prelude=") == 0) prelude_name = argument.substr(10);
		else if (argument == "--memory") print_memory = true;
		else if (argument.compare(0, 9, "--memory=") == 0 && atoi(argument.c_str() + 9) > 0) memory_lines.push_back(atoi(argument.c_str() + 9));
		else if (argument.compare(0, 2, "--") == 0) {
			print_help();
			return 2;
		}
		else { //everything behind it belongs to the program
			file_name = argv[i];
			first_argument = i + 1;
			break;
		}
	}

	if (build && (print_memory || !memory_lines.empty())) {
		printf("--memory can't be used with --build\n");
		return 2;
	}
	if (file_name == NULL || (without_console && !build)) {
		print_help();
		return 2;
	}

	if (build && first_argument < argc) {
		printf("Options must be before the file and arguments of the program are used when the exe is started\n");
		return 2;
	}

	auto path = Utils::find_file(fs::path(file_name)); //arguments are in system encoding
	string code;
	if (path.empty() || !Utils::load_file(path, code)) {
		printf("File '%s' can't be opened\n", file_name);
		return 2;
	}

	fs::path prelude;
	if (!prelude_name.empty()) {
		prelude = Utils::find_file(fs::path(prelude_name));
		if (prelude.empty()) {
			printf("File '%s' can't be opened\n", prelude_name.c_str());
			return 2;
		}
	}
	else if (use_prelude) {
		prelude = Utils::exe_path() / "prelude.pyr";
		error_code error;
		if (!fs::is_regular_file(prelude, error)) {
			fprintf(stderr, "Warning: prelude.pyr is not next to the exe, only print, assert, malloc and free are defined\n");
			prelude.clear();
		}
	}

	auto start = chrono::steady_clock::now();

	//Bytecode is run directly only for --memory, there must be all variables. Otherwise it's machine code as in the exe
	const bool with_memory = print_memory || !memory_lines.empty();
	Compilation compilation(build ? target : with_memory ? NULL : find_target(""), !build, path.u8string(), code);
	auto& interpret = compilation.interpret;
	auto& lexer = compilation.lexer;
	auto& builder = compilation.builder;
	auto& type_resolver = compilation.type_resolver;
	if (!build) interpret.first_argument = first_argument;
	if (!use_checks) builder.disable_checks();
	if (print_memory) builder.print_memory_at_end();
	for (int line : memory_lines) builder.print_memory_on_line(line);
	compilation.compile(path, prelude, print_tokens);

	if (interpret.isError()) {
		printf("\nCan't run because error occured\n");
		return 1;
	}

	if (print_tokens) {
		for (size_t i = 0; i < lexer.token_count(); i++) print_token(lexer.peek_token((int)i));
		return 0;
	}

	//#run is always for this system. When the exe is for other one, the source code is compiled once more only because of the values
	unique_ptr<Compilation> local;
	if (builder.needs_values()) {
		bool is_other = interpret.target != NULL && interpret.target != find_target("");
		if (is_other) {
			local = make_unique<Compilation>(find_target(""), true, path.u8string(), code);
			if (!use_checks) local->builder.disable_checks();
			local->compile(path, prelude, false);
		}
		auto& used = is_other ? *local : compilation;
		run_guarded([&]() { if (!used.interpret.isError() && used.builder.needs_values()) used.builder.evaluate_runs(); });
		if (is_other && !used.interpret.isError()) builder.take_values(used.builder);
		if (used.interpret.isError() || interpret.isError()) {
			printf("\nCan't run because error occured\n");
			return 1;
		}
	}
	Program* program = compilation.program;

	//Memory is printed with all variables, optimizer would remove some of them
	if (optimize && !with_memory) BytecodeOptimizer(*program, interpret.pointer_size, interpret.target != NULL).optimize();

	double compile_time = miliseconds_since(start);
	if (print_bytecode) BytecodeDebuger(*program, &type_resolver).debug();
	if (build) return build_exe(*program, target, path, build_name, without_console);

	auto print_times = [&]() {
		printf("\n\n--------------------\nTokens: %d\nCompilation: %.3f ms\nRun: %.3f ms\n",
			(int)lexer.token_count(), compile_time, miliseconds_since(start));
	};
	if (!with_memory) {
		NativeRunner runner(interpret.target->generate(*program, true));
		compile_time = miliseconds_since(start);
		start = chrono::steady_clock::now();
		runner.run(print_time ? function<void()>(print_times) : function<void()>());
	}

	start = chrono::steady_clock::now();
	BytecodeRunner runner(*program, &type_resolver);
	runner.enable_memory_debug();
	runner.run();
	if (print_time) print_times();
	return 0;
}
