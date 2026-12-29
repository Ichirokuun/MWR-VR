#pragma once
#include <filesystem>
#include <string>
#include <vector>

// Loads one mod made for h1-mod's single player: overlord.exe -mod mods/<name>.
// Without "-mod" nothing is hooked, patched or allocated.
namespace mod_loader
{
	bool active();
	const std::string& mod_name();
	// Search order: the mod's language folder, then the mod folder ("mods/<name>").
	std::vector<std::filesystem::path> roots();
	bool read_file(const std::string& relative, std::string* data);
}
