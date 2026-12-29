#pragma once
#include <cstdint>

// h1_sp64_ship.exe 1.15 addresses of the mod loader. They are the single player
// values of h1-mod (GPLv3, https://github.com/auroramod/h1-mod), whose loader
// this is a port of.
namespace mod_loader::native
{
	// Startup zones.
	inline constexpr std::uintptr_t load_pre_gfx_calls[]{0x1403862ED, 0x1403865E7}; // -> DB_LoadXAssets
	inline constexpr std::uintptr_t load_common_call = 0x1405634AA;                 // -> DB_LoadXAssets
	inline constexpr std::uintptr_t try_load_xfile = 0x1401F5700;                   // DB_TryLoadXFileInternal
	inline constexpr std::uintptr_t read_stream_file = 0x1401FB9D0;                 // DB_ReadStreamFile
	inline constexpr std::uintptr_t compressor_type_check = 0x1401C4BE7;            // 2-byte branch
	inline constexpr std::uintptr_t extra_zones = 0x1401F3FF9;                      // 13 bytes: r8d = 9, rdx = string
	inline constexpr std::uintptr_t extra_zones_string = 0x140782210;
	inline constexpr std::uintptr_t extra_zones_continue = 0x1401F4006;
	inline constexpr std::uintptr_t extra_zones_skip = 0x1401F4023;
	inline constexpr std::uintptr_t zones = 0x1445FE990;

	// Image paks.
	inline constexpr std::uintptr_t image_stream = 0x1401FAD35;
	inline constexpr std::uintptr_t image_stream_open = 0x1401FAD49;
	inline constexpr std::uintptr_t image_stream_opened = 0x1401FAD99;
	inline constexpr std::uintptr_t image_name_call = 0x1401FAD5D; // -> Com_sprintf
	inline constexpr std::uintptr_t image_open_call = 0x1401FAD7B; // -> pakfile_open
	inline constexpr std::uintptr_t pakfile_open = 0x14042BC00;
	inline constexpr std::uintptr_t image_handles = 0x144801D80;
	inline constexpr std::uintptr_t image_states = 0x144802090;

	// Scripts.
	inline constexpr std::uintptr_t begin_load_scripts = 0x1403BDB90;
	inline constexpr std::uintptr_t end_load_scripts = 0x1403BDCC0;
	inline constexpr std::uintptr_t script_buffer_call = 0x1403C7280;  // -> DB_GetRawBuffer
	inline constexpr std::uintptr_t script_find_call = 0x1403C7217;    // -> DB_FindXAssetHeader
	inline constexpr std::uintptr_t script_default_call = 0x1403C7227; // -> DB_IsXAssetDefault
	inline constexpr std::uintptr_t load_level_scripts_call = 0x1402BA152;
	inline constexpr std::uintptr_t load_level_scripts = 0x1402B9DA0;
	inline constexpr std::uintptr_t load_structs = 0x1402E7970;
	inline constexpr std::uintptr_t load_level = 0x1402D4CD0;

	// Memory.
	inline constexpr std::uintptr_t memory_init_call = 0x14038639C;
	inline constexpr std::uintptr_t script_memory_size = 0x140420252; // 32-bit immediate
}
