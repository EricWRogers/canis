// Draws effects over a scene with OpenGL 3.3. EffectView::Painter gathers, lights and sorts the
// particles on the CPU; this draws them as `Painter::over` would, without reading the scene back.
#pragma once
#include "effect_view.hpp"
#include <Canis/OpenGL.hpp>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>

class EffectGl {
    using Painter = EffectView::Painter;
    using FVec = canis::graph::FVec;
    using Look = canis::graph::Look;
    static constexpr int pictures = 6, grids = 16; // texture pairs in one draw, smoke grids in one scene

    struct Program {
        GLuint id = 0;
        Program() = default;
        Program(const Program &) = delete;
        ~Program() { glDeleteProgram(id); }
        void link(const std::string &vs, const std::string &fs) {
            id = glCreateProgram();
            char log[1024]{};
            GLint ok = 0;
            for (const auto &[kind, text] : {std::pair{GL_VERTEX_SHADER, &vs}, std::pair{GL_FRAGMENT_SHADER, &fs}}) {
                const GLuint part = glCreateShader(GLenum(kind));
                const char *source = text->c_str();
                glShaderSource(part, 1, &source, nullptr), glCompileShader(part);
                glGetShaderiv(part, GL_COMPILE_STATUS, &ok);
                if (!ok) glGetShaderInfoLog(part, sizeof log, nullptr, log);
                glAttachShader(id, part), glDeleteShader(part);
                if (!ok) throw std::runtime_error(std::string("Effect shader: ") + log);
            }
            glLinkProgram(id);
            glGetProgramiv(id, GL_LINK_STATUS, &ok);
            if (!ok) glGetProgramInfoLog(id, sizeof log, nullptr, log), throw std::runtime_error(std::string("Effect shader: ") + log);
        }
        GLint at(const char *name) const { return glGetUniformLocation(id, name); }
        void set(const char *name, int v) const { glUniform1i(at(name), v); }
        void set(const char *name, float a, float b) const { glUniform2f(at(name), a, b); }
        void set(const char *name, const FVec &v) const { glUniform3f(at(name), v[0], v[1], v[2]); }
    };
    struct Picture {
        GLuint color = 0, slope = 0;
    };
    std::map<const Painter::Model *, std::pair<GLint, GLsizei>> models; // where each begins in `mesh`
    Program shade, solid, sprite, up;
    std::vector<Picture> loaded; // one for each look, shared by looks with the same flipbook
    GLuint array = 0, buffer = 0, bodies = 0, mesh = 0, empty = 0, volume = 0;
    GLuint fbo[3]{}, color = 0, thin = 0; // the picture with depth and without, and at half size
    int width = 0, height = 0;

