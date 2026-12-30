#pragma once
#include "DwarfWriter.h"

//Writes executable file for 64 bit Linux, with exports it is library .so
class ElfWriter {
private:
	size_t slots = 0;	//offset in data, system writes addresses of foreign procedures there
	size_t symbols = 0, relocations = 0, hash = 0, text = 0, text_size = 0, table = 0;	//other tables there, in this order

	void add_dynamic(const NativeImage& image, string& data, size_t code_address, size_t data_address, size_t& interpreter, size_t& interpreter_size);
	void add_sections(string& content, DwarfWriter* dwarf, bool is_library, const size_t* addresses, size_t code_size, size_t data_offset, size_t data_size, size_t zero_size);
public:
	size_t code_address = 0, zero_address = 0;	//known behind write
	bool write(NativeImage image, const fs::path& file, DwarfWriter* dwarf);	//NULL without informations for debugger
};
