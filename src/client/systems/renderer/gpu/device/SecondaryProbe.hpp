#pragma once
#include "SecondaryAtlas.hpp"
#include <conduit/device.hpp>
#include <conduit/shader_library.hpp>
#include <algorithm>
#include <cstring>
#include <optional>

namespace perlin::gpu {
    class SecondaryProbe {
    public:
        struct Params {
            float planes[6][4], camera[4];
            int32_t center[2], radius;
            uint32_t count;
        };
        static_assert(sizeof(Params) == 128);
        static constexpr uint32_t capacity = 4096;
        struct Sample {
            float minY, maxY;
            uint32_t bucket, flags;
            int32_t chunkX, chunkZ;
            float side;
            uint32_t faces[7];
        };
        static_assert(sizeof(Sample) == 56);

        static const conduit::adapter_info* Select(const std::vector<conduit::adapter_info>& adapters,
                                                   const conduit::adapter_info& primary) {
            const conduit::adapter_info* best = nullptr;
            for (const auto& a : adapters) {
                if (!a.usable || a.api != primary.api || a.index == primary.index ||
                    (primary.luid && a.luid == primary.luid) ||
                    (a.type != conduit::adapter_type::discrete && a.type != conduit::adapter_type::integrated))
                    continue;
                if (!best || a.dedicated_vram > best->dedicated_vram)
                    best = &a;
            }
            return best;
        }

        bool Init(conduit::instance& instance, const conduit::adapter_info& primary,
                  const conduit::shader_library& library) {
            using namespace conduit;
            const auto* a = Select(instance.adapters(), primary);
            const auto* program = library.find("terrain_probe");
            if (!a || !program)
                return false;
            auto target = shader_library::target_for(primary.api);
            auto code = library.code(*program, shader_stage::compute, target);
            if (code.empty())
                return false;
            device_options options;
            options.adapter_index = a->index;
            options.allow_async_compute = false;
            dev = instance.create_device(options);
            if (!dev || !dev->caps().features.compute_dispatch || !dev->caps().features.gpu_queue_waits ||
                dev->caps().adapter.index != a->index)
                return false;
            shader = dev->create_shader({shader_stage::compute, shader_library::format_for(target), code,
                                         shader_library::entry_for(shader_stage::compute, target), "terrain probe"});
            bind_layout_entry bindings[] = {{0, binding_type::storage_buffer, shader_stage::compute},
                                            {1, binding_type::storage_buffer_rw, shader_stage::compute}};
            layout = dev->create_bind_layout({bindings});
            if (!layout || !shader)
                return false;
            pipelineLayout = dev->create_pipeline_layout({{layout}, sizeof(Params), shader_stage::compute});
            if (!pipelineLayout)
                return false;
            pipeline = dev->create_compute_pipeline({shader, pipelineLayout, "secondary terrain probe"});
            input = dev->create_buffer({capacity * sizeof(Sample), buffer_usage::storage, memory_class::upload, sizeof(Sample)});
            output = dev->create_buffer({bytes, buffer_usage::storage | buffer_usage::copy_src,
                                         memory_class::gpu_only, 4});
            result = dev->create_buffer({bytes, buffer_usage::copy_dst, memory_class::readback});
            fence = dev->create_fence();
            if (!pipeline || !input || !output || !result || !fence)
                return false;
            bind_group_entry entries[2]{};
            entries[0].buffer = {input, 0, capacity * sizeof(Sample)};
            entries[1].binding = 1;
            entries[1].buffer = {output, 0, bytes};
            group = dev->create_bind_group({layout, entries});
            upload = dev->map(input);
            read = dev->map(result);
            if (!group || !upload || !read)
                return false;
            atlas.Init(*dev, library);
            return true;
        }

        SecondaryAtlas* Atlas() {
            return !pending && Healthy() && atlas.Ready() ? &atlas : nullptr;
        }

        conduit::device& Device() { return *dev; }

