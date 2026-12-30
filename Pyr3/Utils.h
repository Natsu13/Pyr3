#pragma once

#include "Headers.h"

class Utils
{
public:
	static fs::path exe_file();
	static fs::path exe_path();	//folder with the exe
	static fs::path find_file(const fs::path& file);	//in current folder or next to the exe, empty when not exists
	static string letter(unsigned int code); //in UTF-8
	static string quote(const char* text, size_t count, size_t limit); //for debugers
	static bool run_program(const vector<wstring>& arguments, int* code);	//the first one is the program, it uses the same console
	static bool load_file(const fs::path& path, string& content);
};
