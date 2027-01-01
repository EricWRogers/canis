// One fullscreen pass per effect. The inverse projection is the original
// GL matrix. Flip framebuffer Y when reconstructing view-space positions.
struct Settings {
    inverseProjection: mat4x4f,
    inverseView: mat4x4f,
    correction: vec4f, // exposure, contrast, saturation
    bloom: vec4f,      // threshold, intensity
    occlusion: vec4f,  // radius, bias, strength
    fog: vec4f,        // clear distance, density, height, height falloff
    colorOpacity: vec4f,
    blur: vec4f,       // start, end, radius, strength
}
@group(0) @binding(0) var source: texture_2d<f32>;
@group(0) @binding(1) var linearClamp: sampler;
@group(0) @binding(2) var<uniform> settings: Settings;
@group(0) @binding(3) var depthMap: texture_depth_2d;
@group(0) @binding(4) var nearestClamp: sampler;

struct Quad {
    @builtin(position) position: vec4f,
    @location(0) uv: vec2f,
}
@vertex fn fullscreen(@builtin(vertex_index) index: u32) -> Quad {
    let xy = vec2f(f32((index<<1u)&2u),f32(index&2u));
    return Quad(vec4f(xy*2.-1.,0.,1.), vec2f(xy.x,1.-xy.y));
}
fn texel() -> vec2f { return 1./vec2f(textureDimensions(source)); }
fn sampleAt(uv: vec2f) -> vec4f { return textureSampleLevel(source,linearClamp,uv,0.); }
fn depthAt(uv: vec2f) -> f32 { return textureSampleLevel(depthMap,nearestClamp,uv,0); }
fn viewAt(uv: vec2f, depth: f32, epsilon: f32) -> vec3f {
    let clip = vec4f(uv*vec2f(2,-2)+vec2f(-1,1),depth*2.-1.,1.);
    let v = settings.inverseProjection * clip;
    return v.xyz / max(v.w,epsilon);
}
const offsets = array<vec2f,8>(vec2f(1,0),vec2f(-1,0),vec2f(0,1),vec2f(0,-1),
                               vec2f(1,1),vec2f(-1,1),vec2f(1,-1),vec2f(-1,-1));

@fragment fn colorCorrection(@location(0) uv: vec2f) -> @location(0) vec4f {
    let src = sampleAt(uv);
    let c = settings.correction;
    let rgb = (src.rgb-.5)*c.y+.5;
    let luma = dot(rgb,vec3f(.2126,.7152,.0722));
    return vec4f(saturate(mix(vec3f(luma),rgb,c.z)*c.x),src.a);
}

@fragment fn bloom(@location(0) uv: vec2f) -> @location(0) vec4f {
    var sum = vec3f(0);
    var total = 0.;
    for(var y=-2; y<=2; y++) {
        for(var x=-2; x<=2; x++) {
            let weight = 1.-f32(abs(x)+abs(y))*.125;
            let rgb = sampleAt(uv+vec2f(f32(x),f32(y))*texel()).rgb;
            sum += max(rgb-settings.bloom.x,vec3f(0))*weight;
            total += weight;
        }
    }
    return vec4f(saturate(sampleAt(uv).rgb + sum/total*settings.bloom.y),1.);
}

// Soft shade where surfaces meet, with a reach in metres. The twin of ContactShade in postprocess_ssao.fs.
fn slopeAt(uv: vec2f, center: vec3f, step: vec2f) -> vec3f {
    let a = viewAt(uv+step,depthAt(uv+step),.00001)-center;
    let b = center-viewAt(uv-step,depthAt(uv-step),.00001);
    return select(b,a,abs(a.z)<abs(b.z));
}
fn contactShade(uv: vec2f, center: vec3f, p: vec4f) -> f32 {
    if (depthAt(uv) >= .99999) { return 1.; }
    let t = texel();
    let dx = slopeAt(uv,center,vec2f(t.x,0.));
    let dy = slopeAt(uv,center,vec2f(0.,-t.y));
    let normal = normalize(cross(dx,dy));
    let pixel = abs(viewAt(uv+vec2f(t.x,0.),depthAt(uv),.00001).x-center.x);
    let reach = min(p.w/max(pixel,.00001),96.);
    if (reach < 1.5) { return 1.; }
    // Four pixels share the work, each with its own turn of the pattern. blockMean joins them. Rows count from below, as in OpenGL.
    let row = floor((1.-uv.y)/t.y);
    let column = floor(uv.x/t.x);
    let turn = (column-2.*floor(column*.5)+2.*(row-2.*floor(row*.5))+.5)/4.;
    var sum = 0.;
    for(var i=0u; i<28u; i++) {
        let angle = f32(i)*2.3999632+turn*6.2831853;
        var q = uv+vec2f(cos(angle),-sin(angle))*sqrt((f32(i)+turn)/28.)*reach*t;
        q = (floor(q/t)+.5)*t; // where the depth was measured, or flat ground shades itself
        let v = viewAt(q,depthAt(q),.00001)-center;
        let d = length(v);
        sum += max(0.,dot(v,normal)/max(d,.0001)-.2)*saturate(1.-d*d/(p.w*p.w));
    }
    return saturate(1.-sum*p.z/14.);
}

