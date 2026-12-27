#include <std_include.hpp>
#include "dlss_neural.hpp"
#include "component/command.hpp"
#include "component/console.hpp"
#include "game/game.hpp"
#include "loader/component_loader.hpp"
#include <array>
#include <atomic>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <filesystem>
#include <mutex>
#include <nvsdk_ngx.h>
#include <nvsdk_ngx_defs.h>
#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_params.h>

namespace vr::dlss_neural
{
	namespace
	{
		constexpr const char* project_id = "0f4fd0e9-7a0e-4c3e-9a77-6f0f6b0a1b21"; // Overlord MWR VR (custom engine)
		constexpr unsigned long long application_id = 141959980ull;
		constexpr NVSDK_NGX_Feature feature_id = static_cast<NVSDK_NGX_Feature>(0x12); // DLSS-NR (sl.dlss_nr -> NGX)
		constexpr std::size_t allocator_count = 3;
		// nvngx_dlssnr.dll 310.8: the snippet logger's callback slot. Only written when the image matches.
		constexpr std::uintptr_t snippet_log_slot = 0x1142740;
		constexpr DWORD snippet_image_size = 0x9e41000;

		const game::dvar_t* neural_dvar{};
		const game::dvar_t* intensity_dvar{};
		// vr_neuralIntensity percent -> DLSSNR.Intensity (0..1), read live.
		float intensity() noexcept
		{
			if (!intensity_dvar) intensity_dvar = game::Dvar_FindVar("vr_neuralIntensity");
			return intensity_dvar ? std::clamp(intensity_dvar->current.value, 0.f, 100.f) * .01f : 1.f;
		}
		std::atomic<std::uint64_t> evaluations{0};
		std::atomic<bool> snippet_logging{true};

		using create_device_t = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
		using init_ext_t = NVSDK_NGX_Result(__cdecl*)(unsigned long long, const wchar_t*, ID3D12Device*, NVSDK_NGX_Version, const NVSDK_NGX_Parameter*);
		using create_feature_t = NVSDK_NGX_Result(__cdecl*)(ID3D12GraphicsCommandList*, NVSDK_NGX_Feature, NVSDK_NGX_Parameter*, NVSDK_NGX_Handle**);
		using eval_feature_t = NVSDK_NGX_Result(__cdecl*)(ID3D12GraphicsCommandList*, const NVSDK_NGX_Handle*, const NVSDK_NGX_Parameter*, void*);
		using release_feature_t = NVSDK_NGX_Result(__cdecl*)(NVSDK_NGX_Handle*);

		HMODULE snippet_module{};
		HMODULE ngx_core_module{};

