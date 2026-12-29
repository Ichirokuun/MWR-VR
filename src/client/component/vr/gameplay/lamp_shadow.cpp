#include <std_include.hpp>
#include "lamp_shadow.hpp"
#include "lamp_shadow_table.hpp"
#include "component/fastfiles.hpp"
#include "component/scheduler.hpp"
#include "game/game.hpp"
#include "loader/component_loader.hpp"
#include <utils/native_memory.hpp>
#include <mutex>

// Sun shadows accept any scene object. Lamp shadows accept only objects linked to
// that lamp, which the game does for its own entities and never for ours.
namespace vr::gameplay::lamp_shadow
{
	namespace
	{
		using namespace std::chrono_literals;
		using clock = std::chrono::steady_clock;

		struct entry { unsigned object{}; clock::time_point at{}; };
		struct level
		{
			std::span<std::uint32_t> words;
			const std::byte* lamps{};
			unsigned count{};
		};
		std::mutex mutex;
		std::array<entry, 8> entries{};
		level current{};
		const char* reason = "no level";
		std::atomic_bool alive{true};
		unsigned last_reached{};

		const void* loaded_world(game::XAssetType type)
		{
			// The image has no reviewed world pointers; one map owns each pool.
			const void* found{};
			fastfiles::enum_assets(type, [&](game::XAssetHeader header) { if (header.data) found = header.data; }, false);
			return found;
		}
		level open_level(const char*& why)
		{
			const auto* gfx = loaded_world(game::ASSET_TYPE_GFX_MAP);
			const auto* com = loaded_world(game::ASSET_TYPE_COM_MAP);
			std::array<std::byte, mwr::world_entity_shadow + sizeof(void*)> header{};
			game::ComWorld lights{};
			why = "world unavailable";
			if (!gfx || !com || !utils::native_memory::read_bytes(header.data(), gfx, header.size()) ||
				!utils::native_memory::read_bytes(&lights, com, sizeof(lights))) return {};
			const auto world = read_world(header);
			const auto count = lamp_count(world, lights.primaryLightCount);
			why = "no lamps or unknown world layout";
			if (!count || !lights.primaryLights) return {};

			// Lamps follow the sun in both worlds' shared numbering.
			level out;
			out.count = *count;
			out.lamps = reinterpret_cast<const std::byte*>(lights.primaryLights) + (world.last_sun + 1) * mwr::light_stride;
			std::vector<std::uint32_t> words(table_words(out.count));
			std::vector<std::byte> lamps(out.count * mwr::light_stride);
			why = "lamp table unreadable";
			if (reinterpret_cast<std::uintptr_t>(world.table) % alignof(std::uint32_t) ||
				!utils::native_memory::read_bytes(words.data(), world.table, words.size() * sizeof(words[0])) ||
				!utils::native_memory::read_bytes(lamps.data(), out.lamps, lamps.size())) return {};
			// The game never links the unused scene numbers. Anything there means
			// this is not the expected table, and it must not be written.
			why = "unexpected lamp table contents";
			for (unsigned object = first_free_object; object < scene_objects; ++object)
				if (linked(words, object, out.count)) return {};
			for (unsigned i = 0; i < out.count; ++i)
				if (const auto l = read_lamp(lamps.data() + i * mwr::light_stride); !std::isfinite(l.radius) || l.radius < 0 || !reaches({{}, 1e6f}, l.origin, 0)) return {};
			out.words = {world.table, words.size()};
			why = "ready";
			return out;
		}
		void unlink(unsigned object) noexcept
		{
			for (unsigned i = 0; i < current.count; ++i) set(current.words, object, i, current.count, false);
		}
		void refresh()
		{
			if (!alive.load() || !game::CL_IsCgameInitialized()) return;
			{
				const std::lock_guard lock(mutex);
				if (current.count)
				{
					const auto now = clock::now();
					for (auto& e : entries)
						if (e.object && now - e.at > 250ms) { unlink(e.object); e = {}; }
					return;
				}
			}
			// Asset enumeration takes the database lock: never while holding ours.
			static clock::time_point next{};
			if (clock::now() < next) return;
			next = clock::now() + 2s;
			const char* why{};
			const auto opened = open_level(why);
			const std::lock_guard lock(mutex);
			current = opened;
			reason = why;
		}
	}

	void link(unsigned object, const std::array<float, 3>& center, float radius) noexcept
	{
		if (!alive.load(std::memory_order_relaxed) || object < first_free_object || object >= scene_objects) return;
		const std::lock_guard lock(mutex);
		if (!current.count) return;
		auto slot = std::find_if(entries.begin(), entries.end(), [&](const entry& e) { return e.object == object; });
		if (slot == entries.end()) slot = std::find_if(entries.begin(), entries.end(), [](const entry& e) { return !e.object; });
		if (slot == entries.end()) return;
		*slot = {object, clock::now()};
		unsigned reached{};
		for (unsigned i = 0; i < current.count; ++i)
		{
			const bool on = reaches(read_lamp(current.lamps + i * mwr::light_stride), center, radius);
			reached += on;
			set(current.words, object, i, current.count, on);
		}
		last_reached = reached;
	}

	std::string status()
	{
		const std::lock_guard lock(mutex);
		auto out = std::format("[VR lamp shadows] state=\"{}\" lamps={} reached={} linked=", reason, current.count, last_reached);
		for (const auto& e : entries) if (e.object) out += std::format("{},", e.object);
		// The game's own entries check the assumed order: real objects have low
		// numbers, so the upper half must be nearly empty.
		unsigned low{}, high{};
		if (current.count)
			for (unsigned object = 0; object < 3998; ++object)
				if (linked(current.words, object, current.count)) ++(object < 2048 ? low : high);
		return out + std::format(" native_low={} native_high={}\n", low, high);
	}

	class component final : public component_interface
	{
		void post_unpack() override
		{
			fastfiles::on_pre_unload([]
			{
				// The table may go away with these zones; it is opened again if not.
				const std::lock_guard lock(mutex);
				for (auto& e : entries) if (e.object) unlink(e.object);
				entries = {};
				current = {};
				reason = "no level";
			});
			scheduler::loop(refresh, scheduler::pipeline::main, 250ms);
		}
		void pre_destroy() override { alive = false; }
	};
}
REGISTER_COMPONENT(vr::gameplay::lamp_shadow::component)
