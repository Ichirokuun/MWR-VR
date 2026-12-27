#pragma once

#include "component/console.hpp"
#include "component/d3d11.hpp"
#include "engine_stereo_eye_resources.hpp"
#include "native_conversion_command_list.hpp"
#include "native_render_contract.hpp"
#include "game/game.hpp"

#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <intrin.h>
#include <thread>
#include <vector>

namespace vr::engine_stereo_parallel_passes
{
	inline thread_local void* active_worker_record{};
	// vr_parallelPasses: 0 native engine passes (default), -1 auto, 1 parallel.
	// Parallel recording draws wrong per-object meshes per eye (MWR's draw-list
	// functions are not thread-safe here), so it stays opt-in for debugging only.
	inline game::dvar_t* mode{};

	namespace detail
	{
		using draw_pass_fn = void(*)(void* record, void* draw_list, void* ctx_bundle, std::uint32_t param);

		struct ctx_bundle
		{
			ID3D11DeviceContext* context{};
			ID3D11CommandList* command_list{};
			std::uint32_t slot{};
			std::uint32_t busy{};
		};

		struct job
		{
			draw_pass_fn fn{};
			void* draw_list{};
			std::uint32_t param{};
		};

		constexpr std::size_t max_jobs = 40;
		constexpr std::uintptr_t h2_gpu_context_mutex_handle = 0x141167910;
		constexpr DWORD h2_gpu_context_mutex_timeout_ms = 200;

		class h2_gpu_mutex_guard
		{
		public:
			h2_gpu_mutex_guard() noexcept
			{
				const auto handle = *reinterpret_cast<HANDLE const*>(h2_gpu_context_mutex_handle);
				if (handle != nullptr)
				{
					const auto wait = WaitForSingleObject(handle, h2_gpu_context_mutex_timeout_ms);
					if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED)
					{
						handle_ = handle;
					}
				}
			}

			~h2_gpu_mutex_guard() noexcept
			{
				if (handle_ != nullptr)
				{
					ReleaseMutex(handle_);
				}
			}

			explicit operator bool() const noexcept { return handle_ != nullptr; }

		private:
			HANDLE handle_{};
		};

		class pool
		{
		public:
			pool() = default;
			~pool() { shutdown(); }

			void shutdown() noexcept
			{
				if (started_)
				{
					stop_.store(true, std::memory_order_release);
					generation_.fetch_add(1, std::memory_order_acq_rel);
					generation_.notify_all();
					for (auto& worker : workers_)
					{
						if (worker.joinable()) worker.join();
					}
					workers_.clear();
					started_ = false;
				}
				release_contexts();
			}

			void invalidate_device(const std::uint64_t generation) noexcept
			{
				if (device_generation_ == generation || generation == 0)
				{
					// Wait for any in-flight batch (caller is owner thread on teardown,
					// so batch_active_ is false, but guard defensively).
					abort_if_active();
					release_contexts();
				}
			}

