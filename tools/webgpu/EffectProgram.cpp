// Draws effects of Canis Assets with WebGPU, as EffectGl does with OpenGL.
#include "../../src/Effects/VfxProgram.hpp"
#include "Renderer.hpp"
#include <glm/gtc/packing.hpp>
#include <utility>
#ifdef CANIS_VFX_PROGRAM
#include "../../src/Effects/effect_gl.hpp"
#include "EffectProgram.wgsl.inl"

namespace Canis::WebGPU {
namespace {
using Painter = EffectView::Painter;
constexpr int pictures = 6, lamps = 24, grids = 16;
WGPUStringView text(const char *s) { return {s, WGPU_STRLEN}; }

template <class T, void (*Release)(T)> struct Own { // released when it goes
    T value = nullptr;
    Own() = default;
    explicit Own(T v) : value(v) {
        if (!v) throw std::runtime_error("WebGPU cannot make what an effect needs");
    }
    Own(Own &&o) noexcept : value(std::exchange(o.value, nullptr)) {}
    Own &operator=(Own &&o) noexcept {
        std::swap(value, o.value);
        return *this;
    }
    ~Own() {
        if (value) Release(value);
    }
    operator T() const { return value; }
};
using Buffer = Own<WGPUBuffer, wgpuBufferRelease>;
using Texture = Own<WGPUTexture, wgpuTextureRelease>;
using TextureView = Own<WGPUTextureView, wgpuTextureViewRelease>;
using Pipeline = Own<WGPURenderPipeline, wgpuRenderPipelineRelease>;
using Group = Own<WGPUBindGroup, wgpuBindGroupRelease>;
using Sampler = Own<WGPUSampler, wgpuSamplerRelease>;

struct View { // as the shaders read it
    float at[4], right[4], up[4], forward[4], lens[4], depth[4], sun[4], sunSide[4], day[4], sky[4], ground[4], counts[4];
    float lamp[lamps][4], lampColor[lamps][4], low[grids][4], size[grids][4];
};
void put(float *to, const canis::graph::FVec &v, float w = 0) { to[0] = v[0], to[1] = v[1], to[2] = v[2], to[3] = w; }

struct Picture {
    Texture color, slope;
    TextureView colorView, slopeView;
};
struct Assets { // the pictures and models of one file
    std::weak_ptr<VfxProgram::Shared> of;
    std::vector<std::shared_ptr<Picture>> looks; // null for looks without a picture
    std::map<const Painter::Model *, std::pair<uint32_t, uint32_t>> models;
    Buffer mesh;
};
struct Drawer {
    Renderer::ParticleTarget on;
    Pipeline shade, solid, sprite, up, lay, depths;
    Sampler soft;
    Buffer view, halfView, instances;
    size_t room = 0;
    Texture picture, thin, smoke, depth;
    TextureView pictureView, thinView, smokeView, depthView;
    uint32_t width = 0, height = 0;
    std::shared_ptr<Picture> blank;
    std::map<const void *, Assets> assets;

