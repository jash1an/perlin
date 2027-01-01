#pragma once
#include "render/chunk/GreedyJobs.hpp"
#include <conduit/device.hpp>
#include <conduit/shader_library.hpp>
#include <cstring>
#include <chrono>

namespace perlin::gpu {
    class GreedyCompute {
    public:
        bool Init(conduit::device& device, const conduit::shader_library& library, bool ownFrame = false) {
            using namespace conduit;
            dev = &device;
            independent = ownFrame;
            const auto* program = library.find("terrain_greedy");
            if (!program)
                return false;
            const auto target = shader_library::target_for(dev->caps().adapter.api);
            const auto code = library.code(*program, shader_stage::compute, target);
            if (code.empty())
                return false;
            shader = dev->create_shader({shader_stage::compute, shader_library::format_for(target), code,
                                         shader_library::entry_for(shader_stage::compute, target),
                                         "greedy terrain"});
            bind_layout_entry bindings[] = {{0, binding_type::storage_buffer, shader_stage::compute},
                                            {1, binding_type::storage_buffer_rw, shader_stage::compute}};
            layout = dev->create_bind_layout({bindings});
            if (!layout || !shader)
                return false;
            pipelineLayout = dev->create_pipeline_layout({{layout}, 4, shader_stage::compute});
            if (!pipelineLayout)
                return false;
            pipeline = dev->create_compute_pipeline({shader, pipelineLayout, "greedy terrain"});
            input = dev->create_buffer({inputBytes, buffer_usage::storage, memory_class::upload, 4});
            output = dev->create_buffer(
                {bytes, buffer_usage::storage | buffer_usage::copy_src, memory_class::gpu_only, 4});
            result = dev->create_buffer({bytes, buffer_usage::copy_dst, memory_class::readback});
            fence = dev->create_fence();
            if (!pipeline || !input || !output || !result || !fence)
                return false;
            bind_group_entry entries[2]{};
            entries[0].buffer = {input, 0, inputBytes};
            entries[1].binding = 1;
            entries[1].buffer = {output, 0, bytes};
            group = dev->create_bind_group({layout, entries});
            upload = dev->map(input);
            read = dev->map(result);
            if (!group || !upload || !read)
                return false;
            mesh::greedyJobs.Enable(true);
            return true;
        }

        bool Pump() {
            using namespace conduit;
            if (pending) {
                const auto value = dev->fence_value(fence);
                if (value == UINT64_MAX || dev->lost())
                    return false;
                if (value < serial)
                    return ++age < 120;
                if (!published)
                    dev->invalidate(result, 0, count * recordBytes);
                // Reads and validation share a small frame budget. Leave
                // unconsumed results mapped until a subsequent frame.
                using Clock = std::chrono::steady_clock;
                const auto deadline = Clock::now() + std::chrono::microseconds(60);
                while (published < count) {
                    const unsigned i = published++;
                    std::array<uint32_t, 129> words;
                    std::memcpy(words.data(), read + recordBytes * i, recordBytes);
                    if (!mesh::greedyJobs.Publish(keys[i], words.data()))
                        return false;
                    if (published < count && (published % 4) == 0 && Clock::now() >= deadline)
                        return true;
                }
                published = 0;
                pending = false;
            }
            count = mesh::greedyJobs.Drain(keys);
            if (!count)
                return true;
            if (independent)
                dev->begin_frame();
            auto* list = dev->acquire_command_list(queue_type::graphics);
            if (!list) {
                if (independent)
                    dev->end_frame();
                return false;
            }
            // Uniform planes need only their occupancy words. Put the
            // optional boundary maps after the fixed-size mask array.
            constexpr mesh::FaceMask16 empty{};
            unsigned used = count * 36;
            for (unsigned i = 0; i < count; ++i) {
                const auto& key = keys[i];
                uint32_t offset = 0;
                if (key.right != empty || key.down != empty) {
                    offset = used / 4;
                    std::memcpy(upload + used, key.right.data(), 32);
                    std::memcpy(upload + used + 32, key.down.data(), 32);
                    used += 64;
                }
                std::memcpy(upload + i * 36, &offset, 4);
                std::memcpy(upload + i * 36 + 4, key.cells.data(), 32);
            }
            dev->flush(input, 0, used);
            list->barrier(
                buffer_barrier{output, serial ? state::copy_src : state::undefined, state::shader_write});
            list->set_pipeline(pipeline);
            list->set_bind_group(0, group);
            list->push_constants(&count, sizeof(count));
            list->dispatch(count, 1, 1);
            list->barrier(buffer_barrier{output, state::shader_write, state::copy_src});
            list->copy_buffer(result, 0, output, 0, count * recordBytes);
            fence_op signal{fence, ++serial};
            dev->submit(queue_type::graphics, {{&list, 1}, {}, {&signal, 1}, false});

            if (independent)
                dev->end_frame();
            pending = true;
            age = 0;
            return true;
        }

        bool Independent() const {
            return independent;
        }

        ~GreedyCompute() {
            mesh::greedyJobs.Enable(false);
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
        static constexpr unsigned capacity = 128, recordBytes = 129 * 4;
        static constexpr unsigned bytes = capacity * recordBytes,
                                  inputBytes = capacity * (sizeof(mesh::FacePlane) + 4);
        conduit::device* dev = nullptr;
        std::array<mesh::FacePlane, capacity> keys;
        conduit::buffer_handle input, output, result;
        conduit::shader_handle shader;
        conduit::bind_layout_handle layout;
        conduit::pipeline_layout_handle pipelineLayout;
        conduit::pipeline_handle pipeline;
        conduit::bind_group_handle group;
        conduit::fence_handle fence;
        uint8_t* upload = nullptr;
        uint8_t* read = nullptr;
        uint64_t serial = 0;
        unsigned age = 0, count = 0, published = 0;
        bool independent = false, pending = false;
    };
}
