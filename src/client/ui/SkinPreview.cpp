#include "client/ui/SkinPreview.hpp"

#include <algorithm>
#include <cmath>
#include <atomic>
#include <future>
#include <optional>
#include <string>
#include <thread>
#include <unordered_set>

#include "client/systems/attachable/Geometry.hpp"
#include "client/systems/attachable/Pose.hpp"
#include "client/systems/resources/SkinLoader.hpp"

#include <glm/glm.hpp>

namespace perlin::ui {
    namespace {
        struct Box {
            float mn[3], mx[3];
            int u, v;
            int w, h, d;
            bool overlay;
            bool cape;
            bool head = false;
        };

        struct Hit {
            float t;
            unsigned char c[4];
        };

        struct Sampler {
            const std::vector<unsigned char>* px;
            int w, h;
            float sx, sy;
            bool Get(float u, float v, unsigned char* out) const {
                const int x = std::clamp(static_cast<int>(u * sx), 0, w - 1);
                const int y = std::clamp(static_cast<int>(v * sy), 0, h - 1);
                const unsigned char* p =
                    &(*px)[(static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)) * 4];
                out[0] = p[0];
                out[1] = p[1];
                out[2] = p[2];
                out[3] = p[3];
                return true;
            }
        };

        struct Screen {
            int i0, i1, j0, j1;
        };

        struct Triangle {
            glm::vec3 p[3];
            glm::vec2 uv[3];
            float light = 1.0f;
            Screen screen{};

            bool Crosses(float x, float y, float& depth, glm::vec2& at) const {
                const glm::vec2 a = p[1] - p[0], b = p[2] - p[0], d = glm::vec2(x, y) - glm::vec2(p[0]);
                const float area = a.x * b.y - b.x * a.y;
                const float v = (d.x * b.y - b.x * d.y) / area, w = (a.x * d.y - d.x * a.y) / area;
                constexpr float edge = -1e-4f;
                if (v < edge || w < edge || v + w > 1.0f - edge)
                    return false;
                depth = p[0].z + v * (p[1].z - p[0].z) + w * (p[2].z - p[0].z);
                at = uv[0] + v * (uv[1] - uv[0]) + w * (uv[2] - uv[0]);
                return true;
            }
        };

        constexpr float kFarthest = 4096.0f;

        // The model looks at -Z, the player of the preview at +Z.
        std::vector<attachable::Quad> ModelQuads(const SkinView& view) {
            const auto visible = [&view](const std::string& bone) {
                return !((bone == "cape") || (bone == "hat" && !view.hat) ||
                         (bone == "jacket" && !view.jacket) || (bone == "leftsleeve" && !view.leftSleeve) ||
                         (bone == "rightsleeve" && !view.rightSleeve) ||
                         (bone == "leftpants" && !view.leftPants) ||
                         (bone == "rightpants" && !view.rightPants));
            };
            attachable::Pose pose;
            pose["head"].rotation = {view.headPitch, -view.headYaw, 0.0f};
            attachable::BuiltMesh mesh;
            attachable::BuildMesh(*view.model, pose, {}, mesh, visible, nullptr, true, nullptr,
                                  attachable::BoxLayout::Bedrock);
            std::erase_if(mesh.body, [](const attachable::Quad& quad) {
                return !std::ranges::all_of(quad.p, [](const glm::vec3& p) {
                    return std::abs(p.x) < kFarthest && std::abs(p.y) < kFarthest &&
                           std::abs(p.z) < kFarthest;
                });
            });
            for (attachable::Quad& quad : mesh.body) {
                for (glm::vec3& p : quad.p)
                    p.z = -p.z;
                quad.n.z = -quad.n.z;
            }
            return std::move(mesh.body);
        }

        // Some skins leave the bottom of the head transparent or uniformly zeroed.
        // Extend the last front-face row across missing pixels before forcing base opacity.
        // Work on the preview copy only and leave the hat layer untouched.
        void FillMissingChin(std::vector<unsigned char>& rgba, int size) {
            const int scale = size / 64;
            auto pixel = [&](int x, int y) {
                return rgba.data() + 4 * (y * size + x);
            };
            bool blank = true;
            for (int y = 0; y < 8 * scale && blank; ++y)
                for (int x = 16 * scale; x < 24 * scale; ++x) {
                    auto p = pixel(x, y);
                    if (p[3] && (p[0] || p[1] || p[2])) {
                        blank = false;
                        break;
                    }
                }
            for (int x = 0; x < 8 * scale; ++x) {
                auto edge = pixel(8 * scale + x, 16 * scale - 1);
                for (int y = 0; y < 8 * scale; ++y) {
                    auto p = pixel(16 * scale + x, y);
                    if (!p[3] || blank)
                        std::copy_n(edge, 4, p);
                }
            }
        }

