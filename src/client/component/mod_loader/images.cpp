#include <std_include.hpp>
#include "native.hpp"
#include "parts.hpp"
#include "component/console.hpp"
#include <utils/hook.hpp>
#include <array>
#include <memory>
#include <mutex>
#include <unordered_map>

// Streamed images of the game name one of its numbered paks. A mod's images use the
// reserved number 96, which stands for the pak named like the zone being loaded.
namespace mod_loader::images
{
	namespace
	{
		constexpr unsigned int mod_pak = 96;

		struct stream_state
		{
			std::array<std::uint8_t, 96> data;
		};
		static_assert(sizeof(stream_state) == 96);

		struct pak
		{
			game::DB_IFileSysFile* handle{};
			std::unique_ptr<stream_state> state = std::make_unique<stream_state>();
		};

		// Zones load on the database thread and close on the main thread.
		std::mutex mutex;
		std::unordered_map<std::string, pak> paks;

		void* get_state(const unsigned int index)
		{
			if (index != mod_pak) return &reinterpret_cast<stream_state*>(native::image_states)[index];
			const std::lock_guard lock(mutex);
			return paks[zones::current()].state.get();
		}

		game::DB_IFileSysFile* get_handle(const unsigned int index)
		{
			if (index != mod_pak) return reinterpret_cast<game::DB_IFileSysFile**>(native::image_handles)[index];
			const std::lock_guard lock(mutex);
			return paks[zones::current()].handle;
		}

		// Replaces "movzx eax, cx; rsi = &states[eax]; r12 = handles[eax]; if (r12 != r13) goto opened".
		void stream_stub(utils::hook::assembler& a)
		{
			const auto opened = a.new_label();

			a.movzx(eax, cx);
			a.push(rax);
			a.push(rax);
			a.pushad64();
			a.mov(rcx, rax);
			a.call_aligned(get_state);
			a.mov(qword_ptr(rsp, 0x80), rax);
			a.popad64();
			a.pop(rax);
			a.mov(rsi, rax);
			a.pop(rax);

			a.push(rax);
			a.push(rax);
			a.pushad64();
			a.mov(rcx, rax);
			a.call_aligned(get_handle);
			a.mov(qword_ptr(rsp, 0x80), rax);
			a.popad64();
			a.pop(rax);
			a.mov(r12, rax);
			a.pop(rax);

			a.cmp(r12, r13);
			a.jnz(opened);
			a.jmp(native::image_stream_open);

			a.bind(opened);
			a.jmp(native::image_stream_opened);
		}

		// The first argument is empty here: stream_stub replaces the code that loaded
		// the handle table into its register.
		void* open_stub(void* /*handles*/, const unsigned int count, const int is_image, const unsigned int index, const short is_localized)
		{
			if (index != mod_pak) return utils::hook::invoke<void*>(native::pakfile_open, native::image_handles, count, is_image, index, is_localized);

			const auto zone = zones::current();
			auto* const files = *game::db_fs;
			auto* const handle = files->vftbl->OpenFile(files, game::SF_PAKFILE, (zone + ".pak").data());
			if (!handle) console::error("The image file %s.pak of the mod is missing\n", zone.data());
			const std::lock_guard lock(mutex);
			paks[zone].handle = handle;
			return handle;
		}

		int name_stub(char* buffer, const int length, const char* format, const unsigned int index)
		{
			if (index != mod_pak) return game::Com_sprintf(buffer, length, format, index);
			return game::Com_sprintf(buffer, length, "%s.pak", zones::current().data());
		}

		void close_handle(game::DB_IFileSysFile* handle)
		{
			auto* const files = *game::db_fs;
			if (handle && files) files->vftbl->Close(files, handle);
		}
	}

	void close(const std::string& zone)
	{
		const std::lock_guard lock(mutex);
		const auto entry = paks.find(zone);
		if (entry == paks.end()) return;
		close_handle(entry->second.handle);
		paks.erase(entry);
	}

	void close_all()
	{
		const std::lock_guard lock(mutex);
		for (const auto& entry : paks) close_handle(entry.second.handle);
		paks.clear();
	}

	void status(std::ostream& out)
	{
		const std::lock_guard lock(mutex);
		for (const auto& [zone, file] : paks) out << "  images: " << zone << ".pak " << (file.handle ? "open" : "MISSING") << '\n';
	}

	void install()
	{
		utils::hook::jump(native::image_stream, utils::hook::assemble(stream_stub), true);
		utils::hook::call(native::image_open_call, open_stub);
		utils::hook::call(native::image_name_call, name_stub);
	}
}
