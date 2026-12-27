#pragma once

#include "../../spatial_math.hpp"
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <mutex>

namespace vr::gameplay::hands::solved_arms_bridge
{
	using spatial_math::vec;

	struct snapshot
	{
		std::array<bool, 2> valid{};
		std::array<vec, 2> shoulder{};
		std::array<vec, 2> elbow{};
		std::array<vec, 2> wrist{};
	};

	namespace detail
	{
		struct hand_entry
		{
			bool valid{};
			std::uint64_t generation{};
			std::chrono::steady_clock::time_point at{};
			vec shoulder{};
			vec elbow{};
			vec wrist{};
		};

		struct storage
		{
			std::mutex mutex;
			std::array<hand_entry, 2> hands{};
		};

		inline storage& state() noexcept
		{
			static storage instance;
			return instance;
		}

		inline bool finite_vec(const vec& v) noexcept
		{
			return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
		}
	}

	// Publish exact solved world-space VR arm bones (shoulder/elbow/wrist) per visible hand.
	// Dual-wielding updates each hand independently without overwriting the other.
	inline void publish(std::uint64_t generation,
		unsigned visible_mask,
		const std::array<vec, 2>& shoulder,
		const std::array<vec, 2>& elbow,
		const std::array<vec, 2>& wrist) noexcept
	{
		if (!visible_mask) return;
		const auto now = std::chrono::steady_clock::now();
		auto& st = detail::state();
		const std::lock_guard lock(st.mutex);
		for (int h = 0; h < 2; ++h)
		{
			if (!(visible_mask & (1u << h))) continue;
			if (!detail::finite_vec(shoulder[h]) || !detail::finite_vec(elbow[h]) || !detail::finite_vec(wrist[h]))
				continue;
			st.hands[h] = {true, generation, now, shoulder[h], elbow[h], wrist[h]};
		}
	}

	inline snapshot latest(std::uint64_t generation) noexcept
	{
		snapshot out{};
		const auto now = std::chrono::steady_clock::now();
		auto& st = detail::state();
		const std::lock_guard lock(st.mutex);
		for (int h = 0; h < 2; ++h)
		{
			const auto& e = st.hands[h];
			if (!e.valid || e.generation != generation) continue;
			if (now < e.at || (now - e.at) > std::chrono::milliseconds(150)) continue;
			out.valid[h] = true;
			out.shoulder[h] = e.shoulder;
			out.elbow[h] = e.elbow;
			out.wrist[h] = e.wrist;
		}
		return out;
	}

	inline void reset() noexcept
	{
		auto& st = detail::state();
		const std::lock_guard lock(st.mutex);
		st.hands = {};
	}
}