    static void sharp(GLenum kind, GLint filter) {
        glTexParameteri(kind, GL_TEXTURE_MIN_FILTER, filter), glTexParameteri(kind, GL_TEXTURE_MAG_FILTER, filter);
        for (GLenum side : {GL_TEXTURE_WRAP_S, GL_TEXTURE_WRAP_T, GL_TEXTURE_WRAP_R}) glTexParameteri(kind, side, GL_CLAMP_TO_EDGE);
    }
    static void complete() {
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) throw std::runtime_error("This graphics driver cannot draw effects");
    }
    void load(const Painter &painter) {
        std::map<const Painter::Texture *, Picture> made;
        for (const auto &t : painter.allTextures()) {
            loaded.emplace_back();
            if (!t) continue;
            auto &p = made[t.get()];
            if (!p.color) {
                glGenTextures(1, &p.color), glGenTextures(1, &p.slope);
                for (const GLuint id : {p.color, p.slope}) {
                    glBindTexture(GL_TEXTURE_2D_ARRAY, id);
                    for (size_t n = 0; n < t->levels.size(); ++n) {
                        const auto &l = t->levels[n];
                        if (id == p.color) glTexImage3D(GL_TEXTURE_2D_ARRAY, GLint(n), GL_RGBA16F, l.w, l.h, t->frames, 0, GL_RGBA, GL_FLOAT, l.data.data());
                        else glTexImage3D(GL_TEXTURE_2D_ARRAY, GLint(n), GL_RG16F, l.w, l.h, t->frames, 0, GL_RG, GL_FLOAT, l.slope.data());
                    }
                    sharp(GL_TEXTURE_2D_ARRAY, GL_LINEAR);
                    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
                    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, GLint(t->levels.size()) - 1);
                }
            }
            loaded.back() = p;
        }
    }
    void size(int w, int h, GLuint depth) {
        if (w == width && h == height) return;
        width = w, height = h;
        const auto fill = [](GLuint t, int w, int h) {
            glBindTexture(GL_TEXTURE_2D, t);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F, w, h, 0, GL_RGBA, GL_FLOAT, nullptr);
            sharp(GL_TEXTURE_2D, GL_NEAREST);
        };
        fill(color, w, h);
        fill(thin, (w + 1) / 2, (h + 1) / 2);
        const auto attach = [](GLuint f, std::initializer_list<GLuint> parts) {
            glBindFramebuffer(GL_FRAMEBUFFER, f);
            GLenum at = GL_COLOR_ATTACHMENT0;
            for (const GLuint t : parts) glFramebufferTexture2D(GL_FRAMEBUFFER, at++, GL_TEXTURE_2D, t, 0);
        };
        attach(fbo[0], {color});
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depth, 0);
        complete();
        attach(fbo[1], {color}), complete();
        attach(fbo[2], {thin}), complete();
    }

  public:
    struct Sprite { // as the vertex shader reads it, nine times four numbers
        float x, y, depth, radius;
        float ax, ay, tail, frame;
        float color[4], end[4];
        float sky[3], left;
        float sun[3], fade;
        float glow[3], turnX;
        float turnY, lit, relief, soft;
        float kind, picture, frames, level;
    };
    static_assert(sizeof(Sprite) == 36 * sizeof(float));
    struct Placed { // one particle model, six times four numbers
        float at[3], size, x[3], sunny, y[3], left, z[3], r, color[2], glow[2], blue, air[3];
    };
    static_assert(sizeof(Placed) == 24 * sizeof(float));
    // What a renderer uploads for one item. Nothing when it cannot be seen.
    static std::optional<Sprite> spriteOf(const Painter &painter, const Painter::Item &it) {
        if (it.color[3] < .002f && it.end[3] < .002f) return {};
        const Look &k = *painter.allLooks()[size_t(it.look)];
        const auto *t = painter.allTextures()[size_t(it.look)].get();
        const bool line = k.kind == Look::trail || k.stretch > 0;
        Sprite s{it.x, it.y, it.depth, it.radius, it.ax, it.ay, it.tail, 0, {}, {}, {}, it.left, {}, 1 / std::max(1e-4f, it.world * .7f),
                 {}, it.turnX, it.turnY, k.lit, k.relief, k.soft, float(line ? (k.kind == Look::trail ? 3 : 2) : t ? 1 : 0), 0, 1, 0};
        for (int j = 0; j < 4; ++j) s.color[j] = it.color[j], s.end[j] = it.end[j];
        for (int j = 0; j < 3; ++j) s.sky[j] = it.sky[j], s.sun[j] = it.sun[j], s.glow[j] = it.glow[j];
        if (k.blend == Look::glow) s.kind += 10;
        if (t && !line) {
            s.frames = float(t->frames);
            s.frame = t->frames > 1 ? it.frame * (k.loops > 1 ? t->frames : t->frames - 1.001f) : 0;
            s.frame = std::fmod(s.frame, s.frames);
            size_t n = 0;
            while (n + 1 < t->levels.size() && float(t->levels[n + 1].w) >= 2 * it.radius) ++n;
            s.level = float(n);
        }
        return s;
    }
    static Placed placedOf(const Painter::Body &q) {
        const auto &[x, y, z] = q.turned;
        return {{q.at[0], q.at[1], q.at[2]}, q.size, {x[0], x[1], x[2]}, q.sunny, {y[0], y[1], y[2]}, q.left, {z[0], z[1], z[2]},
                q.color[0], {q.color[1], q.color[2]}, {q.glow[0], q.glow[1]}, q.glow[2], {q.air[0], q.air[1], q.air[2]}};
    }
    explicit EffectGl(const Painter &painter) {
        if (!GLEW_VERSION_3_3) throw std::runtime_error("Effects need OpenGL 3.3");
        const std::string head = "#version 330\n", whole = head + "void main(){gl_Position=vec4(vec2(gl_VertexID&1,gl_VertexID>>1)*4.-1.,0.,1.);}";
        const std::string distance = "uniform sampler2D depth;uniform vec2 lens;\nfloat far(ivec2 p){float z=texelFetch(depth,p,0).r;return z>=1.?1e30:lens.y/(z*2.-1.+lens.x);}\n";
        shade.link(whole, head + distance + R"(
uniform sampler3D smoke;uniform int count;uniform vec4 low[16];uniform vec4 size[16];
uniform vec3 at,right,up,forward,sun;uniform vec3 view;out vec4 frag;
float through(vec3 p,int i){
    vec3 to=sun+vec3(lessThan(abs(sun),vec3(1e-6)))*2e-6,a=(low[i].xyz-p)/to,b=(low[i].xyz+size[i].xyz*low[i].w-p)/to;
    vec3 near=min(a,b),last=max(a,b);
    float from=max(0.,max(near.x,max(near.y,near.z))),end=min(last.x,min(last.y,last.z)),cell=low[i].w,sum=0.;
    vec3 whole=vec3(textureSize(smoke,0));
    for(float t=from+cell*.5;t<end&&sum<5.;t+=cell){
        vec3 q=clamp((p+sun*t-low[i].xyz)/cell,vec3(.5),size[i].xyz-.5);
        sum+=textureLod(smoke,(q+vec3(0.,0.,size[i].w))/whole,0.).r*cell;
    }
    return exp(-sum);
}
void main(){
    float z=far(ivec2(gl_FragCoord.xy));
    if(z>1e20)discard;
    vec3 p=at+(forward+right*((gl_FragCoord.x-view.y)/view.x)+up*((gl_FragCoord.y-view.z)/view.x))*z;
    float k=1.;
    for(int i=0;i<count;++i)k*=through(p,i);
    frag=vec4(0.,0.,0.,.5-.5*k);
})");
        solid.link(head + R"(
layout(location=0) in vec3 place;layout(location=1) in vec3 normal;layout(location=2) in vec4 tint;
layout(location=3) in vec4 b0;layout(location=4) in vec4 b1;layout(location=5) in vec4 b2;layout(location=6) in vec4 b3;layout(location=7) in vec4 b4;layout(location=8) in vec4 b5;
uniform vec3 at,right,up,forward,view,sun,day,skyLight,groundLight;uniform vec2 lens,pixels;
uniform int lamps;uniform vec4 lamp[24];uniform vec3 lampColor[24];out vec3 light;
vec3 lit(vec3 p,vec3 n){
    vec3 sum=vec3(0.);
    for(int i=0;i<lamps;++i){
        vec3 d=lamp[i].xyz-p;float r2=dot(d,d),edge=max(0.,1.-r2/(lamp[i].w*lamp[i].w));
        sum+=lampColor[i]*(edge*edge/(r2+.04)*(max(0.,dot(n,d)/max(sqrt(r2),1e-6))*.75+.02));
    }
    return sum;
}
void main(){
    mat3 turn=mat3(b1.xyz,b2.xyz,b3.xyz);
    vec3 p=b0.xyz+turn*(place*b0.w),n=normalize(turn*normal),d=p-at,color=tint.rgb*vec3(b3.w,b4.xy);
    if(dot(n,d)>0.)n=-n;
    light=color*(day*max(0.,dot(n,sun))*b1.w+skyLight*(.45+.25*n.y)+groundLight*(.16-.16*n.y)+lit(p,n));
    if(tint.a>0.){
        vec3 r=reflect(normalize(d),n);
        light=light*(1.-.5*tint.a)+color*(vec3(.35,.4,.5)*(pow(max(0.,r.y),2.)*.35)+lit(p+r*.2,r)*.4)*tint.a;
    }
    light+=tint.rgb*vec3(b4.zw,b5.x);
    light=b2.w<0.?pow(b5.yzw-b2.w*pow(max(light,0.),vec3(1./2.2)),vec3(2.2)):light*b2.w+b5.yzw;
    float z=dot(d,forward);
    gl_Position=vec4(2.*view.x/pixels*vec2(dot(d,right),dot(d,up))+(2.*view.yz/pixels-1.)*z,lens.y-lens.x*z,z);
})",
                   head + "in vec3 light;out vec4 frag;void main(){frag=vec4(light,1.);}");
        std::string samplers, reads;
        for (int i = 0; i < pictures; ++i) {
            const auto n = std::to_string(i);
            samplers += "uniform sampler2DArray image" + n + ",slope" + n + ";";
            reads += "if(slot==" + n + "){c=mix(textureLod(image" + n + ",a,lod),textureLod(image" + n + ",b,lod),blend);if(shaped)s=mix(textureLod(slope" + n +
                     ",a,lod).rg,textureLod(slope" + n + ",b,lod).rg,blend);}";
        }
        std::string sizes;
        for (int i = 0; i < pictures; ++i) sizes += "if(slot==" + std::to_string(i) + "){vec3 s=vec3(textureSize(image" + std::to_string(i) + ",0));return s.y/s.x;}";
        const std::string fields = "vec4 body;flat VARY vec4 turn,start,stop,sky,light,glow,more,look;";
        const auto carry = [&](const std::string &way) {
            std::string f = way + " " + fields;
            f.replace(f.find("VARY"), 4, way);
            return f;
        };
        sprite.link(head + "layout(location=0) in vec4 a0;layout(location=1) in vec4 a1;layout(location=2) in vec4 a2;layout(location=3) in vec4 a3;"
                           "layout(location=4) in vec4 a4;layout(location=5) in vec4 a5;layout(location=6) in vec4 a6;layout(location=7) in vec4 a7;layout(location=8) in vec4 a8;"
                           "uniform vec2 pixels;" + samplers + "\n" + carry("out") + "flat out vec4 mid;\nfloat tall(int slot){" + sizes + "return 1.;}\n" + R"(
void main(){
    vec2 c=vec2(gl_VertexID&1,gl_VertexID>>1)*2.-1.,p;
    int kind=int(a8.x)%10;
    body=vec4(0.);
    if(kind==0){p=c*(a0.w+.5);body.xy=c;}
    else if(kind==1){
        float shape=tall(int(a8.y));vec2 q=vec2(c.x,c.y*shape);
        p=a0.w*vec2(q.x*a1.x-q.y*a1.y,q.x*a1.y+q.y*a1.x);
        body=vec4(p/a0.w,c*.5+.5);
    }else{
        vec2 d=a1.xy-a0.xy;float len=length(d);d=len>1e-4?d/len:vec2(0.,1.);
        float cap=kind==3?0.:a0.w,wide=a0.w*max(1.,a1.z)+1.;
        float along=c.x<0.?-cap-.5:len+.5;
        p=d*along+vec2(d.y,-d.x)*c.y*wide;
        body=vec4(along,c.y*wide,len,0.);
    }
    p+=a0.xy;
    mid=a0;turn=a1;start=a2;stop=a3;sky=a4;light=a5;glow=a6;more=a7;look=a8;
    gl_Position=vec4(p.x/pixels.x*2.-1.,1.-p.y/pixels.y*2.,0.,1.);
})",
                    head + distance + samplers + "\n" + carry("in") + "flat in vec4 mid;uniform vec3 sunSide;uniform int scale;out vec4 frag;\n" + R"(
