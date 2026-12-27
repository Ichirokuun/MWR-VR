#pragma once
#include "engine_stereo_view.hpp"
#include <cstdint>
#include <d3d11.h>
#include <wrl/client.h>

namespace vr::dlss_inputs
{
	// DLSS needs per-eye depth, motion vectors and the exact sub-pixel jitter the scene
	// was rendered with. MWR's native velocity target is R8G8_SNORM (too coarse and
	// undocumented), so motion vectors are rebuilt from the full-precision depth and the
	// per-eye view/projection data the stereo bridge already owns (camera reprojection;
	// dynamic objects keep their camera-relative vector, DLSS rejects the mismatch).
	struct jitter_px
	{
		float x{}, y{};
	};

	struct frame
	{
		Microsoft::WRL::ComPtr<ID3D11Texture2D> depth; // R32_FLOAT, reverse-Z (1 = near)
		Microsoft::WRL::ComPtr<ID3D11Texture2D> motion; // R16G16_FLOAT, pixels, previous - current
		jitter_px jitter{};                              // DLSS convention, render pixels
		unsigned width{}, height{};
		bool reset{};
	};

	// vr_upscaler == dlss (read live, safe from any thread).
	[[nodiscard]] bool wanted() noexcept;
	// Halton(2,3) sub-pixel phase for a stereo pair, in (-0.5, 0.5) pixels.
	[[nodiscard]] jitter_px sample(std::uint64_t pair) noexcept;
	// Replaces the engine's two-phase jitter written to a view slot (record +0x160/+0x164),
	// scaled to the engine's own jitter units. Returns false when the units are not known yet.
	[[nodiscard]] bool engine_jitter(std::uint64_t pair, float natural_x, float natural_y, float& out_x, float& out_y) noexcept;
	// Owner-thread: rebuild depth + motion for one rendered eye before the next eye reuses the depth target.
	void capture(ID3D11DeviceContext* context, std::uint64_t device_generation, std::uint64_t pair, unsigned eye,
		const engine_stereo_view::slot_pair& views, ID3D11DepthStencilView* scene_depth) noexcept;
	[[nodiscard]] bool take(std::uint64_t pair, unsigned eye, frame& output) noexcept;
	void invalidate() noexcept;
	[[nodiscard]] const char* status() noexcept;
}
