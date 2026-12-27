// Canis VfxGraph uses negative softness for solid faces and sprite atlas rows.
@group(0) @binding(0) var<uniform> projection: mat4x4f;
@group(0) @binding(1) var sprites: texture_2d<f32>;
@group(0) @binding(2) var filtering: sampler;

struct Particle {
    @builtin(position) position: vec4f,
    @location(0) coord: vec2f,
    @location(1) tint: vec4f,
    @location(2) softness: f32,
}

@vertex fn particleVertex(@location(0) position: vec3f, @location(1) coord: vec2f,
                          @location(2) tint: vec4f, @location(3) softness: f32) -> Particle {
    var clip = projection * vec4f(position, 1);
    clip.z = (clip.z + clip.w) * 0.5;
    return Particle(clip, coord, tint, softness);
}

@fragment fn particleFragment(p: Particle) -> @location(0) vec4f {
    if stage.room.w > 0. && p.position.z > textureLoad(stageDepth, vec2i(p.position.xy), 0) { discard; }
    // Keep the continuous beam passes in sync with VfxGraph.cpp.
    if p.softness > 1.5 {
        let band = select(select(2.,4.,p.softness>=4.),6.,p.softness>=6.);
        let d = length(p.coord) / max(.00001,p.softness-band);
        let halo = exp(-4.*d*d)*(1.-smoothstep(.72,1.,d));
        let solid = 1.-smoothstep(select(.78,.52,band==4.),1.,d);
        return vec4f(p.tint.rgb,p.tint.a*select(solid,halo,band==2.));
    }
    if p.softness < -1.5 {
        let row = floor(-p.softness - 1.5);
        let uv = (vec2f(.5) + p.coord * vec2f(.5, -.5)) * 63. + vec2f(.5, .5 + row * 64.);
        return p.tint * textureSampleLevel(sprites, filtering, uv / vec2f(textureDimensions(sprites)), 0.);
    }
    let d = dot(p.coord, p.coord);
    let fade = 1. - smoothstep(1. - max(.001, p.softness), 1., d);
    return vec4f(p.tint.rgb, p.tint.a * select(fade, 1., p.softness < 0.));
}

struct Camera {
    vp: mat4x4f, inv: mat4x4f, eye: vec4f, room: vec4f, sun: vec4f,
    sunlight: vec4f, ambient: vec4f, lamps: array<vec4f,4>, radiance: array<vec4f,4>,
    lightMatrix: mat4x4f,
}
@group(0) @binding(3) var<uniform> stage: Camera;
@group(0) @binding(4) var stageDepth: texture_depth_2d;
@group(0) @binding(5) var stageColor: texture_2d<f32>;

