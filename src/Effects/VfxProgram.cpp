#include "VfxProgram.hpp"
#ifdef CANIS_VFX_PROGRAM
#include "../TextureSamplerBinding.hpp"
#include <SDL3/SDL.h>
#include <glm/gtc/type_ptr.hpp>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>
#include "core/graph/effect_archive.hpp"
#include "effect_gl.hpp"

namespace Canis {
namespace cg = canis::graph;
namespace {
cg::Matrix rows(const Matrix4 &m) {
    cg::Matrix out;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) out.m[size_t(r * 4 + c)] = m[c][r];
    return out;
}
cg::FVec vec(const Vector3 &v) { return {v.x, v.y, v.z}; }
// Scenes are lit in the colours of the screen, effects in linear light.
float decode(float v) { return std::pow(std::max(0.f, v), 2.2f); }
cg::FVec linear(const Vector3 &v) { return {decode(v.x), decode(v.y), decode(v.z)}; }

struct Pass { // a shader over the whole picture
    GLuint program = 0, array = 0;
    void init(const char *text) {
        if (program && glIsProgram(program)) return;
        program = glCreateProgram();
        const char *cover = "#version 330\nout vec2 uv;void main(){uv=vec2(gl_VertexID&1,gl_VertexID>>1)*2.;gl_Position=vec4(uv*2.-1.,0.,1.);}";
        for (const auto &[kind, source] : {std::pair{GL_VERTEX_SHADER, cover}, std::pair{GL_FRAGMENT_SHADER, text}}) {
            const GLuint part = glCreateShader(GLenum(kind));
            glShaderSource(part, 1, &source, nullptr), glCompileShader(part), glAttachShader(program, part), glDeleteShader(part);
        }
        glLinkProgram(program);
        GLint ok = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (!ok) throw std::runtime_error("Effect shader does not link");
        glGenVertexArrays(1, &array);
    }
    GLint at(const char *name) const { return glGetUniformLocation(program, name); }
};
// Everything drawing touches, put back at the end.
struct Keep {
    static constexpr int units = 13;
    GLint active, program, array, buffer, view[4], draw, read, flat[units], layers[units], solid, samplers[units], function, blend[4], equation[2], unpack[4], pixels;
    GLboolean mask, colors[4], cull, test, mix, scissor, stencil;
    Keep() {
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active), glGetIntegerv(GL_CURRENT_PROGRAM, &program), glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &array);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &buffer), glGetIntegerv(GL_VIEWPORT, view), glGetIntegerv(GL_DEPTH_FUNC, &function);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw), glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read), glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &pixels);
        int i = 0;
        for (GLenum e : {GL_BLEND_SRC_RGB, GL_BLEND_DST_RGB, GL_BLEND_SRC_ALPHA, GL_BLEND_DST_ALPHA}) glGetIntegerv(e, &blend[i++]);
        glGetIntegerv(GL_BLEND_EQUATION_RGB, &equation[0]), glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &equation[1]);
        i = 0;
        for (GLenum e : {GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS}) glGetIntegerv(e, &unpack[i]), glPixelStorei(e, i++ ? 0 : 4);
        for (i = 0; i < units; ++i) {
            glActiveTexture(GLenum(GL_TEXTURE0 + i));
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &flat[i]), glGetIntegerv(GL_TEXTURE_BINDING_2D_ARRAY, &layers[i]);
            if (i == 1) glGetIntegerv(GL_TEXTURE_BINDING_3D, &solid);
            samplers[i] = TextureSamplerBinding(i), glBindSampler(GLuint(i), 0);
        }
        glGetBooleanv(GL_DEPTH_WRITEMASK, &mask), glGetBooleanv(GL_COLOR_WRITEMASK, colors);
        cull = glIsEnabled(GL_CULL_FACE), test = glIsEnabled(GL_DEPTH_TEST), mix = glIsEnabled(GL_BLEND), scissor = glIsEnabled(GL_SCISSOR_TEST), stencil = glIsEnabled(GL_STENCIL_TEST);
        glDisable(GL_SCISSOR_TEST), glDisable(GL_STENCIL_TEST), glColorMask(1, 1, 1, 1), glBlendEquation(GL_FUNC_ADD), glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
    }
    ~Keep() {
        const auto set = [](GLenum what, bool on) { on ? glEnable(what) : glDisable(what); };
        set(GL_CULL_FACE, cull), set(GL_DEPTH_TEST, test), set(GL_BLEND, mix), set(GL_SCISSOR_TEST, scissor), set(GL_STENCIL_TEST, stencil);
        glDepthMask(mask), glDepthFunc(GLenum(function)), glColorMask(colors[0], colors[1], colors[2], colors[3]);
        glBlendFuncSeparate(GLenum(blend[0]), GLenum(blend[1]), GLenum(blend[2]), GLenum(blend[3])), glBlendEquationSeparate(GLenum(equation[0]), GLenum(equation[1]));
        for (int i = 0; i < units; ++i) {
            glActiveTexture(GLenum(GL_TEXTURE0 + i));
            glBindTexture(GL_TEXTURE_2D, GLuint(flat[i])), glBindTexture(GL_TEXTURE_2D_ARRAY, GLuint(layers[i]));
            if (i == 1) glBindTexture(GL_TEXTURE_3D, GLuint(solid));
            glBindSampler(GLuint(i), GLuint(samplers[i]));
        }
        int i = 0;
        for (GLenum e : {GL_UNPACK_ALIGNMENT, GL_UNPACK_ROW_LENGTH, GL_UNPACK_SKIP_ROWS, GL_UNPACK_SKIP_PIXELS}) glPixelStorei(e, unpack[i++]);
        glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(pixels));
        glActiveTexture(GLenum(active)), glUseProgram(GLuint(program)), glBindVertexArray(GLuint(array)), glBindBuffer(GL_ARRAY_BUFFER, GLuint(buffer));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(draw)), glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(read)), glViewport(view[0], view[1], view[2], view[3]);
    }
};
// The scene's depth as a texture of the picture's size, when the caller has none that fits.
struct DepthCopy {
    GLuint texture = 0, fbo = 0, raw = 0;
    int w = 0, h = 0;
    GLenum format = 0;
    void size(int width, int height, GLenum kind) {
        if (!texture || !glIsTexture(texture)) glGenTextures(1, &texture), glGenTextures(1, &raw), glGenFramebuffers(1, &fbo), w = 0;
        if (w == width && h == height && kind == format) return;
        w = width, h = height, format = kind;
        const bool both = kind == GL_DEPTH24_STENCIL8;
        for (GLuint t : {texture, raw}) {
            glBindTexture(GL_TEXTURE_2D, t);
            glTexImage2D(GL_TEXTURE_2D, 0, GLint(kind), w, h, 0, both ? GL_DEPTH_STENCIL : GL_DEPTH_COMPONENT, both ? GL_UNSIGNED_INT_24_8 : GL_FLOAT, nullptr);
            for (GLenum e : {GL_TEXTURE_MIN_FILTER, GL_TEXTURE_MAG_FILTER}) glTexParameteri(GL_TEXTURE_2D, e, GL_NEAREST);
            for (GLenum e : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T}) glTexParameteri(GL_TEXTURE_2D, e, GL_CLAMP_TO_EDGE);
        }
    }
    void attach(GLuint t) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, t, 0);
        glDrawBuffer(GL_NONE);
    }
    GLuint take(const GLint view[4], GLuint from) {
        GLint kind = 0, bits = 24, stencil = 0, samples = 0;
        glGetIntegerv(GL_SAMPLES, &samples);
        const GLenum part = from ? GL_DEPTH_ATTACHMENT : GL_DEPTH;
        glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, part, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &kind);
        if (kind != GL_NONE) {
            glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, part, GL_FRAMEBUFFER_ATTACHMENT_DEPTH_SIZE, &bits);
            glGetFramebufferAttachmentParameteriv(GL_DRAW_FRAMEBUFFER, part, GL_FRAMEBUFFER_ATTACHMENT_STENCIL_SIZE, &stencil);
        }
        size(view[2], view[3], stencil ? GL_DEPTH24_STENCIL8 : bits > 24 ? GL_DEPTH_COMPONENT32F : bits < 24 ? GL_DEPTH_COMPONENT16 : GL_DEPTH_COMPONENT24);
        attach(texture);
        if (kind == GL_NONE) {
            const float far = 1;
            glDepthMask(GL_TRUE), glClearBufferfv(GL_DEPTH, 0, &far);
        } else {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, from);
            glBlitFramebuffer(view[0], view[1], view[0] + w, view[1] + h, 0, 0, w, h, GL_DEPTH_BUFFER_BIT, GL_NEAREST);
        }
        return texture;
    }
};
bool flat(const Matrix4 &projection) { return projection[3][3] != 0; } // orthographic
// An orthographic view is close to one from far away with a long lens. Metres behind the camera.
double farAway(const Matrix4 &projection) { return 60. / std::max(1e-6f, std::abs(projection[1][1])); }
EffectView::Eye eyeOf(const Matrix4 &projection, const Matrix4 &view, int w, int h) {
    const Matrix4 back = glm::inverse(view);
    EffectView::Eye e{vec(Vector3(back[3])), vec(Vector3(back[0])), vec(Vector3(back[1])), vec(-Vector3(back[2])), projection[1][1] * float(h) * .5f, float(w) * .5f, float(h) * .5f};
    if (flat(projection)) {
        const float d = float(farAway(projection));
        for (int k = 0; k < 3; ++k) e.at[size_t(k)] -= e.forward[size_t(k)] * d;
        e.focal *= d;
        e.cx -= projection[3][0] * float(w) * -.5f, e.cy += projection[3][1] * float(h) * -.5f;
    } else // off-centre lenses, as headsets have
        e.cx -= projection[2][0] * float(w) * .5f, e.cy += projection[2][1] * float(h) * .5f;
    return e;
}
} // namespace

