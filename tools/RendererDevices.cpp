#include <conduit/frame_regions.hpp>
#include <conduit/scene_batch.hpp>
#include "client/systems/renderer/gpu/device/SecondaryProbe.hpp"
#include "client/systems/renderer/gpu/device/GreedyCompute.hpp"
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <cstdio>

namespace conduit {
    std::vector<std::string> null_device_take_errors(device&);
}

using namespace conduit;
struct Dual : instance {
    std::unique_ptr<instance> null = create_instance(api::none);
    std::vector<adapter_info> cards{2};
    device* d = nullptr;

    Dual() {
        cards[1].index = 1;
        cards[0].type = cards[1].type = adapter_type::discrete;
    }
    api get_api() const override { return api::none; }
    const std::vector<adapter_info>& adapters() const override { return cards; }
    std::unique_ptr<device> create_device(const device_options& options) override {
        assert(options.adapter_index == 0);
        auto dev = null->create_device(options);
        d = dev.get();
        return dev;
    }
};

// Null backend only. Dummy bytecode checks resource and command recording.
int main() {
    for (unsigned h = 720; h <= 4320; ++h) {
        const auto middle = split_row(h);
        assert(middle % 64 == 0 && middle && middle < h);
        for (unsigned y = 0; y < h; y += 7) {
            const rect area{7, int(y), 105, (y * 17u + h) % (h - y + 1)};
            const auto top = clip_rows(area, 0, middle);
            const auto bottom = clip_rows(area, middle, h);
            assert(top.height + bottom.height == area.height);
            assert(top.y + top.height <= middle && unsigned(bottom.y) >= middle);
            if (top.height && bottom.height)
                assert(top.y + top.height == unsigned(bottom.y));
        }
    }
    puts("split scissor coverage passed for heights 720 to 4320");
    Dual instance;
    shader_library lib;
    std::vector<uint8_t> pack;
    auto word = [&](unsigned n, unsigned count = 4) {
        for (unsigned i = 0; i < count; ++i)
            pack.push_back(n >> (8 * i));
    };
    word(0x48534443);
    word(1);
    word(0);
    word(0);
    word(0, 2);
    word(3);
    auto program = [&](std::string name, std::initializer_list<unsigned> stages) {
        word(name.size(), 2);
        for (auto c : name)
            word(c, 1);
        word(0);
        word(0, 2);
        word(stages.size(), 1);
        for (auto stage : stages) {
            word(stage, 1);
            word(1, 1);
            word(0, 1);
            word(0);
            word(4);
        }
    };
    program("terrain_probe", {2});
    program("terrain_greedy", {2});
    program("atlas_secondary", {0, 1});
    pack[8] = pack.size() - 16;
    word(1);
    assert(lib.load(pack));
    perlin::gpu::SecondaryProbe probe;
    assert(probe.Init(instance, instance.cards[1], lib));
    using Rec = perlin::gpu::SecondaryProbe::Sample;
    std::vector<Rec> records(50000);
    std::vector<uint8_t> tiles(512 * 1024);
    for (int i = 0; i < 100; i++) {
        auto view = std::span<const Rec>(records).first(1 + i * 400);
        assert(probe.Submit(view, {}));
        assert(!probe.Submit(view, {}));
        assert(!probe.Atlas());
        assert(probe.Poll().has_value());
        assert(!probe.Poll());
        auto* atlas = probe.Atlas();
        const unsigned side = 16u << (i % 3);
        assert(atlas && atlas->Begin(tiles.data(), 1 + i % atlas->Capacity(side), side));
        assert(!atlas->Begin(tiles.data(), 1));
        assert(atlas->Finish(i % 2 == 0));
    }
    {
        perlin::gpu::GreedyCompute planner;
        assert(planner.Init(*instance.d, lib));
        perlin::mesh::FaceMask16 key{7, 3, 1};
        perlin::mesh::greedyJobs.Build(key, [](int, int, int, int) { return true; });
        perlin::mesh::greedyJobs.Build(key, [](int, int, int, int) { return true; });
        instance.d->begin_frame();
        assert(planner.Pump());
        instance.d->end_frame();
        // The null device produces no rectangles. Reject invalid readback.
        assert(!planner.Pump());
    }
    {
        parallel_recorder pool(3);
        // Three callbacks must all start before any of them can finish.
        // A timeout turns accidental serialization into a useful test failure.
        struct Gate {
            std::mutex mutex;
            std::condition_variable wake;
            unsigned active = 0;
        } gate;
        auto meet = [](command_list&, void* context) noexcept {
            auto& g = *static_cast<Gate*>(context);
            std::unique_lock lock(g.mutex);
            ++g.active;
            g.wake.notify_all();
            const bool concurrent = g.wake.wait_for(lock, std::chrono::seconds(5), [&] {
                return g.active == 3;
            });
            assert(concurrent);
        };
        scene_batch scene;
        for (size_t cost : {83, 203, 32})
            assert(scene.add({meet, &gate}, cost));
        instance.d->begin_frame();
        auto joined = scene.record([&](auto jobs) {
            return pool.record(*instance.d, queue_type::graphics, jobs, true);
        });
        assert(joined.size() == 3 && gate.active == 3);
        instance.d->submit(queue_type::graphics, {joined});
        instance.d->end_frame();
        puts("three concurrent scene callbacks passed");
        for (size_t frame = 0; frame < 300; ++frame) {
            instance.d->begin_frame();
            scene_batch batch;
            std::array<command_list*, scene_batch::capacity> observed{};
            const size_t n = 2 + frame % (observed.size() - 1);
            auto visit = [](command_list& cmd, void* slot) noexcept {
                *static_cast<command_list**>(slot) = &cmd;
            };
            assert(!batch.add({}, 1));
            for (size_t i = 0; i < n; ++i)
                assert(batch.add({visit, &observed[i]}, (frame + 3 * i) % 7));
            if (n == observed.size())
                assert(!batch.add({visit, nullptr}, 1));
            assert(batch.record([&](auto) { return std::span(observed).first(n); }).empty());
            auto lists = batch.record([&](auto jobs) {
                return pool.record(*instance.d, queue_type::graphics, jobs, true);
            });
            assert(lists.size() == n);
            for (size_t i = 0; i < n; ++i)
                assert(lists[i] && lists[i] == observed[i]);
            instance.d->submit(queue_type::graphics, {lists});
            instance.d->end_frame();
        }
        puts("300 ordered scene batches passed");
    }
    auto errors = null_device_take_errors(*instance.d);
    for (auto& e : errors)
        puts(e.c_str());
    assert(errors.empty());
    puts("100 secondary raster/probe pairs and invalid mesh fallback passed on null device");
}
