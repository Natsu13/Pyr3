#pragma once
#include "NativeImage.h"

//Platform for which can be exe built. Next platform needs only next line in Target.cpp:
//file with runtime in Pyr3 and function which changes bytecode to file
struct Target {
	const char* name;
	int pointer_size;
	const char* extension;
	const char* runtime;	//file next to Pyr3.exe
	const char* system;		//value of constant OS, name from enum System in prelude.pyr
	const char* processor;	//value of constant ARCH, name from enum Processor
	const char* library;	//when the program uses this library, procedure from runtime is called at the end
	const char* library_end;
	NativeImage (*generate)(const Program& program, bool is_direct_run);	//NULL for WebAssembly
	bool (*build)(const Program& program, const fs::path& file, bool without_console); //false when file can't be written
};

bool is_arm(const Target* target);
bool is_wasm(const Target* target);
bool is_page(const fs::path& file);		//game.html is page with the program in WebAssembly inside
bool is_script(const fs::path& file);	//geometry.js is module for JavaScript with procedures with #export
bool is_library_file(const fs::path& file);	//geometry.dll or geometry.so is the same for C
bool is_shared_object(const fs::path& file);
const Target* find_target(const string& name);	//the first one for empty name, NULL when not exists
string target_names();