struct VfxProgram::Shared {
    std::shared_ptr<const cg::Effect> effect;
    Painter painter;
    std::unique_ptr<cg::Simulation> warm; // already running, for the next one that starts
    std::map<void *, std::unique_ptr<EffectGl>> gpu; // by OpenGL context
    explicit Shared(std::shared_ptr<const cg::Effect> e) : effect(e), painter(std::move(e)) {}
    ~Shared() {
        for (auto &[context, g] : gpu)
            if (context != SDL_GL_GetCurrentContext()) (void)g.release(); // went away with its context
    }
};

VfxProgram::VfxProgram(const std::string &data, const std::map<std::string, std::string> &images) {
    static std::mutex lock;
    static std::map<size_t, std::weak_ptr<Shared>> all;
    std::lock_guard hold(lock);
    size_t key = std::hash<std::string>{}(data);
    for (const auto &[name, file] : images) key = key * 1099511628211ull ^ std::hash<std::string>{}(name) ^ std::hash<std::string>{}(file) << 1;
    std::erase_if(all, [](const auto &x) { return x.second.expired(); });
    common = all[key].lock();
    if (!common) {
        common = std::make_shared<Shared>(std::make_shared<const cg::Effect>(cg::readEffect(data, images)));
        if (common->effect->layers.empty()) throw std::runtime_error("The effect has no layers");
        all[key] = common;
    }
    leaves = std::any_of(common->effect->layers.begin(), common->effect->layers.end(), [](const auto &l) { return l.leave; });
    restart();
}
VfxProgram::~VfxProgram() = default;

