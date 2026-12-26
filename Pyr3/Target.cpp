#include "Target.h"
#include "X64Generator.h"
#include "PeWriter.h"
#include "ElfWriter.h"

static NativeImage generate_windows_x64(const Program& program, bool is_direct_run) { return X64Generator(program, X64_WINDOWS, is_direct_run).generate(); }
static NativeImage generate_linux_x64(const Program& program, bool is_direct_run) { return X64Generator(program, X64_LINUX, is_direct_run).generate(); }

static bool build_windows_x64(const Program& program, const fs::path& file, bool without_console) {
	auto image = generate_windows_x64(program, false);
	if (!program.is_debug || program.is_testing) return PeWriter().write(image, file, without_console, NULL);
	PdbWriter pdb(program, image);
	return PeWriter().write(image, file, without_console, &pdb);
}

static bool build_linux_x64(const Program& program, const fs::path& file, bool) {
	auto image = generate_linux_x64(program, false);
	if (!program.is_debug || program.is_testing) return ElfWriter().write(image, file, NULL);
	DwarfWriter dwarf(program, image);
	return ElfWriter().write(image, file, &dwarf);
}

static const Target targets[] = {
	{ "windows-x64", 8, ".exe", "windows.pyr", "Windows", "user32", "message_loop", generate_windows_x64, build_windows_x64 },
	{ "linux-x64", 8, "", "linux.pyr", "Linux", "libc", "finish_libc", generate_linux_x64, build_linux_x64 },
};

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