struct Floor {
    @builtin(position) clip: vec4f,
    @location(0) world: vec3f,
}
const corners = array(0u,1u,2u,2u,1u,3u);
@vertex fn stageVertex(@builtin(vertex_index) i: u32) -> Floor {
    let face = i / 6;
    let corner = corners[i % 6];
    let u = f32(corner % 2) * 2. - 1.;
    let v = f32(corner / 2);
    var world: vec3f;
    if face < 5 {
        let x = array(-18.,-.92,-.54,.54,.92,18.);
        let y = array(0.,0.,.18,.18,0.,0.);
        let j = face + corner / 2;
        world = vec3f(x[j],y[j],18.*u);
    } else {
        let side = select(-1.,1.,face%2 == 1);
        let axis = select(2u,0u,face < 7);
        if side*stage.eye[axis] > stage.room[axis] { return Floor(vec4f(2,2,2,1),vec3f(0)); }
        world = stage.room.xyz * select(vec3f(u,v,side),vec3f(side,v,u),face < 7);
    }
    var clip = stage.vp * vec4f(world,1);
    clip.z = .5*(clip.w+clip.z);
    return Floor(clip,world);
}
@fragment fn stageFragment(f: Floor) -> @location(0) vec4f {
    let p = f.world;
    var n = normalize(cross(dpdy(p),dpdx(p)));
    let wall = abs(n.y)<.1;
    n = select(n,-n,n.y<0.);
    let uv = select(p.xz,vec2f(select(p.x,p.z,abs(n.x)>.5),p.y),wall);
    let tile = abs(fract(uv+.5)-.5);
    let grid = tile/max(fwidth(uv),vec2f(.0001));
    let line = 1.-smoothstep(.25,1.,min(grid.x,grid.y));
    if wall { n=select(vec3f(0,0,-sign(p.z)),vec3f(-sign(p.x),0,0),abs(n.x)>.5); }
    var base=vec3f(.19,.24,.31)*(.45+.58*max(0.,dot(stage.sun.xyz,n))*stage.sun.w)+line*.043;
    if stage.room.x>0. {
        let seam=max(tile.x,tile.y);
        let grain=fract(sin(dot(floor(uv*160.),vec2f(19.17,37.43)))*3455.31);
        base*=.87+.13*grain;
        base+=vec3f(.055,.06,.067)*smoothstep(.454,.472,seam);
        base*=1.-.53*smoothstep(.472,.486,seam);
        if !wall {
            let gap=stage.room.xz-abs(p.xz);
            base*=.43+.57*smoothstep(0.,.52,min(gap.x,gap.y));
            base*=1.-.44*exp(-dot(uv,uv)*.82);
            base+=vec3f(.04,.09,.12)*exp(-7.*abs(abs(uv.x)-1.76));
        } else {
            base*=.64+.36*smoothstep(.009,.025,min(tile.x,tile.y));
            let rail=abs(p.y-3.34);
            let lamp=1.-smoothstep(.33,.38,abs(fract(uv.x*.6)-.5));
            base+=vec3f(.43,.56,.68)*exp(-7.*rail);
            base+=vec3f(.81,.96,1.)*lamp*(1.-smoothstep(.023,.042,rail));
            base*=.52+.48*smoothstep(.08,.68,p.y);
            base=mix(base,vec3f(.62,.42,.16),.6*(1.-smoothstep(.018,.028,abs(p.y-.38))));
        }
    }
    return vec4f(mix(vec3f(.025,.04,.08),base,1.-smoothstep(2.,7.,length(p.xz))),1.);
}

