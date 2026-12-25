#pragma once
#include "NativeImage.h"

//Runs machine code directly in memory of the compiler, no exe is created
class NativeRunner {
private:
	NativeImage image;
	const StringValue** current_place = NULL;	//where was the last foreign procedure called

	uint64_t get_foreign(size_t index);
public:
	NativeRunner(NativeImage image) : image(move(image)) {}
	//The program ends the whole process, on_exit is called before it when there was no error
	[[noreturn]] void run(function<void()> on_exit);

	[[noreturn]] void error(const string& message);
	[[noreturn]] void report_missing(size_t index);
};
