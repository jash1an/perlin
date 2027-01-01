#pragma once
#include <conduit/vendor.hpp>

namespace perlin::gpu {
    class FrameLatency {
    public:
        using Marker = conduit::vendor::latency_marker;
        void Prepare(conduit::api api, conduit::vendor_hooks& hooks);
        void PrepareDiagnostics(conduit::api api);
        static void ConfigureRadeon(conduit::device_options& options);
        void Attach(conduit::device& device);
        void Shutdown();
        void Release();
        void SubmitStart();
        void PresentStart();
        void PresentEnd();
        static void StartSimulation();

    private:
        void Mark(Marker marker);
        std::unique_ptr<conduit::vendor::session> session;
        conduit::vendor::low_latency* reflex = nullptr;
        void* intel = nullptr;
        void* nvDevice = nullptr;
        bool requestSleep = false;
        uint64_t frame = 0;
        bool aftermath = false;
        bool simulating = false, submitting = false, presenting = false;
        static inline thread_local FrameLatency* active = nullptr;
    };
}
