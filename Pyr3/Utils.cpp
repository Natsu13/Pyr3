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

//Windows has only one text, so the program must find there the same arguments
static wstring quote_argument(const wstring& argument) {
	wstring result = L"\"";
	size_t backslashes = 0;
	for (wchar_t letter : argument) {
		if (letter == L'\\') backslashes++;
		else {
			if (letter == L'"') result.append(backslashes + 1, L'\\'); //every backslash before quote must be there twice
			backslashes = 0;
		}
		result += letter;
	}
	return result.append(backslashes, L'\\') + L"\"";
}

bool Utils::run_program(const vector<wstring>& arguments, int* code) {
	fflush(stdout);
	wstring command;
	for (auto& it : arguments) command += (command.empty() ? L"" : L" ") + quote_argument(it);
	STARTUPINFOW info = {};
	info.cb = sizeof(info);
	PROCESS_INFORMATION process;
	if (!CreateProcessW(NULL, &command[0], NULL, NULL, TRUE, 0, NULL, NULL, &info, &process)) return false;
	CloseHandle(process.hThread);
	WaitForSingleObject(process.hProcess, INFINITE);
	DWORD result = 1;
	GetExitCodeProcess(process.hProcess, &result);
	CloseHandle(process.hProcess);
	*code = (int)result;
	return true;
}

bool Utils::load_file(const fs::path& path, string& content) {
	ifstream file(path, ios::binary);
	if (!file) return false;
	content.assign(istreambuf_iterator<char>(file), istreambuf_iterator<char>());
	return !file.bad();
}

string Utils::letter(unsigned int code) {
	if (code < 0x80) return string(1, (char)code);
	if (code < 0x800) return { (char)(0xC0 | code >> 6), (char)(0x80 | (code & 63)) };
	if (code < 0x10000) return { (char)(0xE0 | code >> 12), (char)(0x80 | (code >> 6 & 63)), (char)(0x80 | (code & 63)) };
	if (code > 0x10FFFF) return letter(0xFFFD);
	return { (char)(0xF0 | code >> 18), (char)(0x80 | (code >> 12 & 63)), (char)(0x80 | (code >> 6 & 63)), (char)(0x80 | (code & 63)) };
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
