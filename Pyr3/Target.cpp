#include "Target.h"
#include "NativeGenerator.h"
#include "PeWriter.h"
#include "ElfWriter.h"
#include "DebugText.h"
#include "WasmGenerator.h"
#include "Utils.h"

static NativeImage generate_windows_x64(const Program& program, bool is_direct_run) { return NativeGenerator(program, X64_WINDOWS, is_direct_run).generate(); }
static NativeImage generate_linux_x64(const Program& program, bool is_direct_run) { return NativeGenerator(program, X64_LINUX, is_direct_run).generate(); }
static NativeImage generate_linux_arm64(const Program& program, bool is_direct_run) { return NativeGenerator(program, ARM64_LINUX, is_direct_run).generate(); }

static bool write_debug_text(const Program& program, const NativeImage& image, size_t code, size_t zero) {
	return program.debug_text.empty() || DebugText(program, image).write(fs::u8path(program.debug_text), code, zero);
}

static bool build_windows_x64(const Program& program, const fs::path& file, bool without_console) {
	auto image = generate_windows_x64(program, false);
	if (!program.is_debug || program.is_testing) return PeWriter().write(image, file, without_console, NULL);
	PdbWriter pdb(program, image);
	PeWriter writer;
	return writer.write(image, file, without_console, &pdb) && write_debug_text(program, image, writer.code_address, writer.zero_address);
}

static bool build_linux(const Program& program, const NativeImage& image, const fs::path& file) {
	if (!program.is_debug || program.is_testing) return ElfWriter().write(image, file, NULL);
	DwarfWriter dwarf(program, image);
	ElfWriter writer;
	return writer.write(image, file, &dwarf) && write_debug_text(program, image, writer.code_address, writer.zero_address);
}

static bool build_linux_x64(const Program& program, const fs::path& file, bool) { return build_linux(program, generate_linux_x64(program, false), file); }
static bool build_linux_arm64(const Program& program, const fs::path& file, bool) { return build_linux(program, generate_linux_arm64(program, false), file); }

bool is_page(const fs::path& file) { return _stricmp(file.extension().u8string().c_str(), ".html") == 0; }

bool is_script(const fs::path& file) { return _stricmp(file.extension().u8string().c_str(), ".js") == 0; }

bool is_shared_object(const fs::path& file) { return _stricmp(file.extension().u8string().c_str(), ".so") == 0; }

bool is_library_file(const fs::path& file) { return is_shared_object(file) || _stricmp(file.extension().u8string().c_str(), ".dll") == 0; }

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

//Files for the page and JavaScript are in the folder web
static string load_template(const char* name) {
	string text;
	if (Utils::load_file(Utils::exe_path() / "web" / name, text)) return text;
	printf("File 'web/%s' is not next to the compiler\n", name);
	exit(2);
}

//Places are {{name}}
static string fill_template(const string& text, const map<string, string>& values) {
	string result;
	size_t from = 0;
	while (true) {
		size_t start = text.find("{{", from);
		size_t end = start == string::npos ? start : text.find("}}", start);
		if (end == string::npos) return result + text.substr(from);
		result += text.substr(from, start - from);
		auto found = values.find(text.substr(start + 2, end - start - 2));
		if (found != values.end()) result += found->second;
		from = end + 2;
	}
}

static bool build_wasm(const Program& program, const fs::path& file, bool) {
	WasmGenerator generator(program);
	string content = generator.generate();
	if (is_page(file)) content = fill_template(load_template("web.html"), {
		{ "title", html_text(file.stem().u8string()) }, { "host", load_template("web.js") + "\n" + load_template("graphics.js") + "\n" + load_template("http.js") + "\n" + load_template("sound.js") + "\n" + load_template("clipboard.js") + "\n" + load_template("gamepad.js") + "\n" + load_template("storage.js") }, { "events", load_template("events.js") }, { "sound", load_template("sound.js") + "\n" + load_template("clipboard.js") + "\n" + load_template("gamepad.js") + "\n" + load_template("storage.js") }, { "program", base64(content) }
	});
	if (is_script(file) && !program.exports.empty()) {
		auto& imports = generator.get_image().imports;
		auto uses = [&](const char* name) { return any_of(imports.begin(), imports.end(), [&](const ForeignProcedure& it) { return it.name == name; }); };
		string modules;
		if (uses("web_window_open")) modules += "export { page as default };\n\n" + load_template("graphics.js") + "\n" + load_template("events.js") + "\n";
		if (uses("web_http_send")) modules += load_template("http.js") + "\n";
		if (uses("web_sound_open")) modules += load_template("sound.js") + "\n";
		if (uses("web_clipboard_write") || uses("web_clipboard_ask")) modules += load_template("clipboard.js") + "\n";
		if (uses("web_gamepad_read")) modules += load_template("gamepad.js") + "\n";
		if (uses("web_storage_size") || uses("web_storage_write") || uses("web_storage_remove")) modules += load_template("storage.js") + "\n";
		content = fill_template(load_template("library.js"), { { "program", base64(content) }, { "procedures", program.header }, { "modules", modules } });
	}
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
