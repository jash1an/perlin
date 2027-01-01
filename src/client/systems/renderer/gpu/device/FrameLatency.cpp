#include "client/systems/renderer/gpu/device/FrameLatency.hpp"
#include "util/Env.hpp"
#include <cstdio>
#include <string_view>
#if defined(PERLIN_HAS_NVAPI) || defined(PERLIN_HAS_AFTERMATH) || defined(PERLIN_HAS_AGS)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#endif
#ifdef PERLIN_HAS_NVAPI
#include <nvapi.h>
#endif
#ifdef PERLIN_HAS_AFTERMATH
#include <GFSDK_Aftermath.h>
#include <GFSDK_Aftermath_GpuCrashDump.h>
#endif
#ifdef PERLIN_HAS_AGS
#include <dxgi.h>
#include <amd_ags.h>
#endif
#ifdef PERLIN_HAS_XELL
#include <d3d12.h>
#include <xell/xell_d3d12.h>
#endif

namespace perlin::gpu {
    void FrameLatency::Prepare(conduit::api api, conduit::vendor_hooks& hooks) {
        requestSleep = true;
        conduit::vendor::session_request request;
        request.upscaler = false;
        request.low_latency = true;
        std::string log;
        session = conduit::vendor::session::begin(api, request, hooks, &log);
        if (!session)
            std::fprintf(stderr, "[gpu] Reflex unavailable: %s\n", log.c_str());
    }

#ifdef PERLIN_HAS_AFTERMATH
    static void SaveCrashDump(const void* data, const uint32_t bytes, void*) {
        // Avoid the logging system and the renderer lock in a crash callback.
        char path[128];
        std::snprintf(path, sizeof(path), "Perlin-%lu-%llu.nv-gpudmp",
                      GetCurrentProcessId(), GetTickCount64());
        HANDLE file = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return;
        DWORD written = 0;
        WriteFile(file, data, bytes, &written, nullptr);
        CloseHandle(file);
    }
#endif

    void FrameLatency::PrepareDiagnostics([[maybe_unused]] conduit::api api) {
#ifdef PERLIN_HAS_AFTERMATH
        const auto* enabled = PERLIN_ENV("PERLIN_AFTERMATH");
        if (api == conduit::api::d3d12 && enabled && std::string_view(enabled) == "1") {
            const auto result = GFSDK_Aftermath_EnableGpuCrashDumps(
                GFSDK_Aftermath_Version_API, GFSDK_Aftermath_GpuCrashDumpWatchedApiFlags_DX,
                GFSDK_Aftermath_GpuCrashDumpFeatureFlags_DeferDebugInfoCallbacks,
                SaveCrashDump, nullptr, nullptr, nullptr, nullptr);
            aftermath = GFSDK_Aftermath_SUCCEED(result);
        }
#endif
    }

