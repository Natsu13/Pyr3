#include "DirectiveResolver.h"
#include "Lexer.h"
#include "Parser.h"
#include "Utils.h"
#include "Target.h"
#include "CodeManager.h"

DirectiveResolver::DirectiveResolver(Interpret* interpret) {
	this->interpret = interpret;
}

static fs::path full_path(const fs::path& path) {
	if (path.empty()) return path;
	error_code error;
	return fs::weakly_canonical(fs::absolute(path, error), error);	//with --unsaved the file doesn't have to exist
}

//Module testing is searched next to it and it isn't shown in errors
static fs::path tests_file() { return Utils::exe_path() / "modules" / "tests"; }

vector<AST_Block*> DirectiveResolver::resolve(AST_Block* main_block, const fs::path& main_file, const fs::path& prelude_file) {
	program = main_block;
	main_block->scope = load_prelude(prelude_file);

	if (interpret->is_testing) parse(tests_file(), "__testing :: #import \"testing\";", main_block);
	auto path = full_path(main_file);
	imported[main_block].insert(path);
	modules.push_back({ path, set_params(main_block, NULL), main_block });
	modules.push_back({ full_path(prelude_file), "prelude", prelude }); //arguments are different from any import, so it can be imported as normal file too
	resolve_block(prelude);
	if (!program_used) interpret->fail(prelude->token, "Prelude must contain 'program :: #program;' and run it from procedure start");
	resolve_block(main_block);
	auto runtime = load_runtime();
	modules.push_back({ fs::path(), "runtime", runtime });
	for (auto it : runtime_uses) it->module = runtime;

	vector<AST_Block*> blocks;
	for (auto& module : modules) blocks.push_back(module.block);
	return blocks;
}

//Code outside of procedures doesn't run there, only values of variables are made
void DirectiveResolver::add_tests() {
	vector<AST_Expression*> list;
	map<string, Token*> names;
	vector<AST_Declaration*> tests;
	string code = "main :: () { __testing.start();";
	for (auto it : program->expressions) {
		bool is_declaration = it->type == AST_DECLARATION;
		if (!is_declaration && it->type != AST_OPERATOR && it->type != AST_STORED) continue;
		if (is_declaration && ((AST_Declaration*)it)->param_list == NULL && ((AST_Declaration*)it)->ident->name->value == "main") continue;
		list.push_back(it);
		if (!is_declaration || !(it->flags & AST_DECLARATION_FLAG_TEST)) continue;

		tests.push_back((AST_Declaration*)it);
		auto& name = it->token->value;
		if (!names.insert({ name, it->token }).second) interpret->report_error(it->token, "Test '%s' is already defined", name.c_str());
		code += " __testing.run(\"";
		for (char letter : name) {
			if (letter == '\n') code += "\\n";
			else if (letter == '\r') code += "\\r";
			else if (letter == '\t') code += "\\t";
			else if (letter == 0) code += "\\0";
			else code += letter == '"' || letter == '\\' ? string("\\") + letter : string(1, letter);
		}
		code += "\") { " + ((AST_Declaration*)it)->ident->name->value + "(); }";
	}
	program->expressions.swap(list);
	parse(tests_file(), code + " __testing.finish(); }", program);

	//Arguments from #test "name" (check_memory = true) { } are given to run, wrong ones are reported on the name of the test
	auto main = (AST_Procedure*)((AST_Declaration*)program->expressions.back())->value;
	for (size_t i = 0; i < tests.size(); i++) {
		auto call = ((AST_BlockCall*)((AST_Block*)main->body)->expressions[i + 1])->call;
		Token* name = ((AST_Ident*)((AST_Binary*)call->left)->right)->name;
		call->token = tests[i]->token;
		*name = *tests[i]->token;
		name->value = "run";
		auto given = (AST_Unary*)tests[i]->test_call;
		if (given == NULL) continue;
		for (auto it : given->arguments->expressions) call->arguments->expressions.push_back(it);
		call->names = given->names;
	}
	program->index.reset();
}

