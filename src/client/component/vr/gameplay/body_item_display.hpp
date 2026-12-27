#pragma once

#include "hands/pose_math.hpp"
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace vr::gameplay::body_item_display
{
	// Three display modes for interactive items attached to the full-body IK torso/waist:
	//   items (0): Full-body IK + real 3D item models positioned clear in front of the vest
	//   icons (1): Full-body IK + clean minimalist SVG-style icon badges at each slot
	//   none  (2): Full-body IK only (no stowed item visuals or icons on the body)
	enum class mode : int
	{
		items = 0,
		icons = 1,
		none = 2,
	};

	enum class icon_kind : unsigned
	{
		knife = 0,
		flashbang = 1,
		frag = 2,
		smoke = 3,
		claymore = 4,
		weapon = 5,
		flare = 6,
		magazine = 7,
		count = 8,
	};

	enum class slot_id : unsigned
	{
		knife = 0,
		tactical = 1,
		lethal = 2,
		abdomen = 3,
		left_waist = 4,
		right_waist = 5,
		magazine = 6, // Supply waist opposite the pistol holster.
		count = 7,
	};

	inline std::atomic<int> current_mode{static_cast<int>(mode::items)};

	inline mode current() noexcept
	{
		const int v = current_mode.load(std::memory_order_relaxed);
		if (v == static_cast<int>(mode::icons)) return mode::icons;
		if (v == static_cast<int>(mode::none)) return mode::none;
		return mode::items;
	}

	inline bool show_real_items() noexcept { return current() == mode::items; }
	inline bool show_svg_icons() noexcept { return current() == mode::icons; }

	struct slot_marker
	{
		bool active{};
		icon_kind icon{icon_kind::knife};
		hands::vec position{};
		hands::vec body_right{0.f, -1.f, 0.f};
		float units_per_meter{39.3700787f};
		std::chrono::steady_clock::time_point at{};
	};

	namespace detail
	{
		struct storage
		{
			std::mutex mutex;
			std::array<slot_marker, static_cast<std::size_t>(slot_id::count)> slots{};
		};

		inline storage& state() noexcept
		{
			static storage instance;
			return instance;
		}
	}

	inline void publish_slot(slot_id id,
		icon_kind icon,
		hands::vec position,
		hands::vec body_left,
		float units_per_meter) noexcept
	{
		const auto idx = static_cast<std::size_t>(id);
		if (idx >= static_cast<std::size_t>(slot_id::count)) return;
		for (float x : position) if (!std::isfinite(x) || std::abs(x) > 1e7f) return;
		for (float x : body_left) if (!std::isfinite(x)) return;
		if (!std::isfinite(units_per_meter) || units_per_meter <= 1.f) return;

		auto& st = detail::state();
		const std::lock_guard lock(st.mutex);
		st.slots[idx] = {
			true,
			icon,
			position,
			{-body_left[0], -body_left[1], -body_left[2]},
			units_per_meter,
			std::chrono::steady_clock::now()
		};
	}

	inline void clear_slot(slot_id id) noexcept
	{
		const auto idx = static_cast<std::size_t>(id);
		if (idx >= static_cast<std::size_t>(slot_id::count)) return;
		auto& st = detail::state();
		const std::lock_guard lock(st.mutex);
		st.slots[idx].active = false;
	}

	inline void clear_all() noexcept
	{
		auto& st = detail::state();
		const std::lock_guard lock(st.mutex);
		st.slots = {};
	}

	inline std::array<slot_marker, static_cast<std::size_t>(slot_id::count)> snapshot_fresh(
		std::chrono::milliseconds max_age = std::chrono::milliseconds(150)) noexcept
	{
		const auto now = std::chrono::steady_clock::now();
		std::array<slot_marker, static_cast<std::size_t>(slot_id::count)> out{};
		auto& st = detail::state();
		const std::lock_guard lock(st.mutex);
		for (std::size_t i = 0; i < out.size(); ++i)
		{
			const auto& s = st.slots[i];
			if (s.active && now >= s.at && (now - s.at) <= max_age)
				out[i] = s;
		}
		return out;
	}
}

namespace vr::gameplay::body_item_icons
{
	void initialize();
	void shutdown();
}
