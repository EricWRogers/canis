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
@group(0) @binding(3) var depthMap: texture_2d<f32>;
@group(0) @binding(4) var nearestClamp: sampler;

@vertex fn fullscreen(@builtin(vertex_index) index: u32) -> @builtin(position) vec4f {
    return vec4f(vec2f(f32((index<<1u)&2u),f32(index&2u))*2.-1.,0.,1.);
}
fn texel() -> vec2f { return 1./vec2f(textureDimensions(source)); }
fn sampleAt(uv: vec2f) -> vec4f { return textureSampleLevel(source,linearClamp,uv,0.); }
fn depthAt(uv: vec2f) -> f32 { return textureSampleLevel(depthMap,nearestClamp,uv,0.).r; }
fn viewAt(uv: vec2f, depth: f32, epsilon: f32) -> vec3f {
    let clip = vec4f(uv*vec2f(2,-2)+vec2f(-1,1),depth*2.-1.,1.);
    let v = settings.inverseProjection * clip;
    return v.xyz / max(v.w,epsilon);
}
const offsets = array<vec2f,8>(vec2f(1,0),vec2f(-1,0),vec2f(0,1),vec2f(0,-1),
                               vec2f(1,1),vec2f(-1,1),vec2f(1,-1),vec2f(-1,-1));

@fragment fn colorCorrection(@builtin(position) pos: vec4f) -> @location(0) vec4f {
    let src = sampleAt(pos.xy*texel());
    let c = settings.correction;
    let rgb = (src.rgb-.5)*c.y+.5;
    let luma = dot(rgb,vec3f(.2126,.7152,.0722));
    return vec4f(saturate(mix(vec3f(luma),rgb,c.z)*c.x),src.a);
}

@fragment fn bloom(@builtin(position) pos: vec4f) -> @location(0) vec4f {
    let uv = pos.xy*texel();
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

@fragment fn ssao(@builtin(position) pos: vec4f) -> @location(0) vec4f {
    let uv = pos.xy*texel();
    let src = sampleAt(uv);
    let p = settings.occlusion;
    let center = viewAt(uv,depthAt(uv),.00001);
    var sum = 0.;
    for(var i=0u; i<8u; i++) {
        let q = uv + offsets[i]*texel()*p.x;
        let dz = viewAt(q,depthAt(q),.00001).z - center.z;
        sum += step(p.y,dz)*smoothstep(0.,p.x,abs(dz));
    }
    return vec4f(src.rgb*saturate(1.-sum*p.z/8.),src.a);
}

@fragment fn distanceFog(@builtin(position) pos: vec4f) -> @location(0) vec4f {
    let uv = pos.xy*texel();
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