struct Spatial {
    @builtin(position) clip: vec4f,
    @location(0) @interpolate(flat) sphere: vec4f,
    @location(1) @interpolate(flat) tint: vec4f,
    @location(2) @interpolate(flat) shape: vec4f,
    @location(3) @interpolate(flat) optical: vec4f,
    @location(4) @interpolate(flat) effects: vec4f,
    @location(5) @interpolate(flat) kind: f32,
}
@vertex fn spatialVertex(@builtin(vertex_index) index: u32, @location(0) sphere: vec4f,
    @location(1) tint: vec4f, @location(2) shape: vec4f, @location(3) optical: vec4f,
    @location(4) effects: vec4f, @location(5) kind: f32) -> Spatial {
    var extent = vec3f(sphere.w);
    if kind==0. && shape.x>0. {
        let r = sphere.w*length(vec2f(shape.y,1.));
        extent = vec3f(r,shape.x,r);
        if optical.y!=0. { extent=select(vec3f(r,r+optical.z,shape.x),vec3f(shape.x,r+optical.z,r),abs(optical.y)==1.); }
    }
    if kind>0. { extent=vec3f(1.5+abs(shape.y),max(1.,shape.x)*1.6,1.5+abs(shape.y))*sphere.w; }
    var lo=vec2f(1); var hi=vec2f(-1);
    for(var j=0u;j<8u;j++) {
        let delta = vec3f(f32(j&1u),f32((j>>1u)&1u),f32(j>>2u))*2.-1.;
        let p=stage.vp*vec4f(sphere.xyz+extent*delta,1);
        if p.w<=.001 { lo=vec2f(-1); hi=vec2f(1); break; }
        lo=min(lo,p.xy/p.w); hi=max(hi,p.xy/p.w);
    }
    let k=corners[index];
    let xy=mix(lo,hi,vec2f(f32(k%2),f32(k/2)));
    return Spatial(vec4f(xy,0,1),sphere,tint,shape,optical,effects,kind);
}
fn worldPoint(uv: vec2f, z: f32) -> vec3f {
    let p=stage.inv*vec4f(uv*vec2f(2,-2)+vec2f(-1,1),2.*z-1.,1);
    return p.xyz/p.w;
}
fn decal(s: Spatial, surface: vec3f, normal: vec3f) -> vec4f {
    var local=surface-s.sphere.xyz;
    let params=s.shape; let medium=s.optical;
    var facing=normal.y;
    let wall=medium.y!=0.;
    if wall {
        let side=abs(medium.y)==1.;
        local=select(local.xzy,local.zxy,side);
        facing=select(normal.z,normal.x,side)*sign(medium.y);
    }
    if abs(local.y)>params.x || facing<medium.x { discard; }
    if params.w < -1.5 {
        let r=length(local)/s.sphere.w;
        return vec4f(s.tint.rgb,s.tint.a*.46*exp(-5.*r*r)*(1.-smoothstep(.78,1.,r)));
    }
    let co=cos(params.z); let si=sin(params.z);
    let q=mat2x2f(co,-si,si,co)*local.xz/(s.sphere.w*vec2f(params.y,1.));
    var trail=0.;
    if wall && medium.z>0. && local.z<0. {
        let down= -local.z;
        for(var i= -1;i<=1;i++){
            let f=f32(i);
            let len=medium.z*(.71+.26*cos(2.*f+s.sphere.x*5.+s.sphere.z*3.));
            let x=local.x-s.sphere.w*(.36*f+.034*sin(7.*down+f));
            let w=s.sphere.w*(.032+.029*exp(-8.*down));
            let stem=length(vec2f(x,max(0.,down-len)))-w;
            let bead=length(vec2f(x,down-len))-w*2.;
            trail=max(trail,1.-smoothstep(-.007,.007,min(stem,bead)));
        }
    }
    let inside=max(abs(q.x),abs(q.y))<=1.;
    if !inside && trail<=0. { discard; }
    var mask=vec4f(1.,1.,1.,1.-smoothstep(.77,1.,length(q)));
    if inside && params.w>=0. {
        let pixel=(.5+.5*q)*63.+vec2f(.5,.5+64.*params.w);
        mask=textureSampleLevel(sprites,filtering,pixel/vec2f(textureDimensions(sprites)),0.);
    }
    return s.tint*vec4f(mask.rgb*select(1.,.74+.28*trail,wall),
        max(mask.a,trail)*(1.-smoothstep(.84,1.,abs(local.y)/params.x)));
}

@group(0) @binding(6) var noiseField: texture_3d<f32>;
@group(0) @binding(7) var repeatNoise: sampler;

