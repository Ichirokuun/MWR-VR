#include <std_include.hpp>
#include "dlss_inputs.hpp"
#include "native_render_contract.hpp"
#include "settings.hpp"
#include "dlss_neural.hpp"
#include "component/command.hpp"
#include "component/console.hpp"
#include "game/game.hpp"
#include "loader/component_loader.hpp"
#include <d3dcompiler.h>
#include <array>
#include <atomic>
#include <cmath>
#include <mutex>

namespace vr::dlss_inputs
{
	namespace
	{
		constexpr std::size_t origin_offset = 0x100, axis_offset = 0x10C, projection_offset = 0x40, jitter_offset = 0x160;
		constexpr std::size_t ring = 4;
		constexpr unsigned phase_count = 32;
		constexpr float natural_pixels = 0.25f; // H1 0x14058D4D0 T2x jitter magnitude in pixels

		constexpr const char* shader_text = R"hlsl(
cbuffer C : register(b0)
{
	float4 co, cr, cu, cf, cp;
	float4 po, pr, pu, pf, pp;
	float4 misc; // near, jitter ndc x, jitter ndc y, has previous
	float4 dims; // width, height, mv sign, 0
};
Texture2D<float> depth_in : register(t0);
RWTexture2D<float> depth_out : register(u0);
RWTexture2D<float2> mv_out : register(u1);
[numthreads(8, 8, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
	if (id.x >= (uint)dims.x || id.y >= (uint)dims.y) return;
	const float d = depth_in.Load(int3(id.xy, 0));
	depth_out[id.xy] = d;
	float2 mv = 0;
	if (misc.w > 0.5)
	{
		const float2 ndc = float2((id.x + 0.5) / dims.x * 2 - 1, 1 - (id.y + 0.5) / dims.y * 2);
		const float2 nu = ndc - misc.yz;
		const float zv = misc.x / max(d, 1e-8);
		const float xv = (nu.x - cp.z) * zv / cp.x;
		const float yv = (nu.y - cp.w) * zv / cp.y;
		const float3 rel = (co.xyz - po.xyz) - xv * cr.xyz + yv * cu.xyz + zv * cf.xyz;
		const float xp = -dot(rel, pr.xyz), yp = dot(rel, pu.xyz), zp = dot(rel, pf.xyz);
		if (zp > 1e-4)
		{
			const float2 pn = float2(pp.x * xp / zp + pp.z, pp.y * yp / zp + pp.w);
			const float2 dn = pn - nu;
			mv = float2(dn.x * 0.5 * dims.x, -dn.y * 0.5 * dims.y) * dims.z;
		}
	}
	mv_out[id.xy] = mv;
}
)hlsl";

		struct view_data
		{
			bool valid{};
			std::uint64_t generation{}, pair{};
			float origin[4]{}, right[4]{}, up[4]{}, forward[4]{}, projection[4]{}, jitter_ndc[2]{}, near_distance{};
		};
		struct slot
		{
			std::uint64_t pair{};
			Microsoft::WRL::ComPtr<ID3D11Texture2D> depth, motion;
			Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> depth_uav, motion_uav;
			jitter_px jitter{};
			unsigned width{}, height{};
			bool reset{}, ready{};
		};
		struct constants
		{
			float cur[5][4], prev[5][4], misc[4], dims[4];
		};
		struct state
		{
			Microsoft::WRL::ComPtr<ID3D11Device> device;
			Microsoft::WRL::ComPtr<ID3D11ComputeShader> shader;
			Microsoft::WRL::ComPtr<ID3D11Buffer> constant_buffer;
			Microsoft::WRL::ComPtr<ID3D11Texture2D> depth_copy;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> depth_view;
			std::array<std::array<slot, ring>, 2> slots{};
			std::array<view_data, 2> previous{};
			std::uint64_t generation{};
		};
		std::mutex mutex;
		state s;
		std::string last_error{"none"};
		std::atomic<float> unit_x{}, unit_y{};
		std::atomic_uint64_t captures{}, failures{}, resets{};
		std::atomic_bool readback_requested{};
		const game::dvar_t* upscaler_dvar{};
		const game::dvar_t* flip_dvar{};

