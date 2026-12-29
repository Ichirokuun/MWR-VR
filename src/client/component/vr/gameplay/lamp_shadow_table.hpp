#pragma once
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>

// The game keeps one bit per scene object and lamp ("primary light" after the
// sun). A lamp's shadow map draws only objects whose bit is set.
namespace vr::gameplay::lamp_shadow
{
	inline constexpr unsigned scene_objects = 4032; // R_InitGraphicsGlobals entCount (MWR 0x1401AEA69).
	inline constexpr unsigned maximum_lamps = 4096;
	// 4000 and up are free scene numbers which only this mod submits.
	inline constexpr unsigned first_free_object = 4000;

	// MWR layouts, from the public H1 zonetool. The GfxWorld in game/assets.hpp is
	// still the 16 bytes longer H2 one, so read these fields by offset.
	namespace mwr
	{
		inline constexpr std::size_t world_last_sun = 52, world_light_count = 56, world_entity_shadow = 1808;
		inline constexpr std::size_t light_stride = 144, light_origin = 44, light_radius = 80;
	}
	struct world_fields { unsigned last_sun{}, lights{}; std::uint32_t* table{}; };
	inline world_fields read_world(std::span<const std::byte, mwr::world_entity_shadow + sizeof(void*)> world) noexcept
	{
		world_fields out;
		std::memcpy(&out.last_sun, world.data() + mwr::world_last_sun, sizeof(out.last_sun));
		std::memcpy(&out.lights, world.data() + mwr::world_light_count, sizeof(out.lights));
		std::memcpy(&out.table, world.data() + mwr::world_entity_shadow, sizeof(out.table));
		return out;
	}
	// Both worlds number the same lights, so different counts mean a wrong layout.
	inline std::optional<unsigned> lamp_count(const world_fields& world, unsigned common_lights) noexcept
	{
		if (!world.table || world.lights != common_lights || world.lights > maximum_lamps || world.last_sun >= world.lights ||
			world.lights - world.last_sun < 2) return std::nullopt;
		return world.lights - world.last_sun - 1;
	}

	struct lamp { std::array<float, 3> origin{}; float radius{}; };
	inline lamp read_lamp(const std::byte* light) noexcept
	{
		lamp out;
		std::memcpy(out.origin.data(), light + mwr::light_origin, sizeof(out.origin));
		std::memcpy(&out.radius, light + mwr::light_radius, sizeof(out.radius));
		return out;
	}

	// All lamps of object 0, then all lamps of object 1, and so on.
	constexpr std::size_t bit_index(unsigned object, unsigned lamp_number, unsigned lamps) noexcept
	{
		return static_cast<std::size_t>(object) * lamps + lamp_number;
	}
	constexpr std::size_t table_words(unsigned lamps) noexcept
	{
		return (static_cast<std::size_t>(scene_objects) * lamps + 31) / 32;
	}

	inline bool reaches(const lamp& l, const std::array<float, 3>& at, float radius) noexcept
	{
		float distance{};
		for (std::size_t i = 0; i < 3; ++i) distance += (at[i] - l.origin[i]) * (at[i] - l.origin[i]);
		const float range = l.radius + radius;
		return std::isfinite(distance) && range > 0 && distance < range * range;
	}

	inline bool linked(std::span<const std::uint32_t> table, unsigned object, unsigned lamps) noexcept
	{
		for (unsigned i = 0; i < lamps; ++i)
		{
			const auto bit = bit_index(object, i, lamps);
			if (bit / 32 < table.size() && (table[bit / 32] >> (bit % 32)) & 1) return true;
		}
		return false;
	}

	// Other bits in a word belong to native objects: change ours atomically, and
	// only when needed.
	inline bool set(std::span<std::uint32_t> table, unsigned object, unsigned lamp_number, unsigned lamps, bool on) noexcept
	{
		if (object >= scene_objects || lamp_number >= lamps || lamps > maximum_lamps || table.size() < table_words(lamps)) return false;
		const auto bit = bit_index(object, lamp_number, lamps);
		const std::atomic_ref<std::uint32_t> word(table[bit / 32]);
		const auto mask = std::uint32_t{1} << (bit % 32);
		if (((word.load(std::memory_order_relaxed) & mask) != 0) == on) return true;
		if (on) word.fetch_or(mask, std::memory_order_relaxed);
		else word.fetch_and(~mask, std::memory_order_relaxed);
		return true;
	}
}
