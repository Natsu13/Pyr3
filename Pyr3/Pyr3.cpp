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
#include "WasmGenerator.h"
#include "PeWriter.h"
#include <chrono>
#include <memory>

static void print_help() {
	printf("Usage: Pyr3 [options] file.pyr [arguments of the program]\n\n"
		"  --build             create file.exe instead of run, --build=name.exe for other name\n"
		"                      --build=name.dll or name.so is library with procedures marked by #export, name.h (and name.lib for .dll) is for C\n"
		"                      --build=name.js is the same for JavaScript\n"
		"  --test              run tests written as #test \"name\" { }, --test=name only this one\n"
		"  --run               with --test, run the program when all tests passed. The same way works --build\n"
		"  --check             print only errors, nothing runs. --check=other.txt reads the code from there, for example text which isn't saved yet\n"
		"  --unsaved=lib.pyr=other.txt  with --check, the same for imported file. It can be there more times\n"
		"  --target=name       platform for --build, windows-x64 (default), linux-x64, linux-arm64 or wasm. --build=name.html is page with it\n"
		"  --debug             exe has lines and names of procedures for errors, without it are there only addresses\n"
		"  --debug-text=file   with --build and --debug, the same as text for own debugger\n"
		"  --address=0x1A3F    print the line for address from error of exe, other options must be the same as for --build\n"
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

//Only the tests, in own process with the same options
static bool run_tests_first(const vector<wstring>& arguments, int first_argument, bool only_failed, int* code) {
	vector<wstring> used = { Utils::exe_file().wstring() };
	if (only_failed) used.push_back(L"--failed-tests");
	for (int i = 1; i < first_argument; i++) {
		auto& it = arguments[i];
		auto is_option = [&](const wchar_t* name) { return it.compare(0, wcslen(name), name) == 0; };
		if (i == first_argument - 1 || !(is_option(L"--build") || is_option(L"--target=") || it == L"--run" || it == L"--no-console")) used.push_back(it);
	}
	return Utils::run_program(used, code);
}

//Exe with tests is only temporary, it runs itself again for every test. Names are the tests which run, nothing means all of them
static int run_tests(const Program& program, const vector<wstring>& names, bool only_failed) {
	error_code error;
	auto exe = fs::temp_directory_path(error) / ("pyr3-test-" + to_string(GetCurrentProcessId()) + ".exe");
	if (error || !find_target("")->build(program, exe, false)) {
		printf("File '%s' can't be written\n", exe.u8string().c_str());
		return 2;
	}
	vector<wstring> arguments = { exe.wstring(), exe.wstring() };
	if (only_failed) arguments.push_back(L"\n");
	arguments.insert(arguments.end(), names.begin(), names.end());
	int code = 2;
	if (!Utils::run_program(arguments, &code)) printf("Tests can't be started\n");
	for (int i = 0; i < 20 && !fs::remove(exe, error) && error; i++) Sleep(50); //antivirus can still read it
	return code;
}

static bool save_file(const fs::path& file, const string& content) {
	ofstream output(file, ios::binary | ios::trunc);
	output.write(content.data(), (streamsize)content.size());
	output.close();
	if (output.fail()) printf("File '%s' can't be written\n", file.u8string().c_str());
	else printf("%s created\n", file.u8string().c_str());
	return !output.fail();
}

static int build_exe(const Program& program, const Target* target, const fs::path& source, const string& name, bool without_console) {
	fs::path exe = name.empty() ? source.stem() : fs::path(name);
	string extension = target->extension;
	bool is_library = !program.exports.empty() && !program.library_name.empty();
	if (!extension.empty() && !is_library && !(is_wasm(target) && is_page(exe)) && _stricmp(exe.extension().u8string().c_str(), extension.c_str()) != 0) exe += extension;

	fs::path header = exe;
	header.replace_extension(".h");
	string old;
	if (is_library && is_script(exe) && Utils::load_file(exe, old) && old.compare(0, 17, "//Created by Pyr3") != 0) {
		printf("File '%s' isn't created by Pyr3, so it can't be replaced\n", exe.u8string().c_str());
		return 2;
	}
	if (is_library && !is_script(exe) && Utils::load_file(header, old) && old.compare(0, 17, "//Created by Pyr3") != 0) {
		printf("File '%s' isn't created by Pyr3, so the library can't be next to it\n", header.u8string().c_str());
		return 2;
	}

	bool has_lib = is_library && !is_script(exe) && !is_shared_object(exe);
	fs::path lib = exe;
	lib.replace_extension(".lib");
	if (has_lib && Utils::load_file(lib, old) && old.find('\0' + exe.filename().u8string() + '\0') == string::npos) {
		printf("File '%s' isn't for '%s', so the library can't be next to it\n", lib.u8string().c_str(), exe.filename().u8string().c_str());
		return 2;
	}

	error_code error;
	if (fs::equivalent(exe, Utils::exe_file(), error) || !target->build(program, exe, without_console)) {
		printf("File '%s' can't be written\n", exe.u8string().c_str());
		return 2;
	}
	printf("%s created\n", exe.u8string().c_str());
	if (is_library && !is_script(exe)) {
		if (!save_file(header, program.header)) return 2;
		vector<string> names;
		for (auto& it : program.exports) names.push_back(it.name);
		sort(names.begin(), names.end());
		if (has_lib && !save_file(lib, PeWriter::import_library(names, exe.filename().u8string()))) return 2;
	}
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

//Address from error of exe without --debug. Library inlined to our procedure isn't interesting, there is our line before it
static bool print_address(const Program& program, const NativeImage& image, size_t address) {
	auto& places = image.places;
	int i = (int)(upper_bound(places.begin(), places.end(), address, [](size_t position, const CodePlace& it) { return position < it.position; }) - places.begin()) - 1;
	if (i < 0 || address >= image.code.size() || places[i].token == NULL) {
		printf("Address 0x%llX isn't in the program\n", (unsigned long long)address);
		return false;
	}
	auto procedure = program.procedures[places[i].procedure].procedure;
	auto is_library = [&](Token* token) { return program.library_files.count(token->file_name) != 0 || program.runtime_files.count(token->file_name) != 0; };
	Token* token = places[i].token;
	if (!places[i].is_error && (procedure == NULL || !is_library(procedure->token)))
		for (int q = i; q >= 0 && places[q].procedure == places[i].procedure; q--)
			if (places[q].token != NULL && !is_library(places[q].token)) {
				token = places[q].token;
				break;
			}
	string place = place_text(token);
	printf("0x%llX is %s", (unsigned long long)address, place.substr(0, place.size() - 1).c_str());
	if (procedure != NULL) printf(" in %s", program.procedures[places[i].procedure].name.c_str());
	printf("\n%s", marked_text(token, use_color_texts()).c_str());
	return true;
}

static double miliseconds_since(chrono::steady_clock::time_point start) {
	return chrono::duration<double, milli>(chrono::steady_clock::now() - start).count();
}

//12.345 ms, 32.218 s or 1 min 5.2 s
static string time_text(double miliseconds) {
	char text[64];
	long long tenths = llround(miliseconds / 100); //so there is never 60.0 s
	if (tenths >= 600) snprintf(text, sizeof(text), "%lld min %lld.%lld s", tenths / 600, tenths % 600 / 10, tenths % 10);
	else if (miliseconds >= 999.9995) snprintf(text, sizeof(text), "%.3f s", miliseconds / 1000);
	else snprintf(text, sizeof(text), "%.3f ms", miliseconds);
	return text;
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

				AST_Block* main_block = Parser(&interpret, &lexer).parse(NULL, interpret.is_testing);
				DirectiveResolver directive_resolver(&interpret);
				auto modules = directive_resolver.resolve(main_block, path, prelude);

				type_resolver.set_modules(modules);
				ModuleResolver module_resolver(&interpret, &type_resolver);
				module_resolver.expand_conditions(modules);
				if (interpret.is_testing) directive_resolver.add_tests();
				else directive_resolver.add_empty_main();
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
	bool test = false, only_failed = false;
	bool run = false;
	bool check = false;
	wstring checked_text;	//file with the code instead of the main one
	vector<wstring> unsaved;	//lib.pyr=other.txt
	vector<wstring> test_names;
	bool without_console = false;
	string build_name;
	bool is_debug = false;
	fs::path debug_text;
	vector<size_t> addresses;
	const Target* target = NULL;
	string prelude_name;
	vector<int> memory_lines;

	int wide_count = 0;		//names can have any letters, argv is only in encoding of the system
	wchar_t** wide = CommandLineToArgvW(GetCommandLineW(), &wide_count);
	vector<wstring> arguments(wide, wide + wide_count);
	LocalFree(wide);

	int first_argument = argc;
	for (int i = 1; i < argc; i++) {
		string argument = argv[i];
		if (argument == "--time") print_time = true;
		else if (argument == "--bytecode") print_bytecode = true;
		else if (argument == "--tokens") print_tokens = true;
		else if (argument == "--test") test = true;
		else if (argument.compare(0, 7, "--test=") == 0) {
			test = true;
			test_names.push_back(arguments[i].substr(7));
		}
		else if (argument == "--failed-tests") only_failed = true;	//only for tests before --build
		else if (argument == "--run") run = true;
		else if (argument == "--check") check = true;
		else if (argument.compare(0, 8, "--check=") == 0) {
			check = true;
			checked_text = arguments[i].substr(8);
		}
		else if (argument.compare(0, 10, "--unsaved=") == 0) unsaved.push_back(arguments[i].substr(10));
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
		else if (argument == "--debug") is_debug = true;
		else if (argument.compare(0, 13, "--debug-text=") == 0) debug_text = fs::path(arguments[i].substr(13));
		else if (argument.compare(0, 10, "--address=") == 0) {
			char* end;
			addresses.push_back((size_t)strtoull(argument.c_str() + 10, &end, 16));
			if (end == argument.c_str() + 10 || *end != 0) {
				printf("Address must be hexadecimal number, for example --address=0x1A3F\n");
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

	if (target == NULL) target = find_target(is_page(fs::u8path(build_name)) || is_script(fs::u8path(build_name)) ? "wasm" : is_shared_object(fs::u8path(build_name)) ? "linux-x64" : "");
	bool is_module = build && is_script(fs::u8path(build_name));
	if (is_module && !is_wasm(target)) {
		printf("Library .js can be only for wasm\n");
		return 2;
	}
	bool is_library = is_module || (build && is_library_file(fs::u8path(build_name)));
	bool is_for_linux = target->system == string("Linux");
	if (is_library && !is_module && (is_shared_object(fs::u8path(build_name)) ? !is_for_linux : target != find_target("windows-x64"))) {
		printf(is_shared_object(fs::u8path(build_name)) ? "Library .so can be only for linux-x64 and linux-arm64\n" : "Library .dll can be only for windows-x64\n");
		return 2;
	}
	if (test && (!addresses.empty() || print_memory || !memory_lines.empty() || print_tokens || (build && run))) {
		printf("--test can be used only with one of --build and --run and without --address, --memory and --tokens\n");
		return 2;
	}
	if (check && (build || test || !addresses.empty() || print_memory || !memory_lines.empty())) {
		printf("--check can't be used with --build, --test, --address and --memory\n");
		return 2;
	}
	if (!debug_text.empty() && (!build || !is_debug || test || is_wasm(target))) {
		printf("--debug-text can be used only with --build and --debug for Windows and Linux\n");
		return 2;
	}
	if (!unsaved.empty() && !check) {
		printf("--unsaved can be used only with --check\n");
		return 2;
	}
	if (!addresses.empty()) {
		if (is_debug || print_memory || !memory_lines.empty()) {
			printf("--address is only for exe without --debug and --memory\n");
			return 2;
		}
		build = true;	//everything is the same, only the file isn't written
	}
	if (build && (print_memory || !memory_lines.empty())) {
		printf("--memory can't be used with --build\n");
		return 2;
	}
	if (file_name == NULL || (without_console && !build)) {
		print_help();
		return 2;
	}

	if (test && file_name != NULL && (build || run)) {
		int code = 2;
		if (!run_tests_first(arguments, first_argument, build, &code)) printf("Tests can't be started\n");
		if (code != 0) return code;
		test = false;
	}
	if (test) {
		build = true;
		target = find_target("");
	}
	if (build && first_argument < argc) {
		printf("Options must be before the file and arguments of the program are used when the exe is started\n");
		return 2;
	}

	auto path = Utils::find_file(fs::path(file_name)); //arguments are in system encoding
	string code;
	if (path.empty() && !checked_text.empty()) path = fs::path(file_name);	//it isn't saved yet, but imports are next to it
	else if (path.empty() || !Utils::load_file(path, code)) {
		printf("File '%s' can't be opened\n", file_name);
		return 2;
	}

	if (!checked_text.empty() && !Utils::load_file(fs::path(checked_text), code)) {
		printf("File '%s' can't be opened\n", fs::path(checked_text).u8string().c_str());
		return 2;
	}

	map<string, string> unsaved_texts;
	for (auto& it : unsaved) {
		size_t middle = it.rfind(L'=');
		if (middle == wstring::npos) {
			printf("Use --unsaved=lib.pyr=other.txt\n");
			return 2;
		}
		error_code error;
		auto file = fs::weakly_canonical(fs::absolute(fs::path(it.substr(0, middle)), error), error);	//new file doesn't have to be saved yet
		auto other = fs::path(it.substr(middle + 1));
		string text;
		if (error || !Utils::load_file(other, text)) {
			printf("File '%s' can't be opened\n", (error ? fs::path(it.substr(0, middle)) : other).u8string().c_str());
			return 2;
		}
		unsaved_texts[file.u8string()] = text;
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
	interpret.is_debug = !build || is_debug || test;
	interpret.is_testing = test;
	interpret.is_checking = check;
	interpret.unsaved = unsaved_texts;
	if (is_library && !test) interpret.library_name = fs::u8path(build_name).stem().u8string();
	bool with_variables = build && is_debug && !optimize && !test;
	if (with_variables) builder.show_variables();
	if (!use_checks) builder.disable_checks();
	if (print_memory) builder.print_memory_at_end();
	for (int line : memory_lines) builder.print_memory_on_line(line);
	compilation.compile(path, prelude, print_tokens);

	if (interpret.isError()) {
		printf("\nCan't run because error occured\n");
		return 1;
	}

	if (check) return 0;		//#run isn't run either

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
			local->interpret.is_debug = interpret.is_debug;
			local->interpret.library_name = interpret.library_name;
			if (with_variables) local->builder.show_variables();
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

	program->follows_variables = build && is_debug && optimize && !test && !is_wasm(target);
	//Memory is printed with all variables, optimizer would remove some of them
	if (optimize && !with_memory) BytecodeOptimizer(*program, interpret.pointer_size, interpret.target != NULL, is_wasm(target)).optimize();

	program->types = &type_resolver;
	program->debug_text = debug_text.u8string();

	double compile_time = miliseconds_since(start);
	if (print_bytecode) BytecodeDebuger(*program, &type_resolver).debug();
	if ((build || !addresses.empty()) && is_wasm(target) && !test) {
		if (!WasmGenerator(*program).check(&interpret)) {
			printf("\nCan't run because error occured\n");
			return 1;
		}
	}
	if (!addresses.empty()) {
		NativeImage image;
		if (is_wasm(target)) {
			WasmGenerator generator(*program);
			generator.generate();
			image = generator.get_image();
		}
		else image = target->generate(*program, false);
		bool is_found = true;
		for (auto address : addresses) is_found &= print_address(*program, image, address);
		return is_found ? 0 : 1;
	}
	if (test) return run_tests(*program, test_names, only_failed);
	if (build) {
		int code = build_exe(*program, target, path, build_name, without_console);
		if (print_time && code == 0) printf("\n--------------------\nTokens: %d\nCompilation: %s\n", (int)lexer.token_count(), time_text(miliseconds_since(start)).c_str());
		return code;
	}

	auto print_times = [&]() {
		printf("\n\n--------------------\nTokens: %d\nCompilation: %s\nRun: %s\n",
			(int)lexer.token_count(), time_text(compile_time).c_str(), time_text(miliseconds_since(start)).c_str());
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