fn density(v: vec3f, s: Spatial) -> f32 {
    let edge=max(0.,1.-dot(v,v));
    let uv=v*s.optical.y/32.+vec3f(.3,.7,.4)*s.shape.w;
    let n=textureSampleLevel(noiseField,repeatNoise,uv,0.).r*.72+
          textureSampleLevel(noiseField,repeatNoise,uv*2.13,0.).r*.28;
    return edge*smoothstep(.14,.83,n)*s.optical.x;
}
fn phase(g: f32, mu: f32) -> f32 {
    return (1.-g*g)/pow(max(.02,1.+g*g-2.*g*mu),1.5);
}
@fragment fn spatialFragment(s: Spatial) -> @location(0) vec4f {
    let uv=s.clip.xy/vec2f(textureDimensions(stageDepth));
    let depth=textureLoad(stageDepth,vec2i(s.clip.xy),0);
    let surface=worldPoint(uv,depth);
    let normal=normalize(cross(dpdy(surface),dpdx(surface)));
    if s.shape.x>0. {
        if depth>=1. { discard; }
        return decal(s,surface,normal);
    }
    let origin=worldPoint(uv,0.);
    let ray=normalize(worldPoint(uv,.5)-origin);
    let delta=origin-s.sphere.xyz;
    let b=dot(delta,ray);
    let h=b*b-dot(delta,delta)+s.sphere.w*s.sphere.w;
    if h<=0. {discard;}
    let start=max(0.,-b-sqrt(h));
    let stop=min(-b+sqrt(h),dot(surface-origin,ray));
    if stop<=start {discard;}
    let steps=clamp(i32(s.optical.z),1,32);
    let ds=(stop-start)/f32(steps);
    let sun=stage.sun.xyz;
    let sunlight=stage.sunlight.xyz*stage.sun.w*phase(s.optical.w,dot(ray,sun));
    var sum=vec3f(0);
    var trans=1.;
    for(var i=0;i<steps && trans>.015;i++) {
        let p=origin+ray*(start+(f32(i)+.5)*ds);
        let v=(p-s.sphere.xyz)/s.sphere.w;
        let rho=density(v,s)*s.tint.a;
        if rho<.001 {continue;}
        var shadow=0.;
        for(var j=1;j<=3;j++) {shadow+=density(v+sun*(f32(j)*.31),s);}
        var light=stage.ambient.xyz+sunlight*exp(-shadow*.31*s.sphere.w*s.tint.a);
        for(var j=0;j<4;j++) {
            if stage.lamps[j].w<=0. {break;}
            let d=stage.lamps[j].xyz-p;
            let dist=max(length(d),.001);
            let weight=max(0.,1.-dist/stage.lamps[j].w);
            light+=stage.radiance[j].xyz*weight*weight*phase(s.optical.w,dot(ray,d/dist))/(1.+dist*dist);
        }
        let opacity=1.-exp(-rho*ds);
        sum+=trans*opacity*light;
        trans*=1.-opacity;
    }
    return vec4f(s.tint.rgb*sum/max(.00001,1.-trans),1.-trans);
}

