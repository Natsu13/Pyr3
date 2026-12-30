#pragma once
#include "NativeImage.h"

//What is the same in every file for debugger: lines and variables of procedures. The same is in compiler/debug.pyr
class DebugWriter {
protected:
	struct Line {
		size_t position;	//from the start of the function
		int file;
		int row;
		bool is_error;		//breakpoint isn't placed here
	};
	struct Function {
		const NativeFunction* native;
		string name;
		bool is_ours;		//not from library
		int body;			//first statement, parameters are ready
		AST_Procedure* procedure = NULL;	//only for ours
		vector<Line> lines;
		vector<NativeVariable> parameters;
		vector<NativeVariable> variables;	//sorted by position, the longest first
	};

	const Program& program;
	const NativeImage& image;
	vector<string> files;				//full paths
	vector<Function> functions;

	DebugWriter(const Program& program, const NativeImage& image);
	bool is_library(Token* token) const;
private:
	map<string, int> file_indexes;		//by name in token
	int file_index(Token* token);
	void add_function(const NativeFunction& native, size_t& place);
};