        const auto& Adapter() const {
            return dev->caps().adapter;
        }
        bool Healthy() const {
            return dev && !failed && !dev->lost();
        }
        std::optional<uint64_t> Poll() {
            if (!pending || !Healthy())
                return {};
            const auto completed = dev->fence_value(fence);
            if (completed == UINT64_MAX || dev->lost()) {
                failed = true;
                return {};
            }
            if (completed < serial) {
                if (++age > 120)
                    failed = true;
                return {};
            }
            dev->invalidate(result, 0, bytes);
            uint64_t total = 0;
            for (uint32_t i = 0; i < groups; ++i) {
                uint32_t n;
                std::memcpy(&n, read + i * 4, 4);
                total += n;
            }
            pending = false;
            return total * population / sampled;
        }

        template <class Record> bool Submit(std::span<const Record> records, Params p) {
            using namespace conduit;
            if (pending || !Healthy() || records.empty())
                return false;
            population = records.size();
            sampled = p.count = std::min<uint64_t>(population, capacity);
            groups = (sampled + 63) / 64;
            // This buffer is persistent. Camera-only probes submit just
            // push constants. Never read back from write-combined uploads.
            unsigned first = sampled, end = 0;
            for (uint32_t i = 0; i < sampled; ++i) {
                const auto index = population == sampled ? i : ((2ull * i + 1) * population) / (2ull * sampled);
                const auto& r = records[index];
                Sample value{r.minY, r.maxY, r.bucket, r.flags, r.chunkX, r.chunkZ, r.side, {}};
                std::memcpy(value.faces, r.faces, sizeof(value.faces));
                if (i < cached && std::memcmp(&value, &previous[i], sizeof(value)) == 0)
                    continue;
                previous[i] = value;
                std::memcpy(upload + i * sizeof(value), &value, sizeof(value));
                first = std::min(first, i);
                end = i + 1;
            }
            cached = std::max(cached, sampled);
            if (end)
                dev->flush(input, first * sizeof(Sample), (end - first) * sizeof(Sample));
            dev->begin_frame();
            auto* list = dev->acquire_command_list(queue_type::graphics);
            if (!list) {
                dev->end_frame();
                failed = true;
                return false;
            }
            list->barrier(buffer_barrier{output, serial ? state::copy_src : state::undefined, state::shader_write});
            list->set_pipeline(pipeline);
            list->set_bind_group(0, group);
            list->push_constants(&p, sizeof p);
            list->dispatch(groups, 1, 1);
            list->barrier(buffer_barrier{output, state::shader_write, state::copy_src});
            list->copy_buffer(result, 0, output, 0, groups * 4);
            fence_op signal{fence, ++serial};
            dev->submit(queue_type::graphics, {{&list, 1}, {}, {&signal, 1}, false});
            dev->end_frame();
            age = 0;
            pending = true;
            return true;
        }

        ~SecondaryProbe() {
            if (!dev)
                return;
            if (pending && !dev->lost())
                dev->wait_idle();
            if (group)
                dev->destroy(group);
            if (pipeline)
                dev->destroy(pipeline);
            if (pipelineLayout)
                dev->destroy(pipelineLayout);
            if (layout)
                dev->destroy(layout);
            if (shader)
                dev->destroy(shader);
            if (input)
                dev->destroy(input);
            if (output)
                dev->destroy(output);
            if (result)
                dev->destroy(result);
            if (fence)
                dev->destroy(fence);
        }

    private:
        static constexpr uint32_t bytes = capacity / 64 * 4;
        std::unique_ptr<conduit::device> dev;
        SecondaryAtlas atlas;
        conduit::buffer_handle input, output, result;
        conduit::shader_handle shader;
        conduit::bind_layout_handle layout;
        conduit::pipeline_layout_handle pipelineLayout;
        conduit::pipeline_handle pipeline;
        conduit::bind_group_handle group;
        conduit::fence_handle fence;
        uint8_t* upload = nullptr;
        uint8_t* read = nullptr;
        uint64_t serial = 0, population = 0;
        uint32_t groups = 0, sampled = 0, age = 0;
        std::array<Sample, capacity> previous;
        uint32_t cached = 0;
        bool pending = false, failed = false;
    };
}