struct Surface {
    @builtin(position) clip: vec4f,
    @location(0) world: vec3f, @location(1) local: vec3f, @location(2) normal: vec3f,
    @location(3) @interpolate(flat) color: vec4f, @location(4) @interpolate(flat) controls: vec4f,
    @location(5) @interpolate(flat) optics: vec4f, @location(6) @interpolate(flat) radius: f32,
    @location(7) @interpolate(flat) kind: f32,
}
fn field(p: vec3f,t: f32) -> f32 {
    return sin(4.*p.x+t)*sin(4.3*p.y-t)*cos(3.7*p.z+t)
          +.38*sin(dot(p,vec3f(6.,-4.,5.))+t*1.7)
          +.23*cos(8.*p.z-t)*sin(7.*p.y+t);
}
fn breaker(a: f32,b: f32,shape: vec4f) -> vec3f {
    let t=shape.w; let h=.5+.5*sin(b);
    let crest=shape.y*(sin(5.*a-t)+.45*cos(9.*a+2.*t)+.22*sin(17.*a-3.*t));
    let r=.81+.155*cos(b)+.16*h*h+.12*crest;
    return vec3f(cos(a)*r,h*shape.x*(1.+crest),sin(a)*r);
}
@vertex fn meshVertex(@builtin(vertex_index) index: u32, @location(0) sphere: vec4f,
    @location(1) tint: vec4f, @location(2) shape: vec4f, @location(3) motion: vec4f,
    @location(4) effects: vec4f, @location(5) kind: f32) -> Surface {
    let sides = select(select(select(40u,120u,shape.z==2.),12u,kind==3.),7u,kind==1.);
    let rows = select(select(24u,8u,kind==3.),4u,kind==1.);
    let k=corners[index%6]; let cell=index/6;
    let u=f32(cell%sides+(k&1u))/f32(sides);
    let v=f32(cell/sides+(k>>1u))/f32(rows);
    var a=6.2831853*u;
    var p: vec3f; var normal: vec3f;
    if kind==1. {
        let seed=dot(sphere.xz,vec2f(12.73,5.21));
        a+=seed;
        let chip=.81+.17*cos(3.*a+seed+v*3.)+.08*sin(5.*a+7.*v);
        let r=(1.-.42*v-.58*pow(v,8.))*chip;
        p=vec3f(r*cos(a)+v*shape.y,2.*v*shape.x,r*sin(a)+.28*v*sin(seed));
        p.y*=1.+(.18*sin(2.*a+seed)+.12*cos(3.*a+v*6.))*(1.-v);
    } else if shape.z==1. {
        a=6.2831853*floor(u*8.+.01)/8.;
        let r=(.84+.16*smoothstep(0.,.1,v))*(1.-.31*v)*(1.-smoothstep(.66,1.,v));
        let xz=mat2x2f(cos(motion.x),sin(motion.x),-sin(motion.x),cos(motion.x))*vec2f(cos(a)*r+shape.y*v,sin(a)*r);
        p=vec3f(xz.x,2.*shape.x*v,xz.y);
    } else if shape.z==2. {
        let b=v*6.2831853;
        p=breaker(a,b,shape);
        normal=normalize(cross(breaker(a,b+.003,shape)-p,breaker(a+.003,b,shape)-p));
    } else {
        let b=3.14159265*(v-.5);
        let n=vec3f(cos(a)*cos(b),sin(b),sin(a)*cos(b));
        let f=field(n,shape.w); let r=1.+shape.y*f;
        let grad=(vec3f(field(n+vec3f(.005,0,0),shape.w),field(n+vec3f(0,.005,0),shape.w),
                        field(n+vec3f(0,0,.005),shape.w))-f)*200.;
        p=n*r; p.y*=shape.x;
        normal=n*r-shape.y*(grad-n*dot(n,grad));
        normal.y/=shape.x;
        if dot(motion.xyz,motion.xyz)>.001 {
            let axis=normalize(motion.xyz);
            let side=normalize(cross(axis,select(vec3f(1,0,0),vec3f(0,0,1),abs(axis.z)<.95)));
            let basis=mat3x3f(side,axis,cross(side,axis));
            normal=basis*normal;
            p=basis*p;
        }
    }
    let world=sphere.xyz+p*sphere.w;
    var clip=stage.vp*vec4f(world,1);
    clip.z=.5*(clip.w+clip.z);
    return Surface(clip,world,p,normal,tint,shape,effects,sphere.w,kind);
}
@fragment fn meshFragment(s: Surface) -> @location(0) vec4f {
    let V=normalize(stage.eye.xyz-s.world);
    let N=normalize(select(s.normal,cross(dpdy(s.world),dpdx(s.world)),s.kind==1. || s.controls.z==1.));
    if dot(N,V)<0. {discard;}
    let local=s.local; let controls=s.controls; let optics=s.optics; let color=s.color;
    let sun=stage.sun.xyz; let sunlight=stage.sunlight.xyz*stage.sun.w;
    let ambient=stage.ambient.xyz;
    let light=max(0.,dot(N,sun));
    let edge=pow(1.-clamp(dot(N,V),0.,1.),3.);
    var rgb: vec3f;
    if s.kind==1. {
        var h=local.y/(2.*controls.x);
        // Two nearest jittered cells give angular, continuous fractures.
        var q=local*1.47+vec3f(controls.w*.16,0.,controls.x);
        var cell=floor(q);
        var first=10.; var second=10.;
        for(var x=-1;x<=1;x++){ for(var y=-1;y<=1;y++){ for(var z=-1;z<=1;z++){
            var id=cell+vec3f(f32(x),f32(y),f32(z));
            var jitter=fract(sin(dot(id,vec3f(7.1,41.7,17.3))+vec3f(1.,6.,9.))*4271.7);
            var d=id+.15+.7*jitter-q;
            var dist=dot(d,d);
            second=min(second,max(first,dist));
            first=min(first,dist);
        }
        }}
        var vein=second-first;
        var grain=fract(sin(dot(floor(local*66.),vec3f(77.1,103.3,57.2)))*4724.75);
        h=clamp(h+.058*sin(6.*local.x+3.*local.y)*cos(4.*local.z)+.022*grain,0.,1.);
        var magma=(1.-smoothstep(.04,.32,h))+1.13*(1.-smoothstep(.008,.08,vein))*(1.-h)*(1.-h);
        var crust=vec3f(.15,.135,.135)*(ambient+.23+light*sunlight)*(.78+.24*grain+.24*first);
        crust+=vec3f(.21,.106,.05)*edge*(.25+.75*light);
        rgb=crust+color.rgb*controls.z*(magma+vec3f(.39,.08,.01)*exp(-7.*h));
    }else{
        var R=reflect(-V,N);
        var spec=pow(max(dot(R,sun),0.),105.);
        var panel=exp(-110.*abs(R.y-.57))*smoothstep(-.1,.24,R.z);
        var strip=exp(-66.*abs(R.x+.66))*smoothstep(.05,.65,R.y);
        var ripples=sin(local.y*19.+controls.w+sin(11.*local.z))*cos(local.x*14.-controls.w);
        var transmission=pow(1.-clamp(dot(N,V),0.,1.),1.35);
        var scatter=color.rgb*(ambient*.28+sunlight*(.055+.19*light)+transmission*.68);
        rgb=scatter*(.91+.17*ripples)+color.rgb*.085*max(0.,R.y);
        if(optics.x>0.){
            // Snell's law at entry, then estimate the chord through the local lobe.
            var ray=refract(-V,N,1./optics.y);
            var chord=2.*s.radius*max(.08,-dot(ray,N));
            let exitClip=stage.vp*vec4f(s.world+ray*chord,1.);
            var uv=s.clip.xy/vec2f(textureDimensions(stageColor));
            var q=.5+vec2f(.5,-.5)*exitClip.xy/max(.001,exitClip.w);
            var margin=min(q,1.-q);
            q=mix(uv,q,smoothstep(0.,.055,min(margin.x,margin.y)));
            if textureLoad(opaqueDepth,vec2i(q*vec2f(textureDimensions(opaqueDepth))),0)<s.clip.z {q=uv;}
            var absorption=exp(-chord*(vec3f(1.)-clamp(color.rgb,vec3f(0),vec3f(1)))*1.65);
            var fresnel=.035+.965*pow(1.-clamp(dot(N,V),0.,1.),5.);
            var amount=optics.x*(1.-fresnel);
            rgb=rgb*(1.-.55*amount)+textureSampleLevel(stageColor,filtering,q,0.).rgb*absorption*amount;
        }
        if(controls.z==1.){
            var h=local.y/(2.*controls.x);
            var vein=abs(sin(14.*local.y+2.*sin(local.x*7.)+local.z*9.));
            var ice=color.rgb*(.23+light*.47+.65*edge+.44*h);
            rgb=.31*rgb+.73*ice+vec3f(.44,.85,1.)*(.11*(1.-smoothstep(.01,.065,vein))+.4*pow(h,5.));
        }else if(controls.z==2.){
            var h=local.y/controls.x;
            var foam=smoothstep(.81,1.15,h+.23*ripples+.1*cos(43.*local.z+19.*local.x+controls.w));
            rgb+=color.rgb*(.18+.29*h)+vec3f(.62,.89,1.)*foam;
        }
        rgb+=sunlight*(spec*.76+panel*.34+strip*.16)+vec3f(.065,.22,.14)*edge;
    }
    return vec4f(rgb,color.a);
}
@group(0) @binding(8) var opaqueDepth: texture_depth_2d;

