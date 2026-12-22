// Optional OpenGL 4.3 motion integrator. Spawn, capacity, lifetime and drawing
// remain shared. Integrate every pending tick in one dispatch and synchronize
// once for the existing CPU ribbon/mesh renderer.
#if !defined(__EMSCRIPTEN__) && !defined(__APPLE__)
struct ComputeMotion {
    struct Item {
        C position, velocity;
    };
    GLuint program = 0, buffer = 0;
    std::vector<Item> items;
    bool init() {
        if (!SDL_GL_GetCurrentContext() || !GLEW_VERSION_4_3)
            return false;
        if (program && glIsProgram(program))
            return true;
        const char *source = R"GLSL(#version 430
layout(local_size_x=128) in;
struct Item{vec4 p;vec4 v;};
layout(std430,binding=0) buffer Particles {Item items[];};
uniform vec4 params[24];uniform int ops[24];uniform int blocks,count;
uniform float endTime;uniform vec3 origin;
void main(){
 int idx=int(gl_GlobalInvocationID.x);if(idx>=count)return;
 vec3 p=items[idx].p.xyz,v=items[idx].v.xyz;
 const float dt=1./60.;
 for(int step=int(items[idx].p.w);step>0;--step){
  float t=endTime-float(step)*dt;
  for(int j=0;j<blocks;++j){
   vec4 q=params[j];
   switch(ops[j]){
   case 0:v+=q.xyz*dt;break;
   case 1:v*=exp(-q.x*dt);break;
   case 2:{vec3 d=p-origin;v+=vec3(-d.z*q.x,q.y,d.x*q.x)*dt/max(1.,length(d));break;}
   case 3:{vec3 x=p*q.y+vec3(t*q.z);v+=(sin(x.yzx)+cos(x.zxy))*q.x*dt;break;}
   case 4:{vec3 d=q.xyz-p;v+=d*(q.w*dt/max(.25,length(d)));break;}
   case 7:v=mix(v,q.xyz,1.-exp(-q.w*dt));break;
   case 8:{vec3 x=p*q.y+vec3(1,.73,.47)*t*q.z;float amp=q.x*dt;
      for(int k=0;k<int(q.w);++k){v+=(cos(x.yzx)-sin(x.zxy))*amp;amp*=.5;x=x*2.03+vec3(.27,1.1,3.7);}break;}
   case 10:if(length(v)>q.x)v=normalize(v)*q.x;break;
   }
  }
  p+=v*dt;
 }
 items[idx].p.xyz=p;items[idx].v.xyz=v;
})GLSL";
        auto stage = glCreateShader(GL_COMPUTE_SHADER);
        glShaderSource(stage, 1, &source, nullptr);
        glCompileShader(stage);
        program = glCreateProgram();
        glAttachShader(program, stage);
        glLinkProgram(program);
        glDeleteShader(stage);
        GLint ok;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (!ok) {
            glDeleteProgram(program);
            program = 0;
            return false;
        }
        glGenBuffers(1, &buffer);
        return true;
    }
    void advance(std::vector<Particle> &particles, const Emitter &e, float endTime) {
        if (particles.empty())
            return;
        items.resize(particles.size());
        for (size_t i = 0; i < particles.size(); ++i) {
            auto &p = particles[i];
            items[i] = {C(p.p, p.pending), C(p.v, 0)};
        }
        GLint previous, binding, indexed;
        GLint64 offset, length;
        glGetIntegerv(GL_CURRENT_PROGRAM, &previous);
        glGetIntegerv(GL_SHADER_STORAGE_BUFFER_BINDING, &binding);
        glGetIntegeri_v(GL_SHADER_STORAGE_BUFFER_BINDING, 0, &indexed);
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_START, 0, &offset);
        glGetInteger64i_v(GL_SHADER_STORAGE_BUFFER_SIZE, 0, &length);
        glUseProgram(program);
        auto loc = [&](const char *k) { return glGetUniformLocation(program, k); };
        glUniform1i(loc("blocks"), e.blocks.size());
        glUniform1i(loc("count"), items.size());
        glUniform1f(loc("endTime"), endTime);
        glUniform3fv(loc("origin"), 1, glm::value_ptr(e.offset));
        int ops[24] = {};
        float params[96] = {};
        static_assert(Gravity == 0 && Drag == 1 && Vortex == 2 && Turbulence == 3 && Attractor == 4 &&
                      Wind == 7 && Curl == 8 && Limit == 10);
        for (size_t i = 0; i < e.blocks.size(); ++i) {
            ops[i] = int(e.blocks[i].op);
            std::copy_n(e.blocks[i].p, 4, params + 4 * i);
        }
        glUniform1iv(loc("ops"), 24, ops);
        glUniform4fv(loc("params"), 24, params);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, buffer);
        glBufferData(GL_SHADER_STORAGE_BUFFER, items.size() * sizeof(Item), items.data(),
                     GL_STREAM_COPY);
        glDispatchCompute((items.size() + 127) / 128, 1, 1);
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, items.size() * sizeof(Item), items.data());
        if (indexed && length > 0)
            glBindBufferRange(GL_SHADER_STORAGE_BUFFER, 0, indexed, offset, length);
        else
            glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, indexed);
        glBindBuffer(GL_SHADER_STORAGE_BUFFER, binding);
        glUseProgram(previous);
        for (size_t i = 0; i < items.size(); ++i) {
            auto &p = particles[i];
            p.p = V(items[i].position);
            p.v = V(items[i].velocity);
            p.pending = 0;
        }
    }
};
#endif
