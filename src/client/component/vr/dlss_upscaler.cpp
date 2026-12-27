#include <std_include.hpp>
#include "dlss_upscaler.hpp"
#include "component/console.hpp"
#include <array>
#include <filesystem>
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_defs.h>
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_d3d.h>
#include <nvsdk_ngx_params.h>

namespace vr::dlss_upscaler
{
	namespace
	{
		constexpr const char* project_id = "0f4fd0e9-7a0e-4c3e-9a77-6f0f6b0a1b21"; // Overlord MWR VR (custom engine)
		// NGX logs every frame at level ON; keep only failures (the full log is in overlord-mwr/ngx/).
		void ngx_log(const char* message, NVSDK_NGX_Logging_Level, NVSDK_NGX_Feature)
		{
			if (!message) return;
			const std::string_view text{message};
			if (text.find("error") != std::string_view::npos || text.find("fail") != std::string_view::npos ||
			    text.find("Fail") != std::string_view::npos || text.find("Error") != std::string_view::npos)
				console::info("[DLSS NGX] %s", message);
		}

		NVSDK_NGX_PerfQuality_Value quality_for(const unsigned in_width, const unsigned out_width) noexcept
		{
			const float ratio = out_width ? float(in_width) / float(out_width) : 1.f;
			if (ratio >= 0.99f) return NVSDK_NGX_PerfQuality_Value_DLAA;
			if (ratio >= 0.62f) return NVSDK_NGX_PerfQuality_Value_MaxQuality;
			if (ratio >= 0.53f) return NVSDK_NGX_PerfQuality_Value_Balanced;
			return NVSDK_NGX_PerfQuality_Value_MaxPerf;
		}
	}

	struct renderer::impl
	{
		struct eye_feature
		{
			NVSDK_NGX_Handle* handle{};
			NVSDK_NGX_Parameter* parameters{};
			unsigned in_width{}, in_height{}, out_width{}, out_height{};
		};
		ID3D11Device* device{};
		std::uint64_t generation{};
		bool initialized{};
		bool unavailable{};
		std::array<eye_feature, 2> eyes{};
		std::string error{"none"};
		std::wstring data_path;
		std::wstring module_directory;
		std::array<const wchar_t*, 1> search_paths{};

		void release_features() noexcept
		{
			for (auto& eye : eyes)
			{
				if (eye.handle) NVSDK_NGX_D3D11_ReleaseFeature(eye.handle);
				if (eye.parameters) NVSDK_NGX_D3D11_DestroyParameters(eye.parameters);
				eye = {};
			}
		}
		void shutdown() noexcept
		{
			release_features();
			if (initialized && device) NVSDK_NGX_D3D11_Shutdown1(device);
			initialized = false;
			device = nullptr;
			generation = 0;
		}
		bool initialize(const d3d11::device_snapshot& graphics, std::string& out_error)
		{
			if (initialized && generation == graphics.generation && device == graphics.device.Get()) return true;
			shutdown();
			if (unavailable) { out_error = error; return false; }
			wchar_t module[MAX_PATH]{};
			GetModuleFileNameW(nullptr, module, MAX_PATH);
			module_directory = std::filesystem::path(module).parent_path().wstring();
			data_path = (std::filesystem::path(module_directory) / L"overlord-mwr" / L"ngx").wstring();
			std::error_code ignored;
			std::filesystem::create_directories(data_path, ignored);
			if (!std::filesystem::exists(std::filesystem::path(module_directory) / L"nvngx_dlss.dll"))
			{
				unavailable = true;
				error = out_error = "nvngx_dlss.dll is missing next to the game executable";
				return false;
			}
			search_paths = {module_directory.c_str()};
			NVSDK_NGX_FeatureCommonInfo info{};
			info.PathListInfo.Path = search_paths.data();
			info.PathListInfo.Length = static_cast<unsigned>(search_paths.size());
			info.LoggingInfo.LoggingCallback = ngx_log;
			info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_ON;
			info.LoggingInfo.DisableOtherLoggingSinks = false;
			auto result = NVSDK_NGX_D3D11_Init_with_ProjectID(project_id, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", data_path.c_str(),
				graphics.device.Get(), &info);
			if (NVSDK_NGX_FAILED(result))
			{
				char text[96];
				std::snprintf(text, sizeof(text), "NGX init failed (0x%08X); an RTX GPU and a recent driver are required", unsigned(result));
				unavailable = true;
				error = out_error = text;
				return false;
			}
			NVSDK_NGX_Parameter* capabilities{};
			result = NVSDK_NGX_D3D11_GetCapabilityParameters(&capabilities);
			int supported = 0, needs_driver = 0;
			if (NVSDK_NGX_SUCCEED(result) && capabilities)
			{
				NVSDK_NGX_Parameter_GetI(capabilities, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needs_driver);
				NVSDK_NGX_Parameter_GetI(capabilities, NVSDK_NGX_Parameter_SuperSampling_Available, &supported);
			}
			if (needs_driver || !supported)
			{
				NVSDK_NGX_D3D11_Shutdown1(graphics.device.Get());
				unavailable = true;
				error = out_error = needs_driver ? "DLSS needs a newer NVIDIA driver" : "DLSS is not available on this GPU";
				return false;
			}
			device = graphics.device.Get();
			generation = graphics.generation;
			initialized = true;
			console::info("[DLSS] NGX initialized\n");
			return true;
		}
		bool ensure_feature(const request& r, eye_feature& feature, std::string& out_error)
		{
			if (feature.handle && feature.in_width == r.in_width && feature.in_height == r.in_height &&
				feature.out_width == r.out_width && feature.out_height == r.out_height)
				return true;
			if (feature.handle) NVSDK_NGX_D3D11_ReleaseFeature(feature.handle);
			if (feature.parameters) NVSDK_NGX_D3D11_DestroyParameters(feature.parameters);
			feature = {};
			if (NVSDK_NGX_FAILED(NVSDK_NGX_D3D11_AllocateParameters(&feature.parameters)) || !feature.parameters)
			{
				out_error = "NGX parameter allocation failed";
				return false;
			}
			NVSDK_NGX_DLSS_Create_Params create{};
			create.Feature.InWidth = r.in_width;
			create.Feature.InHeight = r.in_height;
			create.Feature.InTargetWidth = r.out_width;
			create.Feature.InTargetHeight = r.out_height;
			create.Feature.InPerfQualityValue = quality_for(r.in_width, r.out_width);
			// Inverted (reverse-Z) depth, low-resolution motion vectors, linear float color
			// (the native copy ring decodes MWR's display sRGB into R16G16B16A16_FLOAT linear).
			create.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
				NVSDK_NGX_DLSS_Feature_Flags_MVLowRes | NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
			Microsoft::WRL::ComPtr<ID3D11DeviceContext> immediate;
			r.graphics.device->GetImmediateContext(&immediate);
			const auto result = NGX_D3D11_CREATE_DLSS_EXT(immediate.Get(), &feature.handle, feature.parameters, &create);
			if (NVSDK_NGX_FAILED(result))
			{
				char text[64];
				std::snprintf(text, sizeof(text), "DLSS feature creation failed (0x%08X)", unsigned(result));
				out_error = text;
				NVSDK_NGX_D3D11_DestroyParameters(feature.parameters);
				feature = {};
				return false;
			}
			feature.in_width = r.in_width;
			feature.in_height = r.in_height;
			feature.out_width = r.out_width;
			feature.out_height = r.out_height;
			console::info("[DLSS] eye %u feature ready: %ux%u -> %ux%u quality=%d\n", r.eye, r.in_width, r.in_height,
				r.out_width, r.out_height, int(create.Feature.InPerfQualityValue));
			return true;
		}
	};

