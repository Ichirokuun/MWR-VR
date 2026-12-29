#pragma once
#include "game/game.hpp"
#include <cstdint>
#include <ostream>
#include <string>

// The loader's parts. mod_loader.cpp checks the native code first and then
// installs them; each expects to be installed once and only with a mod selected.
namespace mod_loader
{
	namespace memory
	{
		inline constexpr std::uint32_t script_size = 0x1000000; // Bytecode of the mod's scripts.
		void install();
	}
	namespace images
	{
		void install();
		void close(const std::string& zone);
		void close_all();
		void status(std::ostream& out);
	}
	namespace zones
	{
		void install();
		// The zone whose file is being read, which names the image pak beside it.
		std::string current();
		// Before the game frees these zones.
		void on_unload(const unsigned short* indices, unsigned int count);
		void status(std::ostream& out);
	}
	namespace scripts
	{
		void install();
		void remove();
		// The mod's compiled script, else the stock one.
		game::ScriptFile* find(game::XAssetType type, const char* script, int allow_create_default);
		void status(std::ostream& out);
	}
}
