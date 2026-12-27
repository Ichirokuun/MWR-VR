#pragma once
#include "component/d3d11.hpp"
#include <memory>
#include <string>

namespace vr::dlss_neural
{
	// DLSS 5 neural rendering (DLSS-NR) as a same-resolution post pass. nvngx_dlssnr.dll only
	// implements the D3D12 entry points, so the pass runs on a private D3D12 device on the
	// game's adapter: the scene colour, depth and motion vectors are copied into D3D11/D3D12
	// shared textures, a shared fence orders the two devices on the GPU, and the neural output
	// comes back as a D3D11 texture. One feature instance per eye keeps each eye's history.
	// nvngx_dlssnr.dll is loaded from the game folder (it is not redistributed with the mod).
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
			ID3D11Texture2D* color;  // scene extent, any 8/10/16-bit colour format
			ID3D11Texture2D* depth;  // R32_FLOAT reverse-Z, scene extent
			ID3D11Texture2D* motion; // R16G16_FLOAT pixels, scene extent
			unsigned width, height;
			bool reset;
		};
		// Returns the neural output (R16G16B16A16_FLOAT, shader-readable) or null with a reason.
		// Call with the GPU queue lock held, like the other immediate-context passes.
		[[nodiscard]] ID3D11Texture2D* evaluate(const request&, std::string& error);
		void reset() noexcept;
		[[nodiscard]] std::string status() const;
	};

	// vr_neuralRendering (read live, safe from any thread).
	[[nodiscard]] bool wanted() noexcept;
}