			bool begin_eye_batch(void* const record, void* const frontend,
				const d3d11::device_snapshot& graphics, const std::uint64_t pair_id,
				const std::uint32_t eye) noexcept
			{
				if (batch_active_ || !record || !frontend || !graphics || !graphics.device || !graphics.context)
					return false;

				// Latch per stereo pair on Eye 0 so toggling vr_parallelPasses mid-frame
				// never mixes paths between the eyes (which mismatches
				// backend_dynamic_index_scope boundary counts).
				if (eye == 0 || pair_id_ != pair_id)
				{
					pair_id_ = pair_id;
					pair_mode_ = mode ? mode->current.integer : 0;
				}
				if (pair_mode_ == 0) return false; // untouched native z-prepass + opaque

				// Only check MWR's MT flags for the specific draw-list passes we execute.
				constexpr std::uint32_t our_passes[]{
					0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
					0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F,
					0x12, 0x13, 0x16,
					0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
					0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x4F, 0x50, 0x51, 0x52,
				};
				const auto* const mt_flags = reinterpret_cast<const std::uint32_t*>(
					static_cast<const std::uint8_t*>(frontend) + 0x540DB0);
				for (const auto p : our_passes)
				{
					if (mt_flags[p] != 0)
					{
						log_once_decline("mt_flag_nonzero", p);
						return false;
					}
				}

				const bool want_parallel = pair_mode_ > 0 || driver_command_lists(graphics);
				const bool use_parallel = want_parallel && ensure_ready(graphics);
				if (want_parallel && !use_parallel)
				{
					log_once_decline("ensure_ready_failed", 0);
				}

				const auto base = reinterpret_cast<std::uintptr_t>(record);
				auto* const flags_ptr = reinterpret_cast<std::uint8_t*>(base + 0x1C77);
				const auto flags = *flags_ptr;

				// Exact draw-list bucket check matching 0x1405B4560: all 12 bucket counts
				// in the 0x130-byte draw-list struct. Skipping empty lists eliminates ~32
				// wasted draw-list setups per frame in BOTH parallel and sequential modes.
				const auto has_draw_list_work = [](const void* const dl) noexcept -> bool
				{
					const auto* const p = static_cast<const std::uint8_t*>(dl);
					const auto u32 = [p](const std::size_t off) noexcept -> std::uint32_t
					{
						std::uint32_t v{};
						std::memcpy(&v, p + off, sizeof(v));
						return v;
					};
					return u32(0x00) > 1u || u32(0x18) > 1u ||
						u32(0x30) != 0u || u32(0x48) != 0u ||
						u32(0x60) != 0u || u32(0x78) != 0u ||
						u32(0x98) != 0u || u32(0xA8) != 0u ||
						u32(0xB8) != 0u || u32(0xD0) != 0u ||
						u32(0xE8) != 0u || u32(0xF8) != 0u;
				};

				// Build exact ordered job list matching 0x1405B82B0 (Z-prepass)
				// followed immediately by 0x1405B8000 (Opaque + 12 lightmaps + emissive).
				std::size_t count = 0;
				std::size_t considered = 0;
				const auto push = [&](const std::uintptr_t fn_addr, const std::uintptr_t offset,
					const std::uint32_t param) noexcept
				{
					++considered;
					auto* const dl = reinterpret_cast<void*>(base + offset);
					if (count < max_jobs && has_draw_list_work(dl))
					{
						jobs_[count++] = {
							reinterpret_cast<draw_pass_fn>(fn_addr),
							dl,
							param,
						};
					}
				};

				// --- Z-prepass (0x1405B82B0) ---
				push(0x140544460, 0x4278, 0);
				if ((flags & 0x20) == 0)
					push(0x140544710, 0x43A8, 0);
				push(0x1405B7D60, 0x2D18, 0);
				const std::uint32_t z_lightmap_end = (flags & 0x10) ? 13u : 2u;
				for (std::uint32_t i = 1; i < z_lightmap_end; ++i)
					push(0x1405B7D60, 0x2D18 + static_cast<std::uintptr_t>(i) * 0x130, i);
				push(0x1405B7D60, 0x3C88, 0xD);
				if ((flags & 0x20) == 0)
					push(0x1405B7D60, 0x3DB8, 0xE);
				push(0x1405B7B90, 0x2D18 + 0x0F * 0x130, 0);
				push(0x1405B7B90, 0x2D18 + 0x10 * 0x130, 1);

				z_count_ = static_cast<std::uint32_t>(count);

				// --- Opaque + 12 Lightmaps + Emissive + Pre-SSAO (0x1405B8000) ---
				push(0x140544FE0, 0x2D18, 0);
				for (std::uint32_t i = 1; i <= 12; ++i)
					push(0x140544890, 0x2E48 + static_cast<std::uintptr_t>(i - 1) * 0x130, i);
				push(0x140544FE0, 0x3C88, 0xD);
				if ((flags & 0x20) == 0)
					push(0x140544E60, 0x3DB8, 0xE);
				push(0x140544FE0, 0x4738, 0x16);
				push(0x1405449F0, 0x2D18 + 0x0F * 0x130, 0);

				total_jobs_ = static_cast<std::uint32_t>(count);
				batch_record_ = record;
				batch_frontend_ = frontend;
				immediate_context_ = graphics.context.Get();
				saved_flags_ = flags;
				batch_parallel_ = use_parallel;
				swapped_ssr_image_ = nullptr;
				saved_ssr_srv_ = nullptr;
				srv_bypassed_ = false;
				executed_until_ = 0;

				if (total_jobs_ == 0)
				{
					pending_workers_.store(0, std::memory_order_relaxed);
					batch_active_ = true;
					return true;
				}

				// Swap target 91 (SSR history) GfxImage::texture.shaderView directly to
				// this eye's isolated SRV. Used by BOTH deferred workers (which bypass
				// immediate-context hooks) and sequential mode (which bypasses per-draw
				// PSSetShaderResources 128 KiB hash-table lookups on AMD D3D11 & DXVK).
				if (auto* const isolated_srv = engine_stereo_eye_resources::isolated_shader_view(
					pair_id, eye, engine_stereo_eye_resources::isolated_target_id))
				{
					game::GfxImage* image{};
					std::memcpy(&image, reinterpret_cast<const void*>(
						native_render_contract::target_registry_base +
						engine_stereo_eye_resources::isolated_target_id *
							native_render_contract::target_registry_stride), sizeof(image));
					if (image != nullptr && image->texture.shaderView != nullptr &&
						image->texture.shaderView != isolated_srv)
					{
						swapped_ssr_image_ = image;
						saved_ssr_srv_ = image->texture.shaderView;
						image->texture.shaderView = isolated_srv;
					}
				}

				if (!use_parallel)
				{
					// Fast sequential immediate-context mode (AMD D3D11 & DXVK):
					// skips empty draw lists AND bypasses per-draw SRV hash-table hooks
					// because target 91 is already bound via target_registry[91].
					if (!logged_sequential_)
					{
						logged_sequential_ = true;
						console::info("[VR parallel] fast sequential: z_jobs=%u total_jobs=%u (considered=%zu)\n",
							z_count_, total_jobs_, considered);
					}
					if (swapped_ssr_image_ != nullptr)
					{
						engine_stereo_eye_resources::set_srv_hook_bypass(true);
						srv_bypassed_ = true;
					}
					batch_active_ = true;
					run_sequential_range(0, z_count_);
					return true;
				}

				// Build heaviest-first dispatch order so Opaque pass 0 (index z_count_)
				// starts recording immediately at t=0 alongside Z-prepass jobs, while
				// ExecuteCommandList still submits results_[0..total-1] in exact order.
				std::uint32_t d = 0;
				if (z_count_ < total_jobs_) dispatch_order_[d++] = z_count_; // Opaque pass 0
				for (std::uint32_t i = 0; i < z_count_; ++i) dispatch_order_[d++] = i;
				for (std::uint32_t i = z_count_ + 1; i < total_jobs_; ++i) dispatch_order_[d++] = i;
				for (std::uint32_t i = 0; i < total_jobs_; ++i)
				{
					results_[i] = nullptr;
					done_[i].store(0, std::memory_order_relaxed);
				}
				if (!logged_active_)
				{
					logged_active_ = true;
					console::info("[VR parallel] active: workers=%u z_jobs=%u total_jobs=%u (considered=%zu)\n",
						worker_count_, z_count_, total_jobs_, considered);
				}

				// Temporarily set bit 3 (0x08) on record+0x1C77 so 0x1400709C0/0x140070B00
				// use 100% stack-local deferred GfxCmdBufState (0x14059D600/0x14059C190)
				// instead of touching MWR's global GfxCmdBufState.
				*flags_ptr = static_cast<std::uint8_t>(flags | 0x08);

				next_job_.store(0, std::memory_order_relaxed);
				pending_workers_.store(worker_count_, std::memory_order_release);
				batch_active_ = true;

				// Wake all workers to record Z-prepass + Opaque draw lists concurrently.
				generation_.fetch_add(1, std::memory_order_acq_rel);
				generation_.notify_all();

				// Render thread helps record and incrementally submits finished Z-prepass
				// command lists in strict order as soon as each becomes ready, so the GPU
				// begins rasterizing Z-prepass while workers continue recording Opaque.
				drive_and_execute_range(0, z_count_);
				return true;
			}

