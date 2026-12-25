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
	{ "System", "System :: enum { Windows; Linux; }" },
	{ "Windows", "Windows :: System.Windows;" },
	{ "Linux", "Linux :: System.Linux;" },
};

const char* CodeManager::default_prelude() {
	return "program :: #program; start :: () { program.main(); }";
}

//Runtime for --memory, BytecodeRunner does it itself, so it knows about all the memory
const char* CodeManager::debug_runtime() {
	return "print :: (value: $T) #intrinsic; fail_here :: (message: string) #intrinsic;"
		"allocate :: (size: s64) -> ptr #intrinsic; release :: (address: ptr) #intrinsic;";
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
	if (!declared.count("FIRST_ARGUMENT")) code += "FIRST_ARGUMENT :: " + to_string(interpret->first_argument) + ";";
	if (!declared.count("IS_DIRECT_RUN")) code += string("IS_DIRECT_RUN :: ") + (interpret->is_direct_run ? "true;" : "false;");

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
