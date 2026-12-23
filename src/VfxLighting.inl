// Included inside VfxGraph.cpp's anonymous namespace. Project each particle's
// local bounds to a conservative screen rectangle. The fragment pass clips it
// against the copied opaque depth, never the current draw attachment.
struct SpatialParticle {
    C centerRadius, tint, shape, optical;
    C effects{0}; // Transmission, index of refraction, shadow opacity, heat distortion.
};
static GLuint vfxProgram(const char *vertex, const char *fragment) {
#ifdef __EMSCRIPTEN__
    const char *header =
        "#version 300 es\nprecision highp float; precision highp int; precision highp sampler3D;\n";
#else
    const char *header = "#version 330 core\n";
#endif
    GLuint program = glCreateProgram();
    for (auto type : {GL_VERTEX_SHADER, GL_FRAGMENT_SHADER}) {
        GLuint shader = glCreateShader(type);
        const char *source[] = {header, type == GL_VERTEX_SHADER ? vertex : fragment};
        glShaderSource(shader, 2, source, nullptr);
        glCompileShader(shader);
        GLint ok;
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[2048]{};
            glGetShaderInfoLog(shader, sizeof log, nullptr, log);
            glDeleteShader(shader);
            glDeleteProgram(program);
            throw std::runtime_error(std::string("VFX shader: ") + log);
        }
        glAttachShader(program, shader);
        glDeleteShader(shader);
    }
    glLinkProgram(program);
    GLint ok;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048]{};
        glGetProgramInfoLog(program, sizeof log, nullptr, log);
        glDeleteProgram(program);
        throw std::runtime_error(std::string("VFX program: ") + log);
    }
    return program;
}
struct SpatialRenderer {
    GLuint program = 0, vao = 0, buffer = 0, noise = 0;
    void init() {
        if (program && glIsProgram(program))
            return;
        program = vfxProgram(R"(
layout(location=0) in vec4 centerRadius;
layout(location=1) in vec4 tint;
layout(location=2) in vec4 shape;
layout(location=3) in vec4 optical;
uniform mat4 mvp;
flat out vec4 sphere, color, params, medium;
void main() {
    sphere=centerRadius; color=tint; params=shape; medium=optical;
    float extent=sphere.w;
    vec3 halfSize=vec3(extent);
    if(shape.x>0.) halfSize=vec3(extent*length(vec2(shape.y,1.)),shape.x,extent*length(vec2(shape.y,1.)));
    if(shape.x>0. && optical.y!=0.){
        halfSize.y=halfSize.x+optical.z;
        if(abs(optical.y)==1.) halfSize.x=shape.x;
        else halfSize.z=shape.x;
    }
    vec2 lo=vec2(1.), hi=vec2(-1.);
    for(int i=0;i<8;i++){
        vec3 s=2.*vec3(float(i&1),float((i>>1)&1),float((i>>2)&1))-1.;
        vec4 p=mvp*vec4(sphere.xyz+halfSize*s,1.);
        if(p.w<.0001){lo=vec2(-1.);hi=vec2(1.);break;}
        lo=min(lo,p.xy/p.w);hi=max(hi,p.xy/p.w);
    }
    vec2 corner=vec2(float(gl_VertexID&1),float((gl_VertexID>>1)&1));
    gl_Position=vec4(clamp(mix(lo,hi,corner),-1.,1.),0.,1.);
})",
                             R"(
flat in vec4 sphere, color, params, medium;
out vec4 result;
uniform mat4 invMvp, model;
uniform vec4 viewport;
uniform sampler2D sceneDepth, sprites;
uniform sampler3D densityNoise;
uniform bool hasDepth;
uniform vec3 toSun, sunlight, ambient;
uniform int lightCount;
uniform vec4 lamps[4];
uniform vec3 radiance[4];
vec3 positionAt(vec2 uv,float depth){
    vec4 p=invMvp*vec4(uv*2.-1.,depth*2.-1.,1.);
    return p.xyz/p.w;
}
float density(vec3 v) {
    float edge=max(0.,1.-dot(v,v));
    vec3 uv=v*medium.y/32.+vec3(.3,.7,.4)*params.w;
    float n=textureLod(densityNoise,uv,0.).r*.72+textureLod(densityNoise,uv*2.13,0.).r*.28;
    return edge*smoothstep(.14,.83,n)*medium.x;
}
void main(){
    vec2 uv=(gl_FragCoord.xy-viewport.xy)/viewport.zw;
    float depth=hasDepth ? texture(sceneDepth,uv).r : 1.;
    vec3 surface=positionAt(uv,depth);
    if(params.x>0.){
        // Rotate the projector into the impact plane. Wall vertical is always local Y.
        vec3 local=surface-sphere.xyz;
        vec3 normal=cross(dFdx(surface),dFdy(surface));
        bool wall=medium.y!=0.;
        if(wall){
            local=abs(medium.y)==1.?local.zxy:local.xzy;
            normal=abs(medium.y)==1.?normal.zxy:normal.xzy;
            normal.y*=sign(medium.y);
        }
        float facing=normal.y/max(1.e-9,length(normal));
        if(depth>=1. || abs(local.y)>params.x || facing<medium.x) discard;
        if(params.w < -1.5){
            float r=length(local)/sphere.w;
            if(r>=1.) discard;
            result=vec4(color.rgb,color.a*.46*exp(-5.*r*r)*(1.-smoothstep(.78,1.,r)));
            return;
        }
        float co=cos(params.z), si=sin(params.z);
        vec2 q=mat2(co,-si,si,co)*local.xz/(sphere.w*vec2(params.y,1.));
        float trace=0.;
        if(wall && medium.z>0. && local.z<0.){
            float down=-local.z;
            for(int i=-1;i<=1;i++){
                float f=float(i);
                float len=medium.z*(.71+.26*cos(2.*f+sphere.x*5.+sphere.z*3.));
                float x=local.x-sphere.w*(.36*f+.034*sin(7.*down+f));
                float width=sphere.w*(.032+.029*exp(-8.*down));
                float stem=length(vec2(x,max(0.,down-len)))-width;
                float bead=length(vec2(x,down-len))-width*2.;
                trace=max(trace,1.-smoothstep(-.007,.007,min(stem,bead)));
            }
        }
        bool inside=max(abs(q.x),abs(q.y))<=1.;
        if(!inside && trace<=0.) discard;
        vec4 mask=vec4(1.,1.,1.,1.-smoothstep(.77,1.,length(q)));
        if(inside && params.w>=0.){
            vec2 pixel=(.5+.5*q)*63.+.5;
            pixel.y+=64.*params.w;
            mask=textureLod(sprites,pixel/vec2(textureSize(sprites,0)),0.);
        }
        mask.a=max(mask.a,trace);
        result=color*mask;
        if(wall) result.rgb*=.74+.28*trace;
        result.a*=1.-smoothstep(.84,1.,abs(local.y)/params.x);
        return;
    }
    // Intersect the view ray with a local density sphere and stop at opaque geometry.
    vec3 origin=positionAt(uv,0.);
    vec3 ray=normalize(positionAt(uv,.5)-origin);
    vec3 delta=origin-sphere.xyz;
    float b=dot(delta,ray), h=b*b-dot(delta,delta)+sphere.w*sphere.w;
    if(h<=0.) discard;
    h=sqrt(h);
    float start=max(0.,-b-h), stop=-b+h;
    if(depth<1.) stop=min(stop,dot(surface-origin,ray));
    if(stop<=start) discard;
    int steps=int(medium.z);
    float ds=(stop-start)/float(steps);
    vec3 viewRay=normalize(mat3(model)*ray);
    float mu=dot(ray,toSun), g=medium.w;
    float phase=(1.-g*g)/pow(max(.02,1.+g*g-2.*g*mu),1.5);
    vec3 sum=vec3(0.);float trans=1.;
    for(int i=0;i<32;i++){
        if(i>=steps || trans<.015) break;
        vec3 p=origin+ray*(start+(float(i)+.5)*ds);
        vec3 v=(p-sphere.xyz)/sphere.w;
        float rho=density(v)*color.a;
        if(rho<.001) continue;
        float shadow=0.;
        for(int j=1;j<=3;j++) shadow+=density(v+toSun*(float(j)*.31));
        vec3 light=ambient+sunlight*phase*exp(-shadow*.31*sphere.w*color.a);
        for(int j=0;j<4;j++){
            if(j>=lightCount) break;
            vec3 d=lamps[j].xyz-(model*vec4(p,1.)).xyz;
            float dist=max(length(d),.001);
            float weight=max(0.,1.-dist/lamps[j].w);
            float scatter=(1.-g*g)/pow(max(.02,1.+g*g-2.*g*dot(viewRay,d/dist)),1.5);
            light+=radiance[j]*weight*weight*scatter/(1.+dist*dist);
        }
        float opacity=1.-exp(-rho*ds);
        sum+=trans*opacity*light;
        trans*=1.-opacity;
    }
    result=vec4(color.rgb*sum/max(.00001,1.-trans),1.-trans);
})");
        glGenVertexArrays(1, &vao);
        glGenBuffers(1, &buffer);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        for (int i = 0; i < 4; ++i) {
            glEnableVertexAttribArray(i);
            glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, sizeof(SpatialParticle),
                                  reinterpret_cast<void *>(i * sizeof(C)));
            glVertexAttribDivisor(i, 1);
        }
        glGenTextures(1, &noise);
        glBindTexture(GL_TEXTURE_3D, noise);
        std::array<unsigned char, 32 * 32 * 32> values;
        uint32_t seed = 4187;
        for (auto &value : values) {
            seed = seed * 1664525u + 1013904223u;
            value = seed >> 24;
        }
        glTexImage3D(GL_TEXTURE_3D, 0, GL_R8, 32, 32, 32, 0, GL_RED, GL_UNSIGNED_BYTE, values.data());
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }
    void draw(const std::vector<SpatialParticle> &particles, const Matrix4 &mvp, const Matrix4 &model,
              const VfxLighting &lighting) {
        if (particles.empty() || std::abs(glm::determinant(model)) < 1.e-12f)
            return;
        GLint active, previousDepth, previousNoise, vp[4];
        glGetIntegerv(GL_VIEWPORT, vp);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        glActiveTexture(GL_TEXTURE2);
        glGetIntegerv(GL_TEXTURE_BINDING_3D, &previousNoise);
        GLint sampler1 = TextureSamplerBinding(1), sampler2 = TextureSamplerBinding(2);
        glBindSampler(1, 0);
        glBindSampler(2, 0);
        init();
        glBindTexture(GL_TEXTURE_3D, noise);
        glActiveTexture(GL_TEXTURE1);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &previousDepth);
        glBindTexture(GL_TEXTURE_2D, lighting.depth);
        glUseProgram(program);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glBufferData(GL_ARRAY_BUFFER, particles.size() * sizeof(SpatialParticle), particles.data(),
                     GL_STREAM_DRAW);
        auto u = [&](const char *name) { return glGetUniformLocation(program, name); };
        glUniform1i(u("sprites"), 0);
        glUniform1i(u("sceneDepth"), 1);
        glUniform1i(u("hasDepth"), lighting.depth != 0);
        glUniform1i(u("densityNoise"), 2);
        glUniform4f(u("viewport"), vp[0], vp[1], vp[2], vp[3]);
        glUniformMatrix4fv(u("mvp"), 1, GL_FALSE, glm::value_ptr(mvp));
        glUniformMatrix4fv(u("invMvp"), 1, GL_FALSE, glm::value_ptr(glm::inverse(mvp)));
        glUniformMatrix4fv(u("model"), 1, GL_FALSE, glm::value_ptr(model));
        V sun = V(glm::inverse(model) * C(-lighting.sunDirection, 0));
        sun = glm::length(sun) > .00001f ? glm::normalize(sun) : V(0, 1, 0);
        glUniform3fv(u("toSun"), 1, glm::value_ptr(sun));
        glUniform3fv(u("sunlight"), 1, glm::value_ptr(lighting.sunColor));
        glUniform3fv(u("ambient"), 1, glm::value_ptr(lighting.ambient));
        int count = std::clamp(lighting.count, 0, 4);
        glUniform1i(u("lightCount"), count);
        for (int i = 0; i < count; i++) {
            auto &light = lighting.points[i];
            std::string index = "[" + std::to_string(i) + "]";
            glUniform4fv(u(("lamps" + index).c_str()), 1, glm::value_ptr(C(light.position, light.range)));
            glUniform3fv(u(("radiance" + index).c_str()), 1, glm::value_ptr(light.color));
        }
        bool depthTest = glIsEnabled(GL_DEPTH_TEST);
        glDisable(GL_DEPTH_TEST);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, GLsizei(particles.size()));
        if (depthTest)
            glEnable(GL_DEPTH_TEST);
        glBindTexture(GL_TEXTURE_2D, previousDepth);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_3D, previousNoise);
        glBindSampler(1, sampler1);
        glBindSampler(2, sampler2);
        glActiveTexture(active);
    }
};
