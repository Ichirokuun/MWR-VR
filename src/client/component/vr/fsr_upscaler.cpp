#include <std_include.hpp>
#include "fsr_upscaler.hpp"
#include "fsr1_source.hpp"
#include "native_conversion_command_list.hpp"
#include <d3dcompiler.h>
#pragma comment(lib, "d3dcompiler.lib")

namespace vr::fsr_upscaler
{
	namespace
	{
		constexpr char vertex_source[] = R"(
float4 main(uint vertex_id : SV_VertexID) : SV_Position
{
    const float2 positions[3] = {float2(-1,-1), float2(-1,3), float2(3,-1)};
    return float4(positions[vertex_id], 0, 1);
})";
		// FSR is specified for perceptual input: the linear scene is taken to gamma 2.0 (sqrt)
		// for EASU, kept there across both passes, and squared back to linear at the end.
		constexpr char easu_wrapper[] = R"(
#define FSR_EASU_F 1
Texture2D<float4> src : register(t0);
SamplerState smp : register(s0);
cbuffer Constants : register(b0) { uint4 con0; uint4 con1; uint4 con2; uint4 con3; };
AF4 FsrEasuRF(AF2 p) { return sqrt(max(src.GatherRed(smp, p), 0)); }
AF4 FsrEasuGF(AF2 p) { return sqrt(max(src.GatherGreen(smp, p), 0)); }
AF4 FsrEasuBF(AF2 p) { return sqrt(max(src.GatherBlue(smp, p), 0)); }
)";
		constexpr char easu_main[] = R"(
float4 main(float4 position : SV_Position) : SV_Target
{
    AF3 color;
    FsrEasuF(color, AU2(position.xy), con0, con1, con2, con3);
    return float4(color, 1);
})";
		constexpr char rcas_wrapper[] = R"(
#define FSR_RCAS_F 1
Texture2D<float4> src : register(t0);
cbuffer Constants : register(b0) { uint4 con; float dim; float3 padding; };
AF4 FsrRcasLoadF(ASU2 p) { return src.Load(int3(p, 0)); }
void FsrRcasInputF(inout AF1 r, inout AF1 g, inout AF1 b) {}
)";
		constexpr char rcas_main[] = R"(