			bool finish_opaque_batch(void* const record) noexcept
			{
				if (!batch_active_ || batch_record_ != record) return false;
				if (!batch_parallel_)
				{
					run_sequential_range(z_count_, total_jobs_);
					restore_batch_state();
					return true;
				}
				drive_and_execute_range(z_count_, total_jobs_);
				wait_workers_idle();
				restore_batch_state();
				return true;
			}

			void abort_if_active() noexcept
			{
				if (!batch_active_) return;
				if (batch_parallel_)
				{
					// Drain remaining jobs and release any unexecuted command lists cleanly.
					drive_until_range_done(0, total_jobs_);
					wait_workers_idle();
					for (std::uint32_t i = executed_until_; i < total_jobs_; ++i)
					{
						if (results_[i] != nullptr)
						{
							results_[i]->Release();
							results_[i] = nullptr;
						}
					}
				}
				restore_batch_state();
			}

		private:
			// Without driver command lists (AMD's D3D11 driver) the runtime records them
			// itself and replays every call on the render thread, so workers add cost.
			bool driver_command_lists(const d3d11::device_snapshot& graphics) noexcept
			{
				if (caps_generation_ != graphics.generation)
				{
					D3D11_FEATURE_DATA_THREADING caps{};
					command_lists_ = SUCCEEDED(graphics.device->CheckFeatureSupport(
						D3D11_FEATURE_THREADING, &caps, sizeof(caps))) && caps.DriverCommandLists;
					caps_generation_ = graphics.generation;
					console::info("[VR parallel] driver command lists=%u\n", command_lists_ ? 1u : 0u);
				}
				return command_lists_;
			}

