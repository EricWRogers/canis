struct Camera {
    vp: mat4x4f,
    sun: mat4x4f,
    eye: vec4f,
    ambient: vec4f,
    light: vec4f,
    sunColor: vec4f,
    surface: vec4f,
    nearSun: mat4x4f,
    shadowScale: vec4f,
}
struct Object {
    low: vec4f,
    high: vec4f,
    first: u32,
    count: u32,
    padding: vec2u,
}
@group(0) @binding(0) var<uniform> camera: Camera;
@group(0) @binding(1) var grid: texture_2d<f32>;
@group(0) @binding(2) var filtering: sampler;
@group(0) @binding(3) var shadow: texture_depth_2d;
@group(0) @binding(4) var nearShadow: texture_depth_2d;
@group(0) @binding(5) var<storage, read> objects: array<Object>;
@group(0) @binding(6) var<storage, read> indices: array<u32>;
@group(0) @binding(7) var<storage, read_write> compact: array<u32>;
@group(0) @binding(8) var<storage, read_write> args: array<u32>;

fn visible(obj: Object) -> bool {
    // WebGPU clip depth spans [0,w]. Keep boxes touching any plane.
    var reject = 63u;
    for(var k=0u; k<8u; k++) {
        let p = select(obj.low.xyz, obj.high.xyz, (vec3u(k) & vec3u(1,2,4)) != vec3u(0));
        let c = camera.vp * vec4f(p,1);
        let w = c.w + 0.0001;
        reject &= select(0u,1u,c.x < -w) | select(0u,2u,c.x > w) |
                  select(0u,4u,c.y < -w) | select(0u,8u,c.y > w) |
                  select(0u,16u,c.z < -0.0001) | select(0u,32u,c.z > w);
    }
    return reject == 0u;
}

// A single ordered prefix scan keeps the original triangle order even for
// coplanar surfaces. No visibility data travels back to the CPU during play.
var<workgroup> offsets: array<u32,256>;
@compute @workgroup_size(256)
fn cull(@builtin(local_invocation_index) i: u32) {
    var n = 0u;
    var start = 0u;
    if (i < arrayLength(&objects)) {
        let obj = objects[i];
        n = select(0u, obj.count, visible(obj));
        start = obj.first;
    }
    offsets[i] = n;
    workgroupBarrier();
    for(var stride=1u; stride<256u; stride *= 2u) {
        var carry = 0u;
        if (i>=stride) { carry = offsets[i-stride]; }
        workgroupBarrier();
        offsets[i] += carry;
        workgroupBarrier();
    }
    if (i==255u) {
        args[0]=offsets[i]; args[1]=1u; args[2]=0u; args[3]=0u; args[4]=0u;
    }
    for (var j=0u; j<n; j++) { compact[offsets[i]-n+j] = indices[start+j]; }
}