float4 main(float4 position : SV_Position) : SV_Target
{
    AF3 color;
    FsrRcasF(color.r, color.g, color.b, AU2(position.xy), con);
    color = saturate(color);
    return float4(color * color * (1 - dim), 1);
})";
		std::string assemble(const char* wrapper, const char* entry)
		{
			std::string text = "#define A_GPU 1\n#define A_HLSL 1\n";
			for (const char* part : fsr1_source::ffx_a)
				text += part;
			text += wrapper;
			for (const char* part : fsr1_source::ffx_fsr1)
				text += part;
			text += entry;
			return text;
		}
		bool compile(const std::string& text, const char* target, Microsoft::WRL::ComPtr<ID3DBlob>& blob, std::string& error)
		{
			Microsoft::WRL::ComPtr<ID3DBlob> errors;
			if (SUCCEEDED(D3DCompile(text.data(), text.size(), "fsr1", nullptr, nullptr, "main", target,
			                         D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &errors)))
				return true;
			error = "FSR shader compilation failed";
			if (errors)
				error += ": " + std::string(static_cast<const char*>(errors->GetBufferPointer()),
				                            (std::min)(std::size_t(2048), errors->GetBufferSize()));
			return false;
		}
		unsigned bits(const float value) noexcept
		{
			unsigned result;
			std::memcpy(&result, &value, sizeof(result));
			return result;
		}
		unsigned half_pair(const float value) noexcept
		{
			// Packed half2 of (value, value), only used by the 16-bit RCAS path; kept for constant parity.
			const unsigned b = bits(value);
			const unsigned sign = (b >> 16) & 0x8000u;
			int exponent = int((b >> 23) & 0xff) - 127 + 15;
			unsigned mantissa = (b >> 13) & 0x3ffu;
			unsigned half = exponent <= 0 ? sign : exponent >= 31 ? (sign | 0x7c00u) : (sign | unsigned(exponent) << 10 | mantissa);
			return half | (half << 16);
		}
	}

	struct renderer::pipeline
	{
		Microsoft::WRL::ComPtr<ID3D11Device> device;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext> deferred;
		Microsoft::WRL::ComPtr<ID3D11VertexShader> vertex;
		Microsoft::WRL::ComPtr<ID3D11PixelShader> easu, rcas;
		Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler;
		Microsoft::WRL::ComPtr<ID3D11RasterizerState> rasterizer;
		Microsoft::WRL::ComPtr<ID3D11DepthStencilState> depth;
		Microsoft::WRL::ComPtr<ID3D11BlendState> blend;
		Microsoft::WRL::ComPtr<ID3D11Buffer> easu_constants, rcas_constants;
		Microsoft::WRL::ComPtr<ID3D11Texture2D> intermediate;
		Microsoft::WRL::ComPtr<ID3D11RenderTargetView> intermediate_target;
		Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> intermediate_view;
		unsigned intermediate_width{}, intermediate_height{};
		struct cached
		{
			Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> view;
		};
		std::array<cached, 8> sources;
		unsigned cursor{};
	};

	renderer::renderer() = default;
	renderer::~renderer() = default;
	void renderer::reset() noexcept { state_.reset(); }

	bool renderer::ensure(const d3d11::device_snapshot& graphics, const unsigned width, const unsigned height, std::string& error)
	{
		if (state_ && state_->device.Get() == graphics.device.Get() && state_->deferred)
		{
			if (state_->intermediate_width == width && state_->intermediate_height == height)
				return true;
		}
		else
		{
			state_ = std::make_unique<pipeline>();
			Microsoft::WRL::ComPtr<ID3DBlob> vertex, easu, rcas;
			if (!compile(vertex_source, "vs_5_0", vertex, error) ||
			    !compile(assemble(easu_wrapper, easu_main), "ps_5_0", easu, error) ||
			    !compile(assemble(rcas_wrapper, rcas_main), "ps_5_0", rcas, error))
			{
				state_.reset();
				return false;
			}
			D3D11_SAMPLER_DESC sampler{};
			sampler.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
			sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
			sampler.MaxLOD = D3D11_FLOAT32_MAX;
			D3D11_RASTERIZER_DESC raster{};
			raster.FillMode = D3D11_FILL_SOLID;
			raster.CullMode = D3D11_CULL_NONE;
			raster.DepthClipEnable = TRUE;
			D3D11_DEPTH_STENCIL_DESC depth{};
			depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
			D3D11_BLEND_DESC blend{};
			blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
			D3D11_BUFFER_DESC buffer{};
			buffer.ByteWidth = 64;
			buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			buffer.Usage = D3D11_USAGE_DEFAULT;
			auto& s = *state_;
			if (FAILED(graphics.device->CreateDeferredContext(0, &s.deferred)) ||
			    !native_conversion_command_list::mark_recording_context(s.deferred.Get()) ||
			    FAILED(graphics.device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &s.vertex)) ||
			    FAILED(graphics.device->CreatePixelShader(easu->GetBufferPointer(), easu->GetBufferSize(), nullptr, &s.easu)) ||
			    FAILED(graphics.device->CreatePixelShader(rcas->GetBufferPointer(), rcas->GetBufferSize(), nullptr, &s.rcas)) ||
			    FAILED(graphics.device->CreateSamplerState(&sampler, &s.sampler)) ||
			    FAILED(graphics.device->CreateRasterizerState(&raster, &s.rasterizer)) ||
			    FAILED(graphics.device->CreateDepthStencilState(&depth, &s.depth)) ||
			    FAILED(graphics.device->CreateBlendState(&blend, &s.blend)) ||
			    FAILED(graphics.device->CreateBuffer(&buffer, nullptr, &s.easu_constants)) ||
			    FAILED(graphics.device->CreateBuffer(&buffer, nullptr, &s.rcas_constants)))
			{
				state_.reset();
				error = "FSR D3D11 pipeline creation failed";
				return false;
			}
			s.device = graphics.device;
		}
		auto& s = *state_;
		s.intermediate.Reset();
		s.intermediate_target.Reset();
		s.intermediate_view.Reset();
		D3D11_TEXTURE2D_DESC description{};
		description.Width = width;
		description.Height = height;
		description.MipLevels = description.ArraySize = 1;
		description.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
		description.SampleDesc.Count = 1;
		description.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		if (FAILED(graphics.device->CreateTexture2D(&description, nullptr, &s.intermediate)) ||
		    FAILED(graphics.device->CreateRenderTargetView(s.intermediate.Get(), nullptr, &s.intermediate_target)) ||
		    FAILED(graphics.device->CreateShaderResourceView(s.intermediate.Get(), nullptr, &s.intermediate_view)))
		{
			s.intermediate.Reset();
			error = "FSR intermediate target creation failed";
			return false;
		}
		s.intermediate_width = width;
		s.intermediate_height = height;
		return true;
	}

	bool renderer::draw(const draw_request& request, std::string& error)
	{
		const auto& [graphics, source, destination, width, height, sharpness, dim] = request;
		if (!graphics || !source || !destination || !width || !height || width > 8192 || height > 8192)
		{
			error = "invalid FSR arguments";
			return false;
		}
		Microsoft::WRL::ComPtr<ID3D11Resource> target;
		destination->GetResource(&target);
		if (target.Get() == source || graphics.context->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
		{
			error = "FSR requires separate source/output on an immediate-context device";
			return false;
		}
		if (!ensure(graphics, width, height, error))
			return false;
		auto& s = *state_;
		D3D11_TEXTURE2D_DESC source_description{};
		source->GetDesc(&source_description);
		if (source_description.MipLevels != 1 || source_description.ArraySize != 1 || source_description.SampleDesc.Count != 1 ||
		    !source_description.Width || !source_description.Height)
		{
			error = "FSR source is not a single sampled 2D image";
			return false;
		}
		pipeline::cached* cached = nullptr;
		for (auto& entry : s.sources)
			if (entry.texture.Get() == source)
			{
				cached = &entry;
				break;
			}
		if (!cached)
		{
			auto& entry = s.sources[s.cursor++ % s.sources.size()];
			entry = {};
			D3D11_SHADER_RESOURCE_VIEW_DESC view{};
			view.Format = source_description.Format;
			view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			view.Texture2D.MipLevels = 1;
			if (FAILED(graphics.device->CreateShaderResourceView(source, &view, &entry.view)))
			{
				error = "FSR source view creation failed";
				return false;
			}
			entry.texture = source;
			cached = &entry;
		}
		const float in_x = float(source_description.Width), in_y = float(source_description.Height);
		const float out_x = float(width), out_y = float(height);
		struct easu_constants { unsigned con0[4], con1[4], con2[4], con3[4]; } easu{};
		easu.con0[0] = bits(in_x / out_x);
		easu.con0[1] = bits(in_y / out_y);
		easu.con0[2] = bits(.5f * in_x / out_x - .5f);
		easu.con0[3] = bits(.5f * in_y / out_y - .5f);
		easu.con1[0] = bits(1.f / in_x);
		easu.con1[1] = bits(1.f / in_y);
		easu.con1[2] = bits(1.f / in_x);
		easu.con1[3] = bits(-1.f / in_y);
		easu.con2[0] = bits(-1.f / in_x);
		easu.con2[1] = bits(2.f / in_y);
		easu.con2[2] = bits(1.f / in_x);
		easu.con2[3] = bits(2.f / in_y);
		easu.con3[0] = bits(0.f);
		easu.con3[1] = bits(4.f / in_y);
		const float stops = std::isfinite(sharpness) ? std::clamp(sharpness, 0.f, 2.f) : .2f;
		const float sharp = std::exp2(-stops);
		struct rcas_constants { unsigned con[4]; float dim; float padding[3]; } rcas{};
		rcas.con[0] = bits(sharp);
		rcas.con[1] = half_pair(sharp);
		rcas.dim = std::isfinite(dim) ? std::clamp(dim, 0.f, 1.f) : 0.f;
		auto& ctx = *s.deferred.Get();
		ctx.ClearState();
		ctx.UpdateSubresource(s.easu_constants.Get(), 0, nullptr, &easu, 0, 0);
		ctx.UpdateSubresource(s.rcas_constants.Get(), 0, nullptr, &rcas, 0, 0);
		const float blend[4]{};
		ctx.OMSetBlendState(s.blend.Get(), blend, D3D11_DEFAULT_SAMPLE_MASK);
		ctx.OMSetDepthStencilState(s.depth.Get(), 0);
		ctx.RSSetState(s.rasterizer.Get());
		const D3D11_VIEWPORT viewport{0, 0, out_x, out_y, 0, 1};
		ctx.RSSetViewports(1, &viewport);
		ctx.IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		ctx.VSSetShader(s.vertex.Get(), nullptr, 0);
		ctx.PSSetSamplers(0, 1, s.sampler.GetAddressOf());
		// EASU: scene -> intermediate (gamma space, output resolution).
		ID3D11RenderTargetView* intermediate_target = s.intermediate_target.Get();
		ctx.OMSetRenderTargets(1, &intermediate_target, nullptr);
		ctx.PSSetShader(s.easu.Get(), nullptr, 0);
		ctx.PSSetShaderResources(0, 1, cached->view.GetAddressOf());
		ctx.PSSetConstantBuffers(0, 1, s.easu_constants.GetAddressOf());
		ctx.Draw(3, 0);
		// RCAS: intermediate -> eye image (linear).
		ID3D11ShaderResourceView* none = nullptr;
		ctx.PSSetShaderResources(0, 1, &none);
		ctx.OMSetRenderTargets(1, &destination, nullptr);
		ctx.PSSetShader(s.rcas.Get(), nullptr, 0);
		ctx.PSSetShaderResources(0, 1, s.intermediate_view.GetAddressOf());
		ctx.PSSetConstantBuffers(0, 1, s.rcas_constants.GetAddressOf());
		ctx.Draw(3, 0);
		Microsoft::WRL::ComPtr<ID3D11CommandList> commands;
		if (FAILED(ctx.FinishCommandList(FALSE, &commands)))
		{
			error = "FSR recording failed";
			return false;
		}
		if (!native_conversion_command_list::mark(commands.Get()))
		{
			error = "FSR command ownership marker failed";
			return false;
		}
		const auto queue = d3d11::acquire_gpu_queue_interop();
		graphics.context->ExecuteCommandList(commands.Get(), TRUE);
		if (FAILED(graphics.device->GetDeviceRemovedReason()))
		{
			error = "FSR device was removed";
			return false;
		}
		return true;
	}
}
