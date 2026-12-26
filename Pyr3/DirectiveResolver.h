#pragma once

#include "Interpret.h"

class DirectiveResolver {
private:
	//File imported with its own names, the same file with the same arguments is there only once
	struct Module {
		fs::path path;
		string arguments;
		AST_Block* block;
	};

	Interpret* interpret;
	AST_Block* prelude = NULL;		//it runs the program
	AST_Block* program = NULL;		//block of the main file
	bool program_used = false;
	vector<AST_Directive*> runtime_uses;		//runtime :: #runtime;
	vector<Module> modules;						//the first one is the main file
	map<AST_Block*, set<fs::path>> imported;	//files whose content is in the block

	fs::path find_import(AST_Directive* directive);
	string load(AST_Directive* directive, const fs::path& path);
	AST_Block* parse(const fs::path& path, const string& code, AST_Block* block);
	string set_params(AST_Block* block, AST_Directive* directive);
	string argument_key(AST_Expression* value, bool is_default);

	void resolve_block(AST_Block* block);
	void import_content(AST_Directive* directive, AST_Block* block);
	void import_module(AST_Directive* directive);
	AST_Block* load_runtime();
	AST_Block* load_prelude(const fs::path& path);
public:
	DirectiveResolver(Interpret* interpret);
	//Returns main block and all modules, runtime is the last one. Block with prelude is scope of all of them, path can be empty
	vector<AST_Block*> resolve(AST_Block* main_block, const fs::path& main_file, const fs::path& prelude_file);
	void add_tests();			//main which runs all #test instead of it
	void add_empty_main(); //must be called when #if are already resolved
};
