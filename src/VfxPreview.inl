// One offscreen scene for editor, inspector, thumbnails and the capture API.
VfxPreview::~VfxPreview() {
    if (SDL_GL_GetCurrentContext()) {
        glDeleteTextures(1, &color);
        glDeleteTextures(1, &copy);
        glDeleteRenderbuffers(1, &depth);
        glDeleteFramebuffers(1, &fbo);
    }
}
unsigned int VfxPreview::Render(const VfxSystem &system, int w, int h, const Matrix4 &projection,
                                const Matrix4 &view, float angle, float intensity) {
    static thread_local GLuint floorProgram = 0, floorVao = 0;
    if (system.NeedsDepth() && (!floorProgram || !glIsProgram(floorProgram))) {
        floorProgram = vfxProgram(R"(
uniform mat4 vp;
out vec3 world;
void main(){
    // Five strips form a broad platform with two beveled shoulders.
    float x[6]=float[6](-18.,-.92,-.54,.54,.92,18.);
    float y[6]=float[6](0.,0.,.18,.18,0.,0.);
    int i=gl_VertexID/2;
    world=vec3(x[i],y[i],(gl_VertexID%2==0)?-18.:18.);
    gl_Position=vp*vec4(world,1.);
})",
                                  R"(
in vec3 world;
uniform vec3 sun;
out vec4 result;
void main(){
    vec3 normal=normalize(cross(dFdx(world),dFdy(world)));
    if(normal.y<0.)normal=-normal;
    vec2 uv=world.xz;
    vec2 grid=abs(fract(uv+.5)-.5)/max(fwidth(uv),vec2(.0001));
    float line=1.-smoothstep(.25,1.,min(grid.x,grid.y));
    vec3 base=vec3(.19,.24,.31)*(.45+.58*max(0.,dot(sun,normal)))+line*.043;
    result=vec4(mix(vec3(.025,.04,.08),base,1.-smoothstep(2.,7.,length(uv))),1.);
})");
        glGenVertexArrays(1, &floorVao);
    }
    GLint prevDraw, prevRead, vp[4], tex, rb, program, vao, func;
    GLfloat clear[4];
    GLboolean mask;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
    glGetIntegerv(GL_VIEWPORT, vp);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &tex);
    glGetIntegerv(GL_RENDERBUFFER_BINDING, &rb);
    glGetIntegerv(GL_CURRENT_PROGRAM, &program);
    glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &vao);
    glGetIntegerv(GL_DEPTH_FUNC, &func);
    glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
    glGetBooleanv(GL_DEPTH_WRITEMASK, &mask);
    bool test = glIsEnabled(GL_DEPTH_TEST), cull = glIsEnabled(GL_CULL_FACE),
         scissor = glIsEnabled(GL_SCISSOR_TEST);
    if (!fbo) {
        glGenFramebuffers(1, &fbo);
        glGenTextures(1, &color);
        glGenTextures(1, &copy);
        glGenRenderbuffers(1, &depth);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    if (w != width || h != height) {
        width = w;
        height = h;
        glBindTexture(GL_TEXTURE_2D, color);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, color, 0);
        glBindRenderbuffer(GL_RENDERBUFFER, depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, w, h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
        glBindRenderbuffer(GL_RENDERBUFFER, rb);
        glBindTexture(GL_TEXTURE_2D, copy);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, w, h, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT,
                     nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glBindTexture(GL_TEXTURE_2D, tex);
    }
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);
    glViewport(0, 0, w, h);
    glClearColor(.025, .04, .08, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    VfxLighting light;
    if (system.NeedsDepth()) {
        V sun = glm::normalize(V(std::sin(angle), .68f, std::cos(angle)));
        light.sunDirection = -sun;
        light.sunColor = V(1.85f, 1.72f, 1.53f) * intensity;
        light.points[0] = {V(-1.4f, .74f, 1.1f), V(.4f, 1.6f, 4.f) * intensity, 4};
        light.count = 1;
        glUseProgram(floorProgram);
        glBindVertexArray(floorVao);
        glUniformMatrix4fv(glGetUniformLocation(floorProgram, "vp"), 1, GL_FALSE,
                           glm::value_ptr(projection * view));
        glUniform3fv(glGetUniformLocation(floorProgram, "sun"), 1, glm::value_ptr(sun * intensity));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 12);
        glBindTexture(GL_TEXTURE_2D, copy);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 0, 0, w, h);
        glBindTexture(GL_TEXTURE_2D, tex);
        light.depth = copy;
        glBindVertexArray(vao);
        glUseProgram(program);
    }
    system.Draw(projection, view, Matrix4(1), light);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, prevDraw);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, prevRead);
    glClearColor(clear[0], clear[1], clear[2], clear[3]);
    glViewport(vp[0], vp[1], vp[2], vp[3]);
    glDepthMask(mask);
    glDepthFunc(func);
    if (!test)
        glDisable(GL_DEPTH_TEST);
    if (cull)
        glEnable(GL_CULL_FACE);
    if (scissor)
        glEnable(GL_SCISSOR_TEST);
    return color;
}
