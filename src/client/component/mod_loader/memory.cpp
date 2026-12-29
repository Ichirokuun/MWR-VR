#include <std_include.hpp>
#include "native.hpp"
#include "parts.hpp"
#include "component/console.hpp"
#include <utils/hook.hpp>

// h1-mod's PMem_Init: more room for a mod's assets and scripts. Address space is
// only reserved here; the game commits what it uses.
namespace mod_loader::memory
{
	namespace
	{
		constexpr std::uint64_t mem_low = 0x100000000;       // Stock 0x80000000.
		constexpr std::uint64_t mem_high = 0x100000000;      // Stock 0x80000000.
		constexpr std::uint64_t script_low = 0x100000;       // Stock.
		constexpr std::uint64_t script_high = 0x100000 + script_size; // Stock 0x100000.
		constexpr std::uint64_t phys_low = 0x700000000;      // Stock.
		constexpr std::uint64_t phys_high = 0x300000000;     // Stock.
		constexpr std::uint64_t stream = 0x2000000;

		void set_range(game::PhysicalMemory* target, unsigned char*& next, const std::uint64_t low, const std::uint64_t high, const int kind)
		{
			std::memset(target, 0, sizeof(*target));
			const std::uint64_t sizes[]{low, high};
			for (const auto side : {game::PHYS_ALLOC_LOW, game::PHYS_ALLOC_HIGH})
			{
				target->prim[side].buf = next;
				target->prim[side].pos = sizes[side];
				target->prim[side].unk1 = kind;
				next += sizes[side];
			}
		}

		void initialize()
		{
			constexpr auto total = mem_low + mem_high + script_low + script_high + phys_low + phys_high;
			auto* next = static_cast<unsigned char*>(VirtualAlloc(nullptr, total, MEM_RESERVE, PAGE_READWRITE));
			auto* stream_memory = static_cast<unsigned char*>(VirtualAlloc(nullptr, stream, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
			if (!next || !stream_memory)
			{
				MessageBoxA(nullptr, "Windows could not reserve the memory for the mod.", "ERROR", MB_ICONERROR);
				TerminateProcess(GetCurrentProcess(), 1);
			}
			*game::pmem_size = total;
			*game::pmem_buffer = next;
			set_range(game::g_mem, next, mem_low, mem_high, 0);
			set_range(game::g_scriptmem, next, script_low, script_high, 0);
			set_range(game::g_physmem, next, phys_low, phys_high, 2);
			*game::stream_size = stream;
			*game::stream_buffer = stream_memory;

			utils::hook::set<std::uint32_t>(native::script_memory_size, static_cast<std::uint32_t>(script_low + script_high));
		}
	}

	void install()
	{
		utils::hook::call(native::memory_init_call, initialize);
	}
}