		int flip_flags() noexcept
		{
			if (!flip_dvar) flip_dvar = game::Dvar_FindVar("vr_dlssFlip");
			return flip_dvar ? flip_dvar->current.integer : 2;
		}
		float halton(unsigned index, const unsigned base) noexcept
		{
			float f = 1.f, r = 0.f;
			while (index)
			{
				f /= float(base);
				r += f * float(index % base);
				index /= base;
			}
			return r;
		}
		float rf(const std::array<std::uint8_t, engine_stereo_view::h2_view_slot_size>& bytes, const std::size_t offset) noexcept
		{
			float value{};
			std::memcpy(&value, bytes.data() + offset, sizeof(value));
			return value;
		}
		bool fail(const char* reason)
		{
			last_error = reason;
			failures.fetch_add(1, std::memory_order_relaxed);
			return false;
		}
		DXGI_FORMAT depth_srv_format(const DXGI_FORMAT format) noexcept
		{
			switch (format)
			{
			case DXGI_FORMAT_R24G8_TYPELESS: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;
			case DXGI_FORMAT_R32_TYPELESS: return DXGI_FORMAT_R32_FLOAT;
			case DXGI_FORMAT_R16_TYPELESS: return DXGI_FORMAT_R16_UNORM;
			default: return DXGI_FORMAT_UNKNOWN;
			}
		}
		bool ensure_pipeline(ID3D11Device* const device)
		{
			if (s.device.Get() == device && s.shader) return true;
			s = {};
			Microsoft::WRL::ComPtr<ID3DBlob> blob, errors;
			if (FAILED(D3DCompile(shader_text, std::strlen(shader_text), "dlss_motion", nullptr, nullptr, "main", "cs_5_0",
				D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &blob, &errors)))
				return fail("motion shader compile");
			D3D11_BUFFER_DESC buffer{};
			buffer.ByteWidth = sizeof(constants);
			buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
			buffer.Usage = D3D11_USAGE_DEFAULT;
			if (FAILED(device->CreateComputeShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &s.shader)) ||
				FAILED(device->CreateBuffer(&buffer, nullptr, &s.constant_buffer)))
				return fail("motion pipeline");
			s.device = device;
			return true;
		}
		bool ensure_slot(ID3D11Device* const device, slot& target, const unsigned width, const unsigned height)
		{
			if (target.depth && target.width == width && target.height == height) return true;
			target = {};
			D3D11_TEXTURE2D_DESC desc{};
			desc.Width = width;
			desc.Height = height;
			desc.MipLevels = desc.ArraySize = 1;
			desc.SampleDesc.Count = 1;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
			desc.Format = DXGI_FORMAT_R32_FLOAT;
			if (FAILED(device->CreateTexture2D(&desc, nullptr, &target.depth)) ||
				FAILED(device->CreateUnorderedAccessView(target.depth.Get(), nullptr, &target.depth_uav)))
				return fail("depth slot");
			desc.Format = DXGI_FORMAT_R16G16_FLOAT;
			if (FAILED(device->CreateTexture2D(&desc, nullptr, &target.motion)) ||
				FAILED(device->CreateUnorderedAccessView(target.motion.Get(), nullptr, &target.motion_uav)))
				return fail("motion slot");
			target.width = width;
			target.height = height;
			return true;
		}
		void fill(view_data& out, const engine_stereo_view::eye_slot& view, const std::uint64_t generation, const std::uint64_t pair) noexcept
		{
			out = {};
			out.valid = true;
			out.generation = generation;
			out.pair = pair;
			for (unsigned i = 0; i < 3; ++i)
			{
				out.origin[i] = rf(view.bytes, origin_offset + i * 4);
				out.forward[i] = rf(view.bytes, axis_offset + i * 4);
				out.right[i] = rf(view.bytes, axis_offset + 0x0C + i * 4);
				out.up[i] = rf(view.bytes, axis_offset + 0x18 + i * 4);
			}
			out.jitter_ndc[0] = rf(view.bytes, jitter_offset);
			out.jitter_ndc[1] = rf(view.bytes, jitter_offset + 4);
			// MWR's view-slot finalizer (0x140592120) bakes slot +0x160/+0x164 into proj[8..9].
			// Strip that baked jitter so current/previous projections stay unjittered and
			// static-camera motion vectors are strictly zero.
			out.projection[0] = rf(view.bytes, projection_offset + 0 * 4);
			out.projection[1] = rf(view.bytes, projection_offset + 5 * 4);
			out.projection[2] = rf(view.bytes, projection_offset + 8 * 4) - out.jitter_ndc[0];
			out.projection[3] = rf(view.bytes, projection_offset + 9 * 4) - out.jitter_ndc[1];
			out.near_distance = rf(view.bytes, projection_offset + 14 * 4);
		}
		void copy_row(float (&row)[4], const float* const v3) noexcept
		{
			row[0] = v3[0];
			row[1] = v3[1];
			row[2] = v3[2];
			row[3] = 0.f;
		}
		void pack(float (&block)[5][4], const view_data& v) noexcept
		{
			copy_row(block[0], v.origin);
			copy_row(block[1], v.right);
			copy_row(block[2], v.up);
			copy_row(block[3], v.forward);
			std::memcpy(block[4], v.projection, sizeof(block[4]));
		}
		bool finite_view(const view_data& v) noexcept
		{
			for (const float value : {v.origin[0], v.origin[1], v.origin[2], v.projection[0], v.projection[1], v.projection[2],
				v.projection[3], v.jitter_ndc[0], v.jitter_ndc[1], v.near_distance})
				if (!std::isfinite(value)) return false;
			return v.projection[0] != 0.f && v.projection[1] != 0.f && v.near_distance > 0.f;
		}

