#include <std_include.hpp>
#include "mod_loader.hpp"
#include "native.hpp"
#include "parts.hpp"
#include "selection.hpp"
#include "component/console.hpp"
#include <utils/concurrency.hpp>
#include <utils/hook.hpp>
#include <algorithm>
#include <optional>

namespace mod_loader::zones
{
	namespace
	{
		// H1's zone record; game::XZone is the MW2 layout.
		struct native_zone
		{
			char __pad0[32];
			char name[64];
			char __pad1[128];
		};
		static_assert(sizeof(native_zone) == 224);

		utils::hook::detour try_load_xfile_hook;
		utils::hook::detour read_stream_file_hook;
		utils::hook::detour create_file_hook;

		utils::concurrency::container<std::string> current_zone;
		utils::concurrency::container<std::vector<std::string>> requested;

		void try_load_xfile_stub(const char* zone, const int flags)
		{
			current_zone.access([&](std::string& name) { name = zone; });
			try_load_xfile_hook.invoke<void>(zone, flags);
		}

		void read_stream_file_stub(const int a1, const int a2)
		{
			// Streamed files are always LZ4, whichever zone was read before.
			*game::g_compressor = 4;
			read_stream_file_hook.invoke<void>(a1, a2);
		}

		std::optional<std::filesystem::path> find(const std::string& file)
		{
			return find_zone_file(roots(), file, game::SEH_GetCurrentLanguageName());
		}

		HANDLE create_file_stub(const game::Sys_Folder folder, const char* file)
		{
			const std::string name = file ? file : "";
			if (!is_mod_zone_file(name))
			{
				const auto handle = create_file_hook.invoke<HANDLE>(folder, file);
				if (handle != INVALID_HANDLE_VALUE) return handle;
			}
			const auto path = find(name);
			if (!path) return INVALID_HANDLE_VALUE;
			return CreateFileW(path->c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
				FILE_FLAG_OVERLAPPED | FILE_FLAG_NO_BUFFERING, nullptr);
		}

		void load_mod_zone(const std::string& zone)
		{
			for (const auto& name : {game::SEH_GetCurrentLanguageCode() + "_"s + zone, zone})
			{
				if (!find(name + ".ff")) continue;
				console::info("Loading mod zone '%s'\n", name.data());
				requested.access([&](std::vector<std::string>& list)
				{
					if (std::find(list.begin(), list.end(), name) == list.end()) list.push_back(name);
				});
				game::XZoneInfo info{};
				info.name = name.data();
				info.allocFlags = game::DB_ZONE_COMMON | game::DB_ZONE_CUSTOM;
				game::DB_LoadXAssets(&info, 1, game::DB_LOAD_ASYNC);
			}
		}

		void load_pre_gfx_stub(game::XZoneInfo* list, const unsigned int count, const game::DBSyncMode mode)
		{
			images::close_all();
			load_mod_zone("mod_pre_gfx");
			game::DB_LoadXAssets(list, count, mode);
		}

		void load_common_stub(game::XZoneInfo* list, const unsigned int count, const game::DBSyncMode mode)
		{
			game::DB_LoadXAssets(list, count, mode);
			// After the game's common zones, so that the mod's assets replace theirs.
			load_mod_zone("mod");
		}

		// The game loads companion zones with each zone. A mod zone has none.
		void extra_zones_stub(utils::hook::assembler& a)
		{
			const auto skip = a.new_label();

			a.test(ebp, static_cast<int>(game::DB_ZONE_CUSTOM)); // allocFlags
			a.jnz(skip);
			a.mov(r8d, 9);
			a.mov(rdx, native::extra_zones_string);
			a.jmp(native::extra_zones_continue);

			a.bind(skip);
			a.mov(r15d, ~static_cast<int>(game::DB_ZONE_CUSTOM)); // Left in r15d as h1-mod does.
			a.and_(ebp, r15d);
			a.jmp(native::extra_zones_skip);
		}
	}

	std::string current()
	{
		return current_zone.access<std::string>([](const std::string& name) { return name; });
	}

	void on_unload(const unsigned short* indices, const unsigned int count)
	{
		if (!active()) return;
		for (unsigned int i = 0; i < count; ++i)
		{
			const auto& zone = reinterpret_cast<const native_zone*>(native::zones)[indices[i]];
			const std::string name(zone.name, strnlen(zone.name, sizeof(zone.name)));
			if (!name.empty()) images::close(name);
		}
	}

	void status(std::ostream& out)
	{
		const auto list = requested.access<std::vector<std::string>>([](const std::vector<std::string>& names) { return names; });
		if (list.empty()) out << "  zones: none (no mod.ff in the mod folder)\n";
		for (const auto& name : list) out << "  zone: " << name << ".ff requested\n";
	}

	void install()
	{
		try_load_xfile_hook.create(native::try_load_xfile, try_load_xfile_stub);
		read_stream_file_hook.create(native::read_stream_file, read_stream_file_stub);
		create_file_hook.create(game::Sys_CreateFile, create_file_stub);
		utils::hook::nop(native::compressor_type_check, 2); // Zones may differ in compression.
		for (const auto call : native::load_pre_gfx_calls) utils::hook::call(call, load_pre_gfx_stub);
		utils::hook::call(native::load_common_call, load_common_stub);
		utils::hook::nop(native::extra_zones, 13);
		utils::hook::jump(native::extra_zones, utils::hook::assemble(extra_zones_stub), true);
	}
}