void VfxProgram::restart() {
    const auto at = now;
    start.reset(), before.reset();
    if (!common->warm) {
        common->warm = std::make_unique<cg::Simulation>(common->effect, 0); // a game never goes back, so it needs no checkpoints
        common->warm->seek(0);
    }
    sim = std::make_unique<cg::Simulation>(*common->warm);
    if (at) place(*at);
}
// Upright and unturned where the effect began, at its size. Left particles live there, so floors lie
// under its first place and weight pulls down however it turns.
Matrix4 VfxProgram::rest() const {
    const Matrix4 &m = *start;
    const float s = glm::length(Vector3(m[0]));
    Matrix4 r(0);
    r[0][0] = r[1][1] = r[2][2] = s, r[3] = m[3], r[3][3] = 1;
    return r;
}
void VfxProgram::place(const Matrix4 &model) {
    now = model;
    if (before) return;
    start = before = model;
    if (!leaves) return;
    // It has been running here before it was first seen.
    const Matrix4 turned = glm::inverse(rest());
    sim->path = [this, turned](int layer, double) {
        return rows(turned * *before) * common->effect->layers[size_t(layer)].place;
    };
    float turn = 0;
    const Matrix4 change = turned * model;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) turn = std::max(turn, std::abs(change[c][r] - (c == r ? 1.f : 0.f)));
    if (sim->tick() > 0 && common->effect->prewarm > 0 && turn > 1e-4f && sim->seconds() < 1e-9) {
        auto path = sim->path;
        sim = std::make_unique<cg::Simulation>(common->effect, 0);
        sim->path = std::move(path);
        sim->seek(0);
    }
}
void VfxProgram::tick() {
    // Births happen between the last tick and this one. `path` is asked for both.
    if (sim->path && now) {
        const Matrix4 from = *before, to = *now;
        const double at = sim->seconds();
        const Matrix4 up = glm::inverse(rest());
        const cg::Matrix first = rows(up * from), last = rows(up * to);
        sim->path = [this, first, last, at](int layer, double t) { return (t > at + 1e-9 ? last : first) * common->effect->layers[size_t(layer)].place; };
        sim->step();
        before = now;
        return;
    }
    sim->step();
}
const VfxProgram::Painter &VfxProgram::painter() const { return common->painter; }
// Where the layers stand when the effect is at `model`.
void VfxProgram::arrange(const Matrix4 &model) const {
    const cg::Matrix at = rows(model), settled = start ? rows(rest()) : at;
    auto &places = common->painter.places;
    places.clear();
    for (const auto &l : common->effect->layers) places.push_back((l.leave && start ? settled : at) * l.place);
}
std::vector<VfxLighting::Point> VfxProgram::lights(const Matrix4 &model) const {
    std::vector<VfxLighting::Point> out;
    arrange(model);
    for (const auto &l : common->painter.lightsOf(*sim)) out.push_back({{l.p[0], l.p[1], l.p[2]}, {l.color[0], l.color[1], l.color[2]}, l.range});
    return out;
}
VfxProgram::Scene VfxProgram::scene(const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model, const VfxLighting &light, int w, int h) const {
    Scene out;
    auto &day = out.day;
    const float length = glm::length(light.sunDirection);
    day.sun = vec(length > 1e-6f ? -light.sunDirection / length : Vector3(0, 1, 0));
    day.light = linear(light.sunColor), day.shade = light.smokeShade;
    day.sky = linear(light.sky.x >= 0 ? light.sky : light.ambient * 1.4f), day.ground = linear(light.ground);
    EffectView::Air air;
    for (int i = 0; i < 2; ++i) air.layers[i] = {light.haze[i].range, light.haze[i].height, linear(light.haze[i].color)};
    auto &painter = common->painter;
    painter.around.clear();
    for (int i = 0; i < light.count; ++i) { // as bright as the scene's own falloff a third of the way out
        const auto &p = light.points[i];
        auto color = linear(p.color);
        for (float &c : color) c *= .05f * p.range * p.range;
        painter.around.push_back({vec(p.position), color, p.range});
    }
    arrange(model);
    if (flat(projection)) out.away = float(farAway(projection));
    out.frame = painter.light(*sim, eyeOf(projection, view, w, h), w, h, day, air);
    return out;
}
void VfxProgram::draw(const Matrix4 &projection, const Matrix4 &view, const Matrix4 &model, const VfxLighting &light) const {
    static thread_local Pass lay, lens;
    static thread_local DepthCopy copy;
    const Keep state;
    const int w = state.view[2], h = state.view[3];
    if (w < 1 || h < 1) return;
    auto &gpu = common->gpu[SDL_GL_GetCurrentContext()];
    if (!gpu) gpu = std::make_unique<EffectGl>(common->painter);
    const auto s = scene(projection, view, model, light, w, h);
    if (s.frame.items.empty() && s.frame.bodies.empty()) return;
    glDisable(GL_CULL_FACE), glDisable(GL_BLEND), glDisable(GL_DEPTH_TEST);
    glActiveTexture(GL_TEXTURE0);
    GLuint depth = light.depth;
    if (depth) {
        GLint a = 0, b = 0;
        glBindTexture(GL_TEXTURE_2D, depth);
        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &a), glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &b);
        if (a != w || b != h) depth = 0;
    }
    if (!depth) depth = copy.take(state.view, GLuint(state.draw));
    float a = projection[2][2], b = projection[3][2];
    if (flat(projection)) { // the depths a lens far away would give
        lens.init("#version 330\nuniform sampler2D depth;uniform vec4 lens;uniform float away;void main(){float z=texelFetch(depth,ivec2(gl_FragCoord.xy),0).r;"
                  "gl_FragDepth=z>=1.?1.:clamp((lens.w/(away-(z*2.-1.-lens.y)/lens.x)-lens.z)*.5+.5,0.,.999999);}");
        const float d = float(farAway(projection)), n = d * .5f, f = d * 4;
        const float na = -(f + n) / (f - n), nb = -2 * f * n / (f - n);
        if (depth != copy.texture) copy.size(w, h, GL_DEPTH_COMPONENT24);
        const GLuint to = copy.raw;
        copy.attach(to);
        glViewport(0, 0, w, h);
        glEnable(GL_DEPTH_TEST), glDepthFunc(GL_ALWAYS), glDepthMask(GL_TRUE);
        glBindTexture(GL_TEXTURE_2D, depth);
        glUseProgram(lens.program), glBindVertexArray(lens.array);
        glUniform1i(lens.at("depth"), 0), glUniform4f(lens.at("lens"), a, b, na, nb), glUniform1f(lens.at("away"), d);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_DEPTH_TEST);
        depth = to, a = na, b = nb;
    }
    // Thick smoke that covers the picture many times is drawn at half size, which takes a quarter of the time.
    double thick = 0;
    for (const auto &it : s.frame.items)
        if (it.radius > 20)
            thick += .785 * std::max(0.f, std::min(float(w), it.x + it.radius) - std::max(0.f, it.x - it.radius)) *
                     std::max(0.f, std::min(float(h), it.y + it.radius) - std::max(0.f, it.y - it.radius));
    const GLuint shown = gpu->draw(common->painter, s.frame, s.day, w, h, depth, a, b, thick > 40. * w * h);
    lay.init(R"(#version 330
in vec2 uv;uniform sampler2D picture;layout(location=0) out vec4 frag;
void main(){
    frag=texture(picture,uv);
    // The scene is held in the colours of the screen. Light without smoke needs some cover to stay as bright.
    float peak=max(frag.r,max(frag.g,frag.b));
    if(peak>0.){frag.a=max(frag.a,min(1.,pow(peak,1./2.2)));frag.rgb=pow(max(frag.rgb,0.)/frag.a,vec3(1./2.2))*frag.a;}
})");
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, GLuint(state.draw));
    glViewport(state.view[0], state.view[1], w, h);
    glActiveTexture(GL_TEXTURE0), glBindTexture(GL_TEXTURE_2D, shown);
    glDisable(GL_DEPTH_TEST), glDepthMask(GL_FALSE), glColorMask(state.colors[0], state.colors[1], state.colors[2], state.colors[3]);
    glEnable(GL_BLEND), glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(lay.program), glBindVertexArray(lay.array);
    glUniform1i(lay.at("picture"), 0);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}
} // namespace Canis
#endif