// The mean over a block of 2x2 pixels, without another pass. Blocks across an outline keep their own values.
fn blockMean(uv: vec2f, value: f32, depth: f32) -> f32 {
    let at = floor(uv/texel());
    let side = .5-(at-2.*floor(at*.5));
    let row = value+side.x*dpdxFine(value);
    let mean = row+side.y*dpdyFine(row);
    return select(value,mean,max(abs(dpdxFine(depth)),abs(dpdyFine(depth)))<.04*abs(depth));
}

// Shade is never grey: light that reaches a crease has touched its colour more than once, and direct sun does not
// care about creases. The pixel's own colour stands in for both. The twin of ShadeTint in postprocess_ssao.fs.
fn shadeTint(shade: f32, light: vec3f) -> vec3f {
    let top = max(light.r,max(light.g,light.b));
    let s = mix(shade,1.,.5*smoothstep(.35,1.1,top));
    let c = light/max(top,.0001)*clamp(top,.2,.8);
    let a = 2.0404*c-.3324;
    let b = -4.7951*c+.6417;
    let k = 2.7552*c+.6903;
    return max(vec3f(s),((s*a+b)*s+k)*s);
}

@fragment fn ssao(@location(0) uv: vec2f) -> @location(0) vec4f {
    let src = sampleAt(uv);
    let p = settings.occlusion;
    let center = viewAt(uv,depthAt(uv),.00001);
    if (p.w > 0.) { return vec4f(src.rgb*shadeTint(blockMean(uv,contactShade(uv,center,p),center.z),src.rgb),src.a); }
    var sum = 0.;
    for(var i=0u; i<8u; i++) {
        let q = uv + offsets[i]*texel()*p.x;
        let dz = viewAt(q,depthAt(q),.00001).z - center.z;
        sum += step(p.y,dz)*smoothstep(0.,p.x,abs(dz));
    }
    return vec4f(src.rgb*saturate(1.-sum*p.z/8.),src.a);
}

@fragment fn distanceFog(@location(0) uv: vec2f) -> @location(0) vec4f {
    let src = sampleAt(uv);
    let depth = depthAt(uv);
    if (depth >= .9999999) { return src; }
    let view = viewAt(uv,depth,.000001);
    let dist = length(view);
    let b = settings.blur;
    let blur = smoothstep(b.x,max(b.x+1.,b.y),dist);
    var rgb = src.rgb;
    if (blur > .001 && b.z > 0. && b.w > 0.) {
        var sum = src.rgb*2.;
        var weight = 2.;
        let radius = texel()*b.z*max(f32(textureDimensions(source).y)/720.,.1)*blur;
        for(var i=0u; i<8u; i++) {
            let q = uv+offsets[i]*radius;
            let z = depthAt(q);
            if (z < .9999999 && length(viewAt(q,z,.000001)) >= b.x) {
                sum += sampleAt(q).rgb;
                weight += 1.;
            }
        }
        rgb = mix(rgb,sum/weight,blur*b.w);
    }
    let f = settings.fog;
    var fog = 0.;
    if (dist > f.x && f.y > 0.) {
        let eye = settings.inverseView[3].xyz;
        let world = (settings.inverseView*vec4f(view,1)).xyz;
        let start = mix(eye,world,min(1.,f.x/max(dist,.001)));
        var density = 0.;
        for(var i=0; i<4; i++) {
            let height = mix(start.y,world.y,(f32(i)+.5)/4.);
            density += exp(-max(0.,height-f.z)*f.w);
        }
        fog = min(settings.colorOpacity.w,1.-exp(-f.y*(dist-f.x)*density/4.));
    }
    return vec4f(mix(rgb,settings.colorOpacity.rgb,fog),src.a);
}
