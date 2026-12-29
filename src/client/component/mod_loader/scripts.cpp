#include <std_include.hpp>
#include "mod_loader.hpp"
#include "native.hpp"
#include "parts.hpp"
#include "selection.hpp"
#include "component/console.hpp"
#include "component/scripting.hpp"
#include <utils/compression.hpp>
#include <utils/concurrency.hpp>
#include <utils/hook.hpp>
#include <utils/memory.hpp>

#include <map>
#include <set>
#include <stdexcept>
#include <unordered_map>

#pragma warning(push, 0)
#include <xsk/gsc/engine/h1.hpp>
#pragma warning(pop)

// Compiles the mod's .gsc files when the game asks for the script they replace.
namespace mod_loader::scripts
{
	namespace
	{
		using source_data = std::pair<xsk::gsc::buffer, std::vector<std::uint8_t>>;

		std::unique_ptr<xsk::gsc::h1::context> compiler;

		utils::hook::detour begin_load_scripts_hook;
		utils::hook::detour end_load_scripts_hook;
		utils::hook::detour load_structs_hook;
		utils::hook::detour load_level_hook;

		std::map<std::string, unsigned int> main_handles;
		std::map<std::string, unsigned int> init_handles;

		utils::memory::allocator allocator;
		std::unordered_map<std::string, game::ScriptFile*> loaded;
		std::map<std::string, std::string> failed;

		// What mod_status prints. The console runs beside a loading level.
		struct summary
		{
			std::size_t compiled{};
			std::size_t bytes{};
			std::map<std::string, std::string> failed;
		};
		utils::concurrency::container<summary> report;

		// Bytecode must lie in the game's script memory: the script machine stores
		// positions relative to it.
		char* bytecode_memory{};
		std::size_t bytecode_used{};

		char* allocate_bytecode(const std::size_t size)
		{
			if (!bytecode_memory)
			{
				bytecode_memory = game::PMem_AllocFromSource_NoDebug(memory::script_size, 4, 1, game::PMEM_SOURCE_SCRIPT);
				bytecode_used = 0;
				if (!bytecode_memory) throw std::runtime_error("no script memory");
			}
			if (size > memory::script_size - bytecode_used) throw std::runtime_error("the mod's scripts exceed the script memory");
			auto* const result = bytecode_memory + bytecode_used;
			bytecode_used += size;
			return result;
		}

		void clear()
		{
			main_handles.clear();
			init_handles.clear();
			loaded.clear();
			failed.clear();
			allocator.clear();
			report.access([](summary& value) { value = {}; });
			if (bytecode_memory) game::PMem_PopFromSource_NoDebug(bytecode_memory, memory::script_size, 4, 1, game::PMEM_SOURCE_SCRIPT);
			bytecode_memory = nullptr;
			bytecode_used = 0;
		}

		bool stock_asset(const game::XAssetType type, const char* name)
		{
			return game::DB_XAssetExists(type, name) && !game::DB_IsXAssetDefault(type, name);
		}

		// Loose files of the mod first, then script sources inside its zone.
		bool read_source(const std::string& file, std::string* data)
		{
			if (read_file(file, data)) return !data->empty();
			if (!stock_asset(game::ASSET_TYPE_RAWFILE, file.data())) return false;
			const auto* raw = game::DB_FindXAssetHeader(game::ASSET_TYPE_RAWFILE, file.data(), false).rawfile;
			const auto length = game::DB_GetRawFileLen(raw);
			if (length <= 1) return false;
			data->resize(length);
			game::DB_GetRawBuffer(raw, data->data(), length);
			data->pop_back(); // Terminator.
			return true;
		}

		std::string current_map()
		{
			const auto* map = game::Dvar_FindVar("mapname");
			return map && map->current.string ? map->current.string : "";
		}

		game::ScriptFile* compile(const char* file_name, const std::string& script)
		{
			if (const auto entry = loaded.find(file_name); entry != loaded.end()) return entry->second;
			if (failed.contains(script)) return nullptr;

			std::string source;
			auto found = false;
			for (const auto& file : script_sources(current_map(), script))
			{
				if (!find_file(roots(), file) && is_development_source(script) &&
					stock_asset(game::ASSET_TYPE_SCRIPTFILE, file_name)) continue;
				if ((found = read_source(file, &source))) break;
			}
			if (!found) return nullptr;

			try
			{
				std::vector<std::uint8_t> data(source.begin(), source.end());
				const auto assembly = compiler->compiler().compile(script, data);
				const auto output = compiler->assembler().assemble(*assembly);
				const auto& bytecode = std::get<0>(output);
				const auto& stack = std::get<1>(output);

				auto* const file = allocator.allocate<game::ScriptFile>();
				file->name = allocator.duplicate_string(file_name);
				file->len = static_cast<int>(stack.size);
				file->bytecodeLen = static_cast<int>(bytecode.size);
				file->compressedLen = 0; // Marks the uncompressed buffer for read_buffer_stub.
				auto* const buffer = allocator.allocate_array<char>(stack.size + 1);
				std::memcpy(buffer, stack.data, stack.size);
				file->buffer = buffer;
				file->bytecode = allocate_bytecode(bytecode.size + 1);
				std::memcpy(file->bytecode, bytecode.data, bytecode.size);

				loaded[file_name] = file;
				report.access([&](summary& value)
				{
					++value.compiled;
					value.bytes += bytecode.size;
				});
				return file;
			}
			catch (const std::exception& error)
			{
				console::error("*********** script compile error *************\n");
				console::error("failed to compile '%s':\n%s\n", script.data(), error.what());
				console::error("**********************************************\n");
				failed[script] = error.what();
				report.access([&](summary& value) { value.failed[script] = error.what(); });
				return nullptr;
			}
		}

