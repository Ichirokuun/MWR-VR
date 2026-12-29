#include "component/mod_loader/selection.hpp"
#include "game/mwr/profile.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace
{
	namespace fs = std::filesystem;

	void require(const bool value, const std::string& message)
	{
		if (!value) throw std::runtime_error(message);
	}

	void write(const fs::path& path)
	{
		fs::create_directories(path.parent_path());
		std::ofstream(path) << "x";
	}

	void names()
	{
		using mod_loader::parse_name;
		for (const auto* value : {"gfl", "mods/gfl", "mods\\gfl", "MODS/gfl/", "./mods/gfl\\"})
			require(parse_name(value) == "gfl", std::string("accepted: ") + value);
		require(parse_name("mods/My Mod 1.2") == "My Mod 1.2", "spaces and dots inside a name");
		for (const auto* value : {"", "mods", "mods/", "/", ".", "..", "mods/..", "mods/../main", "mods/a/b", "C:\\mods\\gfl",
			"C:gfl", "/mods/gfl", "\\\\host\\gfl", "mods/gfl.", "mods/gfl ", "mods/ gfl", "mods/a*", "mods/a\nb"})
			require(!parse_name(value), std::string("rejected: ") + value);
		require(!parse_name(std::string(65, 'a')), "overlong name rejected");
	}

	void files(const fs::path& area)
	{
		using namespace mod_loader;
		const auto root = area / "mods" / "gfl";
		const std::vector<fs::path> roots{root / "english", root};
		write(root / "maps/_a.gsc");
		write(root / "maps/_b.gsc");
		write(root / "english/maps/_b.gsc");
		write(root / "mod.ff");
		write(root / "zone/other.ff");
		write(root / "zone/english/eng_other.ff");
		write(area / "mods/secret.gsc");

		require(find_file(roots, "maps/_a.gsc") == root / "maps/_a.gsc", "general file");
		require(find_file(roots, "maps/_b.gsc") == root / "english/maps/_b.gsc", "language folder wins");
		require(!find_file(roots, "maps/_c.gsc") && !find_file(roots, "maps"), "missing files and folders");
		require(!find_file(roots, "../secret.gsc") && !find_file(roots, "") && !find_file(roots, "/etc/passwd") &&
			!find_file(roots, "C:/x"), "stays in the mod");
		require(!find_file({}, "maps/_a.gsc"), "no mod, no files");

		require(find_zone_file(roots, "mod.ff", "english") == root / "mod.ff", "zone in the mod folder");
		require(find_zone_file(roots, "other.ff", "english") == root / "zone/other.ff", "zone folder");
		require(find_zone_file(roots, "eng_other.ff", "english") == root / "zone/english/eng_other.ff", "localized zone");
		require(!find_zone_file(roots, "maps/_a.gsc", "english"), "only zones and paks");
		require(is_mod_zone_file("mod.ff") && is_mod_zone_file("Mod.PAK") && !is_mod_zone_file("common.ff") &&
			!is_mod_zone_file("eng_mod.ff"), "names reserved for the mod");
	}

	void scripts()
	{
		using namespace mod_loader;
		require(script_sources("killhouse", "maps/_load") ==
			std::vector<std::string>{"killhouse/maps/_load.gsc", "maps/_load.gsc"}, "map copy first");
		require(script_sources("", "maps/_load") == std::vector<std::string>{"maps/_load.gsc"}, "no map yet");
		require(is_development_source("maps/createfx/killhouse_fx") && is_development_source("maps/createart/killhouse_fog"), "leftover sources");
		require(!is_development_source("maps/killhouse_fx") && !is_development_source("character/character_sas"), "ordinary scripts");
	}

	void checkpoints(const fs::path& area)
	{
		using namespace game::mwr::profile;
		const auto profile = area / "profile/players2";
		const auto folder = area / "profile/mods/gfl";
		const auto map = [&](const fs::path& name) { return separate_checkpoint(redirect("players2", profile, "players2" / name), profile, folder); };
		for (const auto* name : {"savegame.svg", "SaveGame.svg", "savegame.svg.bak", "savegame0.tmp", "auto.svg", "*.svg"})
			require(map(name) == folder / name, std::string("moved: ") + name);
		for (const auto* name : {"config.cfg", "savedata.bin", "commondata"})
			require(map(name) == profile / name, std::string("shared: ") + name);
		require(map("user/savegame.svg") == profile / "user/savegame.svg", "only the profile folder itself");
	}
}

int main()
{
	const auto area = fs::absolute(fs::temp_directory_path() /
		("mod-loader-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())));
	auto result = 0;
	try
	{
		names();
		files(area);
		scripts();
		checkpoints(area);
		std::cout << "MOD_LOADER_TESTS_OK\n";
	}
	catch (const std::exception& error)
	{
		std::cerr << error.what() << '\n';
		result = 1;
	}
	std::error_code ignored;
	fs::remove_all(area, ignored);
	return result;
}