struct Surface {
    @builtin(position) clip: vec4f,
    @location(0) normal: vec3f,
    @location(1) uv: vec2f,
    @location(2) tint: vec4f,
    @location(3) light: vec4f,
    @location(4) world: vec3f,
    @location(5) material: vec3f,
}
@vertex fn sunDepth(@location(0) p: vec3f) -> @builtin(position) vec4f {
    return camera.sun * vec4f(p,1);
}
@vertex fn vertex(@location(0) p: vec3f, @location(1) n: vec3f, @location(2) uv: vec2f,
                  @location(3) tint: vec4f) -> Surface {
    return Surface(camera.vp * vec4f(p,1), n, uv, tint, camera.sun * vec4f(p,1), p, camera.surface.xyz);
}
// Same receiver plane and quadratic nine-tap filter as ShadowSamplingGLSL.
// WebGPU framebuffer Y is inverted and the projected Z already spans [0,1].
fn receiver(clip: vec4f) -> vec3f {
    return clip.xyz / clip.w * vec3f(0.5,-0.5,1) + vec3f(0.5,0.5,0);
}
fn receiverSlope(p: vec3f) -> vec2f {
    let dx = dpdx(p);
    let dy = dpdy(p);
    let det = dx.x * dy.y - dx.y * dy.x;
    if (abs(det) <= 0.0001 * length(dx.xy) * length(dy.xy)) { return vec2f(0); }
    return clamp(vec2f(dx.z*dy.y-dy.z*dx.y,dx.x*dy.z-dy.x*dx.z) / det,vec2f(-4),vec2f(4));
}
fn weightsAt(phase: f32) -> vec3f {
    let left = 0.5 - phase;
    let right = 0.5 + phase;
    return vec3f(0.5*left*left,0.75-phase*phase,0.5*right*right);
}
fn filterShadow(map: texture_depth_2d, p: vec3f, slope: vec2f, bias: f32) -> f32 {
    let size = vec2f(textureDimensions(map));
    let texel = p.xy * size;
    let center = floor(texel);
    let phase = fract(texel) - 0.5;
    let wx = weightsAt(phase.x);
    let wy = weightsAt(phase.y);
    let stepZ = slope / size;
    let depth = p.z - dot(stepZ,phase) - bias;
    var occlusion = 0.0;
    // Four overlapping 2x2 gathers cover the exact nine depth taps. The
    // sampler wraps for albedo, so keep explicit border behavior near edges.
    if (all(center >= vec2f(1)) && all(center < size-1.0)) {
        let at = center / size;
        let a = textureGather(map,filtering,at);
        let b = textureGather(map,filtering,at,vec2i(1,0));
        let c = textureGather(map,filtering,at,vec2i(0,1));
        let d = textureGather(map,filtering,at,vec2i(1,1));
        let rows = array<vec3f,3>(vec3f(a.w,a.z,b.z),vec3f(a.x,a.y,b.y),vec3f(c.x,c.y,d.y));
        for(var y=-1;y<=1;y++) {
            for(var x=-1;x<=1;x++) {
                let tap = vec2f(f32(x),f32(y));
                occlusion += select(0.0,wx[x+1]*wy[y+1],depth + dot(stepZ,tap) > rows[y+1][x+1]);
            }
        }
        return occlusion;
    }
    for(var y=-1;y<=1;y++) {
        for(var x=-1;x<=1;x++) {
            let offset = vec2i(x,y);
            let coord = vec2i(center) + offset;
            if (all(coord>=vec2i(0)) && all(coord<vec2i(size))) {
                let d = textureLoad(map,coord,0);
                occlusion += select(0.0,wx[x+1]*wy[y+1],depth + dot(stepZ,vec2f(offset)) > d);
            }
        }
    }
    return occlusion;
}
fn directionalShadow(in: Surface, ndotl: f32) -> f32 {
    let farUV = receiver(in.light);
    let nearUV = receiver(camera.nearSun * vec4f(in.world,1));
    let farSlope = receiverSlope(farUV);
    let nearSlope = receiverSlope(nearUV);
    let dist = 1.0 / in.clip.w;
    if (dist >= 120.0) { return 0.0; }
    let bias = 0.55 * clamp(0.0008 * (1.0-ndotl) / 0.0006,1.0,3.0);
    let scale = camera.shadowScale;
    var nearTerm = 0.0;
    var blend = 1.0;
    if (dist < 24.0 && all(nearUV >= vec3f(0)) && all(nearUV < vec3f(1))) {
        nearTerm = filterShadow(nearShadow,nearUV,nearSlope,bias*scale.z/scale.w);
        if (dist <= 18.0) { return nearTerm; }
        blend = smoothstep(18.0,24.0,dist);
    }
    let farTerm = filterShadow(shadow,farUV,farSlope,bias*scale.x/scale.y);
    return mix(nearTerm,farTerm,blend)*(1.0-smoothstep(102.0,120.0,dist));
}
struct LocalLight {
    positionRange: vec4f,
    colorIntensity: vec4f,
    directionOuter: vec4f,
    cone: vec4f,
}
struct Lighting {
    lights: array<LocalLight,32>,
    count: u32,
    disableShadows: u32,
    captureLinear: u32,
    padding: u32,
}
@group(0) @binding(15) var<uniform> sceneLights: Lighting;

fn contribution(n: vec3f, view: vec3f, l: vec3f, params: vec3f, albedo: vec3f) -> vec3f {
    let diffuse = max(dot(n,l),0.0);
    let specular = pow(max(dot(n,normalize(l+view)),0.0),32.0);
    return albedo * diffuse * (1.0 - 0.4 * params.x) * mix(1.0,0.65,params.z)
           + vec3f(params.y * specular * (1.0 - 0.5 * params.x));
}

