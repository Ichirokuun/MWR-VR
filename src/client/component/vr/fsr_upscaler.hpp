#pragma once
#include "component/d3d11.hpp"
#include <string>

namespace vr::fsr_upscaler
{
	// AMD FidelityFX Super Resolution 1.0 (spatial): EASU upscale + RCAS sharpen from the
	// native eye scene into the runtime's eye image. Same owner-thread, deferred-recording
	// contract as texture_blit::renderer; the source is the engine's LINEAR eye scene.
	class renderer
	{
		struct pipeline;
		std::unique_ptr<pipeline> state_;
		bool ensure(const d3d11::device_snapshot&, unsigned width, unsigned height, std::string& error);

	  public:
		renderer();
		~renderer();
		struct draw_request
		{
			const d3d11::device_snapshot& graphics;
			ID3D11Texture2D* source;
			ID3D11RenderTargetView* destination;
			unsigned width, height; // destination (eye image) extent
			float sharpness;        // RCAS stops of attenuation: 0 sharpest .. 2 softest
			float dim{};
		};
		bool draw(const draw_request&, std::string& error);
		void reset() noexcept;
	};
}