//Program can be only code outside of procedures, but prelude always calls main
void DirectiveResolver::add_empty_main() {
	bool has_code = false;
	for (auto it : program->expressions) {
		if (it->type == AST_DECLARATION) {
			if (((AST_Declaration*)it)->param_list == NULL && ((AST_Declaration*)it)->ident->name->value == "main") return;
			if (it->flags & AST_DECLARATION_FLAG_CONSTANT) continue;
		}
		if (it->type != AST_OPERATOR && it->type != AST_STORED) has_code = true;
	}
	if (!has_code && interpret->library_name.empty() && !interpret->is_checking) interpret->fail(NULL, "Procedure main not found");

	Lexer lexer(interpret, program->token->file_name, "main :: () { }");
	lexer.lex();
	auto block = Parser(interpret, &lexer).parse();
	block->expressions[0]->scope = program;
	program->expressions.push_back(block->expressions[0]);
}

//Print, malloc and others from prelude use procedures from this file
AST_Block* DirectiveResolver::load_runtime() {
	if (interpret->target == NULL) return parse("builtins", CodeManager::debug_runtime(), NULL);
	string name = interpret->target->runtime;
	string code;
	auto path = Utils::exe_path() / name;
	if (!Utils::load_file(path, code)) interpret->fail(NULL, "File '%s' must be next to Pyr3.exe", name.c_str());
	auto runtime = parse(path, code, NULL);
	set_params(runtime, NULL);
	resolve_block(runtime);
	return runtime;
}

//Things which can be used everywhere
AST_Block* DirectiveResolver::load_prelude(const fs::path& path) {
	string code = path.empty() ? CodeManager::default_prelude() : "";
	if (!path.empty() && !Utils::load_file(path, code)) interpret->fail(NULL, "File '%s' can't be opened", path.u8string().c_str());

	prelude = parse(path.empty() ? fs::path("builtins") : path, code, NULL);
	set_params(prelude, NULL);
	CodeManager(interpret).add_builtins(prelude);
	return prelude;
}

void DirectiveResolver::resolve_block(AST_Block* block) {
	vector<AST_Expression*> result;
	vector<AST_Expression*> expressions;
	expressions.swap(block->expressions);

	for (auto it : expressions) {
		if (it->type == AST_DIRECTIVE) { //content of the imported file is placed where the #import was
			import_content((AST_Directive*)it, block);
			result.insert(result.end(), block->expressions.begin(), block->expressions.end());
			block->expressions.clear();
			continue;
		}

		if (it->type == AST_DECLARATION) {
			auto value = ((AST_Declaration*)it)->value;
			if (value != NULL && value->type == AST_DIRECTIVE) {
				auto directive = (AST_Directive*)value;
				if (directive->directive_type == AST_DIRECTIVE_TYPE_IMPORT) import_module(directive);
				else if (directive->directive_type == AST_DIRECTIVE_TYPE_RUNTIME) {
					if (block != prelude) interpret->fail(directive->token, "#runtime can be used only in prelude");
					runtime_uses.push_back(directive);
				}
				else {
					if (block != prelude) interpret->fail(directive->token, "#program can be used only in prelude");
					directive->module = program;
					program_used = true;
				}
			}
		}
		result.push_back(it);
	}

	block->expressions.swap(result);
	block->index.reset();
}

// #import "math";
void DirectiveResolver::import_content(AST_Directive* directive, AST_Block* block) {
	auto path = find_import(directive);
	if (!imported[block].insert(full_path(path)).second) {
		if (!directive->arguments.empty())
			interpret->fail(directive->token, "File '%s' is already imported here, use 'name :: #import' for different arguments",
				path.filename().u8string().c_str());
		return;
	}

	parse(path, load(directive, path), block);
	set_params(block, directive);
	resolve_block(block);
}

// math :: #import "math";
void DirectiveResolver::import_module(AST_Directive* directive) {
	auto path = find_import(directive);
	auto block = parse(path, load(directive, path), NULL);
	auto arguments = set_params(block, directive);
	path = full_path(path);

	for (auto& module : modules) {
		if (module.path == path && module.arguments == arguments) {
			directive->module = module.block;
			return;
		}
	}
	if (modules.size() >= 1000) interpret->fail(directive->token, "Too many imports with different arguments");

	directive->module = block;
	imported[block].insert(path);
	modules.push_back({ path, arguments, block });
	resolve_block(block);
}

