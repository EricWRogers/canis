// Shared by the player and offscreen previews. No sampling from a live color
// attachment. Reserve texture units 3–5 only while a pass is running.
struct OpticsBindings {
    GLint active, texture[3], sampler[3], viewport[4], draw;
    OpticsBindings() {
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &draw);
        for (int i = 0; i < 3; i++) {
            glActiveTexture(GL_TEXTURE3 + i);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture[i]);
            sampler[i] = TextureSamplerBinding(3 + i);
            glBindSampler(3 + i, 0);
        }
    }
    ~OpticsBindings() {
        for (int i = 0; i < 3; i++) {
            glActiveTexture(GL_TEXTURE3 + i);
            glBindTexture(GL_TEXTURE_2D, texture[i]);
            glBindSampler(3 + i, sampler[i]);
        }
        glActiveTexture(active);
    }
};
struct Optics {
    GLuint scene = 0, map = 0, opacity = 0, fbo = 0, resolve = 0, haze = 0, vao = 0;
    int w = 0, h = 0;
    static constexpr int resolution = 512;
    static void texture(GLuint &id, int width, int height, GLenum format, GLenum type, GLint filter) {
        if (!id)
            glGenTextures(1, &id);
        glBindTexture(GL_TEXTURE_2D, id);
        glTexImage2D(GL_TEXTURE_2D, 0, format, width, height, 0, type,
                     type == GL_DEPTH_COMPONENT ? GL_UNSIGNED_INT : GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    // Leave the frozen color and opaque depth bound for the caller.
    bool capture(const OpticsBindings &state, GLuint depth) {
        GLint samples, read;
        glGetIntegerv(GL_SAMPLES, &samples);
        if (!depth || samples > 1)
            return false;
        auto vp = state.viewport;
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_2D, depth);
        glActiveTexture(GL_TEXTURE3);
        if (w != vp[2] || h != vp[3] || !glIsTexture(scene)) {
            w = vp[2];
            h = vp[3];
            scene = glIsTexture(scene) ? scene : 0;
            texture(scene, w, h, GL_RGBA16F, GL_RGBA, GL_LINEAR);
        } else
            glBindTexture(GL_TEXTURE_2D, scene);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, state.draw);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, vp[0], vp[1], w, h);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
        return true;
    }
    void shadows(SurfaceBatch &surfaces, const std::vector<SpatialParticle> &rocks,
                 const std::vector<SpatialParticle> &gels, const std::vector<SpatialParticle> &drops,
                 const Matrix4 &vp, const Matrix4 &model, const VfxLighting &light) {
        if (!light.depth || glm::length(light.sunColor) < .001f || glm::length(light.sunDirection) < .001f)
            return;
        V lo(1.e20f), hi(-1.e20f);
        float scale =
            std::max({glm::length(V(model[0])), glm::length(V(model[1])), glm::length(V(model[2]))});
        for (auto group : {&rocks, &gels, &drops})
            for (auto &p : *group) {
                if (p.effects.z <= 0)
                    continue;
                V center = V(model * C(V(p.centerRadius), 1));
                float radius = p.centerRadius.w * scale *
                               (group == &rocks || p.shape.z == 1 ? 2 * p.shape.x + std::abs(p.shape.y) + 1
                                                : 1.8f * std::max(p.shape.x, 1.f));
                lo = glm::min(lo, center - V(radius));
                hi = glm::max(hi, center + V(radius));
            }
        if (hi.x <= lo.x)
            return;
        OpticsBindings state;
        if (!resolve || !glIsProgram(resolve)) {
            resolve = vfxProgram(R"(
out vec2 uv;
void main(){
    uv=vec2(float((gl_VertexID<<1)&2),float(gl_VertexID&2));
    gl_Position=vec4(uv*2.-1.,0.,1.);
})",
                                 R"(
in vec2 uv;
uniform sampler2D opaqueDepth,shadowMap,opacityMap;
uniform mat4 screenToLight;
uniform float strength;
out vec4 result;
void main(){
    float d=texture(opaqueDepth,uv).r;
    if(d>=1.)discard;
    vec4 clip=screenToLight*vec4(uv*2.-1.,d*2.-1.,1.);
    vec3 p=.5+.5*clip.xyz/clip.w;
    if(any(lessThan(p,vec3(0.)))||any(greaterThan(p,vec3(1.))))discard;
    float shade=0.;
    for(int i=-2;i<=2;i++)for(int j=-2;j<=2;j++){
        vec2 q=p.xy+vec2(i,j)*1.3/vec2(textureSize(shadowMap,0));
        if(texture(shadowMap,q).r+.00045<p.z)shade+=texture(opacityMap,q).r;
    }
    result=vec4(.012,.016,.026,shade*strength/25.);
})");
            glGenVertexArrays(1, &vao);
            glGenFramebuffers(1, &fbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
            map = opacity = 0;
            texture(map, resolution, resolution, GL_DEPTH_COMPONENT24, GL_DEPTH_COMPONENT, GL_NEAREST);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, map, 0);
            texture(opacity, resolution, resolution, GL_R8, GL_RED, GL_LINEAR);
            glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, opacity, 0);
        }
        V dir = glm::normalize(light.sunDirection), focus = (lo + hi) * .5f;
        float extent = std::max(.25f, .51f * glm::length(hi - lo));
        Matrix4 view =
            glm::lookAt(focus - dir * extent * 2.f, focus, std::abs(dir.y) > .98f ? V(1, 0, 0) : V(0, 1, 0));
        Matrix4 proj = glm::ortho(-extent, extent, -extent, extent, .01f, extent * 8.f);
        bool scissor = glIsEnabled(GL_SCISSOR_TEST), testing = glIsEnabled(GL_DEPTH_TEST);
        GLint func;
        glGetIntegerv(GL_DEPTH_FUNC, &func);
        glDisable(GL_SCISSOR_TEST);
        glEnable(GL_DEPTH_TEST);
        glDepthFunc(GL_LESS);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
        glViewport(0, 0, resolution, resolution);
        glDepthMask(GL_TRUE);
        const float one = 1.f;
        glClearBufferfv(GL_DEPTH, 0, &one);
        surfaces.draw(rocks, true, proj, view, model, light, false, true);
        surfaces.draw(gels, false, proj, view, model, light, false, true);
        surfaces.draw(drops, false, proj, view, model, light, true, true);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, state.draw);
        auto v = state.viewport;
        glViewport(v[0], v[1], v[2], v[3]);
        if (scissor)
            glEnable(GL_SCISSOR_TEST);
        glDisable(GL_DEPTH_TEST);
        glDepthFunc(func);
        glUseProgram(resolve);
        glBindVertexArray(vao);
        glActiveTexture(GL_TEXTURE3);
        glBindTexture(GL_TEXTURE_2D, map);
        glActiveTexture(GL_TEXTURE4);
        glBindTexture(GL_TEXTURE_2D, light.depth);
        glActiveTexture(GL_TEXTURE5);
        glBindTexture(GL_TEXTURE_2D, opacity);
        auto u = [&](const char *n) { return glGetUniformLocation(resolve, n); };
        glUniform1i(u("shadowMap"), 3);
        glUniform1i(u("opaqueDepth"), 4);
        glUniform1i(u("opacityMap"), 5);
        glUniform1f(u("strength"), std::min(.84f, glm::length(light.sunColor) * .38f));
        glUniformMatrix4fv(u("screenToLight"), 1, GL_FALSE, glm::value_ptr(proj * view * glm::inverse(vp)));
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        if (testing)
            glEnable(GL_DEPTH_TEST);
    }
    void distort(SurfaceBatch &surfaces, const std::vector<SpatialParticle> &rocks, const Matrix4 &mvp,
                 GLuint depth, float time) {
        OpticsBindings state;
        if (!capture(state, depth))
            return;
        if (!haze || !glIsProgram(haze)) {
            haze = vfxProgram(R"(
layout(location=0) in vec4 centerRadius;
layout(location=2) in vec4 shape;
layout(location=4) in vec4 effects;
uniform mat4 mvp;
out vec2 coord;
flat out float amplitude;
void main(){
    coord=vec2(float(gl_VertexID&1),float(gl_VertexID>>1));
    vec3 center=centerRadius.xyz+vec3(shape.y*.32,shape.x*.55+1.,0.)*centerRadius.w;
    vec4 p=mvp*vec4(center,1.);
    vec2 scale=vec2(length(vec3(mvp[0].x,mvp[1].x,mvp[2].x)),length(vec3(mvp[0].y,mvp[1].y,mvp[2].y)));
    vec2 halfSize=vec2(2.05,2.3+shape.x*.62)*scale*centerRadius.w;
    p.xy+=(2.*coord-1.)*halfSize;
    gl_Position=p;
    amplitude=effects.w*min(1.,shape.z*.5)*min(.04,halfSize.x*.061/max(p.w,.01));
})",
                              R"(
in vec2 coord;
flat in float amplitude;
uniform sampler2D scene, opaqueDepth;
uniform vec4 viewport;
uniform float time;
out vec4 result;
void main(){
    vec2 uv=(gl_FragCoord.xy-viewport.xy)/viewport.zw;
    float weight=1.-smoothstep(.12,1.,length(coord*2.-1.));
    if(weight<=.001 || amplitude<=0.)discard;
    vec2 p=uv*vec2(53.,38.)-vec2(0.,time*5.);
    float wobble=sin(p.y+sin(p.x+time))+ .45*sin(2.3*p.x+2.7*p.y-time);
    vec2 q=uv+vec2(wobble,.4*cos(p.x-p.y))*amplitude*weight;
    if(texture(opaqueDepth,q).r<gl_FragCoord.z)discard;
    result=vec4(texture(scene,q).rgb,weight*.68);
})");
        }
        glUseProgram(haze);
        glBindVertexArray(surfaces.vao);
        glBindBuffer(GL_ARRAY_BUFFER, surfaces.buffer);
        glBufferData(GL_ARRAY_BUFFER, rocks.size() * sizeof(SpatialParticle), rocks.data(), GL_STREAM_DRAW);
        auto u = [&](const char *n) { return glGetUniformLocation(haze, n); };
        glUniform1i(u("scene"), 3);
        glUniform1i(u("opaqueDepth"), 4);
        glUniform1f(u("time"), time);
        glUniform4f(u("viewport"), state.viewport[0], state.viewport[1], w, h);
        glUniformMatrix4fv(u("mvp"), 1, GL_FALSE, glm::value_ptr(mvp));
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(rocks.size()));
    }
};