		// The compiler asks for scripts named by #include to learn their functions.
		source_data read_include(const std::string& file)
		{
			std::string source;
			if (read_source(file, &source)) return {{}, {source.begin(), source.end()}};

			const auto script = std::filesystem::path(file).replace_extension().generic_string();
			const auto id = compiler->token_id(script);
			const auto name = id ? std::to_string(id) : script;
			if (!stock_asset(game::ASSET_TYPE_SCRIPTFILE, name.data())) throw std::runtime_error("Could not load gsc file '" + script + "'");

			const auto* stock = game::DB_FindXAssetHeader(game::ASSET_TYPE_SCRIPTFILE, name.data(), false).scriptfile;
			const auto stack = utils::compression::zlib::decompress({stock->buffer, static_cast<std::size_t>(stock->compressedLen)});
			return {{reinterpret_cast<const std::uint8_t*>(stock->bytecode), static_cast<std::uint32_t>(stock->bytecodeLen)},
				{stack.begin(), stack.end()}};
		}

		void begin_load_scripts_stub()
		{
			compiler->cleanup(); // A load that ended in an error skips end_load_scripts.
			compiler->init(xsk::gsc::build::prod, [](const auto*, const std::string& file) { return read_include(file); });
			begin_load_scripts_hook.invoke<void>();
		}

		void end_load_scripts_stub()
		{
			compiler->cleanup();
			end_load_scripts_hook.invoke<void>();
			console::info("Mod '%s': %zu scripts compiled, %zu failed\n", mod_name().data(), loaded.size(), failed.size());
		}

		int is_default_stub(const game::XAssetType type, const char* name)
		{
			return loaded.contains(name) ? 0 : game::DB_IsXAssetDefault(type, name);
		}

		void read_buffer_stub(const game::RawFile* file, char* buffer, const int size)
		{
			if (file->len > 0 && file->compressedLen == 0)
			{
				std::memset(buffer, 0, size);
				std::memcpy(buffer, file->buffer, std::min(file->len, size));
				return;
			}
			game::DB_GetRawBuffer(file, buffer, size);
		}

		// Scripts in the mod's scripts folder replace nothing; main and init start them.
		void load_extra_scripts(const std::string& folder)
		{
			std::set<std::string> names;
			std::error_code error;
			for (const auto& root : roots())
				for (const auto& entry : std::filesystem::directory_iterator(root / folder, error))
					if (entry.is_regular_file(error) && lower(entry.path().extension().string()) == ".gsc")
						names.insert(folder + "/" + entry.path().stem().string());

			for (const auto& name : names)
			{
				if (!game::Scr_LoadScript(name.data())) continue;
				if (const auto handle = game::Scr_GetFunctionHandle(name.data(), compiler->token_id("main"))) main_handles[name] = handle;
				if (const auto handle = game::Scr_GetFunctionHandle(name.data(), compiler->token_id("init"))) init_handles[name] = handle;
			}
		}

		void load_level_scripts_stub(void* a1, void* a2)
		{
			utils::hook::invoke<void>(native::load_level_scripts, a1, a2);
			load_extra_scripts("scripts/sp");
			load_extra_scripts("scripts");
		}

		void run(const std::map<std::string, unsigned int>& handles)
		{
			for (const auto& entry : handles) game::RemoveRefToObject(game::Scr_ExecThread(static_cast<int>(entry.second), 0));
		}

		void load_structs_stub()
		{
			run(main_handles);
			load_structs_hook.invoke<void>();
		}

		void load_level_stub()
		{
			run(init_handles);
			load_level_hook.invoke<void>();
		}
	}

	game::ScriptFile* find(const game::XAssetType type, const char* script, const int allow_create_default)
	{
		// Stock scripts are named by their number in the script name table.
		const auto id = static_cast<std::uint16_t>(std::atoi(script));
		if (auto* const file = compile(script, id ? compiler->token_name(id) : script)) return file;
		return game::DB_FindXAssetHeader(type, script, allow_create_default).scriptfile;
	}

	void status(std::ostream& out)
	{
		const auto value = report.access<summary>([](const summary& current) { return current; });
		out << "  scripts: " << value.compiled << " compiled, " << value.bytes / 1024 << " KB, " << value.failed.size() << " failed\n";
		for (const auto& [script, error] : value.failed) out << "  FAILED " << script << ": " << error << '\n';
	}

	void install()
	{
		compiler = std::make_unique<xsk::gsc::h1::context>(xsk::gsc::instance::server);

		begin_load_scripts_hook.create(native::begin_load_scripts, begin_load_scripts_stub);
		end_load_scripts_hook.create(native::end_load_scripts, end_load_scripts_stub);
		load_structs_hook.create(native::load_structs, load_structs_stub);
		load_level_hook.create(native::load_level, load_level_stub);
		utils::hook::call(native::script_buffer_call, read_buffer_stub);
		utils::hook::call(native::script_find_call, find);
		utils::hook::call(native::script_default_call, is_default_stub);
		utils::hook::call(native::load_level_scripts_call, load_level_scripts_stub);

		scripting::on_shutdown([](const bool free_scripts, const bool post_shutdown)
		{
			if (free_scripts && post_shutdown) clear();
		});
	}

	void remove()
	{
		(void)begin_load_scripts_hook.clear();
		(void)end_load_scripts_hook.clear();
		(void)load_structs_hook.clear();
		(void)load_level_hook.clear();
	}
}
