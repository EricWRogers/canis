// Procedural, depth-writing particle meshes. The vertex ID selects a corner
// of a latitude strip (gel) or a tapered basalt column (rock).
struct SurfaceBatch {
    GLuint program = 0, vao = 0, buffer = 0;
    void init() {
        if (program && glIsProgram(program))
            return;
        program = vfxProgram(R"(
layout(location=0) in vec4 centerRadius;
layout(location=1) in vec4 tint;
layout(location=2) in vec4 shape;
layout(location=3) in vec4 motion;
layout(location=4) in vec4 effects;
uniform mat4 model, vp;
uniform int sides, rows;
uniform bool rock;
out vec3 world, local, normal;
flat out vec4 color, controls, optics;
flat out float radius;
float field(vec3 p,float t){
    return sin(4.*p.x+t)*sin(4.3*p.y-t)*cos(3.7*p.z+t)
          +.38*sin(dot(p,vec3(6.,-4.,5.))+t*1.7)
          +.23*cos(8.*p.z-t)*sin(7.*p.y+t);
}
// A rolling, uneven crest around a circular wave front.
vec3 breaker(float a,float b){
    float t=shape.w, h=.5+.5*sin(b);
    float crest=shape.y*(sin(5.*a-t)+.45*cos(9.*a+2.*t)+.22*sin(17.*a-3.*t));
    float r=.81+.155*cos(b)+.16*h*h+.12*crest;
    return vec3(cos(a)*r,h*shape.x*(1.+crest),sin(a)*r);
}
void main(){
    color=tint; controls=shape; optics=effects;
    radius=centerRadius.w*length(model[0].xyz);
    int corners[6]=int[6](0,1,2,2,1,3);
    int k=corners[gl_VertexID%6], cell=gl_VertexID/6;
    float u=float(cell%sides+(k&1))/float(sides);
    float v=float(cell/sides+(k>>1))/float(rows);
    float a=6.2831853*u;
    vec3 p;
    if(rock){
        float seed=dot(centerRadius.xz,vec2(12.73,5.21));
        a+=seed;
        float chip=.81+.17*cos(3.*a+seed+v*3.)+.08*sin(5.*a+7.*v);
        float r=(1.-.42*v-.58*pow(v,8.))*chip;
        p=vec3(r*cos(a)+v*shape.y,2.*v*shape.x,r*sin(a)+.28*v*sin(seed));
        p.y*=1.+(.18*sin(2.*a+seed)+.12*cos(3.*a+v*6.))*(1.-v);
        normal=vec3(0.);
    }else if(shape.z==1.){
        // Eight planar faces, bevelled foot and a long asymmetric point.
        a=6.2831853*floor(u*8.+.01)/8.;
        float r=(.84+.16*smoothstep(0.,.1,v))*(1.-.31*v)*(1.-smoothstep(.66,1.,v));
        p=vec3(cos(a)*r+shape.y*v,2.*shape.x*v,sin(a)*r);
        p.xz=mat2(cos(motion.x),sin(motion.x),-sin(motion.x),cos(motion.x))*p.xz;
        normal=vec3(0.);
    }else if(shape.z==2.){
        float b=v*6.2831853;
        p=breaker(a,b);
        normal=normalize(cross(breaker(a,b+.003)-p,breaker(a+.003,b)-p));
        normal=transpose(inverse(mat3(model)))*normal;
    }else{
        float b=3.14159265*(v-.5);
        vec3 n=vec3(cos(a)*cos(b),sin(b),sin(a)*cos(b));
        float f=field(n,shape.w), r=1.+shape.y*f;
        vec3 grad=(vec3(field(n+vec3(.005,0,0),shape.w),field(n+vec3(0,.005,0),shape.w),
                        field(n+vec3(0,0,.005),shape.w))-f)*200.;
        p=n*r; p.y*=shape.x;
        normal=n*r-shape.y*(grad-n*dot(n,grad));
        normal.y/=shape.x;
        // The configured aspect follows the flight direction of moving drops.
        if(dot(motion.xyz,motion.xyz)>.001){
            vec3 axis=normalize(motion.xyz);
            vec3 side=normalize(cross(axis,abs(axis.z)<.95?vec3(0,0,1):vec3(1,0,0)));
            mat3 basis=mat3(side,axis,cross(side,axis));
            normal=basis*normal;
            p=basis*p;
        }
        normal=transpose(inverse(mat3(model)))*normal;
    }
    local=p;
    world=(model*vec4(centerRadius.xyz+p*centerRadius.w,1.)).xyz;
    gl_Position=vp*vec4(world,1.);
})",
                             R"(
in vec3 world, local, normal;
flat in vec4 color, controls, optics;
flat in float radius;
uniform bool shadowPass, captured;
uniform mat4 vp;
uniform sampler2D scene, opaqueDepth;
uniform vec4 viewport;
uniform vec3 eye, sun, sunlight, ambient;
uniform bool rock;
out vec4 result;
void main(){
    if(shadowPass){
        if(optics.z*color.a<.01)discard;
        result=vec4(optics.z*color.a,0.,0.,1.);
        return;
    }
    vec3 V=normalize(eye-world);
    vec3 N=(rock||controls.z==1.)?normalize(cross(dFdx(world),dFdy(world))):normalize(normal);
    if(dot(N,V)<0.) discard;
    float light=max(0.,dot(N,sun));
    float edge=pow(1.-clamp(dot(N,V),0.,1.),3.);
    vec3 rgb;
    if(rock){
        float h=local.y/(2.*controls.x);
        // Two nearest jittered cells give angular, continuous fractures.
        vec3 q=local*1.47+vec3(controls.w*.16,0.,controls.x);
        vec3 cell=floor(q);
        float first=10.,second=10.;
        for(int x=-1;x<=1;x++) for(int y=-1;y<=1;y++) for(int z=-1;z<=1;z++){
            vec3 id=cell+vec3(x,y,z);
            vec3 jitter=fract(sin(dot(id,vec3(7.1,41.7,17.3))+vec3(1.,6.,9.))*4271.7);
            vec3 d=id+.15+.7*jitter-q;
            float dist=dot(d,d);
            second=min(second,max(first,dist));
            first=min(first,dist);
        }
        float vein=second-first;
        float grain=fract(sin(dot(floor(local*66.),vec3(77.1,103.3,57.2)))*4724.75);
        h=clamp(h+.058*sin(6.*local.x+3.*local.y)*cos(4.*local.z)+.022*grain,0.,1.);
        float magma=(1.-smoothstep(.04,.32,h))+1.13*(1.-smoothstep(.008,.08,vein))*(1.-h)*(1.-h);
        vec3 crust=vec3(.15,.135,.135)*(ambient+.23+light*sunlight)*(.78+.24*grain+.24*first);
        crust+=vec3(.21,.106,.05)*edge*(.25+.75*light);
        rgb=crust+color.rgb*controls.z*(magma+vec3(.39,.08,.01)*exp(-7.*h));
    }else{
        vec3 R=reflect(-V,N);
        float spec=pow(max(dot(R,sun),0.),105.);
        float panel=exp(-110.*abs(R.y-.57))*smoothstep(-.1,.24,R.z);
        float strip=exp(-66.*abs(R.x+.66))*smoothstep(.05,.65,R.y);
        float ripples=sin(local.y*19.+controls.w+sin(11.*local.z))*cos(local.x*14.-controls.w);
        float transmission=pow(1.-clamp(dot(N,V),0.,1.),1.35);
        vec3 scatter=color.rgb*(ambient*.28+sunlight*(.055+.19*light)+transmission*.68);
        rgb=scatter*(.91+.17*ripples)+color.rgb*.085*max(0.,R.y);
        if(captured && optics.x>0.){
            // Snell's law at entry, then estimate the chord through the local lobe.
            vec3 ray=refract(-V,N,1./optics.y);
            float chord=2.*radius*max(.08,-dot(ray,N));
            vec4 exitClip=vp*vec4(world+ray*chord,1.);
            vec2 uv=(gl_FragCoord.xy-viewport.xy)/viewport.zw;
            vec2 q=.5+.5*exitClip.xy/max(.001,exitClip.w);
            vec2 margin=min(q,1.-q);
            q=mix(uv,q,smoothstep(0.,.055,min(margin.x,margin.y)));
            if(texture(opaqueDepth,q).r<gl_FragCoord.z)q=uv;
            vec3 absorption=exp(-chord*(vec3(1.)-clamp(color.rgb,0.,1.))*1.65);
            float fresnel=.035+.965*pow(1.-clamp(dot(N,V),0.,1.),5.);
            float amount=optics.x*(1.-fresnel);
            rgb=rgb*(1.-.55*amount)+texture(scene,q).rgb*absorption*amount;
        }
        if(controls.z==1.){
            float h=local.y/(2.*controls.x);
            float vein=abs(sin(14.*local.y+2.*sin(local.x*7.)+local.z*9.));
            vec3 ice=color.rgb*(.23+light*.47+.65*edge+.44*h);
            rgb=.31*rgb+.73*ice+vec3(.44,.85,1.)*(.11*(1.-smoothstep(.01,.065,vein))+.4*pow(h,5.));
        }else if(controls.z==2.){
            float h=local.y/controls.x;
            float foam=smoothstep(.81,1.15,h+.23*ripples+.1*cos(43.*local.z+19.*local.x+controls.w));
            rgb+=color.rgb*(.18+.29*h)+vec3(.62,.89,1.)*foam;
        }
        rgb+=sunlight*(spec*.76+panel*.34+strip*.16)+vec3(.065,.22,.14)*edge;
    }
    result=vec4(rgb,color.a);
})");
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenBuffers(1, &buffer);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        for (int i = 0; i < 5; i++) {
            glEnableVertexAttribArray(i);
            glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, sizeof(SpatialParticle),
                                  reinterpret_cast<void *>(i * sizeof(C)));
            glVertexAttribDivisor(i, 1);
        }
    }
    void draw(const std::vector<SpatialParticle> &instances, bool rock, const Matrix4 &projection,
              const Matrix4 &view, const Matrix4 &model, const VfxLighting &light, bool small = false, bool shadow = false, bool captured = false) {
        if (instances.empty() || std::abs(glm::determinant(model)) < 1.e-12f)
            return;
        init();
        glUseProgram(program);
        glBindVertexArray(vao);
        glBindBuffer(GL_ARRAY_BUFFER, buffer);
        glBufferData(GL_ARRAY_BUFFER, instances.size() * sizeof(SpatialParticle), instances.data(),
                     GL_STREAM_DRAW);
        auto u = [&](const char *name) { return glGetUniformLocation(program, name); };
        glUniformMatrix4fv(u("vp"), 1, GL_FALSE, glm::value_ptr(projection * view));
        glUniformMatrix4fv(u("model"), 1, GL_FALSE, glm::value_ptr(model));
        bool wave = !rock && std::any_of(instances.begin(), instances.end(),
                                        [](auto &p) { return p.shape.z == 2; });
        int sides = rock ? 7 : (small ? 12 : wave ? 120 : 40);
        int rows = rock ? 4 : (small ? 8 : 24);
        glUniform1i(u("sides"), sides);
        glUniform1i(u("rows"), rows);
        glUniform1i(u("rock"), rock);
        glUniform1i(u("shadowPass"), shadow);
        glUniform1i(u("captured"), captured);
        glUniform1i(u("scene"), 3);
        glUniform1i(u("opaqueDepth"), 4);
        GLint viewport[4];
        glGetIntegerv(GL_VIEWPORT,viewport);
        glUniform4f(u("viewport"),viewport[0],viewport[1],viewport[2],viewport[3]);
        glUniform3fv(u("eye"), 1, glm::value_ptr(V(glm::inverse(view)[3])));
        V sun = glm::length(light.sunDirection) > .0001f ? glm::normalize(-light.sunDirection) : V(0, 1, 0);
        glUniform3fv(u("sun"), 1, glm::value_ptr(sun));
        glUniform3fv(u("sunlight"), 1, glm::value_ptr(light.sunColor));
        glUniform3fv(u("ambient"), 1, glm::value_ptr(light.ambient));
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_TRUE);
        glDrawArraysInstanced(GL_TRIANGLES, 0, 6 * sides * rows, GLsizei(instances.size()));
        glDepthMask(GL_FALSE);
    }
};
