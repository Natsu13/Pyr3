#include "DebugWriter.h"

//Debugger needs the path which works from any folder
static string full_path(const string& name) {
	HANDLE file = CreateFileW(fs::u8path(name).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
	if (file == INVALID_HANDLE_VALUE) return name;
	vector<wchar_t> buffer(32768);
	DWORD size = GetFinalPathNameByHandleW(file, buffer.data(), (DWORD)buffer.size(), 0);
	CloseHandle(file);
	string path = fs::path(wstring(buffer.data(), size)).u8string();
	if (path.compare(0, 8, "\\\\?\\UNC\\") == 0) return "\\\\" + path.substr(8);
	if (path.compare(0, 4, "\\\\?\\") == 0) return path.substr(4);
	return path;
}

DebugWriter::DebugWriter(const Program& program, const NativeImage& image) : program(program), image(image) {
	size_t place = 0;
	for (auto& function : image.functions) add_function(function, place);
}

bool DebugWriter::is_library(Token* token) const {
	return program.library_files.count(token->file_name) != 0 || program.runtime_files.count(token->file_name) != 0;
}

int DebugWriter::file_index(Token* token) {
	auto found = file_indexes.find(token->file_name);
	if (found != file_indexes.end()) return found->second;
	string path = full_path(token->file_name);
	int index = (int)(find(files.begin(), files.end(), path) - files.begin());
	if (index == (int)files.size()) files.push_back(path);
	return file_indexes[token->file_name] = index;
}

void DebugWriter::add_function(const NativeFunction& native, size_t& place) {
	auto& places = image.places;
	while (place < places.size() && places[place].position < native.start) place++;
	int index = places[place].procedure;
	Function function = { &native, native.start == image.entry ? "entry" : "callback", true, max(native.body, native.prologue_size) };
	if (index >= 0) {
		auto& info = program.procedures[index];
		function.name = info.name.empty() ? "procedure" : info.name;
		function.is_ours = info.procedure == NULL || !is_library(info.procedure->token);
		if (function.is_ours) function.procedure = info.procedure;
		auto& added = function.lines;
		for (bool is_first = true; place < places.size() && places[place].position < native.end; place++, is_first = false) {
			auto& it = places[place];
			Token* token = is_first && info.procedure != NULL ? info.procedure->token : it.token;
			if (token == NULL || (function.is_ours && is_library(token))) continue; //inlined library belongs to our line before it
			Line line = { it.position - native.start, file_index(token), token->row, it.is_error };
			if (!added.empty() && added.back().position == line.position) added.pop_back();
			if (!added.empty() && added.back().file == line.file && added.back().row == line.row && added.back().is_error == line.is_error) continue;
			added.push_back(line);
		}

		size_t number = 0;
		for (auto& it : native.variables) {
			bool is_parameter = number++ < (size_t)info.parameter_count;
			if (it.from >= it.to || it.info->name->value[0] == ' ' || (function.is_ours && is_library(it.info->name))) continue; //hidden ones have space in the name
			if (is_parameter) function.parameters.push_back(it);
			else function.variables.push_back(it);
		}
		stable_sort(function.variables.begin(), function.variables.end(),
			[](const NativeVariable& a, const NativeVariable& b) { return a.from != b.from ? a.from < b.from : a.to > b.to; });
	}
	functions.push_back(function);
}
