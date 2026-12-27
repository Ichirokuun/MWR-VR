#pragma once

#include <atomic>
#include <cstdint>

// Cross-thread signals from physical VR actions (melee hits, frag/flash throws)
// to the command thread so tutorial scripts waiting on notifyoncommand
// (+melee, +frag, +smoke) advance naturally from physical VR gestures.
namespace vr::gameplay::tutorial_notify
{
	inline std::atomic_uint64_t melee_events{};
	inline std::atomic_uint64_t frag_events{};
	inline std::atomic_uint64_t flash_events{};

	inline void signal_melee() noexcept { melee_events.fetch_add(1, std::memory_order_relaxed); }
	inline void signal_frag() noexcept { frag_events.fetch_add(1, std::memory_order_relaxed); }
	inline void signal_flash() noexcept { flash_events.fetch_add(1, std::memory_order_relaxed); }
}