//Changes params in just parsed file to constants. Returns text which is same for same arguments
string DirectiveResolver::set_params(AST_Block* block, AST_Directive* directive) {
	string key;
	set<AST_Declaration*> used;

	for (auto it : block->expressions) {
		if (!(it->type == AST_DECLARATION && (it->flags & AST_DECLARATION_FLAG_PARAM))) continue;
		auto param = (AST_Declaration*)it;
		auto& name = param->ident->name->value;

		bool is_default = true;
		if (directive != NULL) {
			for (auto argument : directive->arguments) {
				if (argument->ident->name->value != name) continue;
				if (!is_default) interpret->fail(argument->token, "Argument '%s' is already used", name.c_str());
				param->value = argument->value;
				if (param->value->type == AST_PROCEDURE) ((AST_Procedure*)param->value)->name = param->ident->name;
				is_default = false;
				used.insert(argument);
			}
		}
		if (param->value == NULL)
			interpret->fail(directive != NULL ? directive->token : param->token, "Param '%s' must have value", name.c_str());

		key += name + "=" + argument_key(param->value, is_default) + ";";
	}

	if (directive != NULL) {
		for (auto argument : directive->arguments) {
			if (!used.count(argument))
				interpret->fail(argument->token, "Imported file has no param '%s'", argument->ident->name->value.c_str());
		}
	}
	return key;
}

string DirectiveResolver::argument_key(AST_Expression* value, bool is_default) {
	bool is_minus = value->type == AST_UNARYOP && ((AST_Unary*)value)->operation == UNOP_MINUS;
	auto literal = (AST_Literal*)(is_minus ? ((AST_Unary*)value)->left : value);

	if (literal->type == AST_LITERAL) {
		string text = is_minus ? "-" : "";
		switch (literal->value_type) {
		case LITERAL_STRING: //length, so text can't look like next param
			return "string" + to_string(literal->string_value.size()) + ":" + literal->string_value;
		case LITERAL_FLOAT: {
			char number[40];
			snprintf(number, sizeof(number), "float%.17g", literal->float_value);
			return text + number;
		}
		case LITERAL_BOOL:	return text + "bool" + to_string(literal->integer_value);
		case LITERAL_CHAR:	return text + "char" + to_string(literal->integer_value);
		}
		return text + to_string(literal->integer_value);
	}
	if (is_default) return "default";
	if (value->type == AST_UNARYOP && ((AST_Unary*)value)->operation == UNOP_DEF) return "*" + argument_key(((AST_Unary*)value)->left, false);
	if (value->type == AST_TYPE && ((AST_Type*)value)->kind == AST_TYPE_DEFINITION)
		return "type" + to_string(((AST_Type_Definition*)value)->internal_type);
	return "expression" + to_string((uintptr_t)value); //value is not known yet, so it's always new module
}

string DirectiveResolver::load(AST_Directive* directive, const fs::path& path) {
	if (!interpret->unsaved.empty()) {
		auto text = interpret->unsaved.find(full_path(path).u8string());
		if (text != interpret->unsaved.end()) return text->second;
	}
	string code;
	if (!Utils::load_file(path, code))
		interpret->fail(directive->value0->token, "File '%s' can't be opened", path.filename().u8string().c_str());
	return code;
}

AST_Block* DirectiveResolver::parse(const fs::path& path, const string& code, AST_Block* block) {
	Lexer lexer(interpret, path.u8string(), code);
	lexer.lex();
	bool is_new = block == NULL;
	block = Parser(interpret, &lexer).parse(block);
	if (is_new) block->scope = prelude;
	return block;
}

//Next to the file with #import, then in same places as the main file and then in folder with modules. Extension .pyr is optional
fs::path DirectiveResolver::find_import(AST_Directive* directive) {
	auto& name = ((AST_Literal*)directive->value0)->string_value;
	auto folder = fs::u8path(directive->token->file_name).parent_path();
	error_code error;

	for (auto& file : { fs::u8path(name), fs::u8path(name + ".pyr") }) {
		if (fs::is_regular_file(folder / file, error)) return folder / file;
		if (!interpret->unsaved.empty() && interpret->unsaved.count(full_path(folder / file).u8string())) return folder / file;
		auto path = Utils::find_file(file);
		if (!path.empty()) return path;
		path = Utils::exe_path() / "modules" / file;
		if (fs::is_regular_file(path, error)) return path;
	}
	interpret->fail(directive->value0->token, "File '%s' for import not found", name.c_str());
}
