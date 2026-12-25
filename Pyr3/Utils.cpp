#include "Utils.h"

fs::path Utils::exe_file() {
	vector<wchar_t> buffer(32768);
	GetModuleFileNameW(NULL, buffer.data(), (DWORD)buffer.size());
	return fs::path(buffer.data());
}

fs::path Utils::exe_path() {
	return exe_file().parent_path();
}

fs::path Utils::find_file(const fs::path& file) {
	error_code error;
	if (fs::is_regular_file(file, error)) return file;
	if (fs::is_regular_file(exe_path() / file, error)) return exe_path() / file;
	return fs::path();
}

bool Utils::load_file(const fs::path& path, string& content) {
	ifstream file(path, ios::binary);
	if (!file) return false;
	content.assign(istreambuf_iterator<char>(file), istreambuf_iterator<char>());
	return !file.bad();
}

string Utils::quote(const char* text, size_t count, size_t limit) {
	string output = "\"";
	for (size_t i = 0; i < count && i < limit; i++) {
		if (text[i] == '\n') output += "\\n";
		else if (text[i] == '\r') output += "\\r";
		else if (text[i] == '\t') output += "\\t";
		else if (text[i] == '"') output += "\\\"";
		else output += text[i];
	}
	return output + (count > limit ? "...\"" : "\"");
}