// The same procedural mesh supplies the light-space silhouette and opacity.
@group(0) @binding(9) var castDepth: texture_depth_2d;
@group(0) @binding(10) var castAlpha: texture_2d<f32>;
@fragment fn shadowOpacity(s: Surface) -> @location(0) vec4f {
    let alpha=s.optics.z*s.color.a;
    if alpha<.01 {discard;}
    return vec4f(alpha,0,0,1);
}
@vertex fn cover(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    return vec4f(select(-1.,3.,i==1),select(-1.,3.,i==2),0,1);
}
@fragment fn projectShadow(@builtin(position) p: vec4f) -> @location(0) vec4f {
    let uv=p.xy/vec2f(textureDimensions(stageDepth));
    let z=textureLoad(stageDepth,vec2i(p.xy),0);
    if z>=1. {discard;}
    let clip=stage.lightMatrix*vec4f(worldPoint(uv,z),1.);
    let q=.5+vec3f(.5,-.5,.5)*clip.xyz/clip.w;
    if any(q<vec3f(0)) || any(q>vec3f(1)) {discard;}
    var shade=0.;
    let size=vec2f(textureDimensions(castDepth));
    for(var x= -2;x<=2;x++) {
        for(var y= -2;y<=2;y++) {
            let st=q.xy+vec2f(f32(x),f32(y))*1.3/size;
            let pixel=vec2i(clamp(st*size,vec2f(0),size-1.));
            if textureLoad(castDepth,pixel,0)+.00045<q.z {
                shade+=textureSampleLevel(castAlpha,filtering,st,0.).r;
            }
        }
    }
    return vec4f(.012,.016,.026,shade*min(.84,length(stage.sunlight.xyz)*.38)/25.);
}
struct Haze {
    @builtin(position) clip: vec4f,
    @location(0) coord: vec2f,
    @location(1) @interpolate(flat) amplitude: f32,
}
@vertex fn hazeVertex(@builtin(vertex_index) index: u32, @location(0) sphere: vec4f,
    @location(2) shape: vec4f, @location(4) effects: vec4f) -> Haze {
    let k=corners[index];
    let coord=vec2f(f32(k%2),f32(k/2));
    let center=sphere.xyz+vec3f(shape.y*.32,shape.x*.55+1.,0.)*sphere.w;
    let p=stage.vp*vec4f(center,1.);
    let rows=transpose(stage.vp);
    let scale=vec2f(length(rows[0].xyz),length(rows[1].xyz));
    let halfSize=vec2f(2.05,2.3+shape.x*.62)*scale*sphere.w;
    let amplitude=effects.w*min(1.,shape.z*.5)*min(.04,halfSize.x*.061/max(p.w,.01));
    return Haze(vec4f(p.xy+(2.*coord-1.)*halfSize,(p.z+p.w)*.5,p.w),coord,amplitude);
}
@fragment fn hazeFragment(f: Haze) -> @location(0) vec4f {
    let uv=f.clip.xy/vec2f(textureDimensions(stageColor));
    let weight=1.-smoothstep(.12,1.,length(f.coord*2.-1.));
    if weight<=.001 || f.amplitude<=0. {discard;}
    let t=stage.sunlight.w;
    let p=vec2f(uv.x,1.-uv.y)*vec2f(53.,38.)-vec2f(0.,t*5.);
    let wobble=sin(p.y+sin(p.x+t))+.45*sin(2.3*p.x+2.7*p.y-t);
    let q=uv+vec2f(wobble,-.4*cos(p.x-p.y))*f.amplitude*weight;
    if textureLoad(opaqueDepth,vec2i(q*vec2f(textureDimensions(opaqueDepth))),0)<f.clip.z {discard;}
    return vec4f(textureSampleLevel(stageColor,filtering,q,0.).rgb,weight*.68);
}