		float half_to_float(const std::uint16_t h) noexcept
		{
			const int sign = (h >> 15) & 1, exponent = (h >> 10) & 31, mantissa = h & 1023;
			float value = exponent == 0 ? std::ldexp(float(mantissa), -24) : exponent == 31 ? INFINITY : std::ldexp(float(mantissa | 1024), exponent - 25);
			return sign ? -value : value;
		}
		// Debug: print motion vectors (and the engine's own velocity target) at a few pixels of this eye.
		void read_back(ID3D11Device* device, ID3D11DeviceContext* context, ID3D11Texture2D* motion, unsigned width, unsigned height)
		{
			D3D11_TEXTURE2D_DESC desc{};
			motion->GetDesc(&desc);
			desc.BindFlags = 0;
			desc.Usage = D3D11_USAGE_STAGING;
			desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
			if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return;
			context->CopyResource(staging.Get(), motion);
			D3D11_MAPPED_SUBRESOURCE map{};
			if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) return;
			Microsoft::WRL::ComPtr<ID3D11Texture2D> engine_staging;
			game::GfxImage* image{};
			std::memcpy(&image, reinterpret_cast<const void*>(native_render_contract::target_registry_base + 64 * native_render_contract::target_registry_stride), sizeof(image));
			D3D11_MAPPED_SUBRESOURCE engine_map{};
			bool engine_ok = false;
			if (image && image->texture.map)
			{
				auto* engine = static_cast<ID3D11Texture2D*>(image->texture.map);
				D3D11_TEXTURE2D_DESC ed{};
				engine->GetDesc(&ed);
				ed.BindFlags = 0;
				ed.Usage = D3D11_USAGE_STAGING;
				ed.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
				ed.MiscFlags = 0;
				if (SUCCEEDED(device->CreateTexture2D(&ed, nullptr, &engine_staging)))
				{
					context->CopyResource(engine_staging.Get(), engine);
					engine_ok = SUCCEEDED(context->Map(engine_staging.Get(), 0, D3D11_MAP_READ, 0, &engine_map));
				}
			}
			const unsigned points[][2]{{width / 2, height / 2}, {width / 4, height / 2}, {3 * width / 4, height / 2}, {width / 2, height / 4}, {width / 2, 3 * height / 4}};
			for (const auto& pt : points)
			{
				const auto* row = static_cast<const std::uint8_t*>(map.pData) + pt[1] * map.RowPitch;
				std::uint16_t h[2];
				std::memcpy(h, row + pt[0] * 4, 4);
				float ex = 0, ey = 0;
				if (engine_ok)
				{
					const auto* erow = static_cast<const std::int8_t*>(engine_map.pData) + pt[1] * engine_map.RowPitch;
					ex = erow[pt[0] * 2] / 127.f;
					ey = erow[pt[0] * 2 + 1] / 127.f;
				}
				console::info("[DLSS mv] (%u,%u) mv=(%.3f,%.3f) px  engine_velocity=(%.4f,%.4f)\n", pt[0], pt[1], half_to_float(h[0]), half_to_float(h[1]), ex, ey);
			}
			context->Unmap(staging.Get(), 0);
			if (engine_ok) context->Unmap(engine_staging.Get(), 0);
		}

		// MWR port probe: describe the native scene targets a temporal upscaler would consume.
		void probe()
		{
			for (const unsigned id : {4u, 13u, 14u, 64u, 65u, 66u})
			{
				game::GfxImage* image{};
				ID3D11RenderTargetView* rtv{};
				ID3D11DepthStencilView* dsv{};
				const auto base = native_render_contract::target_registry_base + id * native_render_contract::target_registry_stride;
				std::memcpy(&image, reinterpret_cast<const void*>(base), sizeof(image));
				std::memcpy(&rtv, reinterpret_cast<const void*>(base + sizeof(void*)), sizeof(rtv));
				std::memcpy(&dsv, reinterpret_cast<const void*>(base + 2 * sizeof(void*)), sizeof(dsv));
				Microsoft::WRL::ComPtr<ID3D11Resource> resource;
				if (id == 4 && dsv)
				{
					dsv->GetResource(&resource);
					D3D11_DEPTH_STENCIL_VIEW_DESC view{};
					dsv->GetDesc(&view);
					console::info("[DLSS probe] depth dsv format=%u dim=%u flags=0x%x\n", view.Format, view.ViewDimension, view.Flags);
				}
				else if (rtv) rtv->GetResource(&resource);
				else if (dsv) dsv->GetResource(&resource);
				Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
				if (!resource || FAILED(resource.As(&texture)))
				{
					console::info("[DLSS probe] target %u: no texture (image=%p rtv=%p dsv=%p)\n", id, image, rtv, dsv);
					continue;
				}
				D3D11_TEXTURE2D_DESC desc{};
				texture->GetDesc(&desc);
				console::info("[DLSS probe] target %u: %ux%u fmt=%u bind=0x%x mips=%u array=%u samples=%u usage=%u misc=0x%x rtv=%p dsv=%p\n",
					id, desc.Width, desc.Height, desc.Format, desc.BindFlags, desc.MipLevels, desc.ArraySize,
					desc.SampleDesc.Count, desc.Usage, desc.MiscFlags, rtv, dsv);
			}
			console::info("[DLSS inputs] %s\n", status());
		}
	}

	bool wanted() noexcept
	{
		if (!upscaler_dvar) upscaler_dvar = game::Dvar_FindVar(settings::upscaler.name);
		return upscaler_dvar && upscaler_dvar->current.integer == 2;
	}

	jitter_px sample(const std::uint64_t pair) noexcept
	{
		const auto index = unsigned(pair % phase_count) + 1;
		return {halton(index, 2) - 0.5f, halton(index, 3) - 0.5f};
	}

	bool engine_jitter(const std::uint64_t pair, const float natural_x, const float natural_y, float& out_x, float& out_y) noexcept
	{
		if (std::isfinite(natural_x) && std::abs(natural_x) > 0.f) unit_x.store(std::abs(natural_x) / natural_pixels, std::memory_order_relaxed);
		if (std::isfinite(natural_y) && std::abs(natural_y) > 0.f) unit_y.store(std::abs(natural_y) / natural_pixels, std::memory_order_relaxed);
		const auto ux = unit_x.load(std::memory_order_relaxed), uy = unit_y.load(std::memory_order_relaxed);
		if (ux <= 0.f || uy <= 0.f) return false;
		const auto flags = flip_flags();
		const auto p = sample(pair);
		out_x = p.x * ux * ((flags & 1) ? -1.f : 1.f);
		out_y = p.y * uy * ((flags & 2) ? -1.f : 1.f);
		return true;
	}

	void capture(ID3D11DeviceContext* const context, const std::uint64_t generation, const std::uint64_t pair, const unsigned eye,
		const engine_stereo_view::slot_pair& views, ID3D11DepthStencilView* const scene_depth) noexcept
	{
		// DLSS needs the jittered inputs; neural rendering alone needs the same depth + motion without jitter.
		if ((!wanted() && !dlss_neural::wanted()) || eye > 1 || !context || !scene_depth) return;
		try
		{
			std::lock_guard lock(mutex);
			Microsoft::WRL::ComPtr<ID3D11Device> device;
			context->GetDevice(&device);
			if (!device || !ensure_pipeline(device.Get())) return;
			Microsoft::WRL::ComPtr<ID3D11Resource> resource;
			Microsoft::WRL::ComPtr<ID3D11Texture2D> depth;
			scene_depth->GetResource(&resource);
			if (!resource || FAILED(resource.As(&depth))) { fail("depth resource"); return; }
			D3D11_TEXTURE2D_DESC desc{};
			depth->GetDesc(&desc);
			const auto srv_format = depth_srv_format(desc.Format);
			if (srv_format == DXGI_FORMAT_UNKNOWN || desc.SampleDesc.Count != 1 || desc.ArraySize != 1 || !desc.Width || !desc.Height)
			{
				fail("depth format");
				return;
			}
			// A private copy keeps the SRV clear of the engine's bound DSV.
			D3D11_TEXTURE2D_DESC copy_desc = desc;
			copy_desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			copy_desc.MiscFlags = 0;
			D3D11_TEXTURE2D_DESC have{};
			if (s.depth_copy) s.depth_copy->GetDesc(&have);
			if (!s.depth_copy || have.Width != copy_desc.Width || have.Height != copy_desc.Height || have.Format != copy_desc.Format)
			{
				s.depth_copy.Reset();
				s.depth_view.Reset();
				D3D11_SHADER_RESOURCE_VIEW_DESC view{};
				view.Format = srv_format;
				view.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
				view.Texture2D.MipLevels = 1;
				if (FAILED(device->CreateTexture2D(&copy_desc, nullptr, &s.depth_copy)) ||
					FAILED(device->CreateShaderResourceView(s.depth_copy.Get(), &view, &s.depth_view)))
				{
					fail("depth copy");
					return;
				}
			}
			if (s.generation != generation)
			{
				s.previous = {};
				s.generation = generation;
			}
			auto& target = s.slots[eye][pair % ring];
			if (!ensure_slot(device.Get(), target, desc.Width, desc.Height)) return;
			context->CopyResource(s.depth_copy.Get(), depth.Get());

			view_data current{};
			fill(current, views.eyes[eye], generation, pair);
			if (!finite_view(current)) { fail("view data"); return; }
			auto& previous = s.previous[eye];
			const jitter_px p{
				current.jitter_ndc[0] * 0.5f * float(desc.Width),
				-current.jitter_ndc[1] * 0.5f * float(desc.Height)};
			const bool has_previous = previous.valid && previous.generation == generation && finite_view(previous) &&
				pair > previous.pair && pair - previous.pair < 8;
			float travel = 0.f;
			if (has_previous)
				for (unsigned i = 0; i < 3; ++i)
					travel += (current.origin[i] - previous.origin[i]) * (current.origin[i] - previous.origin[i]);
			// A camera cut: far jump or a sudden turn (forward axes more than ~35 degrees apart).
			float facing = 1.f;
			if (has_previous)
			{
				facing = 0.f;
				for (unsigned i = 0; i < 3; ++i) facing += current.forward[i] * previous.forward[i];
			}
			const bool jumped = has_previous && (travel > 300.f * 300.f || facing < 0.82f);
			target.reset = !has_previous || jumped;
			if (target.reset) resets.fetch_add(1, std::memory_order_relaxed);
			constants buffer{};
			pack(buffer.cur, current);
			pack(buffer.prev, has_previous ? previous : current);
			buffer.misc[0] = current.near_distance;
			// Exact rendered NDC shift applied to this eye by finalize_view_slot_function.
			buffer.misc[1] = current.jitter_ndc[0];
			buffer.misc[2] = current.jitter_ndc[1];
			buffer.misc[3] = has_previous && !jumped ? 1.f : 0.f;
			buffer.dims[0] = float(desc.Width);
			buffer.dims[1] = float(desc.Height);
			buffer.dims[2] = (flip_flags() & 4) ? -1.f : 1.f;
			context->UpdateSubresource(s.constant_buffer.Get(), 0, nullptr, &buffer, 0, 0);

			// Only the compute stage is touched; restore it for the engine's state cache.
			Microsoft::WRL::ComPtr<ID3D11ComputeShader> old_shader;
			Microsoft::WRL::ComPtr<ID3D11Buffer> old_buffer;
			Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> old_srv;
			std::array<ID3D11UnorderedAccessView*, 2> old_uav{};
			context->CSGetShader(&old_shader, nullptr, nullptr);
			context->CSGetConstantBuffers(0, 1, &old_buffer);
			context->CSGetShaderResources(0, 1, &old_srv);
			context->CSGetUnorderedAccessViews(0, 2, old_uav.data());
			context->CSSetShader(s.shader.Get(), nullptr, 0);
			context->CSSetConstantBuffers(0, 1, s.constant_buffer.GetAddressOf());
			context->CSSetShaderResources(0, 1, s.depth_view.GetAddressOf());
			ID3D11UnorderedAccessView* uavs[2]{target.depth_uav.Get(), target.motion_uav.Get()};
			context->CSSetUnorderedAccessViews(0, 2, uavs, nullptr);
			context->Dispatch((desc.Width + 7) / 8, (desc.Height + 7) / 8, 1);
			ID3D11UnorderedAccessView* none_uav[2]{};
			context->CSSetUnorderedAccessViews(0, 2, none_uav, nullptr);
			ID3D11ShaderResourceView* none_srv{};
			context->CSSetShaderResources(0, 1, &none_srv);
			context->CSSetShader(old_shader.Get(), nullptr, 0);
			context->CSSetConstantBuffers(0, 1, old_buffer.GetAddressOf());
			context->CSSetShaderResources(0, 1, old_srv.GetAddressOf());
			context->CSSetUnorderedAccessViews(0, 2, old_uav.data(), nullptr);
			for (auto* uav : old_uav)
				if (uav) uav->Release();

			if (eye == 0 && readback_requested.exchange(false))
				read_back(device.Get(), context, target.motion.Get(), desc.Width, desc.Height);
			target.pair = pair;
			target.jitter = p;
			target.ready = true;
			previous = current;
			captures.fetch_add(1, std::memory_order_relaxed);
			last_error = "none";
		}
		catch (...) { failures.fetch_add(1, std::memory_order_relaxed); }
	}

	bool take(const std::uint64_t pair, const unsigned eye, frame& output) noexcept
	{
		if (eye > 1) return false;
		std::lock_guard lock(mutex);
		const auto& source = s.slots[eye][pair % ring];
		if (!source.ready || source.pair != pair) return false;
		output.depth = source.depth;
		output.motion = source.motion;
		output.jitter = source.jitter;
		output.width = source.width;
		output.height = source.height;
		output.reset = source.reset;
		return true;
	}

	void invalidate() noexcept
	{
		std::lock_guard lock(mutex);
		s = {};
	}

	const char* status() noexcept
	{
		static thread_local char text[256];
		std::lock_guard lock(mutex);
		std::snprintf(text, sizeof(text), "captures=%llu failures=%llu resets=%llu unit=%.6f/%.6f error=%s flip=%d",
			static_cast<unsigned long long>(captures.load()), static_cast<unsigned long long>(failures.load()),
			static_cast<unsigned long long>(resets.load()), unit_x.load(), unit_y.load(), last_error.c_str(), flip_flags());
		return text;
	}

	class component final : public component_interface
	{
		void post_unpack() override
		{
			command::add("vr_dlss_probe", [] { probe(); });
			command::add("vr_dlss_mv", [] { readback_requested.store(true); });
		}
	};
}
REGISTER_COMPONENT(vr::dlss_inputs::component)
