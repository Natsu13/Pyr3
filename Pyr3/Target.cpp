#include "Target.h"
#include "NativeGenerator.h"
#include "PeWriter.h"
#include "ElfWriter.h"
#include "WasmGenerator.h"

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

static bool build_wasm(const Program& program, const fs::path& file, bool) {
	string content = WasmGenerator(program).generate();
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
