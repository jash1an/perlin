#pragma once
#include <conduit/device.hpp>
#include <conduit/shader_library.hpp>
#include <cstring>

namespace perlin::gpu {
    // Independent offscreen renderer. Only the loading thread accesses this
    // object. Host transfer works even across unrelated PCIe devices.
    class SecondaryAtlas {
    public:
        static constexpr unsigned capacity = 512;
        static constexpr unsigned Capacity(unsigned side) {
            return side == 16 || side == 32 || side == 64 ? capacity * 256 / (side * side) : 0;
        }
        bool Init(conduit::device& device, const conduit::shader_library& lib) {
            using namespace conduit;
            dev = &device;
            const auto* program = lib.find("atlas_secondary");
            if (!program)
                return false;
            auto target = shader_library::target_for(dev->caps().adapter.api);
            const auto make = [&](shader_stage stage) -> shader_handle {
                auto code = lib.code(*program, stage, target);
                if (code.empty())
                    return {};
                return dev->create_shader({stage, shader_library::format_for(target), code,
                                           shader_library::entry_for(stage, target), "atlas raster"});
            };
            vs = make(shader_stage::vertex);
            fs = make(shader_stage::fragment);
            bind_layout_entry bindings[] = {{0, binding_type::storage_buffer, shader_stage::fragment}};
            layout = dev->create_bind_layout({bindings});
            if (!vs || !fs || !layout)
                return false;
            pipelineLayout = dev->create_pipeline_layout({{layout}, 4, shader_stage::fragment});
            if (!pipelineLayout)
                return false;
            graphics_pipeline_desc desc;
            desc.vertex = vs;
            desc.fragment = fs;
            desc.layout = pipelineLayout;
            desc.color_formats[0] = format::rgba8_unorm;
            desc.color_count = 1;
            desc.name = "secondary atlas";
            pipeline = dev->create_graphics_pipeline(desc);
            texture_desc image;
            image.format = desc.color_formats[0];
            image.width = 64;
            image.height = capacity * 5;
            image.usage = texture_usage::color_target | texture_usage::copy_src;
            output = dev->create_texture(image);
            input = dev->create_buffer({capacity * 1024, buffer_usage::storage, memory_class::upload, 4});
            result = dev->create_buffer({capacity * 1280, buffer_usage::copy_dst, memory_class::readback});
            fence = dev->create_fence();
            if (!pipeline || !input || !output || !result || !fence)
                return false;
            bind_group_entry binding{};
            binding.buffer = {input, 0, capacity * 1024};
            group = dev->create_bind_group({layout, {&binding, 1}});
            upload = dev->map(input);
            read = dev->map(result);
            ready = group && upload && read;
            return ready;
        }

        bool Ready() {
            if (!ready || dev->lost())
                return false;
            if (busy && abandoned && dev->fence_value(fence) == serial)
                busy = false;
            return !busy;
        }

        bool Begin(const uint8_t* rgba, unsigned n, unsigned side = 16) {
            using namespace conduit;
            if (!Ready() || !n || n > Capacity(side))
                return false;
            const unsigned area = side * side;
            const unsigned rows = n * area * 5 / 256;
            std::memcpy(upload, rgba, n * area * 4);
            dev->flush(input, 0, n * area * 4);
            dev->begin_frame();
            auto* list = dev->acquire_command_list(queue_type::graphics);
            if (!list) {
                dev->end_frame();
                ready = false;
                return false;
            }
            list->barrier(texture_barrier{output, serial ? state::copy_src : state::undefined, state::color_target});
            rendering_desc pass;
            pass.color_count = 1;
            pass.colors[0].texture = output;
            pass.colors[0].load = load_op::dont_care;
            list->begin_rendering(pass);
            list->set_pipeline(pipeline);
            list->set_bind_group(0, group);
            list->push_constants(&side, sizeof(side));
            list->set_viewport({0, 0, 64, float(rows)});
            list->set_scissor({0, 0, 64, rows});
            list->draw(3, 1, 0, 0);
            list->end_rendering();
            list->barrier(texture_barrier{output, state::color_target, state::copy_src});
            buffer_texture_copy region;
            region.buffer_row_pitch = 256;
            region.width = 64;
            region.height = rows;
            list->copy_texture_to_buffer(result, output, {&region, 1});
            fence_op signal{fence, ++serial};
            dev->submit(queue_type::graphics, {{&list, 1}, {}, {&signal, 1}, false});
            dev->end_frame();
            count = rows;
            abandoned = false;
            busy = true;
            return true;
        }

        const uint8_t* Finish(bool wait = true) {
            if (!busy || !ready)
                return nullptr;
            if (!wait && dev->fence_value(fence) != serial) {
                // Animation deadlines never wait for another adapter. Keep
                // ownership of staging memory until its fence retires.
                abandoned = true;
                return nullptr;
            }
            if (dev->lost() || (wait && !dev->wait_fence(fence, serial, 50000000))) {
                ready = false;
                return nullptr;
            }
            dev->invalidate(result, 0, count * 256);
            busy = false;
            return read;
        }

        ~SecondaryAtlas() {
            if (!dev)
                return;
            if (busy && !dev->lost())
                dev->wait_idle();
            if (group)
                dev->destroy(group);
            if (pipeline)
                dev->destroy(pipeline);
            if (pipelineLayout)
                dev->destroy(pipelineLayout);
            if (layout)
                dev->destroy(layout);
            if (vs)
                dev->destroy(vs);
            if (fs)
                dev->destroy(fs);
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
        conduit::device* dev = nullptr;
        conduit::texture_handle output;
        conduit::buffer_handle input, result;
        conduit::shader_handle vs, fs;
        conduit::bind_layout_handle layout;
        conduit::pipeline_layout_handle pipelineLayout;
        conduit::pipeline_handle pipeline;
        conduit::bind_group_handle group;
        conduit::fence_handle fence;
        uint8_t* upload = nullptr;
        uint8_t* read = nullptr;
        uint64_t serial = 0;
        unsigned count = 0;
        bool ready = false, busy = false, abandoned = false;
    };
}
