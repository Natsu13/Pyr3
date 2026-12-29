#include "Target.h"
#include "NativeGenerator.h"
#include "PeWriter.h"
#include "ElfWriter.h"
#include "WasmGenerator.h"
#include "Utils.h"

static NativeImage generate_windows_x64(const Program& program, bool is_direct_run) { return NativeGenerator(program, X64_WINDOWS, is_direct_run).generate(); }
static NativeImage generate_linux_x64(const Program& program, bool is_direct_run) { return NativeGenerator(program, X64_LINUX, is_direct_run).generate(); }
static NativeImage generate_linux_arm64(const Program& program, bool is_direct_run) { return NativeGenerator(program, ARM64_LINUX, is_direct_run).generate(); }

static bool build_windows_x64(const Program& program, const fs::path& file, bool without_console) {
	auto image = generate_windows_x64(program, false);
	if (!program.is_debug || program.is_testing) return PeWriter().write(image, file, without_console, NULL);
	PdbWriter pdb(program, image);
	return PeWriter().write(image, file, without_console, &pdb);
}

static bool build_linux(const Program& program, const NativeImage& image, const fs::path& file) {
	if (!program.is_debug || program.is_testing) return ElfWriter().write(image, file, NULL);
	DwarfWriter dwarf(program, image);
	return ElfWriter().write(image, file, &dwarf);
}

static bool build_linux_x64(const Program& program, const fs::path& file, bool) { return build_linux(program, generate_linux_x64(program, false), file); }
static bool build_linux_arm64(const Program& program, const fs::path& file, bool) { return build_linux(program, generate_linux_arm64(program, false), file); }

bool is_page(const fs::path& file) { return _stricmp(file.extension().u8string().c_str(), ".html") == 0; }

bool is_library_file(const fs::path& file) { return _stricmp(file.extension().u8string().c_str(), ".dll") == 0; }

static string base64(const string& bytes) {
	const char* letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	string result;
	for (size_t i = 0; i < bytes.size(); i += 3) {
		size_t count = min(bytes.size() - i, (size_t)3);
		int value = 0;
		for (size_t q = 0; q < 3; q++) value = value << 8 | (q < count ? (unsigned char)bytes[i + q] : 0);
		for (size_t q = 0; q < 4; q++) result += q <= count ? letters[value >> (18 - q * 6) & 63] : '=';
	}
	return result;
}

static string html_text(const string& text) {
	string result;
	for (char it : text) result += it == '&' ? "&amp;" : it == '<' ? "&lt;" : it == '>' ? "&gt;" : string(1, it);
	return result;
}

//web.html with name of the page, web.js and the program on places {{title}}, {{host}} and {{program}}
static string make_page(const string& title, const string& program) {
	string page, host;
	for (auto& it : { make_pair("web.html", &page), make_pair("web.js", &host) }) {
		if (Utils::load_file(Utils::exe_path() / it.first, *it.second)) continue;
		printf("File '%s' is not next to the compiler\n", it.first);
		exit(2);
	}
	string result;
	size_t from = 0;
	while (true) {
		size_t start = page.find("{{", from);
		size_t end = start == string::npos ? start : page.find("}}", start);
		if (end == string::npos) return result + page.substr(from);
		string name = page.substr(start + 2, end - start - 2);
		result += page.substr(from, start - from) + (name == "title" ? html_text(title) : name == "host" ? host : base64(program));
		from = end + 2;
	}
}

static bool build_wasm(const Program& program, const fs::path& file, bool) {
	string content = WasmGenerator(program).generate();
	if (is_page(file)) content = make_page(file.stem().u8string(), content);
	ofstream output(file, ios::binary | ios::trunc);
	output.write(content.data(), (streamsize)content.size());
	output.close();
	return !output.fail();
}

static const Target targets[] = {
	{ "windows-x64", 8, ".exe", "windows.pyr", "Windows", "X64", "user32", "message_loop", generate_windows_x64, build_windows_x64 },
	{ "linux-x64", 8, "", "linux.pyr", "Linux", "X64", "libc", "finish_libc", generate_linux_x64, build_linux_x64 },
	{ "linux-arm64", 8, "", "linux.pyr", "Linux", "ARM64", "libc", "finish_libc", generate_linux_arm64, build_linux_arm64 },
	{ "wasm", 8, ".wasm", "web.pyr", "Web", "WASM", "none", "finish", NULL, build_wasm },
};

bool is_arm(const Target* target) { return target != NULL && target->processor == string("ARM64"); }

bool is_wasm(const Target* target) { return target != NULL && target->processor == string("WASM"); }

const Target* find_target(const string& name) {
	if (name.empty()) return &targets[0];
	for (auto& target : targets) if (name == target.name) return &target;
	return NULL;
}

string target_names() {
	string names;
	for (auto& target : targets) names += string("  ") + target.name + "\n";
	return names;
}