			bool ensure_ready(const d3d11::device_snapshot& graphics) noexcept
			{
				if (device_generation_ == graphics.generation && device_.Get() == graphics.device.Get() &&
					!contexts_.empty() && started_)
				{
					return true;
				}
				release_contexts();
				const auto hw = std::thread::hardware_concurrency();
				worker_count_ = hw >= 8 ? 6u : (hw >= 4 ? (hw - 2u) : 2u);
				const std::uint32_t total_contexts = worker_count_ + 1u; // slot 0 = render thread
				contexts_.resize(total_contexts);
				for (std::uint32_t i = 0; i < total_contexts; ++i)
				{
					if (FAILED(graphics.device->CreateDeferredContext(0, &contexts_[i])) ||
						!contexts_[i] ||
						!native_conversion_command_list::mark_recording_context(contexts_[i].Get()))
					{
						release_contexts();
						return false;
					}
				}
				device_ = graphics.device;
				device_generation_ = graphics.generation;
				if (!started_)
				{
					stop_.store(false, std::memory_order_relaxed);
					workers_.reserve(worker_count_);
					try
					{
						for (std::uint32_t w = 1; w <= worker_count_; ++w)
						{
							workers_.emplace_back([this, w]() noexcept { worker_loop(w); });
						}
						started_ = true;
					}
					catch (...)
					{
						shutdown();
						return false;
					}
				}
				return true;
			}

			void release_contexts() noexcept
			{
				contexts_.clear();
				device_.Reset();
				device_generation_ = 0;
			}