    explicit Drawer(const Renderer::ParticleTarget &t) : on(t) {
        view = buffer(sizeof(View), WGPUBufferUsage_Uniform), halfView = buffer(sizeof(View), WGPUBufferUsage_Uniform);
        WGPUSamplerDescriptor s = WGPU_SAMPLER_DESCRIPTOR_INIT;
        s.minFilter = s.magFilter = WGPUFilterMode_Linear;
        soft = Sampler(wgpuDeviceCreateSampler(on.device, &s));
        const WGPUBlendState over{{WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha},
                                  {WGPUBlendOperation_Add, WGPUBlendFactor_One, WGPUBlendFactor_OneMinusSrcAlpha}};
        const auto linear = WGPUTextureFormat_RGBA16Float;
        const std::string common = effectCommon;
        shade = pipeline((common + effectShade).c_str(), "cover", "shade", linear, nullptr, {});
        solid = pipeline((common + effectSolid).c_str(), "solidVertex", "solidFragment", linear, nullptr, {40, sizeof(EffectGl::Placed)});
        sprite = pipeline((common + effectSprite).c_str(), "spriteVertex", "spriteFragment", linear, &over, {sizeof(EffectGl::Sprite)});
        up = pipeline((common + effectUp).c_str(), "cover", "up", linear, &over, {});
        lay = pipeline(effectLay, "whole", "lay", on.format, &over, {});
        depths = pipeline(effectDepth, "whole", "copy", WGPUTextureFormat_Undefined, nullptr, {});
        blank = std::make_shared<Picture>();
        const std::array<uint64_t, 1> clear{};
        blank->color = texture(1, 1, 1, 1, linear), blank->slope = texture(1, 1, 1, 1, WGPUTextureFormat_RG16Float);
        fill(blank->color, 0, 1, 1, 1, 8, clear.data()), fill(blank->slope, 0, 1, 1, 1, 4, clear.data());
        blank->colorView = layers(blank->color), blank->slopeView = layers(blank->slope);
    }
    Buffer buffer(size_t bytes, WGPUBufferUsage usage) {
        WGPUBufferDescriptor d = WGPU_BUFFER_DESCRIPTOR_INIT;
        d.size = bytes, d.usage = usage | WGPUBufferUsage_CopyDst;
        return Buffer(wgpuDeviceCreateBuffer(on.device, &d));
    }
    Texture texture(uint32_t w, uint32_t h, uint32_t deep, uint32_t levels, WGPUTextureFormat format, bool solid = false) {
        WGPUTextureDescriptor d = WGPU_TEXTURE_DESCRIPTOR_INIT;
        d.size = {w, h, deep}, d.format = format, d.mipLevelCount = levels, d.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        if (solid) d.dimension = WGPUTextureDimension_3D;
        return Texture(wgpuDeviceCreateTexture(on.device, &d));
    }
    void fill(WGPUTexture t, uint32_t level, uint32_t w, uint32_t h, uint32_t deep, uint32_t bytes, const void *data) {
        WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        to.texture = t, to.mipLevel = level;
        WGPUTexelCopyBufferLayout rows = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        rows.bytesPerRow = w * bytes, rows.rowsPerImage = h;
        const WGPUExtent3D size{w, h, deep};
        wgpuQueueWriteTexture(on.queue, &to, data, size_t(w) * h * deep * bytes, &rows, &size);
    }
    TextureView layers(WGPUTexture t) { // also of a single frame
        WGPUTextureViewDescriptor d = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        d.dimension = WGPUTextureViewDimension_2DArray;
        return TextureView(wgpuTextureCreateView(t, &d));
    }
    // Without a format it only writes depth.
    Pipeline pipeline(const char *code, const char *vertex, const char *fragment, WGPUTextureFormat format, const WGPUBlendState *blend, std::vector<size_t> strides) {
        WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
        wgsl.code = text(code);
        WGPUShaderModuleDescriptor sm = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        sm.nextInChain = &wgsl.chain;
        const Own<WGPUShaderModule, wgpuShaderModuleRelease> module(wgpuDeviceCreateShaderModule(on.device, &sm));
        WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
        target.format = format, target.blend = blend;
        WGPUFragmentState f = WGPU_FRAGMENT_STATE_INIT;
        f.module = module, f.entryPoint = text(fragment), f.targetCount = format != WGPUTextureFormat_Undefined, f.targets = &target;
        // Rows of four numbers for each instance. Corners of a model come first when there are two buffers.
        std::vector<WGPUVertexAttribute> attributes(16);
        std::vector<WGPUVertexBufferLayout> buffers;
        uint32_t slot = 0;
        for (const size_t stride : strides) {
            WGPUVertexBufferLayout l = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
            const bool corners = strides.size() == 2 && buffers.empty();
            l.arrayStride = stride, l.stepMode = corners ? WGPUVertexStepMode_Vertex : WGPUVertexStepMode_Instance;
            l.attributes = &attributes[slot], l.attributeCount = corners ? 3 : stride / 16;
            for (uint32_t i = 0; i < l.attributeCount; ++i, ++slot) {
                attributes[slot] = WGPU_VERTEX_ATTRIBUTE_INIT;
                attributes[slot].shaderLocation = slot, attributes[slot].offset = i * (corners ? 12 : 16);
                attributes[slot].format = corners && i < 2 ? WGPUVertexFormat_Float32x3 : WGPUVertexFormat_Float32x4;
            }
            buffers.push_back(l);
        }
        WGPUDepthStencilState z = WGPU_DEPTH_STENCIL_STATE_INIT;
        z.format = WGPUTextureFormat_Depth32Float, z.depthWriteEnabled = WGPUOptionalBool_True, z.depthCompare = WGPUCompareFunction_Less;
        if (!f.targetCount) z.depthCompare = WGPUCompareFunction_Always;
        WGPURenderPipelineDescriptor d = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        d.vertex.module = module, d.vertex.entryPoint = text(vertex), d.vertex.bufferCount = buffers.size(), d.vertex.buffers = buffers.data();
        d.fragment = &f;
        if (strides.size() == 2 || !f.targetCount) d.depthStencil = &z;
        if (strides.size() == 1) d.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
        return Pipeline(wgpuDeviceCreateRenderPipeline(on.device, &d));
    }
    static WGPUBindGroupEntry entry(uint32_t slot, WGPUBuffer b, size_t bytes) {
        WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
        e.binding = slot, e.buffer = b, e.size = bytes;
        return e;
    }
    static WGPUBindGroupEntry entry(uint32_t slot, WGPUTextureView v) {
        WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
        e.binding = slot, e.textureView = v;
        return e;
    }
    static WGPUBindGroupEntry entry(uint32_t slot, WGPUSampler s) {
        WGPUBindGroupEntry e = WGPU_BIND_GROUP_ENTRY_INIT;
        e.binding = slot, e.sampler = s;
        return e;
    }
    Group group(WGPURenderPipeline p, const std::vector<WGPUBindGroupEntry> &entries) {
        const Own<WGPUBindGroupLayout, wgpuBindGroupLayoutRelease> layout(wgpuRenderPipelineGetBindGroupLayout(p, 0));
        WGPUBindGroupDescriptor d = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        d.layout = layout, d.entries = entries.data(), d.entryCount = entries.size();
        return Group(wgpuDeviceCreateBindGroup(on.device, &d));
    }
    const Assets &load(const VfxProgram &program) {
        std::erase_if(assets, [](const auto &a) { return a.second.of.expired(); });
        auto &a = assets[program.shared().get()];
        if (!a.of.expired()) return a;
        const auto &painter = program.painter();
        std::map<const Painter::Texture *, std::shared_ptr<Picture>> made;
        for (const auto &t : painter.allTextures()) {
            a.looks.emplace_back();
            if (!t) continue;
            auto &p = made[t.get()];
            if (!p) {
                p = std::make_shared<Picture>();
                const auto &first = t->levels[0];
                const uint32_t frames = uint32_t(t->frames), levels = uint32_t(t->levels.size());
                p->color = texture(uint32_t(first.w), uint32_t(first.h), frames, levels, WGPUTextureFormat_RGBA16Float);
                p->slope = texture(uint32_t(first.w), uint32_t(first.h), frames, levels, WGPUTextureFormat_RG16Float);
                for (uint32_t n = 0; n < levels; ++n) {
                    const auto &l = t->levels[n];
                    std::vector<uint64_t> color(l.data.size());
                    std::vector<uint32_t> slope(l.slope.size());
                    for (size_t i = 0; i < color.size(); ++i) color[i] = glm::packHalf4x16({l.data[i][0], l.data[i][1], l.data[i][2], l.data[i][3]});
                    for (size_t i = 0; i < slope.size(); ++i) slope[i] = glm::packHalf2x16({l.slope[i][0], l.slope[i][1]});
                    fill(p->color, n, uint32_t(l.w), uint32_t(l.h), frames, 8, color.data()), fill(p->slope, n, uint32_t(l.w), uint32_t(l.h), frames, 4, slope.data());
                }
                p->colorView = layers(p->color), p->slopeView = layers(p->slope);
            }
            a.looks.back() = p;
        }
        std::vector<float> corners;
        for (const auto &set : painter.allModels())
            for (const auto &m : set) {
                a.models[&m] = {uint32_t(corners.size() / 10), uint32_t(m.size() * 3)};
                for (const auto &t : m)
                    for (const auto &c : t.c) corners.insert(corners.end(), {c.p[0], c.p[1], c.p[2], c.n[0], c.n[1], c.n[2], t.color[0], t.color[1], t.color[2], t.metal});
            }
        if (!corners.empty()) {
            a.mesh = buffer(corners.size() * 4, WGPUBufferUsage_Vertex);
            wgpuQueueWriteBuffer(on.queue, a.mesh, 0, corners.data(), corners.size() * 4);
        }
        a.of = program.shared();
        return a;
    }
    // Every smoke grid behind the other in one volume. Past sixteen, the smallest cast no shadow.
    void grid(const Painter::Frame &f, View &v) {
        std::vector<const Painter::Haze *> list;
        for (const auto &g : f.hazes) list.push_back(&g);
        std::sort(list.begin(), list.end(), [](auto *a, auto *b) { return a->cell > b->cell; });
        if (list.size() > grids) list.resize(grids);
        uint32_t n[3]{1, 1, 0};
        for (const auto *g : list) n[0] = std::max(n[0], uint32_t(g->n[0])), n[1] = std::max(n[1], uint32_t(g->n[1])), n[2] += uint32_t(g->n[2]);
        std::vector<uint16_t> all(size_t(n[0]) * n[1] * n[2]);
        uint32_t z = 0;
        for (size_t i = 0; i < list.size(); ++i) {
            const auto &g = *list[i];
            for (int c = 0; c < g.n[2]; ++c)
                for (int b = 0; b < g.n[1]; ++b)
                    for (int a = 0; a < g.n[0]; ++a)
                        all[(size_t(z + uint32_t(c)) * n[1] + size_t(b)) * n[0] + size_t(a)] = glm::packHalf1x16(g.data[(size_t(c) * size_t(g.n[1]) + size_t(b)) * size_t(g.n[0]) + size_t(a)]);
            put(v.low[i], g.low, g.cell);
            v.size[i][0] = float(g.n[0]), v.size[i][1] = float(g.n[1]), v.size[i][2] = float(g.n[2]), v.size[i][3] = float(z);
            z += uint32_t(g.n[2]);
        }
        v.counts[1] = float(list.size());
        smoke = texture(n[0], n[1], n[2], 1, WGPUTextureFormat_R16Float, true);
        fill(smoke, 0, n[0], n[1], n[2], 2, all.data());
        smokeView = TextureView(wgpuTextureCreateView(smoke, nullptr));
    }
    void draw(const VfxProgram &program, const Matrix4 &projection, const Matrix4 &view4, const Matrix4 &model, const VfxLighting &light) {
        const auto s = program.scene(projection, view4, model, light, int(on.width), int(on.height));
        const auto &f = s.frame;
        if (f.items.empty() && f.bodies.empty()) return;
        const auto &painter = program.painter();
        const auto &a = load(program);
        if (width != on.width || height != on.height) {
            WGPUTextureDescriptor d = WGPU_TEXTURE_DESCRIPTOR_INIT;
            d.size = {on.width, on.height, 1}, d.format = WGPUTextureFormat_RGBA16Float, d.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment;
            picture = Texture(wgpuDeviceCreateTexture(on.device, &d)), pictureView = TextureView(wgpuTextureCreateView(picture, nullptr));
            d.format = WGPUTextureFormat_Depth32Float;
            depth = Texture(wgpuDeviceCreateTexture(on.device, &d)), depthView = TextureView(wgpuTextureCreateView(depth, nullptr));
            thin = {}, thinView = {};
            width = on.width, height = on.height;
        }
        const auto &e = f.eye;
        View v{};
        put(v.at, e.at), put(v.right, e.right), put(v.up, e.up), put(v.forward, e.forward);
        v.lens[0] = e.focal, v.lens[1] = e.cx, v.lens[2] = e.cy, v.lens[3] = s.away;
        v.depth[0] = projection[2][2], v.depth[1] = projection[3][2], v.depth[2] = float(width), v.depth[3] = float(height);
        put(v.sun, s.day.sun), put(v.day, s.day.light), put(v.sky, s.day.sky), put(v.ground, EffectView::operator*(s.day.ground, s.day.light));
        put(v.sunSide, {EffectView::dot(s.day.sun, e.right), -EffectView::dot(s.day.sun, e.up), -EffectView::dot(s.day.sun, e.forward)});
        const size_t lit = std::min(f.lights.size(), size_t(lamps));
        v.counts[0] = float(lit);
        for (size_t i = 0; i < lit; ++i) put(v.lamp[i], f.lights[i].p, f.lights[i].range), put(v.lampColor[i], f.lights[i].color);
        if (!f.hazes.empty()) grid(f, v);
        v.counts[2] = 1;
        wgpuQueueWriteBuffer(on.queue, view, 0, &v, sizeof v);
        const bool half = EffectGl::heavy(f, int(width), int(height));
        if (half) {
            v.counts[2] = 2;
            wgpuQueueWriteBuffer(on.queue, halfView, 0, &v, sizeof v);
            if (!thin) {
                WGPUTextureDescriptor d = WGPU_TEXTURE_DESCRIPTOR_INIT;
                d.size = {(width + 1) / 2, (height + 1) / 2, 1}, d.format = WGPUTextureFormat_RGBA16Float, d.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment;
                thin = Texture(wgpuDeviceCreateTexture(on.device, &d)), thinView = TextureView(wgpuTextureCreateView(thin, nullptr));
            }
        }

        std::vector<const Painter::Body *> order;
        for (const auto &b : f.bodies) order.push_back(&b);
        std::sort(order.begin(), order.end(), [](auto *x, auto *y) { return std::less<>()(x->model, y->model); });
        std::vector<EffectGl::Placed> placed;
        for (const auto *b : order) placed.push_back(EffectGl::placedOf(*b));
        // Each draw reaches a few flipbooks; another one begins when it needs more.
        struct Call {
            uint32_t first, count;
            std::vector<const Picture *> pictures;
        };
        auto [sprites, pictureOf, runs] = EffectGl::arrange(painter, f, half);
        std::vector<std::vector<Call>> calls;
        for (const auto &run : runs) {
            auto &list = calls.emplace_back();
            list.push_back({uint32_t(run.first), 0, {}});
            for (size_t i = run.first; i < run.first + run.count; ++i) {
                if (pictureOf[i] >= 0) {
                    const auto *p = a.looks[size_t(pictureOf[i])].get();
                    auto *c = &list.back();
                    auto at = std::find(c->pictures.begin(), c->pictures.end(), p);
                    if (at == c->pictures.end() && c->pictures.size() == pictures) list.push_back({uint32_t(i), 0, {}}), c = &list.back(), at = c->pictures.end();
                    const auto &level = painter.allTextures()[size_t(pictureOf[i])]->levels[0];
                    sprites[i].tail = float(level.h) / float(level.w); // the shader cannot ask in its first stage
                    sprites[i].picture = float(at - c->pictures.begin());
                    if (at == c->pictures.end()) c->pictures.push_back(p);
                }
                ++list.back().count;
            }
        }
        const size_t bodies = placed.size() * sizeof(EffectGl::Placed), bytes = bodies + sprites.size() * sizeof(EffectGl::Sprite);
        if (bytes > room) room = bytes * 3 / 2, instances = buffer((room + 3) / 4 * 4, WGPUBufferUsage_Vertex);
        if (bodies) wgpuQueueWriteBuffer(on.queue, instances, 0, placed.data(), bodies);
        if (!sprites.empty()) wgpuQueueWriteBuffer(on.queue, instances, bodies, sprites.data(), sprites.size() * sizeof(EffectGl::Sprite));

        const Own<WGPUCommandEncoder, wgpuCommandEncoderRelease> encoder(wgpuDeviceCreateCommandEncoder(on.device, nullptr));
        std::vector<Group> keep;
        const auto pass = [&](WGPUTextureView to, bool clear, bool solid, auto &&body) {
            WGPURenderPassColorAttachment c = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
            c.view = to, c.loadOp = clear ? WGPULoadOp_Clear : WGPULoadOp_Load, c.storeOp = WGPUStoreOp_Store, c.clearValue = {0, 0, 0, 0};
            WGPURenderPassDepthStencilAttachment z = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
            z.view = depthView, z.depthLoadOp = to ? WGPULoadOp_Load : WGPULoadOp_Clear, z.depthClearValue = 1, z.depthStoreOp = WGPUStoreOp_Store;
            WGPURenderPassDescriptor d = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
            d.colorAttachmentCount = to != nullptr, d.colorAttachments = &c;
            if (solid) d.depthStencilAttachment = &z;
            const Own<WGPURenderPassEncoder, wgpuRenderPassEncoderRelease> p(wgpuCommandEncoderBeginRenderPass(encoder, &d));
            body(p.value);
            wgpuRenderPassEncoderEnd(p);
        };
        const auto use = [&](WGPURenderPassEncoder p, WGPURenderPipeline with, const std::vector<WGPUBindGroupEntry> &entries) {
            keep.push_back(group(with, entries));
            wgpuRenderPassEncoderSetPipeline(p, with), wgpuRenderPassEncoderSetBindGroup(p, 0, keep.back(), 0, nullptr);
        };
        pass(pictureView, true, false, [&](WGPURenderPassEncoder p) { // smoke shades the solid scene
            if (f.hazes.empty()) return;
            use(p, shade, {entry(0, view, sizeof v), entry(1, on.depth), entry(2, smokeView), entry(3, soft)});
            wgpuRenderPassEncoderDraw(p, 3, 1, 0, 0);
        });
        // Solid particles hide what lies behind them. The scene's own depth stays as it was, since later
        // steps such as ambient occlusion would draw their outlines through the smoke.
        const WGPUTextureView seen = placed.empty() ? on.depth : WGPUTextureView(depthView);
        if (!placed.empty()) {
            pass(nullptr, false, true, [&](WGPURenderPassEncoder p) {
                use(p, depths, {entry(0, on.depth)});
                wgpuRenderPassEncoderDraw(p, 3, 1, 0, 0);
            });
            pass(pictureView, false, true, [&](WGPURenderPassEncoder p) {
                use(p, solid, {entry(0, view, sizeof v)});
                wgpuRenderPassEncoderSetVertexBuffer(p, 0, a.mesh, 0, WGPU_WHOLE_SIZE), wgpuRenderPassEncoderSetVertexBuffer(p, 1, instances, 0, bodies);
                for (size_t first = 0, last; first < order.size(); first = last) {
                    for (last = first; last < order.size() && order[last]->model == order[first]->model;) ++last;
                    const auto &m = a.models.at(order[first]->model);
                    wgpuRenderPassEncoderDraw(p, m.second, uint32_t(last - first), m.first, uint32_t(first));
                }
            });
        }
        for (size_t r = 0; r < runs.size(); ++r) {
            const bool small = runs[r].half;
            pass(small ? thinView : pictureView, small, false, [&](WGPURenderPassEncoder p) {
                for (const auto &c : calls[r]) {
                    if (!c.count) continue;
                    std::vector<WGPUBindGroupEntry> entries{entry(0, small ? halfView : view, sizeof v), entry(1, seen), entry(2, soft)};
                    for (size_t i = 0; i < pictures; ++i) {
                        const Picture &q = i < c.pictures.size() ? *c.pictures[i] : *blank;
                        entries.push_back(entry(uint32_t(4 + 2 * i), q.colorView)), entries.push_back(entry(uint32_t(5 + 2 * i), q.slopeView));
                    }
                    use(p, sprite, entries);
                    wgpuRenderPassEncoderSetVertexBuffer(p, 0, instances, bodies, sprites.size() * sizeof(EffectGl::Sprite));
                    wgpuRenderPassEncoderDraw(p, 4, c.count, 0, c.first);
                }
            });
            if (small)
                pass(pictureView, false, false, [&](WGPURenderPassEncoder p) {
                    use(p, up, {entry(0, view, sizeof v), entry(1, seen), entry(2, thinView)});
                    wgpuRenderPassEncoderDraw(p, 3, 1, 0, 0);
                });
        }
        pass(on.color, false, false, [&](WGPURenderPassEncoder p) {
            use(p, lay, {entry(0, pictureView)});
            wgpuRenderPassEncoderDraw(p, 3, 1, 0, 0);
        });
        const Own<WGPUCommandBuffer, wgpuCommandBufferRelease> commands(wgpuCommandEncoderFinish(encoder, nullptr));
        wgpuQueueSubmit(on.queue, 1, &commands.value);
    }
};
} // namespace

void drawProgram(Renderer &gpu, const VfxProgram &program, const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model, const VfxLighting &light) {
    const auto target = gpu.particleTarget();
    if (!gpu.programs) gpu.programs = std::make_shared<Drawer>(target);
    auto &drawer = *static_cast<Drawer *>(gpu.programs.get());
    drawer.on = target;
    drawer.draw(program, projection, view, model, light);
}
} // namespace Canis::WebGPU
#else
namespace Canis::WebGPU {
void drawProgram(Renderer &, const VfxProgram &, const Matrix4 &, const Matrix4 &, const Matrix4 &, const VfxLighting &) {}
}
#endif
