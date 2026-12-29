#include <std_include.hpp>
#include "loader/component_loader.hpp"
#include "mod_loader.hpp"
#include "native.hpp"
#include "parts.hpp"
#include "selection.hpp"
#include "component/command.hpp"
#include "component/console.hpp"
#include "component/game_data.hpp"
#include <utils/flags.hpp>
#include <utils/io.hpp>
#include <algorithm>
#include <array>
#include <span>
#include <sstream>
#include <stdexcept>

namespace mod_loader
{
	namespace
	{
		struct selected_mod
		{
			std::string name;
			std::string error;
		};

		const selected_mod& selected()
		{
			static const auto value = []
			{
				selected_mod result;
				if (!utils::flags::has_flag("mod")) return result;
				const auto flag = utils::flags::get_flag("mod").value_or("");
				const auto parsed = parse_name(flag);
				std::error_code error;
				if (!parsed)
					result.error = "\"-mod " + flag + "\" does not name a mod folder. Example: overlord.exe -mod mods/gfl";
				else if (!std::filesystem::is_directory(std::filesystem::path("mods") / *parsed, error))
					result.error = "The mod folder mods/" + *parsed + " was not found in the game folder.";
				else result.name = *parsed;
				return result;
			}();
			return value;
		}

		// Every patched call must still be a call, before any of them is changed. A
		// different destination is only reported: h1-mod replaces the same calls.
		std::vector<std::string> remarks;
		void check_call(const std::uintptr_t address, const std::uintptr_t expected)
		{
			const auto* code = reinterpret_cast<const std::uint8_t*>(address);
			char text[128]{};
			if (*code != 0xE8)
			{
				snprintf(text, sizeof(text), "The mod loader does not recognize the game code at 0x%llX (0x%02X).",
					static_cast<unsigned long long>(address), *code);
				throw std::runtime_error(text);
			}
			std::int32_t offset{};
			std::memcpy(&offset, code + 1, sizeof(offset));
			const auto target = address + 5 + offset;
			if (!expected || target == expected) return;
			snprintf(text, sizeof(text), "call 0x%llX -> 0x%llX, expected 0x%llX", static_cast<unsigned long long>(address),
				static_cast<unsigned long long>(target), static_cast<unsigned long long>(expected));
			remarks.emplace_back(text);
		}

		void check_native_code()
		{
			const auto load = reinterpret_cast<std::uintptr_t>(game::DB_LoadXAssets.get());
			for (const auto call : native::load_pre_gfx_calls) check_call(call, load);
			check_call(native::load_common_call, load);
			check_call(native::image_name_call, reinterpret_cast<std::uintptr_t>(game::Com_sprintf.get()));
			check_call(native::image_open_call, native::pakfile_open);
			check_call(native::script_buffer_call, reinterpret_cast<std::uintptr_t>(game::DB_GetRawBuffer.get()));
			check_call(native::script_find_call, reinterpret_cast<std::uintptr_t>(game::DB_FindXAssetHeader.get()));
			check_call(native::script_default_call, reinterpret_cast<std::uintptr_t>(game::DB_IsXAssetDefault.get()));
			check_call(native::load_level_scripts_call, native::load_level_scripts);
			check_call(native::memory_init_call, 0);

			constexpr std::array<std::uint8_t, 6> flags{0x41, 0xB8, 0x09, 0x00, 0x00, 0x00}; // mov r8d, 9
			const std::span code(reinterpret_cast<const std::uint8_t*>(native::extra_zones), 13);
			if (std::search(code.begin(), code.end(), flags.begin(), flags.end()) == code.end())
				remarks.emplace_back("unexpected code before the companion zones");
		}

		void print_status()
		{
			std::ostringstream out;
			out << "mod: " << (active() ? mod_name() : "none") << '\n';
			if (active())
			{
				zones::status(out);
				images::status(out);
				scripts::status(out);
				for (const auto& remark : remarks) out << "  note: " << remark << '\n';
			}
			std::istringstream lines(out.str());
			for (std::string line; std::getline(lines, line);) console::info("%s\n", line.data());
		}
	}

	bool active() { return !selected().name.empty(); }
	const std::string& mod_name() { return selected().name; }

	std::vector<std::filesystem::path> roots()
	{
		if (!active()) return {};
		const auto root = std::filesystem::path("mods") / mod_name();
		return {root / game::SEH_GetCurrentLanguageName(), root};
	}

	bool read_file(const std::string& relative, std::string* data)
	{
		const auto path = find_file(roots(), relative);
		return path && utils::io::read_file(path->string(), data);
	}

	class component final : public component_interface
	{
	public:
		void post_start() override
		{
			if (!selected().error.empty()) throw std::runtime_error(selected().error);
			// A checkpoint stores script state, so it only fits the scripts it was made with.
			if (active()) game_data::use_separate_checkpoints(mod_name());
		}

		void post_unpack() override
		{
			command::add("mod_status", print_status);
			if (!active()) return;

			console::info("Loading mod '%s'\n", mod_name().data());
			check_native_code();
			memory::install();
			images::install();
			zones::install();
			scripts::install();
		}

		void pre_destroy() override
		{
			if (active()) scripts::remove();
		}
	};
}

REGISTER_COMPONENT(mod_loader::component)