fn illuminate(in: Surface, normal: vec3f, surface: vec3f, emission: vec3f,
              weather: vec4f, cutoff: f32) -> vec4f {
    let base = textureSample(grid,filtering,in.uv) * in.tint;
    var albedo = pow(max(base.rgb,vec3f(0)),vec3f(2.2));
    var n = normal;
    var params = surface;
    if (weather.x >= 0.) {
        let original = normalize(in.normal);
        let upward = smoothstep(.15,.85,original.y);
        let p = in.world.xz;
        let wetPatch = smoothstep(-.65,.75,sin(p.x*.57+sin(p.y*.39))*cos(p.y*.61));
        let exposure = mix(.42,.78+.22*wetPatch,upward) * smoothstep(-.60,.05,original.y);
        let wet = saturate(weather.x) * exposure;
        n = normalize(mix(n,original,wet*.65));
        params.x = mix(max(params.x,weather.y),weather.z,wet);
        albedo *= 1. - weather.w * wet;
    }
    let l = -camera.light.xyz;
    let view = normalize(camera.eye.xyz - in.world);
    var occlusion = 0.;
    if (sceneLights.disableShadows == 0u) {
        occlusion = directionalShadow(in,dot(n,l));
    }
    if (base.a < cutoff) { discard; }
    var lighting = emission + albedo * saturate(camera.ambient.xyz) * max(camera.ambient.w,0.) +
                   contribution(n,view,l,params,albedo) * camera.sunColor.xyz * camera.light.w * (1.0 - 0.95 * occlusion);
    for (var i=0u; i<sceneLights.count; i++) {
        let light = sceneLights.lights[i];
        let delta = light.positionRange.xyz - in.world;
        let dist = length(delta);
        let dir = select(vec3f(0,1,0),delta/max(dist,.0001),dist>.0001);
        var attenuation = 1.;
        if (light.positionRange.w > .0001) {
            let falloff = saturate(1. - dist/light.positionRange.w);
            attenuation = falloff*falloff;
        }
        let outer = light.directionOuter.w;
        if (outer >= 0.) {
            attenuation *= smoothstep(outer,max(outer+.0001,light.cone.x),dot(light.directionOuter.xyz,-dir));
        }
        lighting += contribution(n,view,dir,params,albedo) * light.colorIntensity.rgb * light.colorIntensity.w * attenuation;
    }
    if (sceneLights.captureLinear != 0u) { return vec4f(lighting,base.a); }
    let mapped = (lighting * (2.51 * lighting + 0.03)) /
                 (lighting * (2.43 * lighting + 0.59) + 0.14);
    return vec4f(pow(saturate(mapped),vec3f(1.0/2.2)),base.a);
}

@fragment fn shade(in: Surface) -> @location(0) vec4f {
    return illuminate(in,normalize(in.normal),in.material,vec3f(0),vec4f(-1),0.);
}
struct Material {
    // roughness, specular, metallic and normal scale
    values: vec4f,
    emission: vec4f,
    weather: vec4f,
    options: vec4f,
}
@group(0) @binding(11) var normalMap: texture_2d<f32>;
@group(0) @binding(12) var roughMetal: texture_2d<f32>;
@group(0) @binding(13) var emissionMap: texture_2d<f32>;
@group(0) @binding(14) var<uniform> material: Material;

@fragment fn skinShade(in: Surface) -> @location(0) vec4f {
    // Reconstruct the tangent basis from screen derivatives, including mirrored UVs.
    let q1 = dpdx(in.world);
    let q2 = dpdy(in.world);
    let st1 = dpdx(in.uv);
    let st2 = dpdy(in.uv);
    let det = st1.x * st2.y - st1.y * st2.x;
    var n = normalize(in.normal);
    let v = material.values;
    if (v.w != 0.0) {
        let sampleNormal = textureSample(normalMap,filtering,in.uv).xyz * 2.0 - 1.0;
        if (abs(det) > 1e-8) {
            let t = (q1*st2.y-q2*st1.y)/det;
            let b = (q2*st1.x-q1*st2.x)/det;
            let orthogonal = t-n*dot(n,t);
            if (dot(orthogonal,orthogonal) > 1e-6) {
                let tangent = normalize(orthogonal);
                let bitangent = normalize(cross(n,tangent));
                let signB = select(1.0,-1.0,dot(bitangent,b)<0.0);
                n = normalize(mat3x3f(tangent,bitangent*signB,n)*(sampleNormal*vec3f(v.w,v.w,1)));
            }
        }
    }
    let rm = textureSample(roughMetal,filtering,in.uv).rg;
    let params = saturate(v.xyz * vec3f(rm.x,1,rm.y));
    let e = material.emission;
    let emissive = pow(textureSample(emissionMap,filtering,in.uv).rgb * e.rgb,vec3f(2.2))*e.w;
    return illuminate(in,n,params,emissive,material.weather,material.options.x);
}

