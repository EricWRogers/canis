// The shaders of EffectGl, in WGSL. Pixels count from the top here.
constexpr char effectCommon[] = R"WGSL(
struct View {
    at: vec4f, right: vec4f, up: vec4f, forward: vec4f,
    lens: vec4f,     // focal length, middle x, middle y from the top, metres that an orthographic eye stands back
    depth: vec4f,    // a, b, width, height
    sun: vec4f, sunSide: vec4f, day: vec4f, sky: vec4f, ground: vec4f,
    counts: vec4f,   // lamps, smoke grids
    lamp: array<vec4f,24>, lampColor: array<vec4f,24>,
    low: array<vec4f,16>, size: array<vec4f,16>,
}
@group(0) @binding(0) var<uniform> view: View;
fn far(z: f32) -> f32 {
    if z >= 1. { return 1e30; }
    if view.lens.w > 0. { return view.lens.w-(z*2.-1.-view.depth.y)/view.depth.x; }
    return view.depth.y / (z*2.-1.+view.depth.x);
}
struct Cover { @builtin(position) position: vec4f, @location(0) uv: vec2f }
@vertex fn cover(@builtin(vertex_index) i: u32) -> Cover {
    let uv = vec2f(f32(i&1u), f32(i>>1u))*2.;
    return Cover(vec4f(uv*2.-1., 0., 1.), vec2f(uv.x, 1.-uv.y));
}
)WGSL";
constexpr char effectShade[] = R"WGSL(
@group(0) @binding(1) var depth: texture_depth_2d;
@group(0) @binding(2) var smoke: texture_3d<f32>;
@group(0) @binding(3) var soft: sampler;
fn through(p: vec3f, i: u32) -> f32 {
    let low = view.low[i]; let size = view.size[i];
    let to = view.sun.xyz + select(vec3f(0), vec3f(2e-6), abs(view.sun.xyz) < vec3f(1e-6));
    let a = (low.xyz-p)/to; let b = (low.xyz+size.xyz*low.w-p)/to;
    let near = min(a,b); let last = max(a,b);
    let start = max(0., max(near.x, max(near.y, near.z))); let end = min(last.x, min(last.y, last.z));
    let cell = low.w; var sum = 0.;
    let whole = vec3f(textureDimensions(smoke));
    for (var t = start+cell*.5; t < end && sum < 5.; t += cell) {
        let q = clamp((p+view.sun.xyz*t-low.xyz)/cell, vec3f(.5), size.xyz-.5);
        sum += textureSampleLevel(smoke, soft, (q+vec3f(0.,0.,size.w))/whole, 0.).r*cell;
    }
    return exp(-sum);
}
@fragment fn shade(v: Cover) -> @location(0) vec4f {
    let z = far(textureLoad(depth, vec2i(v.position.xy), 0));
    if z > 1e20 { discard; }
    let p = view.at.xyz+(view.forward.xyz+view.right.xyz*((v.position.x-view.lens.y)/view.lens.x)+view.up.xyz*((view.lens.z-v.position.y)/view.lens.x))*z;
    var k = 1.;
    for (var i = 0u; i < u32(view.counts.y); i++) { k *= through(p, i); }
    return vec4f(0., 0., 0., .5-.5*k);
}
)WGSL";
constexpr char effectSolid[] = R"WGSL(
struct Solid { @builtin(position) position: vec4f, @location(0) light: vec3f }
fn lit(p: vec3f, n: vec3f) -> vec3f {
    var sum = vec3f(0);
    for (var i = 0u; i < u32(view.counts.x); i++) {
        let d = view.lamp[i].xyz-p; let r2 = dot(d,d); let edge = max(0., 1.-r2/(view.lamp[i].w*view.lamp[i].w));
        sum += view.lampColor[i].xyz*(edge*edge/(r2+.04)*(max(0., dot(n,d)/max(sqrt(r2),1e-6))*.75+.02));
    }
    return sum;
}
@vertex fn solidVertex(@location(0) place: vec3f, @location(1) normal: vec3f, @location(2) tint: vec4f, @location(3) b0: vec4f,
    @location(4) b1: vec4f, @location(5) b2: vec4f, @location(6) b3: vec4f, @location(7) b4: vec4f, @location(8) b5: vec4f) -> Solid {
    let turn = mat3x3f(b1.xyz, b2.xyz, b3.xyz);
    let p = b0.xyz+turn*(place*b0.w); var n = normalize(turn*normal);
    let d = p-view.at.xyz; let color = tint.rgb*vec3f(b3.w, b4.xy);
    if dot(n,d) > 0. { n = -n; }
    var light = color*(view.day.xyz*max(0., dot(n,view.sun.xyz))*b1.w+view.sky.xyz*(.45+.25*n.y)+view.ground.xyz*(.16-.16*n.y)+lit(p,n));
    if tint.a > 0. {
        let r = reflect(normalize(d), n);
        light = light*(1.-.5*tint.a)+color*(vec3f(.35,.4,.5)*(pow(max(0.,r.y),2.)*.35)+lit(p+r*.2,r)*.4)*tint.a;
    }
    light += tint.rgb*vec3f(b4.zw,b5.x);
    if b2.w < 0. { light = pow(b5.yzw-b2.w*pow(max(light,vec3f(0)),vec3f(1./2.2)), vec3f(2.2)); }
    else { light = light*b2.w+b5.yzw; }
    let z = dot(d, view.forward.xyz); let pixels = view.depth.zw;
    let xy = 2.*view.lens.x/pixels*vec2f(dot(d,view.right.xyz),dot(d,view.up.xyz))+vec2f(2.*view.lens.y/pixels.x-1., 1.-2.*view.lens.z/pixels.y)*z;
    let deep = select(view.depth.y-view.depth.x*z, (view.depth.x*(view.lens.w-z)+view.depth.y)*z, view.lens.w > 0.);
    return Solid(vec4f(xy, (deep+z)*.5, z), light);
}
@fragment fn solidFragment(s: Solid) -> @location(0) vec4f { return vec4f(s.light, 1.); }
)WGSL";
constexpr char effectSprite[] = R"WGSL(
@group(0) @binding(1) var depth: texture_depth_2d;
@group(0) @binding(2) var soft: sampler;
@group(0) @binding(4) var image0: texture_2d_array<f32>; @group(0) @binding(5) var slope0: texture_2d_array<f32>;
@group(0) @binding(6) var image1: texture_2d_array<f32>; @group(0) @binding(7) var slope1: texture_2d_array<f32>;
@group(0) @binding(8) var image2: texture_2d_array<f32>; @group(0) @binding(9) var slope2: texture_2d_array<f32>;
@group(0) @binding(10) var image3: texture_2d_array<f32>; @group(0) @binding(11) var slope3: texture_2d_array<f32>;
@group(0) @binding(12) var image4: texture_2d_array<f32>; @group(0) @binding(13) var slope4: texture_2d_array<f32>;
@group(0) @binding(14) var image5: texture_2d_array<f32>; @group(0) @binding(15) var slope5: texture_2d_array<f32>;
struct Sprite {
    @builtin(position) position: vec4f, @location(0) body: vec4f,
    @location(1) @interpolate(flat) mid: vec4f, @location(2) @interpolate(flat) turn: vec4f, @location(3) @interpolate(flat) start: vec4f,
    @location(4) @interpolate(flat) stop: vec4f, @location(5) @interpolate(flat) sky: vec4f, @location(6) @interpolate(flat) light: vec4f,
    @location(7) @interpolate(flat) glow: vec4f, @location(8) @interpolate(flat) more: vec4f, @location(9) @interpolate(flat) look: vec4f,
}
@vertex fn spriteVertex(@builtin(vertex_index) i: u32, @location(0) a0: vec4f, @location(1) a1: vec4f, @location(2) a2: vec4f, @location(3) a3: vec4f,
    @location(4) a4: vec4f, @location(5) a5: vec4f, @location(6) a6: vec4f, @location(7) a7: vec4f, @location(8) a8: vec4f) -> Sprite {
    let c = vec2f(f32(i&1u), f32(i>>1u))*2.-1.; var p: vec2f; var body = vec4f(0);
    let kind = i32(a8.x)%10;
    if kind == 0 { p = c*(a0.w+.5); body = vec4f(c, 0., 0.); }
    else if kind == 1 {
        let q = vec2f(c.x, c.y*a1.z);
        p = a0.w*vec2f(q.x*a1.x-q.y*a1.y, q.x*a1.y+q.y*a1.x);
        body = vec4f(p/a0.w, c*.5+.5);
    } else {
        var d = a1.xy-a0.xy; let len = length(d); d = select(vec2f(0.,1.), d/max(len,1e-6), len > 1e-4);
        let cap = select(a0.w, 0., kind == 3); let wide = a0.w*max(1.,a1.z)+1.;
        let along = select(len+.5, -cap-.5, c.x < 0.);
        p = d*along+vec2f(d.y,-d.x)*c.y*wide;
        body = vec4f(along, c.y*wide, len, 0.);
    }
    p += a0.xy;
    return Sprite(vec4f(p.x/view.depth.z*2.-1., 1.-p.y/view.depth.w*2., 0., 1.), body, a0, a1, a2, a3, a4, a5, a6, a7, a8);
}
struct Read { c: vec4f, s: vec2f }
fn read(image: texture_2d_array<f32>, slope: texture_2d_array<f32>, uv: vec2f, a: i32, b: i32, blend: f32, lod: f32, shaped: bool) -> Read {
    var out: Read;
    out.c = mix(textureSampleLevel(image,soft,uv,a,lod), textureSampleLevel(image,soft,uv,b,lod), blend);
    if shaped { out.s = mix(textureSampleLevel(slope,soft,uv,a,lod).rg, textureSampleLevel(slope,soft,uv,b,lod).rg, blend); }
    return out;
}
@fragment fn spriteFragment(v: Sprite) -> @location(0) vec4f {
    let scale = i32(view.counts.z); // 2 at half size
    let room = far(textureLoad(depth, min(vec2i(v.position.xy)*scale+scale/2, vec2i(textureDimensions(depth))-1), 0))-v.mid.z;
    if room <= 0. { discard; }
    let kind = i32(v.look.x)%10; let shaped = v.more.y > 0.;
    var c = vec4f(1); var tint = v.start; var covered = 1.; var s = vec2f(0); var place = vec2f(0);
    if kind == 0 {
        let d = length(v.body.xy);
        if d >= 1. { discard; }
        covered = 1.-smoothstep(1.-max(.02,v.more.w), 1., d);
        place = v.body.xy; s = place*(-.7/sqrt(max(.05,1.-d*d)));
    } else if kind == 1 {
        let whole = i32(floor(v.turn.w)); let blend = fract(v.turn.w); let frames = i32(v.look.z);
        let a = whole%frames; let b = (whole+1)%frames; let uv = v.body.zw; let lod = v.look.w;
        var r: Read;
        switch i32(v.look.y) {
            case 0: { r = read(image0,slope0,uv,a,b,blend,lod,shaped); } case 1: { r = read(image1,slope1,uv,a,b,blend,lod,shaped); }
            case 2: { r = read(image2,slope2,uv,a,b,blend,lod,shaped); } case 3: { r = read(image3,slope3,uv,a,b,blend,lod,shaped); }
            case 4: { r = read(image4,slope4,uv,a,b,blend,lod,shaped); } default: { r = read(image5,slope5,uv,a,b,blend,lod,shaped); }
        }
        c = r.c;
        if shaped && c.a < .002 { discard; }
        place = v.body.xy; s = vec2f(r.s.x*v.turn.x-r.s.y*v.turn.y, r.s.x*v.turn.y+r.s.y*v.turn.x);
    } else {
        let along = v.body.x; let side = abs(v.body.y); let len = v.body.z;
        let u = select(0., clamp(along/max(len,1e-6),0.,1.), len > 0.);
        let wide = v.mid.w*(1.+(v.turn.z-1.)*u); let d = select(side, length(vec2f(side,along)), along < 0. && kind == 2);
        if kind == 2 && along > len { discard; }
        let ends = select(1., clamp(along+.5,0.,1.)-clamp(along-len+.5,0.,1.), kind == 3);
        covered = (1.-smoothstep(max(0.,wide*.35), wide+.35, d))*ends;
        tint = mix(v.start, v.stop, u);
    }
    if shaped {
        let sunny = clamp(1.+v.glow.w*place.x+v.more.x*place.y, 0., 3.); var face = .62;
        if v.more.z > 0. { s *= v.more.z; face = max(0., (view.sunSide.z-dot(s,view.sunSide.xy))/sqrt(1.+dot(s,s))*.8+.2); }
        tint = vec4f(tint.rgb*(1.-v.more.y+v.more.y*(v.light.rgb*(sunny*face*1.5)+v.sky.rgb)), tint.a);
    }
    let a = tint.a*covered*min(1., room*v.light.w);
    let hide = select(min(1., a*c.a), 0., v.look.x >= 10.);
    var sum = tint.rgb*c.rgb*a;
    // A share below zero: haze mixed in the colours of the screen. Light without cover only fades.
    if v.sky.w >= 0. { sum = sum*v.sky.w+v.glow.rgb*hide; }
    else if hide < 1e-4 { sum *= pow(-v.sky.w, 2.2); }
    else { sum = pow(v.glow.rgb-v.sky.w*pow(max(sum,vec3f(0))/hide,vec3f(1./2.2)), vec3f(2.2))*hide; }
    return vec4f(sum, hide);
}
)WGSL";
// Half-size smoke on the whole picture. Of the four nearest samples, those at another distance than
// this pixel count little, so edges stay sharp.
constexpr char effectUp[] = R"WGSL(
@group(0) @binding(1) var depth: texture_depth_2d;
@group(0) @binding(2) var thin: texture_2d<f32>;
@fragment fn up(v: Cover) -> @location(0) vec4f {
    let at = v.position.xy*.5-.5; let f = fract(at); let base = vec2i(floor(at)); let last = vec2i(textureDimensions(thin))-1;
    let z = far(textureLoad(depth, vec2i(v.position.xy), 0)); var sum = 0.; var c = vec4f(0);
    for (var i = 0; i < 4; i++) {
        let o = vec2i(i&1, i>>1u); let p = clamp(base+o, vec2i(0), last);
        let d = far(textureLoad(depth, min(p*2+1, vec2i(textureDimensions(depth))-1), 0));
        var w = select(1.-f.x, f.x, o.x == 1)*select(1.-f.y, f.y, o.y == 1);
        w = w*(1./(1e-3+min(abs(1./d-1./z)*z, 1e3)))+1e-6;
        c += textureLoad(thin, p, 0)*w; sum += w;
    }
    return c/sum;
}
)WGSL";
constexpr char effectLay[] = R"WGSL(
@group(0) @binding(0) var picture: texture_2d<f32>;
@vertex fn whole(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    return vec4f(vec2f(f32(i&1u), f32(i>>1u))*4.-1., 0., 1.);
}
@fragment fn lay(@builtin(position) at: vec4f) -> @location(0) vec4f {
    var c = textureLoad(picture, vec2i(at.xy), 0);
    // The scene is held in the colours of the screen. Light without smoke needs some cover to stay as bright.
    let peak = max(c.r, max(c.g, c.b));
    if peak > 0. {
        let a = max(c.a, min(1., pow(peak, 1./2.2)));
        c = vec4f(pow(max(c.rgb,vec3f(0))/a, vec3f(1./2.2))*a, a);
    }
    return c;
}
)WGSL";
// The scene's depth for the effect to add its solid particles to.
constexpr char effectDepth[] = R"WGSL(
@group(0) @binding(0) var depth: texture_depth_2d;
@vertex fn whole(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    return vec4f(f32(i&1u)*4.-1., f32(i>>1u)*4.-1., 0., 1.);
}
@fragment fn copy(@builtin(position) at: vec4f) -> @builtin(frag_depth) f32 { return textureLoad(depth, vec2i(at.xy), 0); }
)WGSL";