			void run_one_job(const std::uint32_t slot, const std::uint32_t idx) noexcept
			{
				auto* const dc = contexts_[slot].Get();
				ctx_bundle bundle{dc, nullptr, slot, 0};
				const auto& item = jobs_[idx];
				item.fn(batch_record_, item.draw_list, &bundle, item.param);
				ID3D11CommandList* list{};
				if (SUCCEEDED(dc->FinishCommandList(FALSE, &list)) && list != nullptr)
				{
					(void)native_conversion_command_list::mark(list);
				}
				else
				{
					dc->ClearState();
					if (list != nullptr)
					{
						list->Release();
						list = nullptr;
					}
				}
				results_[idx] = list;
				done_[idx].store(1, std::memory_order_release);
			}

			void worker_loop(const std::uint32_t slot) noexcept
			{
				std::uint64_t seen = 0;
				while (true)
				{
					generation_.wait(seen, std::memory_order_acquire);
					if (stop_.load(std::memory_order_acquire)) break;
					seen = generation_.load(std::memory_order_acquire);

					active_worker_record = batch_record_;
					while (true)
					{
						const auto pos = next_job_.fetch_add(1, std::memory_order_relaxed);
						if (pos >= total_jobs_) break;
						run_one_job(slot, dispatch_order_[pos]);
					}
					active_worker_record = nullptr;
					pending_workers_.fetch_sub(1, std::memory_order_acq_rel);
				}
			}

			void drive_and_execute_range(const std::uint32_t begin, const std::uint32_t end) noexcept
			{
				std::uint32_t cursor = begin;
				while (cursor < end)
				{
					// Drain any consecutive ready command lists immediately into the GPU.
					if (done_[cursor].load(std::memory_order_acquire) != 0)
					{
						h2_gpu_mutex_guard gpu_lock;
						while (cursor < end && done_[cursor].load(std::memory_order_acquire) != 0)
						{
							if (auto* const list = results_[cursor])
							{
								immediate_context_->ExecuteCommandList(list, TRUE);
								list->Release();
								results_[cursor] = nullptr;
							}
							++cursor;
							executed_until_ = cursor;
						}
						continue;
					}
					// Help record remaining jobs while waiting for cursor to complete.
					const auto pos = next_job_.fetch_add(1, std::memory_order_relaxed);
					if (pos < total_jobs_)
					{
						active_worker_record = batch_record_;
						run_one_job(0, dispatch_order_[pos]);
						active_worker_record = nullptr;
					}
					else
					{
						_mm_pause();
					}
				}
			}

			void drive_until_range_done(const std::uint32_t begin, const std::uint32_t end) noexcept
			{
				active_worker_record = batch_record_;
				for (std::uint32_t check = begin; check < end; ++check)
				{
					while (done_[check].load(std::memory_order_acquire) == 0)
					{
						const auto pos = next_job_.fetch_add(1, std::memory_order_relaxed);
						if (pos < total_jobs_)
						{
							run_one_job(0, dispatch_order_[pos]);
						}
						else
						{
							_mm_pause();
						}
					}
				}
				active_worker_record = nullptr;
			}

			void execute_range(const std::uint32_t begin, const std::uint32_t end) noexcept
			{
				h2_gpu_mutex_guard gpu_lock;
				for (std::uint32_t i = begin; i < end; ++i)
				{
					if (auto* const list = results_[i])
					{
						immediate_context_->ExecuteCommandList(list, TRUE);
						list->Release();
						results_[i] = nullptr;
					}
					executed_until_ = i + 1;
				}
			}

			void wait_workers_idle() noexcept
			{
				while (pending_workers_.load(std::memory_order_acquire) != 0)
				{
					_mm_pause();
				}
			}