        bool Intersect(const Box& b, const float* o, const float* dir, float& tNear, int& axis, int& sign) {
            float t0 = -1e9f, t1 = 1e9f;
            int a = -1, s = 0;
            for (int i = 0; i < 3; i++) {
                if (std::fabs(dir[i]) < 1e-8f) {
                    if (o[i] < b.mn[i] || o[i] > b.mx[i])
                        return false;
                    continue;
                }
                float ta = (b.mn[i] - o[i]) / dir[i], tb = (b.mx[i] - o[i]) / dir[i];
                int sg = dir[i] > 0 ? -1 : 1;
                if (ta > tb)
                    std::swap(ta, tb);
                if (ta > t0) {
                    t0 = ta;
                    a = i;
                    s = sg;
                }
                t1 = std::min(t1, tb);
                if (t0 > t1)
                    return false;
            }
            if (a < 0 || t1 < 0.0f)
                return false;
            tNear = t0;
            axis = a;
            sign = s;
            return true;
        }

        void FaceUv(const Box& b, int axis, int sign, const float* p, float& u, float& v) {
            const float sx = b.mx[0] - b.mn[0], sy = b.mx[1] - b.mn[1], sz = b.mx[2] - b.mn[2];
            const float fx = (p[0] - b.mn[0]) / sx, fy = (b.mx[1] - p[1]) / sy, fz = (p[2] - b.mn[2]) / sz;
            const float w = static_cast<float>(b.w), h = static_cast<float>(b.h), d = static_cast<float>(b.d);
            const float u0 = static_cast<float>(b.u), v0 = static_cast<float>(b.v);
            if (axis == 2) {
                const bool front = b.cape ? sign < 0 : sign > 0;
                if (sign > 0) {
                    u = (front ? u0 + d : u0 + 2 * d + w) + (front ? fx : 1.0f - fx) * w;
                } else {
                    u = (front ? u0 + d : u0 + 2 * d + w) + (front ? 1.0f - fx : 1.0f - fx) * w;
                    if (front)
                        u = u0 + d + (1.0f - fx) * w;
                }
                v = v0 + d + fy * h;
            } else if (axis == 0) {
                if (sign < 0) {
                    u = u0 + fz * d;
                } else {
                    u = u0 + d + w + (1.0f - fz) * d;
                }
                v = v0 + d + fy * h;
            } else {
                if (sign > 0) {
                    u = u0 + d + fx * w;
                    v = v0 + fz * d;
                } else {
                    u = u0 + d + w + fx * w;
                    v = v0 + (1.0f - fz) * d;
                }
            }
        }
    }

    bool GuessSlimSkin(const std::vector<unsigned char>& skin, int skinW, int skinH) {
        return DetectSlimSkin(skin, skinW, skinH);
    }

    Texture RenderSkin3D(const SkinView& view, int outW, int outH) {
        Texture out;
        out.width = outW;
        out.height = outH;
        out.pixels.assign(static_cast<size_t>(outW) * static_cast<size_t>(outH) * 4, 0);
        const bool haveSkin =
            view.skin && view.skinW >= 64 && view.skinH >= (view.model ? 32 : 64) &&
            view.skin->size() >= static_cast<size_t>(view.skinW) * static_cast<size_t>(view.skinH) * 4;
        if (!haveSkin || outW <= 0 || outH <= 0)
            return out;
        std::vector<unsigned char> validated = *view.skin;
        ValidateSkinAlpha(validated, view.skinW, view.skinH, view.model != nullptr);
        if (!view.model && view.studioLighting && view.skinW == view.skinH &&
            (view.skinW == 64 || view.skinW == 128))
            FillMissingChin(validated, view.skinW);
        const Sampler skin{&validated, view.skinW, view.skinH, static_cast<float>(view.skinW) / 64.0f,
                           static_cast<float>(view.skinH) / 64.0f};
        const Sampler atlas{&validated, view.skinW, view.skinH, static_cast<float>(view.skinW),
                            static_cast<float>(view.skinH)};
        const bool haveCape =
            view.cape && view.capeW >= 22 && view.capeH >= 17 &&
            view.cape->size() >= static_cast<size_t>(view.capeW) * static_cast<size_t>(view.capeH) * 4;
        const Sampler cape{view.cape, view.capeW, view.capeH, static_cast<float>(view.capeW) / 64.0f,
                           static_cast<float>(view.capeH) / 32.0f};
        const float aw = view.slim ? 3.0f : 4.0f;
        std::vector<Box> boxes;
        const auto add = [&](float x0, float y0, float z0, float x1, float y1, float z1, int u, int v, int w,
                             int h, int d, float grow, bool overlay) {
            Box b{{x0 - grow, y0 - grow, z0 - grow},
                  {x1 + grow, y1 + grow, z1 + grow},
                  u,
                  v,
                  w,
                  h,
                  d,
                  overlay,
                  false};
            b.head = y0 >= 24.0f;
            boxes.push_back(b);
        };
        const int iaw = view.slim ? 3 : 4;
        for (int layer = 0; layer < 2 && !view.model; layer++) {
            const float g = layer == 0 ? 0.0f : 0.5f;
            const bool ov = layer == 1;
            if (!ov || view.hat)
                add(-4, 24, -4, 4, 32, 4, ov ? 32 : 0, 0, 8, 8, 8, g, ov);
            const float gb = layer == 0 ? 0.0f : 0.25f;
            if (!ov || view.jacket)
                add(-4, 12, -2, 4, 24, 2, 16, ov ? 32 : 16, 8, 12, 4, gb, ov);
            if (!ov || view.rightSleeve)
                add(-4 - aw, 12, -2, -4, 24, 2, 40, ov ? 32 : 16, iaw, 12, 4, gb, ov);
            if (!ov || view.leftSleeve)
                add(4, 12, -2, 4 + aw, 24, 2, ov ? 48 : 32, 48, iaw, 12, 4, gb, ov);
            if (!ov || view.rightPants)
                add(-4, 0, -2, 0, 12, 2, 0, ov ? 32 : 16, 4, 12, 4, gb, ov);
            if (!ov || view.leftPants)
                add(0, 0, -2, 4, 12, 2, 0 + (ov ? 0 : 16), 48, 4, 12, 4, gb, ov);
        }
        if (haveCape) {
            Box c{{-5, 8, -3.2f}, {5, 24, -2.1f}, 0, 0, 10, 16, 1, false, true, false};
            boxes.push_back(c);
        }
        const float cy = std::cos(view.yaw * 0.017453292f), sy = std::sin(view.yaw * 0.017453292f);
        const float cp = std::cos(view.pitch * 0.017453292f), sp = std::sin(view.pitch * 0.017453292f);
        float scale = static_cast<float>(outH) / 36.0f, centre = 16.0f;
        std::vector<attachable::Quad> quads;
        if (view.model) {
            quads = ModelQuads(view);
            float low = 0.0f, high = 32.0f, reach = 0.0f;
            for (const attachable::Quad& quad : quads)
                for (const glm::vec3& p : quad.p) {
                    low = std::min(low, p.y);
                    high = std::max(high, p.y);
                    reach = std::max(reach, std::hypot(p.x, p.z));
                }
            centre = (low + high) * 0.5f;
            scale = std::min(static_cast<float>(outH) / (high - low + 4.0f),
                             static_cast<float>(outW) / (2.0f * reach + 2.0f));
        }
        const auto toModel = [&](const float* a, float* r, bool direction) {
            const float x1 = a[0];
            const float y1 = cp * a[1] + sp * a[2];
            const float z1 = -sp * a[1] + cp * a[2];
            r[0] = cy * x1 - sy * z1;
            r[1] = y1;
            r[2] = sy * x1 + cy * z1;
            if (!direction)
                r[1] += centre;
        };
        const auto toView = [&](const glm::vec3& a) {
            const float z = -sy * a.x + cy * a.z;
            return glm::vec3(cy * a.x + sy * a.z, cp * a.y - sp * z, sp * a.y + cp * z);
        };
        const float dirView[3] = {0.0f, 0.0f, -1.0f};
        float md[3];
        toModel(dirView, md, true);
        float ex[3], ey[3], e0[3];
        {
            const float ax[3] = {1.0f, 0.0f, 0.0f}, ay[3] = {0.0f, 1.0f, 0.0f}, az[3] = {0.0f, 0.0f, 60.0f};
            toModel(ax, ex, true);
            toModel(ay, ey, true);
            toModel(az, e0, false);
        }

        const bool headTurned = view.headYaw != 0.0f || view.headPitch != 0.0f;
        const float hcy = std::cos(-view.headYaw * 0.017453292f),
                    hsy = std::sin(-view.headYaw * 0.017453292f);
        const float hcp = std::cos(-view.headPitch * 0.017453292f),
                    hsp = std::sin(-view.headPitch * 0.017453292f);
        const auto toHead = [&](const float* a, float* r, bool point) {
            const float x = a[0], y = point ? a[1] - 24.0f : a[1], z = a[2];
            const float x1 = hcy * x + hsy * z, z1 = -hsy * x + hcy * z;
            r[0] = x1;
            r[1] = hcp * y - hsp * z1;
            r[2] = hsp * y + hcp * z1;
            if (point)
                r[1] += 24.0f;
        };
        float hd[3];
        toHead(md, hd, false);

        // Transform a soft upper-left key and a weaker right fill into model space once.
        // The light stays fixed relative to the camera as the player turns.
        float shade[2][3][2]{};
        const float keyView[] = {-.48f, .72f, .5f}, fillView[] = {.85f, .28f, .44f};
        if (view.studioLighting) {
            float key[2][3], fill[2][3];
            toModel(keyView, key[0], true);
            toModel(fillView, fill[0], true);
            toHead(key[0], key[1], false);
            toHead(fill[0], fill[1], false);
            for (int head : {0, 1})
                for (int axis = 0; axis < 3; axis++)
                    for (int side : {-1, 1}) {
                        float diffuse = .38f + .96f * std::max(0.f, side * key[head][axis]) +
                                        .28f * std::max(0.f, side * fill[head][axis]);
                        shade[head][axis][side > 0] = std::sqrt(diffuse);
                    }
        }
        const auto onScreen = [&](float minX, float maxX, float minY, float maxY) {
            const float middleX = static_cast<float>(outW) * 0.5f, middleY = static_cast<float>(outH) * 0.5f;
            return Screen{std::max(0, static_cast<int>(std::floor(minX * scale + middleX)) - 1),
                          std::min(outW - 1, static_cast<int>(std::ceil(maxX * scale + middleX)) + 1),
                          std::max(0, static_cast<int>(std::floor(middleY - maxY * scale)) - 1),
                          std::min(outH - 1, static_cast<int>(std::ceil(middleY - minY * scale)) + 1)};
        };
        std::vector<Screen> bounds(boxes.size());
        for (size_t k = 0; k < boxes.size(); k++) {
            const Box& b = boxes[k];
            float minX = 1e9f, maxX = -1e9f, minY = 1e9f, maxY = -1e9f;
            for (int c = 0; c < 8; c++) {
                const float px = (c & 1) ? b.mx[0] : b.mn[0];
                const float py = (c & 2) ? b.mx[1] : b.mn[1];
                const float pz = (c & 4) ? b.mx[2] : b.mn[2];
                const float qy = py - centre;
                const float vx = cy * px + sy * pz;
                const float z1 = -sy * px + cy * pz;
                const float vy = cp * qy - sp * z1;
                minX = std::min(minX, vx);
                maxX = std::max(maxX, vx);
                minY = std::min(minY, vy);
                maxY = std::max(maxY, vy);
            }
            if (b.head && headTurned) {

                minX -= 3.0f;
                maxX += 3.0f;
                minY -= 3.0f;
                maxY += 3.0f;
            }
            bounds[k] = onScreen(minX, maxX, minY, maxY);
        }

        std::vector<Triangle> triangles;
        triangles.reserve(quads.size() * 2);
        for (const attachable::Quad& quad : quads) {
            glm::vec3 corners[4];
            for (int c = 0; c < 4; c++)
                corners[c] = toView(quad.p[c] - glm::vec3(0.0f, centre, 0.0f));
            float light = 1.0f;
            if (view.studioLighting) {
                glm::vec3 normal = toView(quad.n);
                if (normal.z < 0.0f)
                    normal = -normal;
                const float key = glm::dot(normal, glm::vec3(keyView[0], keyView[1], keyView[2]));
                const float fill = glm::dot(normal, glm::vec3(fillView[0], fillView[1], fillView[2]));
                light = std::sqrt(.38f + .96f * std::max(0.f, key) + .28f * std::max(0.f, fill));
            }
            for (const int c : {1, 2}) {
                const Triangle triangle{{corners[0], corners[c], corners[c + 1]},
                                        {quad.uv[0], quad.uv[c], quad.uv[c + 1]},
                                        light};
                const glm::vec2 a = triangle.p[1] - triangle.p[0], b = triangle.p[2] - triangle.p[0];
                if (std::abs(a.x * b.y - b.x * a.y) < 1e-6f)
                    continue;
                const auto [left, right] = std::minmax({triangle.p[0].x, triangle.p[1].x, triangle.p[2].x});
                const auto [bottom, top] = std::minmax({triangle.p[0].y, triangle.p[1].y, triangle.p[2].y});
                triangles.push_back(triangle);
                triangles.back().screen = onScreen(left, right, bottom, top);
            }
        }

        const auto renderRows = [&](int rowFrom, int rowTo) {
            std::vector<Hit> hits;
            hits.reserve(24);
            std::vector<const Triangle*> row;
            for (int j = rowFrom; j < rowTo; j++) {
                row.clear();
                for (const Triangle& triangle : triangles)
                    if (j >= triangle.screen.j0 && j <= triangle.screen.j1)
                        row.push_back(&triangle);
                const float vy = (static_cast<float>(outH) * 0.5f - static_cast<float>(j) - 0.5f) / scale;
                for (int i = 0; i < outW; i++) {
                    const float vx = (static_cast<float>(i) + 0.5f - static_cast<float>(outW) * 0.5f) / scale;
                    float mo[3] = {e0[0] + ex[0] * vx + ey[0] * vy, e0[1] + ex[1] * vx + ey[1] * vy,
                                   e0[2] + ex[2] * vx + ey[2] * vy};
                    hits.clear();
                    for (size_t k = 0; k < boxes.size(); k++) {
                        const Screen& sb = bounds[k];
                        if (i < sb.i0 || i > sb.i1 || j < sb.j0 || j > sb.j1)
                            continue;
                        const Box& b = boxes[k];
                        const float* ro = mo;
                        const float* rd = md;
                        float ho[3];
                        if (b.head && headTurned) {
                            toHead(mo, ho, true);
                            ro = ho;
                            rd = hd;
                        }
                        float t;
                        int axis, sign;
                        if (!Intersect(b, ro, rd, t, axis, sign))
                            continue;
                        float p[3] = {ro[0] + rd[0] * t, ro[1] + rd[1] * t, ro[2] + rd[2] * t};
                        float u, v;
                        FaceUv(b, axis, sign, p, u, v);
                        Hit h;
                        h.t = t;
                        if (b.cape)
                            cape.Get(u, v, h.c);
                        else
                            skin.Get(u, v, h.c);
                        if (!b.overlay && !b.cape)
                            h.c[3] = 255;
                        else if (h.c[3] < 20)
                            continue;
                        if (view.studioLighting) {
                            float light = shade[b.head][axis][sign > 0];
                            // Contact shading immediately under the chin.
                            if (!b.head && !b.cape && p[1] > 21.f)
                                light *= 1.f - .14f * std::clamp((p[1] - 21.f) / 3.f, 0.f, 1.f) *
                                                   std::clamp(5.f - std::abs(p[0]), 0.f, 1.f);
                            for (int channel = 0; channel < 3; channel++)
                                h.c[channel] =
                                    static_cast<unsigned char>(std::min(255.f, h.c[channel] * light + .5f));
                        }
                        hits.push_back(h);
                    }
                    for (const Triangle* triangle : row) {
                        float depth;
                        glm::vec2 at;
                        if (i < triangle->screen.i0 || i > triangle->screen.i1 ||
                            !triangle->Crosses(vx, vy, depth, at))
                            continue;
                        Hit h;
                        h.t = 60.0f - depth;
                        atlas.Get(at.x, at.y, h.c);
                        if (h.c[3] < 20)
                            continue;
                        h.c[3] = 255;
                        for (int channel = 0; channel < 3; channel++)
                            h.c[channel] = static_cast<unsigned char>(
                                std::min(255.f, h.c[channel] * triangle->light + .5f));
                        hits.push_back(h);
                    }
                    if (hits.empty())
                        continue;
                    std::ranges::sort(hits, [](const Hit& a, const Hit& b) {
                        return a.t < b.t;
                    });
                    float r = 0, g = 0, bl = 0, a = 0;
                    for (const Hit& h : hits) {
                        const float ha = static_cast<float>(h.c[3]) / 255.0f;
                        const float w = (1.0f - a) * ha;
                        r += w * static_cast<float>(h.c[0]);
                        g += w * static_cast<float>(h.c[1]);
                        bl += w * static_cast<float>(h.c[2]);
                        a += w;
                        if (a > 0.99f)
                            break;
                    }
                    if (a <= 0.001f)
                        continue;
                    unsigned char* px = &out.pixels[(static_cast<size_t>(j) * static_cast<size_t>(outW) +
                                                     static_cast<size_t>(i)) *
                                                    4];
                    px[0] = static_cast<unsigned char>(std::clamp(r / a, 0.0f, 255.0f));
                    px[1] = static_cast<unsigned char>(std::clamp(g / a, 0.0f, 255.0f));
                    px[2] = static_cast<unsigned char>(std::clamp(bl / a, 0.0f, 255.0f));
                    px[3] = static_cast<unsigned char>(std::clamp(a * 255.0f, 0.0f, 255.0f));
                }
            }
        };

        int top = outH, bottom = -1;
        for (const Screen& s : bounds) {
            top = std::min(top, s.j0);
            bottom = std::max(bottom, s.j1);
        }
        for (const Triangle& triangle : triangles) {
            top = std::min(top, triangle.screen.j0);
            bottom = std::max(bottom, triangle.screen.j1);
        }
        if (bottom < top)
            return out;
        const int rows = bottom - top + 1;
        const int workers = std::clamp(static_cast<int>(std::thread::hardware_concurrency()), 1, 8);
        if (workers <= 1 || rows < 64) {
            renderRows(top, bottom + 1);
            return out;
        }
        std::vector<std::future<void>> jobs;
        const int chunk = (rows + workers * 4 - 1) / (workers * 4);
        std::atomic<int> next{top};
        jobs.reserve(workers);
        for (int w = 0; w < workers; w++)
            jobs.push_back(std::async(std::launch::async, [&] {
                for (;;) {
                    const int from = next.fetch_add(chunk);
                    if (from > bottom)
                        break;
                    renderRows(from, std::min(from + chunk, bottom + 1));
                }
            }));
        for (auto& j : jobs)
            j.get();
        return out;
    }

    namespace {
        // The square of the picture, seen from the joint of the head. Its left top corner comes first.
        struct FaceFrame {
            float left = -4.0f, top = 8.0f, side = 8.0f;
        };

        // A model can have a small or a large head, ears, or its head away from the joint.
        FaceFrame FrameHead(const attachable::Geometry& geometry, const attachable::Bone& head) {
            constexpr float slack = 1.0f, smallest = 2.0f, largest = 20.0f;
            attachable::BuiltMesh mesh;
            attachable::BuildMesh(
                geometry, {}, {}, mesh,
                [&head](const std::string& bone) {
                    return bone == head.name;
                },
                nullptr, true, nullptr, attachable::BoxLayout::Bedrock);
            glm::vec3 low(kFarthest), high(-kFarthest);
            for (const attachable::Quad& quad : mesh.body)
                for (const glm::vec3& corner : quad.p) {
                    low = glm::min(low, corner - head.pivot);
                    high = glm::max(high, corner - head.pivot);
                }
            const FaceFrame usual;
            const float side = std::max(high.x - low.x, high.y - low.y);
            // A layer a little above the skin does not make the usual head smaller. Wings or a cloud on the
            // bone of the head would leave nothing to see of the face.
            const bool fits = std::abs(low.x - usual.left) <= slack &&
                              std::abs(high.y - usual.top) <= slack &&
                              std::abs(high.x - usual.left - usual.side) <= slack &&
                              std::abs(low.y - usual.top + usual.side) <= slack;
            if (fits || !(side >= smallest && side <= largest))
                return usual;
            return {(low.x + high.x - side) * 0.5f, (low.y + high.y + side) * 0.5f, side};
        }
    }

    Texture RenderFace(std::span<const HeadModel> models, int size) {
        std::optional<FaceFrame> frame;
        Texture out;
        out.width = out.height = size;
        out.pixels.assign(static_cast<size_t>(size) * static_cast<size_t>(size) * 4, 0);
        std::vector<float> nearest(out.pixels.size() / 4, kFarthest);
        bool drawn = false;
        for (const HeadModel& model : models) {
            if (!model.geometry || !model.texture || model.width <= 0 || model.height <= 0 ||
                model.texture->size() <
                    static_cast<size_t>(model.width) * static_cast<size_t>(model.height) * 4)
                continue;
            const Sampler texture{model.texture, model.width, model.height, static_cast<float>(model.width),
                                  static_cast<float>(model.height)};
            const auto& bones = model.geometry->bones;
            const auto head = std::ranges::find(bones, "head", &attachable::Bone::name);
            if (head == bones.end())
                continue;
            // What hangs on the head, such as the hat and the hair. Parents come before their children.
            std::unordered_set<std::string> parts{"head"};
            for (const auto& bone : bones)
                if (bone.parent >= 0 && parts.contains(bones[static_cast<size_t>(bone.parent)].name))
                    parts.insert(bone.name);
            attachable::BuiltMesh mesh;
            attachable::BuildMesh(
                *model.geometry, {}, {}, mesh,
                [&parts](const std::string& bone) {
                    return parts.contains(bone);
                },
                nullptr, true, nullptr, attachable::BoxLayout::Bedrock);
            // The eyes of a persona are a second model on the same head.
            if (!frame)
                frame = FrameHead(*model.geometry, *head);
            const float scale = static_cast<float>(size) / frame->side;
            // The model looks at -Z. In the picture x goes right, y down and the depth away from the viewer.
            const auto place = [&](const glm::vec3& p) {
                return glm::vec3((p.x - head->pivot.x - frame->left) * scale,
                                 (head->pivot.y + frame->top - p.y) * scale, p.z);
            };
            for (const attachable::Quad& quad : mesh.body)
                for (const int corner : {1, 2}) {
                    const Triangle triangle{
                        {place(quad.p[0]), place(quad.p[corner]), place(quad.p[corner + 1])},
                        {quad.uv[0], quad.uv[corner], quad.uv[corner + 1]}};
                    const glm::vec2 a = triangle.p[1] - triangle.p[0], b = triangle.p[2] - triangle.p[0];
                    if (!(std::abs(a.x * b.y - b.x * a.y) > 1e-6f))
                        continue;
                    const auto range = [&](int axis) {
                        const auto [low, high] =
                            std::minmax({triangle.p[0][axis], triangle.p[1][axis], triangle.p[2][axis]});
                        const auto limit = static_cast<float>(size);
                        return std::pair{static_cast<int>(std::floor(std::clamp(low, 0.0f, limit))),
                                         static_cast<int>(std::ceil(std::clamp(high, 0.0f, limit)))};
                    };
                    const auto [left, right] = range(0);
                    const auto [top, bottom] = range(1);
                    for (int y = top; y < bottom; y++)
                        for (int x = left; x < right; x++) {
                            float depth;
                            glm::vec2 at;
                            if (!triangle.Crosses(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f,
                                                  depth, at))
                                continue;
                            const size_t pixel =
                                static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x);
                            // Not true for the depth of a model with endless numbers.
                            if (!(depth < nearest[pixel]))
                                continue;
                            unsigned char color[4];
                            texture.Get(at.x, at.y, color);
                            if (color[3] < 20)
                                continue;
                            nearest[pixel] = depth;
                            color[3] = 255;
                            std::copy_n(color, 4, &out.pixels[pixel * 4]);
                            drawn = true;
                        }
                }
        }
        return drawn ? out : Texture{};
    }
}