    void FrameLatency::ConfigureRadeon([[maybe_unused]] conduit::device_options& options) {
#ifdef PERLIN_HAS_AGS
        if (PERLIN_ENV("PERLIN_NO_AGS_DEVICE"))
            return;
        options.registered_d3d12 = [](void* adapter) -> std::shared_ptr<void> {
            AGSContext* context = nullptr;
            AGSGPUInfo info{};
            if (agsInitialize(AGS_MAKE_VERSION(AMD_AGS_VERSION_MAJOR, AMD_AGS_VERSION_MINOR,
                                               AMD_AGS_VERSION_PATCH), nullptr, &context, &info) != AGS_SUCCESS)
                return {};
            AGSDX12DeviceCreationParams create{};
            create.pAdapter = static_cast<IDXGIAdapter*>(adapter);
            create.iid = __uuidof(ID3D12Device);
            create.FeatureLevel = D3D_FEATURE_LEVEL_12_0;
            AGSDX12ExtensionParams params{};
            params.pAppName = L"Perlin";
            params.pEngineName = L"Conduit";
            AGSDX12ReturnedParams result{};
            if (agsDriverExtensionsDX12_CreateDevice(context, &create, &params, &result) != AGS_SUCCESS ||
                !result.pDevice) {
                agsDeInitialize(context);
                return {};
            }
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(create.pAdapter->GetDesc(&desc))) {
                for (int i = 0; i < info.numDevices; ++i) {
                    const auto& d = info.devices[i];
                    if (static_cast<uint32_t>(d.deviceId) == desc.DeviceId &&
                        static_cast<uint32_t>(d.vendorId) == desc.VendorId)
                        std::fprintf(stderr, "[gpu] AGS DX12 ASIC %d core %d MHz memory %d MHz driver %s\n",
                                     static_cast<int>(d.asicFamily), d.coreClock, d.memoryClock,
                                     info.driverVersion ? info.driverVersion : "unknown");
                }
            }
            return std::shared_ptr<void>(result.pDevice, [context](void* device) {
                agsDriverExtensionsDX12_DestroyDevice(context, static_cast<ID3D12Device*>(device), nullptr);
                agsDeInitialize(context);
            });
        };
#endif
    }

    void FrameLatency::Attach(conduit::device& device) {
        const auto& adapter = device.caps().adapter;
#ifdef PERLIN_HAS_AFTERMATH
        if (aftermath && device.get_api() == conduit::api::d3d12) {
            auto result = GFSDK_Aftermath_DX12_Initialize(
                GFSDK_Aftermath_Version_API, GFSDK_Aftermath_FeatureFlags_EnableResourceTracking,
                static_cast<ID3D12Device*>(device.native().device));
            if (!GFSDK_Aftermath_SUCCEED(result))
                std::fprintf(stderr, "[gpu] Aftermath resource tracking unavailable\n");
        }
#endif
#ifdef PERLIN_HAS_NVAPI
        if (adapter.vendor_id == conduit::vendor_id::nvidia && NvAPI_Initialize() == NVAPI_OK) {
            NvPhysicalGpuHandle handles[NVAPI_MAX_PHYSICAL_GPUS]{};
            NvU32 count = 0;
            if (NvAPI_EnumPhysicalGPUs(handles, &count) == NVAPI_OK) {
                for (NvU32 i = 0; i < count; ++i) {
                    NvU32 pci = 0, sub = 0, revision = 0, ext = 0;
                    if (NvAPI_GPU_GetPCIIdentifiers(handles[i], &pci, &sub, &revision, &ext) != NVAPI_OK ||
                        (pci >> 16) != adapter.device_id)
                        continue;
                    NV_GPU_CLOCK_FREQUENCIES clocks{};
                    clocks.version = NV_GPU_CLOCK_FREQUENCIES_VER;
                    clocks.ClockType = NV_GPU_CLOCK_FREQUENCIES_CURRENT_FREQ;
                    if (NvAPI_GPU_GetAllClockFrequencies(handles[i], &clocks) == NVAPI_OK &&
                        clocks.domain[NVAPI_GPU_PUBLIC_CLOCK_GRAPHICS].bIsPresent)
                        std::fprintf(stderr, "[gpu] NVAPI GPU %u graphics %u MHz\n", i,
                                     clocks.domain[NVAPI_GPU_PUBLIC_CLOCK_GRAPHICS].frequency / 1000);
                }
            }
            if (!session && requestSleep && device.get_api() == conduit::api::d3d12) {
                auto* native = static_cast<ID3D12Device*>(device.native().device);
                NV_SET_SLEEP_MODE_PARAMS sleep{};
                sleep.version = NV_SET_SLEEP_MODE_PARAMS_VER;
                sleep.bLowLatencyMode = 1;
                if (native && NvAPI_D3D_SetSleepMode(native, &sleep) == NVAPI_OK) {
                    nvDevice = native;
                    active = this;
                    std::fprintf(stderr, "[gpu] NVAPI low latency enabled\n");
                }
            }
            if (!nvDevice)
                NvAPI_Unload();
        }
#endif
        if (session && session->attach(device)) {
            auto* latency = session->latency();
            if (latency && latency->set_mode(true, false, 0)) {
                reflex = latency;
                active = this;
                std::fprintf(stderr, "[gpu] Streamline Reflex enabled\n");
            }
        }
#ifdef PERLIN_HAS_AGS
        if (adapter.vendor_id == conduit::vendor_id::amd && !device.caps().features.registered_device) {
            AGSContext* context = nullptr;
            AGSGPUInfo info{};
            if (agsInitialize(AGS_MAKE_VERSION(AMD_AGS_VERSION_MAJOR, AMD_AGS_VERSION_MINOR,
                                               AMD_AGS_VERSION_PATCH), nullptr, &context, &info) == AGS_SUCCESS) {
                for (int i = 0; i < info.numDevices; ++i) {
                    const auto& d = info.devices[i];
                    if (static_cast<uint32_t>(d.deviceId) == adapter.device_id &&
                        static_cast<uint32_t>(d.vendorId) == adapter.vendor_id)
                        std::fprintf(stderr, "[gpu] AGS ASIC %d core %d MHz memory %d MHz driver %s\n",
                                     static_cast<int>(d.asicFamily), d.coreClock, d.memoryClock,
                                     info.driverVersion ? info.driverVersion : "unknown");
                }
                agsDeInitialize(context);
            }
        }
#endif
#ifdef PERLIN_HAS_XELL
        const char* setting = PERLIN_ENV("PERLIN_XELL");
        if (!session && device.get_api() == conduit::api::d3d12 &&
            adapter.vendor_id == conduit::vendor_id::intel && setting && std::string_view(setting) == "1") {
            xell_context_handle_t context = nullptr;
            if (xellD3D12CreateContext(static_cast<ID3D12Device*>(device.native().device), &context) ==
                XELL_RESULT_SUCCESS) {
                xell_sleep_params_t params{};
                params.bLowLatencyMode = true;
                if (xellSetSleepMode(context, &params) == XELL_RESULT_SUCCESS) {
                    intel = context;
                    active = this;
                    std::fprintf(stderr, "[gpu] XeLL enabled\n");
                } else {
                    xellDestroyContext(context);
                }
            }
        }
#endif
        (void)adapter;
    }

    void FrameLatency::StartSimulation() {
        auto* p = active;
        if (!p)
            return;
        if (p->simulating)
            p->Mark(Marker::simulation_end);
        if (p->submitting)
            p->Mark(Marker::render_submit_end);
        p->submitting = false;
        ++p->frame;
#ifdef PERLIN_HAS_NVAPI
        if (p->nvDevice)
            NvAPI_D3D_Sleep(static_cast<ID3D12Device*>(p->nvDevice));
#endif
        if (p->reflex) {
            p->session->begin_frame(p->frame);
            p->reflex->sleep();
        }
#ifdef PERLIN_HAS_XELL
        if (p->intel)
            xellSleep(static_cast<xell_context_handle_t>(p->intel), p->frame);
#endif
        p->Mark(Marker::simulation_start);
        p->simulating = true;
    }

    void FrameLatency::Mark(Marker marker) {
#ifdef PERLIN_HAS_NVAPI
        if (nvDevice) {
            constexpr NV_LATENCY_MARKER_TYPE markers[] = {
                SIMULATION_START, SIMULATION_END, RENDERSUBMIT_START, RENDERSUBMIT_END,
                PRESENT_START, PRESENT_END};
            NV_LATENCY_MARKER_PARAMS params{};
            params.version = NV_LATENCY_MARKER_PARAMS_VER;
            params.frameID = frame;
            params.markerType = markers[static_cast<unsigned>(marker)];
            NvAPI_D3D_SetLatencyMarker(static_cast<ID3D12Device*>(nvDevice), &params);
        }
#endif
        if (reflex)
            reflex->mark(marker);
#ifdef PERLIN_HAS_XELL
        if (intel) {
            constexpr xell_latency_marker_type_t markers[] = {
                XELL_SIMULATION_START, XELL_SIMULATION_END, XELL_RENDERSUBMIT_START,
                XELL_RENDERSUBMIT_END, XELL_PRESENT_START, XELL_PRESENT_END};
            xellAddMarkerData(static_cast<xell_context_handle_t>(intel), frame, markers[static_cast<unsigned>(marker)]);
        }
#endif
    }

    void FrameLatency::SubmitStart() {
        if (!simulating)
            return;
        Mark(Marker::simulation_end);
        simulating = false;
        Mark(Marker::render_submit_start);
        submitting = true;
    }

    void FrameLatency::PresentStart() {
        if (!submitting)
            return;
        Mark(Marker::render_submit_end);
        submitting = false;
        Mark(Marker::present_start);
        presenting = true;
    }

    void FrameLatency::PresentEnd() {
        if (presenting)
            Mark(Marker::present_end);
        presenting = false;
    }

    void FrameLatency::Shutdown() {
        if (active == this)
            active = nullptr;
        simulating = submitting = presenting = false;
        reflex = nullptr;
        requestSleep = false;
#ifdef PERLIN_HAS_NVAPI
        if (nvDevice) {
            NV_SET_SLEEP_MODE_PARAMS sleep{};
            sleep.version = NV_SET_SLEEP_MODE_PARAMS_VER;
            NvAPI_D3D_SetSleepMode(static_cast<ID3D12Device*>(nvDevice), &sleep);
            NvAPI_Unload();
            nvDevice = nullptr;
        }
#endif
        if (session)
            session->shutdown();
#ifdef PERLIN_HAS_XELL
        if (intel)
            xellDestroyContext(static_cast<xell_context_handle_t>(intel));
#endif
        intel = nullptr;
    }

    void FrameLatency::Release() {
        session.reset();
#ifdef PERLIN_HAS_AFTERMATH
        if (aftermath)
            GFSDK_Aftermath_DisableGpuCrashDumps();
#endif
        aftermath = false;
    }
}