	renderer::renderer() : state_(std::make_unique<impl>()) {}
	renderer::~renderer()
	{
		if (state_) state_->shutdown();
	}

	void renderer::reset() noexcept
	{
		if (state_) state_->shutdown();
	}

	const std::string& renderer::last_error() const noexcept { return state_->error; }

	bool renderer::evaluate(const request& r, std::string& error)
	{
		auto& s = *state_;
		if (!r.graphics || !r.color || !r.depth || !r.motion || !r.output || r.eye > 1 || !r.in_width || !r.in_height ||
			!r.out_width || !r.out_height)
		{
			error = "invalid DLSS arguments";
			return false;
		}
		if (!s.initialize(r.graphics, error)) return false;
		auto& feature = s.eyes[r.eye];
		if (!s.ensure_feature(r, feature, error))
		{
			s.error = error;
			return false;
		}
		// NGX records compute work on the immediate context; keep the engine's compute-stage cache valid.
		auto& context = *r.graphics.context.Get();
		Microsoft::WRL::ComPtr<ID3D11ComputeShader> old_shader;
		Microsoft::WRL::ComPtr<ID3D11Buffer> old_buffers[4];
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> old_views[8];
		Microsoft::WRL::ComPtr<ID3D11SamplerState> old_samplers[2];
		std::array<ID3D11UnorderedAccessView*, 4> old_uavs{};
		context.CSGetShader(&old_shader, nullptr, nullptr);
		for (unsigned i = 0; i < 4; ++i) context.CSGetConstantBuffers(i, 1, old_buffers[i].GetAddressOf());
		for (unsigned i = 0; i < 8; ++i) context.CSGetShaderResources(i, 1, old_views[i].GetAddressOf());
		for (unsigned i = 0; i < 2; ++i) context.CSGetSamplers(i, 1, old_samplers[i].GetAddressOf());
		context.CSGetUnorderedAccessViews(0, 4, old_uavs.data());

		NVSDK_NGX_D3D11_DLSS_Eval_Params eval{};
		eval.Feature.pInColor = r.color;
		eval.Feature.pInOutput = r.output;
		eval.Feature.InSharpness = r.sharpness;
		eval.pInDepth = r.depth;
		eval.pInMotionVectors = r.motion;
		eval.InJitterOffsetX = r.jitter_x;
		eval.InJitterOffsetY = r.jitter_y;
		eval.InRenderSubrectDimensions = {r.in_width, r.in_height};
		eval.InReset = r.reset ? 1 : 0;
		eval.InMVScaleX = r.mv_scale_x;
		eval.InMVScaleY = r.mv_scale_y;
		const auto result = NGX_D3D11_EVALUATE_DLSS_EXT(&context, feature.handle, feature.parameters, &eval);

		context.CSSetShader(old_shader.Get(), nullptr, 0);
		for (unsigned i = 0; i < 4; ++i) context.CSSetConstantBuffers(i, 1, old_buffers[i].GetAddressOf());
		for (unsigned i = 0; i < 8; ++i) context.CSSetShaderResources(i, 1, old_views[i].GetAddressOf());
		for (unsigned i = 0; i < 2; ++i) context.CSSetSamplers(i, 1, old_samplers[i].GetAddressOf());
		context.CSSetUnorderedAccessViews(0, 4, old_uavs.data(), nullptr);
		for (auto* uav : old_uavs)
			if (uav) uav->Release();
		if (NVSDK_NGX_FAILED(result))
		{
			char text[64];
			std::snprintf(text, sizeof(text), "DLSS evaluate failed (0x%08X)", unsigned(result));
			s.error = error = text;
			return false;
		}
		return true;
	}
}