		// The snippet only serves callers that live in the NGX core module ("Not called from NGX
		// runtime"). The core refuses an unsigned/modified snippet, so the mod loads it itself and
		// lets the snippet see the core as its caller. Calls that originate in the snippet itself
		// (resources, other modules) are untouched.
		BOOL resolve_caller(const DWORD flags, HMODULE self, HMODULE* out) noexcept
		{
			if ((flags & GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS) && self && self != snippet_module && ngx_core_module)
			{
				wchar_t path[MAX_PATH]{};
				GetModuleFileNameW(self, path, MAX_PATH);
				if (!wcsstr(path, L"nvngx.dll"))
				{
					*out = ngx_core_module;
					return TRUE;
				}
			}
			*out = self;
			return self != nullptr;
		}
		BOOL WINAPI caller_proxy_a(const DWORD flags, LPCSTR address, HMODULE* out)
		{
			HMODULE self{};
			if (!GetModuleHandleExA(flags, address, &self)) { *out = nullptr; return FALSE; }
			return resolve_caller(flags, self, out);
		}
		BOOL WINAPI caller_proxy_w(const DWORD flags, LPCWSTR address, HMODULE* out)
		{
			HMODULE self{};
			if (!GetModuleHandleExW(flags, address, &self)) { *out = nullptr; return FALSE; }
			return resolve_caller(flags, self, out);
		}
		bool patch_import(HMODULE module, const char* function, void* replacement) noexcept
		{
			const auto* base = reinterpret_cast<const BYTE*>(module);
			const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
			const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
			const auto& directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
			if (!directory.VirtualAddress) return false;
			bool patched = false;
			for (auto* descriptor = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + directory.VirtualAddress); descriptor->Name; ++descriptor)
			{
				auto* thunk = reinterpret_cast<IMAGE_THUNK_DATA*>(const_cast<BYTE*>(base) + descriptor->FirstThunk);
				const auto* original = reinterpret_cast<const IMAGE_THUNK_DATA*>(base + descriptor->OriginalFirstThunk);
				for (; original->u1.AddressOfData; ++original, ++thunk)
				{
					if (original->u1.Ordinal & IMAGE_ORDINAL_FLAG64) continue;
					const auto* name = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + original->u1.AddressOfData);
					if (std::strcmp(name->Name, function) != 0) continue;
					DWORD old{};
					if (!VirtualProtect(&thunk->u1.Function, sizeof(thunk->u1.Function), PAGE_READWRITE, &old)) continue;
					thunk->u1.Function = reinterpret_cast<ULONGLONG>(replacement);
					VirtualProtect(&thunk->u1.Function, sizeof(thunk->u1.Function), old, &old);
					patched = true;
				}
			}
			return patched;
		}
		void __cdecl snippet_log(const char* line)
		{
			if (!line || !snippet_logging.load(std::memory_order_relaxed)) return;
			// The snippet prefixes its own timestamp; keep only warnings and failures out of the per-frame noise.
			const std::string_view text{line};
			if (text.find("rror") != std::string_view::npos || text.find("ail") != std::string_view::npos ||
			    text.find("Created feature") != std::string_view::npos || text.find("Unsupported") != std::string_view::npos)
				console::info("[DLSS-NR] %s", line);
		}

		DXGI_FORMAT color_format_for(const DXGI_FORMAT format) noexcept
		{
			switch (format)
			{
			case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
			case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
			case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
			case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
			case DXGI_FORMAT_R11G11B10_FLOAT:
			case DXGI_FORMAT_R16G16B16A16_FLOAT:
			case DXGI_FORMAT_R8G8B8A8_UNORM:
			case DXGI_FORMAT_B8G8R8A8_UNORM:
			case DXGI_FORMAT_R10G10B10A2_UNORM: return format;
			default: return DXGI_FORMAT_UNKNOWN;
			}
		}
	}

	struct renderer::impl
	{
		struct shared_texture
		{
			Microsoft::WRL::ComPtr<ID3D11Texture2D> d3d11;
			Microsoft::WRL::ComPtr<ID3D12Resource> d3d12;
		};
		struct eye_state
		{
			shared_texture color, depth, motion, output;
			unsigned width{}, height{};
			DXGI_FORMAT color_format{};
			NVSDK_NGX_Handle* feature{};
			NVSDK_NGX_Parameter* parameters{};
			std::array<Microsoft::WRL::ComPtr<ID3D12CommandAllocator>, allocator_count> allocators;
			std::array<std::uint64_t, allocator_count> allocator_values{};
			std::size_t allocator_index{};
			Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> list;
		};

		std::mutex mutex;
		ID3D11Device* device_key{};
		std::uint64_t generation{};
		bool initialized{};
		bool unavailable{};
		std::string error{"idle"};
		std::wstring module_directory;
		std::wstring data_path;
		std::array<const wchar_t*, 1> search_paths{};
		Microsoft::WRL::ComPtr<ID3D12Device> device12;
		Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue12;
		Microsoft::WRL::ComPtr<ID3D12Fence> fence12;
		Microsoft::WRL::ComPtr<ID3D11Fence> fence11;
		Microsoft::WRL::ComPtr<ID3D11Device5> device11;
		Microsoft::WRL::ComPtr<ID3D11DeviceContext4> context11;
		std::uint64_t fence_value{};
		HANDLE wait_event{};
		bool ngx_core_ready{};
		init_ext_t snippet_init{};
		create_feature_t snippet_create{};
		eval_feature_t snippet_evaluate{};
		release_feature_t snippet_release{};
		std::array<eye_state, 2> eyes{};
		unsigned last_width{}, last_height{};

		void release_eye(eye_state& eye) noexcept
		{
			if (eye.feature && snippet_release) snippet_release(eye.feature);
			if (eye.parameters) NVSDK_NGX_D3D12_DestroyParameters(eye.parameters);
			eye = {};
		}
		void shutdown() noexcept
		{
			for (auto& eye : eyes) release_eye(eye);
			if (ngx_core_ready && device12) NVSDK_NGX_D3D12_Shutdown1(device12.Get());
			ngx_core_ready = false;
			fence11.Reset();
			context11.Reset();
			device11.Reset();
			fence12.Reset();
			queue12.Reset();
			device12.Reset();
			if (wait_event) CloseHandle(wait_event);
			wait_event = nullptr;
			initialized = false;
			device_key = nullptr;
			generation = 0;
			fence_value = 0;
		}
		bool fail(const std::string& reason, std::string& out_error, const bool permanent = false)
		{
			error = out_error = reason;
			if (permanent) unavailable = true;
			return false;
		}
		bool initialize(const d3d11::device_snapshot& graphics, std::string& out_error)
		{
			if (initialized && generation == graphics.generation && device_key == graphics.device.Get()) return true;
			shutdown();
			if (unavailable) { out_error = error; return false; }
			wchar_t module[MAX_PATH]{};
			GetModuleFileNameW(nullptr, module, MAX_PATH);
			module_directory = std::filesystem::path(module).parent_path().wstring();
			const auto snippet_path = std::filesystem::path(module_directory) / L"nvngx_dlssnr.dll";
			if (!std::filesystem::exists(snippet_path))
				return fail("nvngx_dlssnr.dll is missing next to the game executable", out_error, true);
			data_path = (std::filesystem::path(module_directory) / L"overlord-mwr" / L"ngx").wstring();
			std::error_code ignored;
			std::filesystem::create_directories(data_path, ignored);

			if (FAILED(graphics.device.As(&device11)) || FAILED(graphics.context.As(&context11)))
				return fail("DLSS 5 needs a D3D11.4 device (Windows 10 1703 or newer)", out_error, true);
			Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
			Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
			if (FAILED(graphics.device.As(&dxgi_device)) || FAILED(dxgi_device->GetAdapter(&adapter)))
				return fail("DXGI adapter lookup failed", out_error);
			static const auto create_device = reinterpret_cast<create_device_t>(
				GetProcAddress(LoadLibraryW(L"d3d12.dll"), "D3D12CreateDevice"));
			if (!create_device) return fail("d3d12.dll is not available", out_error, true);
			if (FAILED(create_device(adapter.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device12))))
				return fail("D3D12 device creation failed on the game's GPU", out_error, true);
			const D3D12_COMMAND_QUEUE_DESC queue_desc{D3D12_COMMAND_LIST_TYPE_DIRECT, D3D12_COMMAND_QUEUE_PRIORITY_NORMAL};
			if (FAILED(device12->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue12))) ||
			    FAILED(device12->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&fence12))))
				return fail("D3D12 queue creation failed", out_error);
			HANDLE shared_fence{};
			if (FAILED(device12->CreateSharedHandle(fence12.Get(), nullptr, GENERIC_ALL, nullptr, &shared_fence)) ||
			    FAILED(device11->OpenSharedFence(shared_fence, IID_PPV_ARGS(&fence11))))
			{
				if (shared_fence) CloseHandle(shared_fence);
				return fail("shared fence creation failed", out_error);
			}
			CloseHandle(shared_fence);
			wait_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);

			search_paths = {module_directory.c_str()};
			NVSDK_NGX_FeatureCommonInfo info{};
			info.PathListInfo.Path = search_paths.data();
			info.PathListInfo.Length = static_cast<unsigned>(search_paths.size());
			info.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;
			auto result = NVSDK_NGX_D3D12_Init_with_ProjectID(project_id, NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0", data_path.c_str(),
				device12.Get(), &info);
			if (NVSDK_NGX_FAILED(result))
			{
				char text[96];
				std::snprintf(text, sizeof(text), "NGX D3D12 init failed (0x%08X)", unsigned(result));
				return fail(text, out_error);
			}
			ngx_core_ready = true;
			ngx_core_module = GetModuleHandleW(L"_nvngx.dll");
			if (!ngx_core_module) ngx_core_module = GetModuleHandleW(L"nvngx.dll");
			if (!ngx_core_module) return fail("NGX core module not found", out_error);

			if (!snippet_module) snippet_module = LoadLibraryW(snippet_path.c_str());
			if (!snippet_module) return fail("nvngx_dlssnr.dll failed to load", out_error, true);
			if (!patch_import(snippet_module, "GetModuleHandleExA", reinterpret_cast<void*>(caller_proxy_a)) &&
			    !patch_import(snippet_module, "GetModuleHandleExW", reinterpret_cast<void*>(caller_proxy_w)))
				return fail("nvngx_dlssnr.dll import patch failed", out_error, true);
			patch_import(snippet_module, "GetModuleHandleExW", reinterpret_cast<void*>(caller_proxy_w));
			const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(snippet_module);
			const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(reinterpret_cast<const BYTE*>(snippet_module) + dos->e_lfanew);
			if (nt->OptionalHeader.SizeOfImage == snippet_image_size)
			{
				auto* slot = reinterpret_cast<void**>(reinterpret_cast<BYTE*>(snippet_module) + snippet_log_slot);
				DWORD old{};
				if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old))
				{
					*slot = reinterpret_cast<void*>(snippet_log);
					VirtualProtect(slot, sizeof(void*), old, &old);
				}
			}
			snippet_init = reinterpret_cast<init_ext_t>(GetProcAddress(snippet_module, "NVSDK_NGX_D3D12_Init_Ext"));
			snippet_create = reinterpret_cast<create_feature_t>(GetProcAddress(snippet_module, "NVSDK_NGX_D3D12_CreateFeature"));
			snippet_evaluate = reinterpret_cast<eval_feature_t>(GetProcAddress(snippet_module, "NVSDK_NGX_D3D12_EvaluateFeature"));
			snippet_release = reinterpret_cast<release_feature_t>(GetProcAddress(snippet_module, "NVSDK_NGX_D3D12_ReleaseFeature"));
			if (!snippet_init || !snippet_create || !snippet_evaluate || !snippet_release)
				return fail("nvngx_dlssnr.dll lacks the D3D12 entry points", out_error, true);
			NVSDK_NGX_Parameter* populate{};
			if (NVSDK_NGX_FAILED(NVSDK_NGX_D3D12_AllocateParameters(&populate)) || !populate)
				return fail("NGX parameter allocation failed", out_error);
			result = snippet_init(application_id, data_path.c_str(), device12.Get(), NVSDK_NGX_Version_API, populate);
			NVSDK_NGX_D3D12_DestroyParameters(populate);
			if (NVSDK_NGX_FAILED(result))
			{
				char text[96];
				std::snprintf(text, sizeof(text), "DLSS-NR init failed (0x%08X)", unsigned(result));
				return fail(text, out_error, true);
			}
			device_key = graphics.device.Get();
			generation = graphics.generation;
			initialized = true;
			error = "none";
			console::info("[DLSS-NR] neural runtime initialized\n");
			return true;
		}

		bool make_shared(const D3D11_TEXTURE2D_DESC& desc, shared_texture& out, ID3D11Device* device)
		{
			if (FAILED(device->CreateTexture2D(&desc, nullptr, &out.d3d11))) return false;
			Microsoft::WRL::ComPtr<IDXGIResource1> resource;
			HANDLE handle{};
			if (FAILED(out.d3d11.As(&resource)) || FAILED(resource->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &handle))) return false;
			const auto opened = device12->OpenSharedHandle(handle, IID_PPV_ARGS(&out.d3d12));
			CloseHandle(handle);
			return SUCCEEDED(opened);
		}
		bool ensure_eye(const request& r, eye_state& eye, const DXGI_FORMAT color_format, std::string& out_error)
		{
			if (eye.color.d3d11 && eye.width == r.width && eye.height == r.height && eye.color_format == color_format) return true;
			release_eye(eye);
			D3D11_TEXTURE2D_DESC desc{};
			desc.Width = r.width;
			desc.Height = r.height;
			desc.MipLevels = desc.ArraySize = 1;
			desc.SampleDesc.Count = 1;
			desc.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
			desc.Format = color_format;
			if (!make_shared(desc, eye.color, r.graphics.device.Get())) return fail("colour image creation", out_error);
			desc.Format = DXGI_FORMAT_R32_FLOAT;
			if (!make_shared(desc, eye.depth, r.graphics.device.Get())) return fail("depth image creation", out_error);
			desc.Format = DXGI_FORMAT_R16G16_FLOAT;
			if (!make_shared(desc, eye.motion, r.graphics.device.Get())) return fail("motion image creation", out_error);
			desc.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
			desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
			if (!make_shared(desc, eye.output, r.graphics.device.Get())) return fail("output image creation", out_error);
			for (auto& allocator : eye.allocators)
				if (FAILED(device12->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))))
					return fail("D3D12 allocator creation", out_error);
			if (FAILED(device12->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, eye.allocators[0].Get(), nullptr, IID_PPV_ARGS(&eye.list))))
				return fail("D3D12 command list creation", out_error);
			eye.list->Close();
			eye.allocator_values.fill(0);
			eye.allocator_index = 0;
			eye.width = r.width;
			eye.height = r.height;
			eye.color_format = color_format;
			return true;
		}
		static void transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource, const D3D12_RESOURCE_STATES from, const D3D12_RESOURCE_STATES to)
		{
			D3D12_RESOURCE_BARRIER barrier{};
			barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
			barrier.Transition.pResource = resource;
			barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
			barrier.Transition.StateBefore = from;
			barrier.Transition.StateAfter = to;
			list->ResourceBarrier(1, &barrier);
		}
		bool record_and_run(const request& r, eye_state& eye, const std::uint64_t input_value, std::uint64_t& output_value, std::string& out_error)
		{
			auto& slot = eye.allocator_index;
			if (fence12->GetCompletedValue() < eye.allocator_values[slot])
			{
				if (FAILED(fence12->SetEventOnCompletion(eye.allocator_values[slot], wait_event)) ||
				    WaitForSingleObject(wait_event, 2000) != WAIT_OBJECT_0)
					return fail("D3D12 allocator wait timed out", out_error);
			}
			if (FAILED(eye.allocators[slot]->Reset()) || FAILED(eye.list->Reset(eye.allocators[slot].Get(), nullptr)))
				return fail("D3D12 command list reset", out_error);
			if (FAILED(queue12->Wait(fence12.Get(), input_value))) return fail("D3D12 queue wait", out_error);

			constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
			transition(eye.list.Get(), eye.color.d3d12.Get(), D3D12_RESOURCE_STATE_COMMON, read);
			transition(eye.list.Get(), eye.depth.d3d12.Get(), D3D12_RESOURCE_STATE_COMMON, read);
			transition(eye.list.Get(), eye.motion.d3d12.Get(), D3D12_RESOURCE_STATE_COMMON, read);
			transition(eye.list.Get(), eye.output.d3d12.Get(), D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

			if (!eye.feature || !eye.parameters)
			{
				if (eye.feature) snippet_release(eye.feature);
				if (eye.parameters) NVSDK_NGX_D3D12_DestroyParameters(eye.parameters);
				eye.feature = nullptr;
				eye.parameters = nullptr;
				if (NVSDK_NGX_FAILED(NVSDK_NGX_D3D12_AllocateParameters(&eye.parameters)) || !eye.parameters)
					return fail("NGX parameter allocation failed", out_error);
				NVSDK_NGX_Parameter_SetUI(eye.parameters, "CreationNodeMask", 1);
				NVSDK_NGX_Parameter_SetUI(eye.parameters, "VisibilityNodeMask", 1);
				NVSDK_NGX_Parameter_SetUI(eye.parameters, "DLSSNR.Width", r.width);
				NVSDK_NGX_Parameter_SetUI(eye.parameters, "DLSSNR.Height", r.height);
				NVSDK_NGX_Parameter_SetUI(eye.parameters, "DLSSNR.Hint.Render.Preset", 0);
				const auto created = snippet_create(eye.list.Get(), feature_id, eye.parameters, &eye.feature);
				if (NVSDK_NGX_FAILED(created) || !eye.feature)
				{
					char text[96];
					std::snprintf(text, sizeof(text), "DLSS-NR feature creation failed (0x%08X)", unsigned(created));
					NVSDK_NGX_D3D12_DestroyParameters(eye.parameters);
					eye.parameters = nullptr;
					eye.list->Close();
					return fail(text, out_error);
				}
			}
			auto* p = eye.parameters;
			NVSDK_NGX_Parameter_SetD3d12Resource(p, "DLSSNR.Color", eye.color.d3d12.Get());
			NVSDK_NGX_Parameter_SetD3d12Resource(p, "DLSSNR.MVec", eye.motion.d3d12.Get());
			NVSDK_NGX_Parameter_SetD3d12Resource(p, "DLSSNR.Depth", eye.depth.d3d12.Get());
			NVSDK_NGX_Parameter_SetD3d12Resource(p, "DLSSNR.Output", eye.output.d3d12.Get());
			NVSDK_NGX_Parameter_SetUI(p, "DLSSNR.Width", r.width);
			NVSDK_NGX_Parameter_SetUI(p, "DLSSNR.Height", r.height);
			for (const char* prefix : {"DLSSNR.Color", "DLSSNR.MVec", "DLSSNR.Depth", "DLSSNR.Output"})
			{
				char name[64];
				std::snprintf(name, sizeof(name), "%sSubrectBaseX", prefix);
				NVSDK_NGX_Parameter_SetUI(p, name, 0);
				std::snprintf(name, sizeof(name), "%sSubrectBaseY", prefix);
				NVSDK_NGX_Parameter_SetUI(p, name, 0);
				std::snprintf(name, sizeof(name), "%sSubrectWidth", prefix);
				NVSDK_NGX_Parameter_SetUI(p, name, r.width);
				std::snprintf(name, sizeof(name), "%sSubrectHeight", prefix);
				NVSDK_NGX_Parameter_SetUI(p, name, r.height);
			}
			NVSDK_NGX_Parameter_SetF(p, "DLSSNR.MVecScaleX", 1.f);
			NVSDK_NGX_Parameter_SetF(p, "DLSSNR.MVecScaleY", 1.f);
			NVSDK_NGX_Parameter_SetI(p, "DLSSNR.DepthInverted", 1);
			NVSDK_NGX_Parameter_SetI(p, "DLSSNR.Reset", r.reset ? 1 : 0);
			NVSDK_NGX_Parameter_SetF(p, "DLSSNR.Intensity", intensity());
			const auto evaluated = snippet_evaluate(eye.list.Get(), eye.feature, p, nullptr);
			transition(eye.list.Get(), eye.color.d3d12.Get(), read, D3D12_RESOURCE_STATE_COMMON);
			transition(eye.list.Get(), eye.depth.d3d12.Get(), read, D3D12_RESOURCE_STATE_COMMON);
			transition(eye.list.Get(), eye.motion.d3d12.Get(), read, D3D12_RESOURCE_STATE_COMMON);
			transition(eye.list.Get(), eye.output.d3d12.Get(), D3D12_RESOURCE_STATE_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
			if (FAILED(eye.list->Close())) return fail("D3D12 command list close", out_error);
			if (NVSDK_NGX_FAILED(evaluated))
			{
				char text[96];
				std::snprintf(text, sizeof(text), "DLSS-NR evaluate failed (0x%08X)", unsigned(evaluated));
				return fail(text, out_error);
			}
			ID3D12CommandList* lists[]{eye.list.Get()};
			queue12->ExecuteCommandLists(1, lists);
			output_value = ++fence_value;
			if (FAILED(queue12->Signal(fence12.Get(), output_value))) return fail("D3D12 queue signal", out_error);
			eye.allocator_values[slot] = output_value;
			slot = (slot + 1) % allocator_count;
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
		if (!state_) return;
		std::lock_guard lock(state_->mutex);
		state_->shutdown();
	}

	std::string renderer::status() const
	{
		std::lock_guard lock(state_->mutex);
		char text[192];
		std::snprintf(text, sizeof(text), "neural=%s evals=%llu error=%s", state_->initialized ? "on" : "off",
			static_cast<unsigned long long>(evaluations.load()), state_->error.c_str());
		return text;
	}

	ID3D11Texture2D* renderer::evaluate(const request& r, std::string& error)
	{
		auto& s = *state_;
		std::lock_guard lock(s.mutex);
		if (!r.graphics || !r.color || !r.depth || !r.motion || r.eye > 1 || !r.width || !r.height)
		{
			error = "invalid DLSS-NR arguments";
			return nullptr;
		}
		D3D11_TEXTURE2D_DESC color{};
		r.color->GetDesc(&color);
		const auto color_format = color_format_for(color.Format);
		if (color_format == DXGI_FORMAT_UNKNOWN || color.SampleDesc.Count != 1 || color.ArraySize != 1 ||
		    color.Width != r.width || color.Height != r.height)
		{
			error = "scene image format or extent not supported by DLSS-NR";
			return nullptr;
		}
		if (!s.initialize(r.graphics, error)) return nullptr;
		auto& eye = s.eyes[r.eye];
		if (!s.ensure_eye(r, eye, color_format, error)) return nullptr;
		auto& context = *s.context11.Get();
		context.CopyResource(eye.color.d3d11.Get(), r.color);
		context.CopyResource(eye.depth.d3d11.Get(), r.depth);
		context.CopyResource(eye.motion.d3d11.Get(), r.motion);
		const auto input_value = ++s.fence_value;
		if (FAILED(context.Signal(s.fence11.Get(), input_value)))
		{
			error = "D3D11 fence signal failed";
			return nullptr;
		}
		std::uint64_t output_value{};
		if (!s.record_and_run(r, eye, input_value, output_value, error)) return nullptr;
		if (FAILED(context.Wait(s.fence11.Get(), output_value)))
		{
			error = "D3D11 fence wait failed";
			return nullptr;
		}
		evaluations.fetch_add(1, std::memory_order_relaxed);
		return eye.output.d3d11.Get();
	}

	bool wanted() noexcept
	{
		if (!neural_dvar) neural_dvar = game::Dvar_FindVar("vr_neuralRendering");
		return neural_dvar && neural_dvar->current.enabled;
	}
}