// Both passes use the same solved hand, weapon and locomotion matrices.
// Rigid weapons and tracer segments use a single weight of one.
@group(0) @binding(9) var pose: texture_2d<f32>;
fn jointMatrix(row: u32) -> mat4x4f {
    return mat4x4f(textureLoad(pose,vec2u(0,row),0), textureLoad(pose,vec2u(1,row),0),
                   textureLoad(pose,vec2u(2,row),0), textureLoad(pose,vec2u(3,row),0));
}
fn skin(joints: vec4f, weights: vec4f) -> mat4x4f {
    let j = vec4u(joints);
    let w = weights / dot(weights, vec4f(1));
    return jointMatrix(j.x)*w.x + jointMatrix(j.y)*w.y + jointMatrix(j.z)*w.z + jointMatrix(j.w)*w.w;
}

@vertex fn skinDepth(@location(0) p: vec3f, @location(4) joints: vec4f,
                     @location(5) weights: vec4f) -> @builtin(position) vec4f {
    return camera.sun * (skin(joints,weights) * vec4f(p,1));
}

@vertex fn skinVertex(@location(0) p: vec3f, @location(1) n: vec3f, @location(2) uv: vec2f,
                      @location(3) tint: vec4f, @location(4) joints: vec4f,
                      @location(5) weights: vec4f) -> Surface {
    let m = skin(joints,weights);
    let world = m * vec4f(p,1);
    return Surface(camera.vp * world, normalize((m * vec4f(n,0)).xyz), uv, tint, camera.sun * world, world.xyz, vec3f(1.0,0.5,0.0));
}

// Fullscreen triangle at the far plane. Recover the ray from the rigid
// view-projection rows, with translation excluded to keep the sky at infinity.
struct Sky {
    @builtin(position) clip: vec4f,
    @location(0) direction: vec3f,
}
@group(0) @binding(10) var environment: texture_cube<f32>;
@vertex fn skyVertex(@builtin(vertex_index) i: u32) -> Sky {
    let p = vec2f(f32((i << 1u) & 2u), f32(i & 2u)) * 2.0 - 1.0;
    let rows = transpose(camera.vp);
    let right = rows[0].xyz;
    let up = rows[1].xyz;
    let ray = rows[3].xyz + p.x * right / dot(right,right) + p.y * up / dot(up,up);
    return Sky(vec4f(p,1,1), ray);
}
@fragment fn skyFragment(in: Sky) -> @location(0) vec4f {
    return vec4f(textureSample(environment,filtering,in.direction).rgb, 1);
}

struct Glyph {
    @builtin(position) clip: vec4f,
    @location(0) tint: vec4f,
    @location(1) uv: vec2f,
    @location(2) @interpolate(flat) sdf: f32,
}
@vertex fn spriteVertex(@location(0) clip: vec4f, @location(1) tint: vec4f,
                        @location(2) uv: vec2f, @location(3) sdf: f32) -> Glyph {
    return Glyph(clip,tint,uv,sdf);
}
@fragment fn spriteFragment(in: Glyph) -> @location(0) vec4f {
    let sampleColor = textureSample(grid,filtering,in.uv);
    var color = sampleColor * in.tint;
    let width = max(fwidth(sampleColor.a)*0.5,0.5/255.0);
    if (in.sdf > 0.5) {
        let coverage = smoothstep(128.0/255.0-width,128.0/255.0+width,sampleColor.a);
        color = vec4f(in.tint.rgb,in.tint.a*coverage);
    }
    if (color.a <= 0) { discard; }
    return color;
}
