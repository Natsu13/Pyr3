#pragma once
#include "DwarfWriter.h"

//Writes executable file for 64 bit Linux
class ElfWriter {
private:
	size_t slots = 0;	//offset in data, system writes addresses of foreign procedures there
	size_t add_dynamic(const NativeImage& image, string& data, size_t data_address, size_t& interpreter, size_t& interpreter_size);
public:
	bool write(NativeImage image, const fs::path& file, DwarfWriter* dwarf);	//NULL without informations for debugger
};
