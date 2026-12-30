#pragma once
#include "DebugWriter.h"
#include "PdbTypes.h"

//Writes PDB, from this file Visual Studio knows lines and procedures of the exe. The same is in compiler/pdb.pyr
class PdbWriter : private DebugWriter {
private:
	PdbTypes types;
	vector<string> streams;
	vector<size_t> file_names;			//where are they in names
	string names;						//all paths, name of file with views is the first
	string symbols, lines;				//of module, the whole program is one
	string references;					//list of procedures and global variables
	vector<pair<string, size_t>> globals;	//name and position in references

	void add_globals();
	void add_variable(const NativeVariable& variable, size_t address, bool is_parameter);
	void add_place(const NativePlace& place, int size, size_t address);
	void add_variables(const Function& function, size_t start);
	void add_function(const Function& function);
	void add_lines(const NativeFunction& function, const vector<Line>& added);
	static string views_header();
	string types_stream(const PdbTypes& types, int hash_stream) const;
	string names_stream(const string& text, const vector<size_t>& offsets) const;
	string info_stream(const string& identity) const;
	string module_info(const string& sections) const;
	string hash_table(const vector<pair<string, size_t>>& symbols) const;
	string file_content() const;
public:
	PdbWriter(const Program& program, const NativeImage& image);
	//16 bytes which are in the exe too, so the debugger knows that they belong together
	string identity(const string& code, const string& data) const;
	//sections are headers from the exe
	bool write(const fs::path& file, const string& identity, const string& sections);
};
