#pragma once
#include <algorithm>
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Portable rules of the mod loader: which folder "-mod" names, where its files are
// looked up and which scripts a mod may replace. No game or Windows types.
namespace mod_loader
{
	inline std::string lower(std::string_view text)
	{
		std::string result(text);
		for (auto& c : result) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
		return result;
	}

	// "mods/gfl", "mods\gfl\" and "gfl" all select the folder mods/gfl. Anything
	// that could leave the mods folder is rejected.
	inline std::optional<std::string> parse_name(std::string_view value)
	{
		std::string path(value);
		std::replace(path.begin(), path.end(), '\\', '/');
		while (path.starts_with("./")) path.erase(0, 2);
		while (path.ends_with('/')) path.pop_back();
		if (lower(path).starts_with("mods/")) path.erase(0, 5);
		if (path.empty() || path.size() > 64 || lower(path) == "mods") return {};
		if (path.back() == '.' || path.back() == ' ' || path.front() == ' ') return {}; // Also "." and "..".
		for (const auto c : path)
			if (static_cast<unsigned char>(c) < 0x20 || std::string_view("/:*?\"<>|").find(c) != std::string_view::npos) return {};
		return path;
	}

	inline bool safe_relative(std::string_view path)
	{
		return !path.empty() && path.front() != '/' && path.front() != '\\' &&
			path.find(':') == std::string_view::npos && path.find("..") == std::string_view::npos;
	}

	// The first root that has the file wins; callers put the language folder first.
	inline std::optional<std::filesystem::path> find_file(const std::vector<std::filesystem::path>& roots, std::string_view relative)
	{
		if (!safe_relative(relative)) return {};
		std::error_code error;
		for (const auto& root : roots)
		{
			auto path = root / std::filesystem::path(relative);
			if (std::filesystem::is_regular_file(path, error)) return path;
		}
		return {};
	}

	// Fastfiles and image paks lie in the mod folder or its zone folder. The game asks
	// for localized files without their folder, so that is tried as well.
	inline std::optional<std::filesystem::path> find_zone_file(const std::vector<std::filesystem::path>& roots,
		const std::string& name, const std::string& language)
	{
		const auto file = lower(name);
		if (!file.ends_with(".ff") && !file.ends_with(".pak")) return {};
		for (const auto& candidate : {name, "zone/" + name, language + "/" + name, "zone/" + language + "/" + name})
			if (auto path = find_file(roots, candidate)) return path;
		return {};
	}

	// These names belong to the mod: a stray copy elsewhere must not be loaded instead.
	inline bool is_mod_zone_file(std::string_view name)
	{
		const auto file = lower(name);
		constexpr std::array<std::string_view, 4> names{"mod.ff", "mod.pak", "mod_pre_gfx.ff", "mod_pre_gfx.pak"};
		return std::find(names.begin(), names.end(), file) != names.end();
	}

	// A copy for one map wins over the general one.
	inline std::vector<std::string> script_sources(const std::string& map, const std::string& script)
	{
		std::vector<std::string> result;
		if (!map.empty()) result.push_back(map + "/" + script + ".gsc");
		result.push_back(script + ".gsc");
		return result;
	}

	// Stock zones carry leftover source files of some effect, fog and art scripts next
	// to the compiled script. The compiled script is the one the game uses (h1-mod).
	inline bool is_development_source(std::string_view script)
	{
		return (script.starts_with("maps/createfx") || script.starts_with("maps/createart") || script.starts_with("maps/mp")) &&
			(script.ends_with("_fx") || script.ends_with("_fog") || script.ends_with("_hdr"));
	}
}
