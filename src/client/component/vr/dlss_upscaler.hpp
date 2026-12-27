#pragma once
#include "component/d3d11.hpp"
#include <memory>
#include <string>

namespace vr::dlss_upscaler
{
	// NVIDIA DLSS Super Resolution through NGX (D3D11). One feature instance per eye keeps
	// each eye's temporal history. Runs on the H2 device's immediate context under the GPU
	// queue lock; compute state it touches is saved and restored around evaluation.
	class renderer
	{
		struct impl;
		std::unique_ptr<impl> state_;

	  public:
		renderer();
		~renderer();
		struct request
		{
			const d3d11::device_snapshot& graphics;
			unsigned eye;
			ID3D11Texture2D* color;  // scene extent
			ID3D11Texture2D* depth;  // R32_FLOAT reverse-Z, scene extent
			ID3D11Texture2D* motion; // R16G16_FLOAT pixels, scene extent
			ID3D11Texture2D* output; // eye extent, UAV
			unsigned in_width, in_height, out_width, out_height;
			float jitter_x, jitter_y;
			float mv_scale_x, mv_scale_y;
			float sharpness;
			bool reset;
		};
		// False with a human-readable reason when DLSS cannot run (no RTX GPU, old driver, DLL missing).
		bool evaluate(const request&, std::string& error);
		// Drops features and NGX state (device loss, resolution change).
		void reset() noexcept;
		[[nodiscard]] const std::string& last_error() const noexcept;
	};
}