vec3 shine(vec2 p,vec2 s){
    float sunny=clamp(1.+glow.w*p.x+more.x*p.y,0.,3.),face=.62;
    if(more.z>0.){s*=more.z;face=max(0.,(sunSide.z-dot(s,sunSide.xy))/sqrt(1.+dot(s,s))*.8+.2);}
    return 1.-more.y+more.y*(light.rgb*(sunny*face*1.5)+sky.rgb);
}
void main(){
    float room=far(min(ivec2(gl_FragCoord.xy)*scale+scale/2,textureSize(depth,0)-1))-mid.z;
    if(room<=0.)discard;
    int kind=int(look.x)%10,slot=int(look.y);
    bool shaped=more.y>0.;
    vec4 c=vec4(1.),tint=start;float cover=1.;vec2 s=vec2(0.),place=vec2(0.);
    if(kind==0){
        float d=length(body.xy);
        if(d>=1.)discard;
        cover=1.-smoothstep(1.-max(.02,more.w),1.,d);
        place=body.xy;s=place*(-.7/sqrt(max(.05,1.-d*d)));
    }else if(kind==1){
        float whole=floor(turn.w),blend=turn.w-whole,lod=look.w;
        vec3 a=vec3(body.zw,mod(whole,look.z)),b=vec3(body.zw,mod(whole+1.,look.z));
)" + reads + R"(
        if(shaped&&c.a<.002)discard;
        place=body.xy;s=vec2(s.x*turn.x-s.y*turn.y,s.x*turn.y+s.y*turn.x);
    }else{
        float along=body.x,side=abs(body.y),len=body.z,u=len>0.?clamp(along/len,0.,1.):0.;
        float wide=mid.w*(1.+(turn.z-1.)*u),d=along<0.&&kind==2?length(vec2(side,along)):side;
        if(kind==2&&along>len)discard;
        float ends=kind==3?clamp(along+.5,0.,1.)-clamp(along-len+.5,0.,1.):1.;
        cover=(1.-smoothstep(max(0.,wide*.35),wide+.35,d))*ends;
        tint=mix(start,stop,u);
    }
    if(shaped)tint.rgb*=shine(place,s);
    float a=tint.a*cover*min(1.,room*light.w);
    float hide=look.x>=10.?0.:min(1.,a*c.a);
    vec3 sum=tint.rgb*c.rgb*a;
    // A share below zero: haze mixed in the colours of the screen. Light without cover only fades.
    if(sky.w>=0.)sum=sum*sky.w+glow.rgb*hide;
    else if(hide<1e-4)sum*=pow(-sky.w,2.2);
    else sum=pow(glow.rgb-sky.w*pow(max(sum,0.)/hide,vec3(1./2.2)),vec3(2.2))*hide;
    frag=vec4(sum,hide);
})");
        // Half-size smoke on the whole picture. Of the four nearest samples, those at another
        // distance than this pixel count little, so edges stay sharp.
        up.link(whole, head + distance + R"(
uniform sampler2D thin;out vec4 frag;
void main(){
    vec2 at=gl_FragCoord.xy*.5-.5,f=fract(at);ivec2 base=ivec2(floor(at)),last=textureSize(thin,0)-1;
    float z=far(ivec2(gl_FragCoord.xy)),sum=0.;vec4 c=vec4(0.);
    for(int i=0;i<4;++i){
        ivec2 o=ivec2(i&1,i>>1),p=clamp(base+o,ivec2(0),last);
        float d=far(min(p*2+1,textureSize(depth,0)-1)),w=(o.x==1?f.x:1.-f.x)*(o.y==1?f.y:1.-f.y);
        w=w*(1./(1e-3+min(abs(1./d-1./z)*z,1e3)))+1e-6;
        c+=texelFetch(thin,p,0)*w;sum+=w;
    }
    frag=c/sum;
})");
        glGenVertexArrays(1, &array), glGenVertexArrays(1, &empty), glGenVertexArrays(1, &bodies), glGenBuffers(1, &buffer), glGenBuffers(1, &mesh);
        glGenFramebuffers(3, fbo);
        for (GLuint *t : {&color, &thin, &volume}) glGenTextures(1, t);
        load(painter);
        std::vector<float> corners;
        for (const auto &set : painter.allModels())
            for (const auto &m : set) {
                models[&m] = {GLint(corners.size() / 10), GLsizei(m.size() * 3)};
                for (const auto &t : m)
                    for (const auto &c : t.c) corners.insert(corners.end(), {c.p[0], c.p[1], c.p[2], c.n[0], c.n[1], c.n[2], t.color[0], t.color[1], t.color[2], t.metal});
            }
        glBindBuffer(GL_ARRAY_BUFFER, mesh);
        glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(corners.size() * sizeof(float)), corners.data(), GL_STATIC_DRAW);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
    }
    EffectGl(const EffectGl &) = delete;
    ~EffectGl() {
        glDeleteVertexArrays(1, &array), glDeleteVertexArrays(1, &empty), glDeleteVertexArrays(1, &bodies), glDeleteBuffers(1, &buffer), glDeleteBuffers(1, &mesh);
        glDeleteFramebuffers(3, fbo);
        for (GLuint *t : {&color, &thin, &volume}) glDeleteTextures(1, t);
        for (auto &p : loaded) glDeleteTextures(1, &p.color), glDeleteTextures(1, &p.slope); // a second delete does nothing
    }
    struct Run {
        size_t first, count;
        bool half;
    };
    struct Drawing {
        std::vector<Sprite> order;
        std::vector<int> pictureOf; // the look with the picture, or -1
        std::vector<Run> runs;
    };
    // What a renderer draws one after the other. `half` puts thick smoke in runs at half size.
    static Drawing arrange(const Painter &painter, const Painter::Frame &f, bool half) {
        std::vector<Sprite> all;
        std::vector<int> looks;
        std::vector<bool> thick;
        all.reserve(f.items.size()), looks.reserve(f.items.size()), thick.reserve(f.items.size());
        double area = 0;
        for (const auto &it : f.items) {
            const auto made = spriteOf(painter, it);
            if (!made) continue;
            const Sprite &s = *made;
            const Look &k = *painter.allLooks()[size_t(it.look)];
            const auto *t = painter.allTextures()[size_t(it.look)].get();
            const bool line = k.kind == Look::trail || k.stretch > 0;
            all.push_back(s), looks.push_back(t && !line ? it.look : -1);
            thick.push_back(half && !line && it.radius > 20);
            if (thick.back()) area += double(it.radius) * it.radius;
        }
        // Thick smoke at half size and small things at full size go down in turns, so that each
        // still covers what is well behind it.
        constexpr int turns = 6;
        Drawing out;
        auto &[order, pictureOf, runs] = out;
        order.reserve(all.size()), pictureOf.reserve(all.size());
        for (size_t first = 0; first < all.size();) {
            size_t last = first;
            for (double sum = 0; last < all.size() && (!half || sum <= area / turns); ++last)
                if (thick[last]) sum += double(all[last].radius) * all[last].radius;
            for (const bool big : {true, false}) {
                Run run{order.size(), 0, big};
                for (size_t i = first; i < last; ++i)
                    if (thick[i] == big) order.push_back(all[i]), pictureOf.push_back(looks[i]), ++run.count;
                if (run.count) runs.push_back(run);
            }
            first = last;
        }
        return out;
    }
    // Whether smoke covers the picture so many times that half size takes a quarter of the time.
    static bool heavy(const Painter::Frame &f, int w, int h) {
        double thick = 0;
        for (const auto &it : f.items)
            if (it.radius > 20)
                thick += .785 * std::max(0.f, std::min(float(w), it.x + it.radius) - std::max(0.f, it.x - it.radius)) *
                         std::max(0.f, std::min(float(h), it.y + it.radius) - std::max(0.f, it.y - it.radius));
        return thick > 40. * w * h;
    }
    // Light times cover in linear light, then cover, with the first row at the bottom. `depth` is
    // the scene's depth texture of this size, and `a` and `b` turn its values into metres:
    // b / (2 z - 1 + a). Particle models are added to it. `half` draws thick smoke at half size.
    GLuint draw(const Painter &painter, const Painter::Frame &f, const canis::graph::Daylight &day, int w, int h, GLuint depth, float a, float b, bool half) {
        GLint view[4], oldArray = 0, oldFbo = 0;
        glGetIntegerv(GL_VIEWPORT, view), glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &oldArray), glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oldFbo);
        const auto &e = f.eye;
        glActiveTexture(GL_TEXTURE0);
        size(w, h, depth);
        const auto see = [&](const Program &p) { // what every shader needs
            glUseProgram(p.id);
            p.set("depth", 0), p.set("lens", a, b), p.set("pixels", float(w), float(h));
            p.set("at", e.at), p.set("right", e.right), p.set("up", e.up), p.set("forward", e.forward);
            p.set("view", FVec{e.focal, e.cx, h - e.cy});
        };
        const float nothing[4]{};
        glBindFramebuffer(GL_FRAMEBUFFER, fbo[1]);
        glViewport(0, 0, w, h);
        glClearBufferfv(GL_COLOR, 0, nothing);
        glDisable(GL_CULL_FACE), glDisable(GL_DEPTH_TEST), glDisable(GL_BLEND);
        glBindVertexArray(empty);
        if (!f.hazes.empty()) { // smoke shades the solid scene
            shadows(f);
            see(shade);
            glBindTexture(GL_TEXTURE_2D, depth);
            shade.set("sun", day.sun);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
        if (!f.bodies.empty()) {
            std::vector<const Painter::Body *> order;
            for (const auto &b : f.bodies) order.push_back(&b);
            std::sort(order.begin(), order.end(), [](auto *a, auto *b) { return std::less<>()(a->model, b->model); });
            std::vector<Placed> placed;
            placed.reserve(order.size());
            for (const auto *q : order) placed.push_back(placedOf(*q));
            glBindFramebuffer(GL_FRAMEBUFFER, fbo[0]);
            glEnable(GL_DEPTH_TEST), glDepthMask(GL_TRUE), glDepthFunc(GL_LESS);
            glBindVertexArray(bodies);
            glBindBuffer(GL_ARRAY_BUFFER, mesh);
            for (GLuint i = 0; i < 3; ++i) glEnableVertexAttribArray(i), glVertexAttribPointer(i, i < 2 ? 3 : 4, GL_FLOAT, GL_FALSE, 40, reinterpret_cast<void *>(size_t(i) * 12));
            glBindBuffer(GL_ARRAY_BUFFER, buffer);
            glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(placed.size() * sizeof(Placed)), placed.data(), GL_STREAM_DRAW);
            see(solid);
            glBindTexture(GL_TEXTURE_2D, 0);
            solid.set("sun", day.sun), solid.set("day", day.light), solid.set("skyLight", day.sky), solid.set("groundLight", EffectView::operator*(day.ground, day.light));
            solid.set("lamps", int(f.lights.size()));
            for (size_t i = 0; i < f.lights.size(); ++i) {
                const auto &l = f.lights[i];
                const auto each = "[" + std::to_string(i) + "]";
                glUniform4f(solid.at(("lamp" + each).c_str()), l.p[0], l.p[1], l.p[2], l.range), solid.set(("lampColor" + each).c_str(), l.color);
            }
            for (size_t first = 0, last; first < order.size(); first = last) {
                for (last = first; last < order.size() && order[last]->model == order[first]->model;) ++last;
                for (GLuint i = 0; i < 6; ++i) {
                    glEnableVertexAttribArray(3 + i), glVertexAttribDivisor(3 + i, 1);
                    glVertexAttribPointer(3 + i, 4, GL_FLOAT, GL_FALSE, sizeof(Placed), reinterpret_cast<void *>(first * sizeof(Placed) + i * 16));
                }
                const auto &m = models.at(order[first]->model);
                glDrawArraysInstanced(GL_TRIANGLES, m.first, m.second, GLsizei(last - first));
            }
            glDisable(GL_DEPTH_TEST);
        }
        glBindVertexArray(array);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glEnable(GL_BLEND), glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

        auto [order, pictureOf, runs] = arrange(painter, f, half);
        // Each draw reaches a few flipbooks; another one begins when it needs more.
        struct Call {
            size_t first, count;
            std::vector<GLuint> color, slope;
        };
        std::vector<std::vector<Call>> calls;
        for (const auto &run : runs) {
            auto &list = calls.emplace_back();
            list.push_back({run.first, 0, {}, {}});
            for (size_t i = run.first; i < run.first + run.count; ++i) {
                if (pictureOf[i] >= 0) {
                    const auto &p = loaded[size_t(pictureOf[i])];
                    auto *c = &list.back();
                    auto at = std::find(c->color.begin(), c->color.end(), p.color);
                    if (at == c->color.end() && c->color.size() == pictures) list.push_back({i, 0, {}, {}}), c = &list.back(), at = c->color.end();
                    order[i].picture = float(at - c->color.begin());
                    if (at == c->color.end()) c->color.push_back(p.color), c->slope.push_back(p.slope);
                }
                ++list.back().count;
            }
        }
        if (!order.empty()) glBufferData(GL_ARRAY_BUFFER, GLsizeiptr(order.size() * sizeof(Sprite)), order.data(), GL_STREAM_DRAW);
        see(sprite);
        sprite.set("sunSide", FVec{EffectView::dot(day.sun, e.right), -EffectView::dot(day.sun, e.up), -EffectView::dot(day.sun, e.forward)});
        for (int i = 0; i < pictures; ++i)
            sprite.set(("image" + std::to_string(i)).c_str(), 1 + 2 * i), sprite.set(("slope" + std::to_string(i)).c_str(), 2 + 2 * i);
        for (size_t r = 0; r < runs.size(); ++r) {
            glUseProgram(sprite.id);
            glBindVertexArray(array);
            glBindFramebuffer(GL_FRAMEBUFFER, fbo[runs[r].half ? 2 : 1]);
            if (runs[r].half) glViewport(0, 0, (w + 1) / 2, (h + 1) / 2), glClearBufferfv(GL_COLOR, 0, nothing);
            sprite.set("scale", runs[r].half ? 2 : 1);
            glActiveTexture(GL_TEXTURE0), glBindTexture(GL_TEXTURE_2D, depth);
            for (const auto &c : calls[r]) {
                for (size_t i = 0; i < c.color.size(); ++i) {
                    glActiveTexture(GLenum(GL_TEXTURE1 + 2 * i)), glBindTexture(GL_TEXTURE_2D_ARRAY, c.color[i]);
                    glActiveTexture(GLenum(GL_TEXTURE2 + 2 * i)), glBindTexture(GL_TEXTURE_2D_ARRAY, c.slope[i]);
                }
                for (GLuint i = 0; i < 9; ++i) {
                    glEnableVertexAttribArray(i), glVertexAttribDivisor(i, 1);
                    glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, sizeof(Sprite), reinterpret_cast<void *>(c.first * sizeof(Sprite) + i * 16));
                }
                glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(c.count));
            }
            if (!runs[r].half) continue;
            glBindFramebuffer(GL_FRAMEBUFFER, fbo[1]);
            glViewport(0, 0, w, h);
            glBindVertexArray(empty);
            see(up);
            up.set("thin", 1);
            glActiveTexture(GL_TEXTURE1), glBindTexture(GL_TEXTURE_2D, thin);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
        for (int i = 2 * pictures; i > 0; --i) glActiveTexture(GLenum(GL_TEXTURE0 + i)), glBindTexture(GL_TEXTURE_2D_ARRAY, 0);
        glActiveTexture(GL_TEXTURE0);
        glDisable(GL_BLEND), glEnable(GL_DEPTH_TEST);
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindVertexArray(GLuint(oldArray)), glBindFramebuffer(GL_FRAMEBUFFER, GLuint(oldFbo));
        glViewport(view[0], view[1], view[2], view[3]);
        return color;
    }

  private:
    // All smoke grids behind each other in one volume. Past sixteen, the smallest cast no shadow.
    void shadows(const Painter::Frame &f) {
        std::vector<const Painter::Haze *> list;
        for (const auto &g : f.hazes) list.push_back(&g);
        std::sort(list.begin(), list.end(), [](auto *a, auto *b) { return a->cell > b->cell; });
        if (list.size() > grids) list.resize(grids);
        int n[3]{};
        for (const auto *g : list) n[0] = std::max(n[0], g->n[0]), n[1] = std::max(n[1], g->n[1]), n[2] += g->n[2];
        glUseProgram(shade.id);
        shade.set("smoke", 1), shade.set("count", int(list.size()));
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_3D, volume);
        glTexImage3D(GL_TEXTURE_3D, 0, GL_R32F, n[0], n[1], n[2], 0, GL_RED, GL_FLOAT, nullptr);
        sharp(GL_TEXTURE_3D, GL_LINEAR);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        int z = 0;
        for (size_t i = 0; i < list.size(); ++i) {
            const auto &g = *list[i];
            glTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, z, g.n[0], g.n[1], g.n[2], GL_RED, GL_FLOAT, g.data.data());
            const auto each = "[" + std::to_string(i) + "]";
            glUniform4f(shade.at(("low" + each).c_str()), g.low[0], g.low[1], g.low[2], g.cell);
            glUniform4f(shade.at(("size" + each).c_str()), float(g.n[0]), float(g.n[1]), float(g.n[2]), float(z));
            z += g.n[2];
        }
        glActiveTexture(GL_TEXTURE0);
    }
};
