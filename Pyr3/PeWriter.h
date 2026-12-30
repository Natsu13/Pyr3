#pragma once
#include "NativeImage.h"
#include "PdbWriter.h"

//Writes exe for 64 bit Windows
class PeWriter {
private:
	struct Part {
		const char* name;
		unsigned long flags;
		string content;
		size_t size;	//in memory
		size_t address;
	};
	vector<Part> parts;

	size_t next_address();
	Part& add_part(const char* name, unsigned long flags, const string& content, size_t size);
	string imports(const NativeImage& image, size_t address, vector<size_t>& functions);
	string exports(const NativeImage& image, size_t code_address, size_t address, const string& name);
	static string unwind_info(const NativeFunction& function);
public:
	//geometry.lib for the linker of C++, it says that the procedures are in geometry.dll
	static string import_library(const vector<string>& procedures, const string& library);
	//Windows needs it for errors, both addresses are from the start of the image
	static string function_table(const NativeImage& image, size_t code_address, size_t table_address);
	//With pdb is written also the file for debugger, it has the same name
	size_t code_address = 0, zero_address = 0;	//known behind write, from the start of the exe
	bool write(const NativeImage& image, const fs::path& file, bool without_console, PdbWriter* pdb);
};