			void run_sequential_range(const std::uint32_t begin, const std::uint32_t end) noexcept
			{
				using init_bundle_fn = void(*)(void* frontend, void* out_bundle);
				const auto init_bundle = reinterpret_cast<init_bundle_fn>(0x140533990);
				for (std::uint32_t i = begin; i < end; ++i)
				{
					alignas(16) std::uint8_t bundle_storage[32]{};
					init_bundle(batch_frontend_, bundle_storage);
					const auto& item = jobs_[i];
					item.fn(batch_record_, item.draw_list, bundle_storage, item.param);
				}
			}

			void restore_batch_state() noexcept
			{
				if (srv_bypassed_)
				{
					engine_stereo_eye_resources::set_srv_hook_bypass(false);
					srv_bypassed_ = false;
				}
				if (swapped_ssr_image_ != nullptr)
				{
					swapped_ssr_image_->texture.shaderView = saved_ssr_srv_;
					swapped_ssr_image_ = nullptr;
					saved_ssr_srv_ = nullptr;
				}
				if (batch_record_ != nullptr)
				{
					if (batch_parallel_)
					{
						auto* const flags_ptr = reinterpret_cast<std::uint8_t*>(
							reinterpret_cast<std::uintptr_t>(batch_record_) + 0x1C77);
						*flags_ptr = saved_flags_;
					}
					batch_record_ = nullptr;
				}
				batch_frontend_ = nullptr;
				immediate_context_ = nullptr;
				batch_parallel_ = false;
				batch_active_ = false;
			}

			void log_once_decline(const char* const reason, const std::uint32_t detail) noexcept
			{
				if (!logged_decline_)
				{
					logged_decline_ = true;
					console::info("[VR parallel] declined: %s (detail=%u)\n", reason, detail);
				}
			}

			Microsoft::WRL::ComPtr<ID3D11Device> device_;
			std::uint64_t device_generation_{};
			std::uint64_t caps_generation_{};
			bool command_lists_{};
			std::uint64_t pair_id_{};
			int pair_mode_{};
			std::vector<Microsoft::WRL::ComPtr<ID3D11DeviceContext>> contexts_;
			std::vector<std::thread> workers_;
			std::uint32_t worker_count_{};
			bool started_{};
			bool logged_active_{};
			bool logged_sequential_{};
			bool logged_decline_{};

			std::atomic_bool stop_{};
			std::atomic_uint64_t generation_{};
			std::atomic_uint32_t next_job_{};
			std::atomic_uint32_t pending_workers_{};

			std::array<job, max_jobs> jobs_{};
			std::array<std::uint32_t, max_jobs> dispatch_order_{};
			std::array<ID3D11CommandList*, max_jobs> results_{};
			std::array<std::atomic_uint8_t, max_jobs> done_{};

			void* batch_record_{};
			void* batch_frontend_{};
			ID3D11DeviceContext* immediate_context_{};
			game::GfxImage* swapped_ssr_image_{};
			ID3D11ShaderResourceView* saved_ssr_srv_{};
			std::uint8_t saved_flags_{};
			std::uint32_t z_count_{};
			std::uint32_t total_jobs_{};
			std::uint32_t executed_until_{};
			bool batch_parallel_{};
			bool srv_bypassed_{};
			bool batch_active_{};
		};

		inline pool& instance() noexcept
		{
			static pool value;
			return value;
		}
	}

	inline bool begin_eye_batch(void* const record, void* const frontend,
		const d3d11::device_snapshot& graphics, const std::uint64_t pair_id,
		const std::uint32_t eye) noexcept
	{
		return detail::instance().begin_eye_batch(record, frontend, graphics, pair_id, eye);
	}

	inline bool finish_opaque_batch(void* const record) noexcept
	{
		return detail::instance().finish_opaque_batch(record);
	}

	inline void abort_if_active() noexcept
	{
		detail::instance().abort_if_active();
	}

	inline void invalidate_device(const std::uint64_t generation) noexcept
	{
		detail::instance().invalidate_device(generation);
	}

	inline void shutdown() noexcept
	{
		detail::instance().shutdown();
	}
}
