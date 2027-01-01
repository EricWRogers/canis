#include <unordered_map>
#include "EditorViewport.hpp"
#include <cstdlib>
#include <cstring>
#ifdef CANIS_XR_VULKAN
extern "C" uint32_t canis_xr_pass(bool, bool, const float *);
extern "C" bool canis_multiview_supported(WGPUDevice);
#endif
#include "EditorPostShader.hpp"
#include <algorithm>
#include <atomic>
#include <map>
#include <iostream>
#include <limits>
#include <stdexcept>
namespace Canis::WebGPU
{
namespace
{
constexpr char shader[] = R"WGSL(
struct LocalLight {
    positionRange:vec4f, colorIntensity:vec4f, directionOuter:vec4f, cone:vec4f,
}
struct Probe { position:vec4f, extent:vec4f, params:vec4f, sh:array<vec4f,9> }
struct Camera {
    vp:mat4x4f, eyeSpacing:vec4f, light:vec4f, sun:vec4f, ambient:vec4f,
    shadowVP:array<mat4x4f,3>,
    lightCount:u32, cascades:u32, shadowSize:u32, softness:f32,
    viewDepth:vec4f, ranges:vec4f, scale:vec4f,
    lights:array<LocalLight,32>,
    viewport:vec4f, probeInfo:vec4f, probes:array<Probe,6>,
    weather:vec4f, shadowChanges:array<vec4f,8>, history:vec4u, inverseProjection:mat4x4f, skyRay:mat4x4f, skyMix:vec4f, cloudMin:vec4f, cloudMax:vec4f, cloudWind:vec4f, cloudSun:vec4f,
    fog:vec4f, fogColor:vec4f, ground:vec4f, closeUp:vec4f,
}
@group(0) @binding(0) var<uniform> camera:Camera;
@group(0) @binding(1) var shadows:texture_depth_2d_array;
@group(0) @binding(2) var probeMaps:texture_cube_array<f32>;
@group(0) @binding(3) var probeSampler:sampler;
// One layout across all graphs in a frame, including the shadow pass.
fn sgVertexSample(slot:u32, uv:vec2f)->vec4f {
    switch slot {
        case 0u: { return textureSampleLevel(baseMap,baseSampler,uv,0.); }
        case 1u: { return textureSampleLevel(normalMap,normalSampler,uv,0.); }
        case 2u: { return textureSampleLevel(specularMap,specularSampler,uv,0.); }
        case 3u: { return textureSampleLevel(roughnessMap,roughnessSampler,uv,0.); }
        case 4u: { return textureSampleLevel(metalMap,metalSampler,uv,0.); }
        default: { return textureSampleLevel(glowMap,glowSampler,uv,0.); }
    }
}
struct Pose { position:vec3f, normal:vec3f }
fn deform(p:vec3f,normal:vec3f,vertexUV:vec2f,object:vec4f,x:vec3f,y:vec3f,z:vec3f)->Pose {
    let sgPosition=object.xyz;
    let sgWorldPos=vec4f(p,1);
    let sgWorldNormal=normalize(normal);
    let origin=p-mat3x3f(x,y,z)*sgPosition;
    let sgModel=mat4x4f(vec4f(x,0),vec4f(y,0),vec4f(z,0),vec4f(origin,1));
    let TIME=camera.viewport.z;
    let cameraPosition=camera.eyeSpacing.xyz;
    let ambientLightLinear=camera.ambient.xyz;
    // CANIS_VERTEX_CASES
    return Pose(p,normal);
}
@vertex fn shadow(@location(0) position:vec3f, @builtin(instance_index) layer:u32,
                  @location(4) uv:vec2f,@location(5) normal:vec3f,@location(9) object:vec4f,
                  @location(10) x:vec3f,@location(11) y:vec3f,@location(12) z:vec3f)->@builtin(position) vec4f {
    let pose=deform(position,normal,uv,object,x,y,z);
    let p = camera.shadowVP[layer] * vec4f(pose.position,1);
    return vec4f(p.xy,(p.z+p.w)*.5,p.w);
}
// Orthographic shadow maps use the same receiver-plane depth correction,
// cascade transition and distance fade as ShadowSamplingGLSL.hpp.
fn shadowUV(world:vec3f, layer:u32)->vec3f {
    let p = camera.shadowVP[layer] * vec4f(world,1);
    return p.xyz / p.w * vec3f(.5,-.5,.5) + .5;
}
// Derivatives must be uniform. Fit the receiver plane only for active cascades.
struct ShadowGradient { dx:vec3f, dy:vec3f }
fn gradientAt(p:vec3f)->ShadowGradient {
    return ShadowGradient(dpdx(p), dpdy(p));
}
fn planeSlope(dx:vec3f, dy:vec3f)->vec2f {
    let det = dx.x*dy.y - dx.y*dy.x;
    if (abs(det) <= .0001*length(dx.xy)*length(dy.xy)) { return vec2f(0); }
    return clamp(vec2f(dx.z*dy.y-dy.z*dx.y, dx.x*dy.z-dy.x*dx.z)/det,vec2f(-4),vec2f(4));
}
fn weights(t:f32)->vec3f {
    return vec3f(.5*(.5-t)*(.5-t),.75-t*t,.5*(.5+t)*(.5+t));
}
// Group taps by row. The receiver-plane correction and the nine comparisons
// match the scalar filter, with the center reused from the blocker search.
fn depthsAt(x:vec3i, y:i32, layer:i32)->vec3f {
    return vec3f(textureLoad(shadows,vec2i(x.x,y),layer,0),
                 textureLoad(shadows,vec2i(x.y,y),layer,0),
                 textureLoad(shadows,vec2i(x.z,y),layer,0));
}
fn filterMap(p:vec3f, slope:vec2f, layer:i32, scale:vec2f, biasTexels:f32)->f32 {
    if (any(p < vec3f(0)) || any(p >= vec3f(1))) { return 0.; }
    let size = f32(camera.shadowSize);
    let uv = p.xy*size;
    let center = floor(uv);
    let bias = biasTexels * scale.x / max(scale.y,.0001);
    let middle = p.z + dot(slope,(center+.5)/size-p.xy)
                 - textureLoad(shadows,vec2i(center),layer,0);
    var radius = 1.;
    if (camera.softness > 0. && scale.x > 0.) {
        let ratio = scale.y * camera.softness / scale.x;
        let search = .7071 * clamp(p.z * ratio,1.,4.);
        let lo = floor(uv-search);
        let hi = floor(uv+search);
        let x = vec4f(lo.x,hi.x,lo.x,hi.x);
        let y = vec4f(lo.yy,hi.yy);
        let d = vec4f(textureLoad(shadows,vec2i(lo),layer,0),
                      textureLoad(shadows,vec2i(vec2f(hi.x,lo.y)),layer,0),
                      textureLoad(shadows,vec2i(vec2f(lo.x,hi.y)),layer,0),
                      textureLoad(shadows,vec2i(hi),layer,0));
        let delta = p.z + (slope.x*((x+.5)/size-p.x)+slope.y*((y+.5)/size-p.y)) - d;
        let hit = (delta>vec4f(bias)) & (min(x,y)>=vec4f(0)) & (max(x,y)<vec4f(size));
        let t = select(vec4f(0),delta,hit);
        let total = t.x+t.y+t.z+t.w+select(0.,middle,middle>bias);
        let hits = dot(vec4f(1),select(vec4f(0),vec4f(1),hit))+select(0.,1.,middle>bias);
        radius = clamp(total * ratio / max(hits,1.),1.,4.);
    }
    let phase = fract(uv)-.5;
    let wx = weights(phase.x);
    let wy = weights(phase.y);
    let offsets = vec3f(-radius,0.,radius);
    let x = floor(uv.x+offsets);
    let y = floor(uv.y+offsets);
    let dx = slope.x*((x+.5)/size-p.x);
    let dy = slope.y*((y+.5)/size-p.y);
    let columns = vec3i(x);
    let top = p.z+(dx+dy.x)-depthsAt(columns,i32(y.x),layer);
    let bottom = p.z+(dx+dy.z)-depthsAt(columns,i32(y.z),layer);
    let left = p.z+(dx.x+dy.y)-textureLoad(shadows,vec2i(columns.x,i32(y.y)),layer,0);
    let right = p.z+(dx.z+dy.y)-textureLoad(shadows,vec2i(columns.z,i32(y.y)),layer,0);
    let valid = (x>=vec3f(0)) & (x<vec3f(size));
    let threshold = vec3f(bias);
    let wide = radius>1.;
    let a = select(vec3f(0),select(wx*wy.x,vec3f(1./9.),wide),valid & (top>threshold) & vec3<bool>(y.x>=0.));
    let b = select(vec3f(0),select(wx*wy.y,vec3f(1./9.),wide),valid & (vec3f(left,middle,right)>threshold));
    let c = select(vec3f(0),select(wx*wy.z,vec3f(1./9.),wide),valid & (bottom>threshold) & vec3<bool>(y.z<size));
    return a.x+a.y+a.z+b.x+b.y+b.z+c.x+c.y+c.z;
}
fn sunlight(world:vec3f, cosine:f32)->f32 {
    if (camera.cascades == 0u) { return 1.; }
    let farUV = shadowUV(world,0u);
    let nearUV = shadowUV(world,1u);
    let farSlope = gradientAt(farUV);
    let nearSlope = gradientAt(nearUV);
    return filteredSun(world,cosine,farUV,nearUV,farSlope,nearSlope);
}
fn filteredSun(world:vec3f,cosine:f32,farUV:vec3f,nearUV:vec3f,farSlope:ShadowGradient,nearSlope:ShadowGradient)->f32 {
    if (camera.cascades==0u) { return 1.; }
    let depth = dot(camera.viewDepth,vec4f(world,1));
    let range = camera.ranges;
    // A collarbone is smaller than a texel and would shade itself in blocks, so skin stands further off.
    let bias = .55 * select(clamp(.0008*(1.-cosine)/.0006,1.,3.),6.,skin.x>0.);
    var fade = 1.;
    if (range.w > 0.) { fade -= smoothstep(range.z,range.w,depth); }
    if (fade == 0.) { return 1.; }
    var nearWeight = 0.;
    var blocked = 0.;
    // People close to the camera have a map of their own. All maps look along the sun, so their slopes only differ in scale.
    var closeWeight = 0.;
    if (camera.cascades == 3u) {
        let at = shadowUV(world,2u);
        let edge = min(min(at.x,1.-at.x),min(at.y,1.-at.y));
        closeWeight = camera.closeUp.x*smoothstep(.002,.06,edge)*step(0.,at.z)*step(at.z,1.);
        if (closeWeight > 0.) {
            let ratio = vec3f(vec2f(camera.scale.z/camera.closeUp.y),camera.scale.w/camera.closeUp.z);
            // This map is narrow and deep. A triangle that the sun only grazes would reach through a whole neck.
            let steep = 4.*camera.closeUp.y*f32(camera.shadowSize)/camera.closeUp.z;
            let slope = clamp(planeSlope(nearSlope.dx*ratio,nearSlope.dy*ratio),vec2f(-steep),vec2f(steep));
            // The sun is a disc, so the edge of a shadow is some millimetres wide. Skin shows that and takes four
            // filters side by side. Hair and cloth hide it, and one is enough for them.
            if (skin.x > 0.) {
                let a = vec2f(1.6,.6)/f32(camera.shadowSize);
                let b = vec2f(-a.y,a.x);
                let sum = filterMap(at+vec3f(a,dot(slope,a)),slope,2,camera.closeUp.yz,bias)+filterMap(at-vec3f(a,dot(slope,a)),slope,2,camera.closeUp.yz,bias)
                         +filterMap(at+vec3f(b,dot(slope,b)),slope,2,camera.closeUp.yz,bias)+filterMap(at-vec3f(b,dot(slope,b)),slope,2,camera.closeUp.yz,bias);
                blocked = closeWeight*.25*sum;
            } else { blocked = closeWeight*filterMap(at,slope,2,camera.closeUp.yz,bias); }
        }
        if (closeWeight >= 1.) { return 1.-blocked*fade; }
    }
    var usual = 0.;
    if (camera.cascades >= 2u && depth < range.y && all(nearUV >= vec3f(0)) && all(nearUV < vec3f(1))) {
        nearWeight = 1.-smoothstep(range.x,range.y,depth);
        usual = nearWeight * filterMap(nearUV,planeSlope(nearSlope.dx,nearSlope.dy),1,camera.scale.zw,bias);
    }
    if (nearWeight < 1.) {
        usual += (1.-nearWeight)*filterMap(farUV,planeSlope(farSlope.dx,farSlope.dy),0,camera.scale.xy,bias);
    }
    blocked += (1.-closeWeight)*usual;
    return 1.-blocked*fade;
}
struct Vertex {
    @builtin(position) @invariant clip:vec4f,
    @location(0) world:vec3f,
    @location(1) color:vec3f,
    @location(2) @interpolate(flat) id:u32,
    @location(3) alpha:f32,
    @location(4) uv:vec2f,
    @location(5) normal:vec3f,
    @location(6) surface:vec4f,
    @location(7) glow:vec4f,
    @location(8) baked:vec4f,
    @location(9) object:vec4f,
    @location(10) @interpolate(flat) modelScale:vec2f,
    @location(11) @interpolate(flat) weatherSurface:f32,
}
fn project(world:vec3f) -> vec4f {
    let p = camera.vp * vec4f(world,1);
    return vec4f(p.xy, (p.z+p.w)*0.5, p.w);
}
@vertex fn model(@location(0) p:vec3f,@location(1) color:vec3f,@location(2) id:u32,@location(3) alpha:f32,
                 @location(4) uv:vec2f,@location(5) normal:vec3f,@location(6) surface:vec4f,
                 @location(7) glow:vec4f,@location(8) baked:vec4f,@location(9) object:vec4f,
                 @location(10) x:vec3f,@location(11) y:vec3f,@location(12) z:vec3f, @location(13) weather:f32)->Vertex{
    let pose=deform(p,normal,uv,object,x,y,z);
    var clip = project(pose.position);
    // Line lists have no hardware depth bias. IDs start at one for meshes.
    if (id == 0u) { clip.z -= 0.00001 * clip.w; }
    return Vertex(clip,pose.position,color,id,alpha,uv,pose.normal,surface,glow,baked,object,vec2f(length(x),length(y)),weather);
}
struct Result { @location(0) color:vec4f, @location(1) id:u32 }
@group(1) @binding(0) var skyA:texture_cube<f32>;
@group(1) @binding(1) var skyB:texture_cube<f32>;
@group(1) @binding(2) var skySampler:sampler;
@group(1) @binding(3) var cloudVolume:texture_3d<f32>;
@group(1) @binding(4) var cloudSampler:sampler;
struct SkyVertex { @builtin(position) clip:vec4f, @location(0) ray:vec3f }
@vertex fn skyVertex(@builtin(vertex_index) i:u32)->SkyVertex {
    let p = vec2f(f32((i<<1u)&2u), f32(i&2u))*2.-1.;
    let clip = vec4f(p,1.,1.);
    return SkyVertex(clip,(camera.skyRay*clip).xyz);
}
fn cloudShape(world:vec3f)->f32 {
    let p = (world-camera.cloudMin.xyz)/(camera.cloudMax.xyz-camera.cloudMin.xyz);
    let edge = min(p.xz,1.-p.xz);
    let taper = smoothstep(0.,.09,p.y)*(1.-smoothstep(.72,1.,p.y))*smoothstep(0.,.09,min(edge.x,edge.y));
    if (taper <= 0.) { return 0.; }
    let uv = (world-vec3f(camera.cloudWind.x,0.,camera.cloudWind.y))*camera.cloudMin.w;
    let noise = textureSampleLevel(cloudVolume,cloudSampler,uv,0.).rg;
    let high = textureSampleLevel(cloudVolume,cloudSampler,uv*2.+vec3f(.137,.371,.719),0.).r;
    let shape = mix(noise.r,high,.28)-.08*smoothstep(.12,.94,p.y);
    let threshold = .66-.30*camera.cloudWind.z;
    let body = smoothstep(threshold-.035,threshold+.09,shape);
    return max(body-(1.-noise.g)*.13*(1.-body),0.)*taper*camera.cloudWind.w;
}
fn clouds(background:vec3f,ray:vec3f,pixel:vec2f)->vec3f {
    let safe = select(vec3f(-1),vec3f(1),ray>=vec3f(0))*max(abs(ray),vec3f(.00001));
    let first = (camera.cloudMin.xyz-camera.eyeSpacing.xyz)/safe;
    let last = (camera.cloudMax.xyz-camera.eyeSpacing.xyz)/safe;
    let low = min(first,last);
    let high = max(first,last);
    let enter = max(0.,max(low.x,max(low.y,low.z)));
    let leave = min(4000.,min(high.x,min(high.y,high.z)));
    if (leave<=enter) { return background; }
    let thickness = camera.cloudMax.y-camera.cloudMin.y;
    let count = clamp(i32(ceil(camera.skyMix.w*sqrt(max((leave-enter)/thickness,1.)))),8,64);
    let stepSize = (leave-enter)/f32(count);
    let sun = -camera.light.xyz;
    let phase = .45+1.8*pow(max(dot(ray,sun),0.),12.);
    let jitter = .18+.64*fract(52.9829189*fract(dot(pixel,vec2f(.06711056,.00583715))));
    var transmission = 1.;
    var scattering = vec3f(0);
    for (var i=0; i<count && transmission>.012; i++) {
        let point = camera.eyeSpacing.xyz+ray*(enter+(f32(i)+jitter)*stepSize);
        let density = cloudShape(point);
        if (density < .001) { continue; }
        var shadowDepth = 0.;
        let stride = thickness*.23;
        for (var s=1; s<=3; s++) { shadowDepth+=cloudShape(point+sun*(f32(s)*stride))*stride; }
        let h = saturate((point.y-camera.cloudMin.y)/thickness);
        let ao = .35+.65*exp(-density*thickness*camera.cloudMax.w*.5);
        let incident = max(camera.ambient.xyz,vec3f(.008,.012,.02))*(.35+.8*h)*ao+
            camera.cloudSun.xyz*exp(-shadowDepth*camera.cloudMax.w)*(.24+.64*phase);
        let opacity = 1.-exp(-density*camera.cloudMax.w*stepSize);
        scattering+=transmission*opacity*incident;
        transmission*=1.-opacity;
    }
    return background*transmission+scattering;
}
@fragment fn skyColor(v:SkyVertex)->Result {
    let ray = normalize(v.ray);
    let a = pow(textureSampleLevel(skyA,skySampler,ray,0.).rgb,vec3f(2.2))*camera.skyMix.x;
    let b = pow(textureSampleLevel(skyB,skySampler,ray,0.).rgb,vec3f(2.2))*camera.skyMix.y;
    var radiance = mix(a,b,camera.skyMix.z);
    if (camera.skyMix.w>0.) {
        radiance = clouds(radiance,ray,vec2f(v.clip.x,camera.cloudSun.w-v.clip.y));
    }
    if (camera.viewport.w > 0.) { return Result(vec4f(radiance,1.),0u); }
    return Result(vec4f(pow(max(radiance,vec3f(0)),vec3f(1./2.2)),1.),0u);
}
// Same light modes as CanisDirectLightVisible in DirectLightingGLSL.hpp.
fn directVisible(mode:f32, baked:bool)->bool {
    return mode == 0. || (mode == 1. && !baked);
}
fn localLighting(v:Vertex,normal:vec3f,view:vec3f,base:vec3f,params:vec3f,materials:bool)->vec3f {
    var lit = vec3f(0.);
    for (var i=0u; i<camera.lightCount; i++) {
        let light = camera.lights[i];
        // Mixed lights are already present in baked irradiance.
        if (materials && !directVisible(light.cone.y, v.baked.w > .5)) { continue; }
        let delta = light.positionRange.xyz - v.world;
        let dist = length(delta);
        let dir = delta / max(dist,.0001);
        var weight = 1.;
        if (light.positionRange.w > .0001) {
            let falloff = saturate(1. - dist/light.positionRange.w);
            weight = falloff*falloff;
        }
        let outer = light.directionOuter.w;
        if (outer >= 0.) {
            weight *= smoothstep(outer,max(outer+.0001,light.cone.x),dot(light.directionOuter.xyz,-dir));
        }
        var reflected = base * max(dot(normal,dir),0.);
        if (materials) { reflected = contribution(normal,view,dir,params,base); }
        lit += reflected * light.colorIntensity.rgb * light.colorIntensity.w * weight;
    }
    return lit;
}
@group(1) @binding(0) var baseMap:texture_2d<f32>;
@group(1) @binding(1) var baseSampler:sampler;
@group(1) @binding(2) var normalMap:texture_2d<f32>;
@group(1) @binding(3) var normalSampler:sampler;
@group(1) @binding(4) var specularMap:texture_2d<f32>;
@group(1) @binding(5) var specularSampler:sampler;
@group(1) @binding(6) var roughnessMap:texture_2d<f32>;
@group(1) @binding(7) var roughnessSampler:sampler;
@group(1) @binding(8) var metalMap:texture_2d<f32>;
@group(1) @binding(9) var metalSampler:sampler;
@group(1) @binding(10) var glowMap:texture_2d<f32>;
@group(1) @binding(11) var glowSampler:sampler;

)WGSL"
#include "EditorSurface.wgsl.inl"
R"WGSL(
fn mappedNormal(v:Vertex,uvOverride:vec2f)->vec3f {
    let dx = dpdx(v.world);
    let dy = dpdy(v.world);
    let a = dpdx(uvOverride);
    let b = dpdy(uvOverride);
    let sampled = textureSample(normalMap,normalSampler,uvOverride).xyz*2.-1.;
    var n = normalize(cross(dy,dx));
    if (dot(v.normal,v.normal) > .000001) { n = normalize(v.normal); }
    let det = a.x*b.y-a.y*b.x;
    if (abs(det) < .00000001 || v.glow.w == 0.) { return n; }
    var tangent = (dx*b.y-dy*a.y)/det;
    tangent -= n*dot(n,tangent);
    if (dot(tangent,tangent) < .000001) { return n; }
    tangent = normalize(tangent);
    let bitangent = (dy*a.x-dx*b.x)/det;
    let bit = cross(n,tangent)*select(1.,-1.,dot(cross(n,tangent),bitangent)<0.);
    return normalize(mat3x3f(tangent,bit,n)*vec3f(sampled.xy*v.glow.w,sampled.z));
}
)WGSL"
#include "Tissue.wgsl.inl"
R"WGSL(
fn contribution(n:vec3f, view:vec3f, dir:vec3f, params:vec3f, base:vec3f)->vec3f {
    if (skin.x > 0.) { return skinContribution(n,view,dir,base); }
    if (isHair) { return hairLight(base,n,dir,view,partRough); }
    if (partRough > 0.) { return partContribution(n,view,dir,base); }
    let diffuse = max(dot(n,dir),0.)*(1.-.4*params.x);
    let shine = pow(max(dot(n,normalize(view+dir)),0.),32.);
    return base*diffuse*mix(1.,.65,params.z) + vec3f(params.y*shine*(1.-.5*params.x));
}
fn canisLit(input:Vertex,uvOverride:vec2f,packedAO:bool)->vec4f {
    let v=input;
    let texel = textureSample(baseMap,baseSampler,uvOverride);
    var base = pow(max(texel.rgb*v.color,vec3f(0)),vec3f(2.2));
    var n = mappedNormal(v,uvOverride);
    let worldX = dpdx(v.world); let worldY = dpdy(v.world);
    let uvX = dpdx(uvOverride); let uvY = dpdy(uvOverride); let acrossHair = fwidth(v.alpha);
    let packed = textureSample(roughnessMap,roughnessSampler,uvOverride);
    let roughness = packed[u32(round(v.surface.w))];
    let gloss = packed.g;
    let ao = select(1.,packed.a,packedAO);
    let spec = textureSample(specularMap,specularSampler,uvOverride).r;
    let metal = textureSample(metalMap,metalSampler,uvOverride).r;
    var params = saturate(v.surface.xyz*vec3f(roughness,spec,metal));
    let emission = v.glow.xyz*pow(textureSample(glowMap,glowSampler,uvOverride).rgb,vec3f(2.2));
    // Painted terrain uses the six material slots for weights and four
    // independently filtered layer textures. The fourth weight is not opacity.
    if (v.object.w < -15.) {
        let packed = u32(round(-v.object.w))-16u;
        skin = vec4f(f32(packed&15u),f32((packed>>4u)&15u),f32((packed>>8u)&15u),f32((packed>>12u)&15u))/15.;
        skinFilm = select(n,normalize(v.normal),dot(v.normal,v.normal)>.000001);
        // The factor and the paint on the points are linear in glTF, and skin shows any error in them.
        base = pow(max(texel.rgb,vec3f(0)),vec3f(2.2))*max(v.color,vec3f(0));
        base = pow(base,vec3f(1.+.22*skin.w));
        skinOil = oilOf(gloss);
        skinBare = bareOf(base);
    } else if (v.object.w < -10.) {
        base = pow(max(texel.rgb,vec3f(0)),vec3f(2.2))*max(v.color,vec3f(0));
        partRough = max(packed.g,.01);
        if (v.object.w < -12.5) {
            hairSurface(uvOverride,v.alpha,normalize(camera.eyeSpacing.xyz-v.world),worldX,worldY,uvX,uvY,acrossHair,&base,&n);
        }
    } else if (v.object.w < -.5) {
        let uv = uvOverride;
        let a = textureSample(normalMap,normalSampler,uv).rgb;
        let b = textureSample(specularMap,specularSampler,uv).rgb;
        let c = textureSample(roughnessMap,roughnessSampler,uv).rgb;
        let d = textureSample(metalMap,metalSampler,uv).rgb;
        let sum = dot(texel,vec4f(1));
        let weights = select(vec4f(1,0,0,0),texel/max(sum,.0001),sum>.0001);
        base = pow(max((a*weights.x+b*weights.y+c*weights.z+d*weights.w)*v.color,vec3f(0)),vec3f(2.2));
        params = saturate(v.surface.xyz);
    }

    let farUV=shadowUV(v.world,0u);
    let nearUV=shadowUV(v.world,1u);
    return lightSurface(v,texel,base,n,params,emission,ao,farUV,nearUV,gradientAt(farUV),gradientAt(nearUV));
}
// Only the standalone albedo pipeline needs these optional snapshots.
@group(0) @binding(6) var oldLight:texture_2d<f32>;

fn outsideChange(uv:vec2f, rect:vec4f)->bool {
    return any(uv<rect.xy) || any(uv>rect.zw);
}
fn finishLit(v:Vertex,texel:vec4f,face:vec3f,farUV:vec3f,nearUV:vec3f,farSlope:ShadowGradient,nearSlope:ShadowGradient)->vec4f {
    let base = pow(max(texel.rgb*v.color,vec3f(0)),vec3f(2.2));
    let n = select(face,normalize(v.normal),dot(v.normal,v.normal)>.000001);
    return lightSurface(v,texel,base,n,saturate(v.surface.xyz),v.glow.xyz,1.,farUV,nearUV,farSlope,nearSlope);
}
override canisSunOnly:bool = false;
fn lightSurface(v:Vertex,texel:vec4f,initialBase:vec3f,initialNormal:vec3f,initialParams:vec3f,emission:vec3f,ao:f32,
                farUV:vec3f,nearUV:vec3f,farSlope:ShadowGradient,nearSlope:ShadowGradient)->vec4f {
    var base=initialBase;
    var n=initialNormal;
    var params=initialParams;
    let view=normalize(camera.eyeSpacing.xyz-v.world);
    let sun= -camera.light.xyz;
    let baked = v.baked.w > .5;
    let indirect = select(camera.ambient.xyz, max(v.baked.rgb,vec3f(0)), baked);
    if (v.weatherSurface>.5 && camera.weather.x>=0.) {
        let up = normalize(v.normal);
        let p = v.world.xz;
        let patchiness = smoothstep(-.65,.75,sin(p.x*.57+sin(p.y*.39))*cos(p.y*.61));
        let exposure = mix(.42,.78+.22*patchiness,smoothstep(.15,.85,up.y))*smoothstep(-.60,.05,up.y);
        let wet = saturate(camera.weather.x)*exposure;
        n = normalize(mix(n,up,wet*.65));
        params.x = mix(max(params.x,camera.weather.y),camera.weather.z,wet);
        if (partRough > 0.) { partRough = mix(max(partRough,camera.weather.y),camera.weather.z,wet); }
        base *= 1.-camera.weather.w*wet;
    }
    let below = select(camera.ground.xyz*(.5-.5*n.y), vec3f(0), baked);
    var lit = base*(indirect+below)*ao + emission;
    if (skin.x > 0.) { lit += (indirect+below)*ao*skinSheen(skinFilm,view); }
    if (isHair) { lit = hairSky(base,view,partRough)*(indirect+below)*ao + emission; }
    if (directVisible(camera.sun.w, baked)) {
        // Test both lobes. A surface facing away from the sun can still have a highlight.
        let direct = contribution(n,view,sun,params,base)*camera.sun.xyz;
        if (any(direct != vec3f(0))) {
            let seen = filteredSun(v.world,dot(n,sun),farUV,nearUV,farSlope,nearSlope);
            if (skin.x > 0.) { lit += direct*tissueShadow(seen,tissueReach(base,skin.x)); }
            else if (isHair) { lit += direct*mix(seen,1.,.28*hairLock); } // light leaks between hairs
            else { lit += direct*seen; }
        }
    }
    if (!canisSunOnly) {
        lit += localLighting(v,n,view,base,params,true);
        lit += CanisProbeLighting(v.world,n,view,base,params.x,mix(vec3f(.04*params.y),base,params.z),1.-params.z)*ao;
    }
    var alpha = v.alpha*select(texel.a,1.,v.object.w < -.5 && v.object.w > -10.);
    if (isHair) { alpha = hairPart; }

    if (camera.viewport.w > 0.) { return vec4f(lit,alpha); }
    let mapped = saturate((lit*(2.51*lit+.03))/(lit*(2.43*lit+.59)+.14));
    return vec4f(pow(mapped,vec3f(1./2.2)),alpha);
}
@fragment fn depthOnly()->Result { return Result(vec4f(0),0u); }
@fragment fn freshShade(v:Vertex)->Result {
    let farUV=shadowUV(v.world,0u);
    let nearUV=shadowUV(v.world,1u);
    let face=normalize(cross(dpdy(v.world),dpdx(v.world)));
    let texel=textureSample(baseMap,baseSampler,v.uv);
    let color=finishLit(v,texel,face,farUV,nearUV,gradientAt(farUV),gradientAt(nearUV));
    return Result(vec4f(color.rgb,saturate(color.a)),v.id);
}
@fragment fn solidShade(v:Vertex)->Result {
    let farUV=shadowUV(v.world,0u);
    let nearUV=shadowUV(v.world,1u);
    // Derivatives must be uniform. Defer plane fitting and normalization
    // until we know the fragment actually needs fresh lighting.
    let farSlope=gradientAt(farUV);
    let nearSlope=gradientAt(nearUV);
    let u=dpdx(v.uv);
    let t=dpdy(v.uv);
    let worldDx=dpdx(v.world);
    let worldDy=dpdy(v.world);
    if (v.id!=0u && camera.history.x>0u) {
        let pixel=vec2i(v.clip.xy);
        let cached=textureLoad(oldLight,pixel,0);
        let winner=u32(cached.a);
        if (winner==v.id) {
            // Match filteredSun's cascade selection. Keep old and new
            // caster footprints separate so movement leaves no stale shadow.
            let depth=dot(camera.viewDepth,vec4f(v.world,1));
            let near=camera.cascades>=2u && depth<camera.ranges.y &&
                     all(nearUV>=vec3f(0)) && all(nearUV<vec3f(1));
            let far=camera.cascades!=0u && (!near || depth>camera.ranges.x);
            if ((!far || (outsideChange(farUV.xy,camera.shadowChanges[0]) &&
                          outsideChange(farUV.xy,camera.shadowChanges[2]) &&
                          outsideChange(farUV.xy,camera.shadowChanges[4]) &&
                          outsideChange(farUV.xy,camera.shadowChanges[6]))) &&
                (!near || (outsideChange(nearUV.xy,camera.shadowChanges[1]) &&
                           outsideChange(nearUV.xy,camera.shadowChanges[3]) &&
                          outsideChange(nearUV.xy,camera.shadowChanges[5]) &&
                          outsideChange(nearUV.xy,camera.shadowChanges[7])))) {
                return Result(vec4f(cached.rgb,1.),v.id);
            }
        } else if (winner>0u && winner<=96u &&
                   (camera.history.yzw[(winner-1u)>>5u] & (1u<<((winner-1u)&31u)))!=0u) {
            // The unchanged nearer surface will win the depth test again.
            return Result(vec4f(0),v.id);
        }
    }
    let face=normalize(cross(worldDy,worldDx));
    let texel=textureSampleGrad(baseMap,baseSampler,v.uv,u,t);
    let color = finishLit(v,texel,face,farUV,nearUV,farSlope,nearSlope);
    return Result(vec4f(color.rgb,saturate(color.a)),v.id);
}
// The distance fog pass has run before blended things, so they bring their own.
override canisBlended:bool = false;
fn hazed(rgb:vec3f,at:vec3f)->vec3f {
    if (!canisBlended || camera.fog.y<=0.) { return rgb; }
    let eye=camera.eyeSpacing.xyz;
    let dist=length(at-eye);
    if (dist<=camera.fog.x) { return rgb; }
    let start=mix(eye.y,at.y,min(1.,camera.fog.x/max(dist,.001)));
    var thick=0.;
    for (var i=0; i<4; i++) {
        thick+=exp(-max(0.,mix(start,at.y,(f32(i)+.5)/4.)-camera.fog.z)*camera.fog.w);
    }
    return mix(rgb,camera.fogColor.rgb,min(camera.fogColor.w,1.-exp(-camera.fog.y*(dist-camera.fog.x)*thick/4.)));
}
// The target takes a part of a pixel, by alpha. Only hair asks for that: everything else stays whole.
override canisSmooth:bool = false;
@fragment fn materialShade(v:Vertex)->Result {
    var color = surface(v);
    if (isHair && !canisSmooth) { color.a = step(.5,color.a); }
    if (color.a<=0.) {discard;}
    if (canisSmooth && !isHair) { color.a = 1.; }
    return Result(vec4f(hazed(color.rgb,v.world),saturate(color.a)),v.id);
}
@fragment fn shade(v:Vertex)->Result{
    let normal = normalize(cross(dpdy(v.world),dpdx(v.world)));
    let view = normalize(camera.eyeSpacing.xyz-v.world);
    let sun = -camera.light.xyz;
    let diffuse = max(dot(normal,sun),0.);
    let spec = pow(max(dot(normal,normalize(view+sun)),0.),32.) * 0.08;
    var lit = v.color * camera.ambient.xyz + (v.color * diffuse + spec) * camera.sun.xyz * sunlight(v.world,dot(normal,sun));
    lit += localLighting(v,normal,view,v.color,vec3f(0),false);
    if (v.alpha <= 0.) { discard; }
    return Result(vec4f(select(hazed(lit,v.world), normal*0.5+0.5, camera.light.w>0.5),v.alpha),v.id);
}
@fragment fn lineColor(v:Vertex)->Result{
    return Result(vec4f(v.color,v.alpha),0u);
}
fn radius()->f32 {return max(64.,abs(camera.eyeSpacing.y)*12.);}
@vertex fn plane(@builtin(vertex_index) i:u32)->Vertex{
    let corner = vec2f(f32(i & 1u),f32((i>>1u)&1u));
    let xz = camera.eyeSpacing.xz + (corner*2.-1.)*radius();
    let p=vec3f(xz.x,0,xz.y);
    return Vertex(project(p),p,vec3f(0),0u,1.,vec2f(0),vec3f(0),vec4f(0),vec4f(0),vec4f(0),vec4f(0),vec2f(1),0.);
}
fn lines(world:vec2f,w:vec2f,step:f32)->f32{
    let cell=abs(fract(world/step+0.5)-0.5);
    let coverage=(1.-smoothstep(vec2f(0),vec2f(1.05),cell*step/w))*
                 (1.-smoothstep(vec2f(0.06),vec2f(0.23),w/step));
    return max(coverage.x,coverage.y);
}
@fragment fn ground(v:Vertex)->Result{
    let world=v.world.xz;
    let w=max(fwidth(world),vec2f(0.000001));
    let s=camera.eyeSpacing.w;
    let a=max(0.16*lines(world,w,s),max(0.32*lines(world,w,s*10.),0.38*lines(world,w,s*100.)));
    let axis=1.-smoothstep(vec2f(0.15),vec2f(1.4),abs(world)/w);
    let base=mix(vec3f(0.48,0.55,0.65),vec3f(0.85,0.19,0.15),axis.y);
    let tint=mix(base,vec3f(0.16,0.42,0.95),axis.x);
    let fade=1.-smoothstep(0.25,1.,length(world-camera.eyeSpacing.xz)/radius());
    return Result(vec4f(tint,max(a,0.76*max(axis.x,axis.y))*fade),0u);
}
)WGSL";
}
MaterialImage::~MaterialImage()
{
    if (sampler) wgpuSamplerRelease(sampler);
    if (view) wgpuTextureViewRelease(view);
}

std::shared_ptr<MaterialImage> uploadMaterialImage(WGPUDevice device, unsigned width, unsigned height,
                                                   const uint8_t *rgba, ImageSettings settings)
{
    if (!device || !width || !height || !rgba || width > 8192 || height > 8192) return {};
    auto image = std::make_shared<MaterialImage>();
    image->device = device;
    for (size_t a = 3; a < size_t(width) * height * 4; a += 4)
        if (rgba[a] != 255) { image->translucent = true; break; }

    WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.format = WGPUTextureFormat_RGBA8Unorm;
    desc.size = {width, height, 1};
    desc.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    desc.mipLevelCount = 1;
    if (settings.mips)
        for (auto n = std::max(width, height); n > 1; n /= 2) ++desc.mipLevelCount;
    auto texture = wgpuDeviceCreateTexture(device, &desc);
    auto queue = wgpuDeviceGetQueue(device);
    std::vector<uint8_t> mip;
    for (unsigned level = 0; level < desc.mipLevelCount; ++level)
    {
        WGPUTexelCopyTextureInfo dest = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        dest.texture = texture;
        dest.mipLevel = level;
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.bytesPerRow = width * 4;
        layout.rowsPerImage = height;
        WGPUExtent3D size{width, height, 1};
        wgpuQueueWriteTexture(queue, &dest, rgba, size_t(width) * height * 4, &layout, &size);
        if (level + 1 == desc.mipLevelCount) break;

        // Include the final row and column even for odd-size source images.
        const unsigned w = std::max(1u, width / 2), h = std::max(1u, height / 2);
        std::vector<uint8_t> next(size_t(w) * h * 4);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x)
            {
                unsigned sum[4]{}, count = 0;
                for (unsigned j = y * height / h; j < (y + 1) * height / h; ++j)
                    for (unsigned i = x * width / w; i < (x + 1) * width / w; ++i)
                    {
                        for (int c = 0; c < 4; ++c) sum[c] += rgba[(j * width + i) * 4 + c];
                        ++count;
                    }
                for (int c = 0; c < 4; ++c)
                    next[(y * w + x) * 4 + c] = uint8_t((sum[c] + count / 2) / count);
            }
        mip.swap(next);
        rgba = mip.data();
        width = w;
        height = h;
    }
    wgpuQueueRelease(queue);
    image->view = wgpuTextureCreateView(texture, nullptr);
    wgpuTextureRelease(texture);
    auto address = [](Address wrap) {
        return wrap == Address::Mirror ? WGPUAddressMode_MirrorRepeat :
               wrap == Address::Clamp ? WGPUAddressMode_ClampToEdge : WGPUAddressMode_Repeat;
    };
    WGPUSamplerDescriptor sampler = WGPU_SAMPLER_DESCRIPTOR_INIT;
    sampler.addressModeU = address(settings.u);
    sampler.addressModeV = address(settings.v);
    sampler.minFilter = settings.filter == Filter::Point ? WGPUFilterMode_Nearest : WGPUFilterMode_Linear;
    sampler.magFilter = settings.filter == Filter::Bilinear || settings.filter == Filter::Trilinear
        ? WGPUFilterMode_Linear : WGPUFilterMode_Nearest;
    sampler.mipmapFilter = settings.filter == Filter::Trilinear ? WGPUMipmapFilterMode_Linear : WGPUMipmapFilterMode_Nearest;
    image->sampler = wgpuDeviceCreateSampler(device, &sampler);
    return image;
}

static std::shared_ptr<MaterialImage> uploadEnvironment(WGPUDevice device, unsigned side,
                                                       const uint8_t *data, bool cube)
{
    if (!device || !data || !side || side > 8192) return {};
    WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.format = cube ? WGPUTextureFormat_RGBA8Unorm : WGPUTextureFormat_RG8Unorm;
    desc.dimension = cube ? WGPUTextureDimension_2D : WGPUTextureDimension_3D;
    desc.size = {side, side, cube ? 6u : side};
    desc.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    auto texture = wgpuDeviceCreateTexture(device, &desc);
    WGPUTexelCopyTextureInfo dest = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    dest.texture = texture;
    WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow = side * (cube ? 4 : 2);
    layout.rowsPerImage = side;
    auto queue = wgpuDeviceGetQueue(device);
    wgpuQueueWriteTexture(queue, &dest, data, size_t(layout.bytesPerRow) * side * desc.size.depthOrArrayLayers,
                          &layout, &desc.size);
    wgpuQueueRelease(queue);
    auto image = std::make_shared<MaterialImage>();
    image->device = device;
    WGPUTextureViewDescriptor view = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    view.dimension = cube ? WGPUTextureViewDimension_Cube : WGPUTextureViewDimension_3D;
    image->view = wgpuTextureCreateView(texture, &view);
    wgpuTextureRelease(texture);
    WGPUSamplerDescriptor sampler = WGPU_SAMPLER_DESCRIPTOR_INIT;
    sampler.magFilter = sampler.minFilter = WGPUFilterMode_Linear;
    sampler.addressModeU = sampler.addressModeV = sampler.addressModeW =
        cube ? WGPUAddressMode_ClampToEdge : WGPUAddressMode_Repeat;
    image->sampler = wgpuDeviceCreateSampler(device, &sampler);
    return image;
}

std::shared_ptr<MaterialImage> uploadSky(WGPUDevice device, unsigned side, const uint8_t *rgba)
{
    return uploadEnvironment(device, side, rgba, true);
}

std::shared_ptr<MaterialImage> uploadProbes(WGPUDevice device, unsigned count, const uint16_t *mips)
{
    WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.format = WGPUTextureFormat_RGBA16Float;
    desc.dimension = WGPUTextureDimension_2D;
    unsigned side = mips ? 64 : 1;
    desc.size = {side,side,6*count};
    desc.mipLevelCount = mips ? 7 : 1;
    desc.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    auto texture = wgpuDeviceCreateTexture(device,&desc);
    auto queue = wgpuDeviceGetQueue(device);
    for (unsigned level=0; mips && level<7; ++level,side/=2)
    {
        WGPUTexelCopyTextureInfo dest = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        dest.texture = texture;
        dest.mipLevel = level;
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.bytesPerRow = side*8;
        layout.rowsPerImage = side;
        WGPUExtent3D size{side,side,6*count};
        const size_t words = size_t(side)*side*6*count*4;
        wgpuQueueWriteTexture(queue,&dest,mips,words*2,&layout,&size);
        mips += words;
    }
    wgpuQueueRelease(queue);
    auto image = std::make_shared<MaterialImage>();
    image->device = device;
    WGPUTextureViewDescriptor view = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    view.dimension = WGPUTextureViewDimension_CubeArray;
    image->view = wgpuTextureCreateView(texture,&view);
    wgpuTextureRelease(texture);
    WGPUSamplerDescriptor sampler = WGPU_SAMPLER_DESCRIPTOR_INIT;
    sampler.magFilter = sampler.minFilter = WGPUFilterMode_Linear;
    sampler.mipmapFilter = WGPUMipmapFilterMode_Linear;
    image->sampler = wgpuDeviceCreateSampler(device,&sampler);
    return image;
}

void EditorViewport::drawSky(WGPURenderPassEncoder pass, const ViewportFrame &frame)
{
    const uint8_t zero[24]{};
    if (!blackSky) blackSky = uploadSky(device, 1, zero);
    auto &volume = frame.cloudNoise ? noise : emptyNoise;
    if (!volume)
        volume = frame.cloudNoise ? uploadEnvironment(device, 64, frame.cloudNoise, false)
                                  : uploadEnvironment(device, 1, zero, false);
    const auto &a = frame.sky ? frame.sky : blackSky;
    const auto &b = frame.targetSky ? frame.targetSky : blackSky;
    WGPUBindGroupEntry entries[5]{};
    for (unsigned i = 0; i < 5; ++i) entries[i].binding = i;
    entries[0].textureView = a->view;
    entries[1].textureView = b->view;
    entries[2].sampler = a->sampler;
    entries[3].textureView = volume->view;
    entries[4].sampler = volume->sampler;
    WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    desc.layout = wgpuRenderPipelineGetBindGroupLayout(pipelines[Sky], 1);
    desc.entryCount = 5;
    desc.entries = entries;
    auto group = wgpuDeviceCreateBindGroup(device, &desc);
    wgpuBindGroupLayoutRelease(desc.layout);
    wgpuRenderPassEncoderSetPipeline(pass, pipelines[Sky]);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, groups[Sky], 0, nullptr);
    wgpuRenderPassEncoderSetBindGroup(pass, 1, group, 0, nullptr);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
    wgpuBindGroupRelease(group);
}

void EditorViewport::init(WGPUDevice d)
{
    device = d;
    queue = wgpuDeviceGetQueue(device);
    WGPUBufferDescriptor b = WGPU_BUFFER_DESCRIPTOR_INIT;
    b.size = sizeof(ViewportCamera) * (multiview ? 2 : 1);
    b.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    uniform = wgpuDeviceCreateBuffer(device, &b);
}

static bool finishShaderValidation(WGPUDevice device)
{
    // A bad sidecar must fail this view without triggering the fatal uncaptured-error handler.
    std::atomic<int> status{0};
    WGPUPopErrorScopeCallbackInfo cb = WGPU_POP_ERROR_SCOPE_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowSpontaneous;
    cb.userdata1 = &status;
    cb.callback = [](WGPUPopErrorScopeStatus result, WGPUErrorType type, WGPUStringView msg, void *ptr, void *) {
        const bool ok = result == WGPUPopErrorScopeStatus_Success && type == WGPUErrorType_NoError;
        if (!ok && msg.data) std::cerr << "WebGPU surface: " << std::string_view(msg.data,msg.length) << std::endl;
        static_cast<std::atomic<int> *>(ptr)->store(ok ? 1 : -1);
    };
    wgpuDevicePopErrorScope(device,cb);
    while (!status.load()) wgpuDevicePoll(device,true,nullptr);
    return status.load() == 1;
}

#include "ResidentMesh.inl"
#include "LightingHistory.inl"

bool EditorViewport::buildPipelines(const std::vector<std::string> &sources)
{
    std::string code = shader, cases;
    std::string deformations;
    constexpr std::string_view separator = "\n// CANIS_VERTEX_STAGE\n";
    for (size_t i=0; i<sources.size(); ++i)
    {
        const auto split = sources[i].find(separator);
        const auto test = " == " + std::to_string(i+1) + ".) {\n";
        cases += "if (round(v.object.w)" + test + sources[i].substr(0,split) + "\n}\n";
        if (split != std::string::npos)
            deformations += "if (round(object.w)" + test + sources[i].substr(split+separator.size()) + "\n}\n";
    }
    vertexTextures = deformations.find("sgVertexSample(") != std::string::npos;
    // Grid lines and untextured inspection passes have no material bind group.
    const auto start = code.find("@vertex fn model(");
    auto plain = code.substr(start, code.find("struct Result", start)-start);
    plain.replace(plain.find("fn model("),9,"fn plain(");
    constexpr std::string_view call = "deform(p,normal,uv,object,x,y,z)";
    plain.replace(plain.find(call),call.size(),"Pose(p,normal)");
    code.insert(start,plain);
    if (resident) useResidentShaders(code);
    code.insert(code.find("// CANIS_VERTEX_CASES"), deformations);
    needsColor = cases.find("sgSceneColor(") != std::string::npos;
    needsDepth = cases.find("sgSceneDepthDifference(") != std::string::npos;
    code.insert(code.find("// CANIS_SURFACE_CASES"), cases);
    if (multiview)
    {
        // Include graph-generated expressions in camera selection. The shadow
        // entry uses camera zero because both eyes share the light-space fit.
        const std::string declaration = "var<uniform> camera:Camera;";
        code.replace(code.find(declaration), declaration.size(),
                     "var<uniform> cameras:array<Camera,2>; var<private> eyeIndex:u32;");
        for (size_t i = 0; (i = code.find("camera.", i)) != std::string::npos; )
            code.replace(i, 7, "cameras[eyeIndex].");
        for (auto name : {"prime", "model", "plain", "skyVertex", "skyColor", "freshShade", "solidShade", "materialShade", "shade", "lineColor", "plane", "ground"})
        {
            const std::string entry = std::string("fn ") + name + "(";
            const auto start = code.find(entry);
            if (!resident && entry == "fn prime(") continue; // Only resident meshes have a depth prepass.
            if (start == std::string::npos) return false;
            code.insert(start + entry.size(), "@builtin(view_index) eyeId:u32,");
            code.insert(code.find('{', start) + 1, "eyeIndex=eyeId;");
        }
    }
    wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
    WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
    src.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor sm = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    sm.nextInChain = &src.chain;
    auto module = wgpuDeviceCreateShaderModule(device, &sm);
    WGPUVertexAttribute attrs[14]{};
    const size_t offsets[] = {offsetof(ViewportVertex, position), offsetof(ViewportVertex, color),
                              offsetof(ViewportVertex, id), offsetof(ViewportVertex, alpha),
                              offsetof(ViewportVertex, uv), offsetof(ViewportVertex, normal),
                              offsetof(ViewportVertex, surface), offsetof(ViewportVertex, emission),
                              offsetof(ViewportVertex, baked), offsetof(ViewportVertex, object),
                              offsetof(ViewportVertex, basis), offsetof(ViewportVertex, basis)+3*sizeof(float),
                              offsetof(ViewportVertex, basis)+6*sizeof(float), offsetof(ViewportVertex, weatherSurface)};
    const WGPUVertexFormat formats[] = {WGPUVertexFormat_Float32x3, WGPUVertexFormat_Float32x3,
                                        WGPUVertexFormat_Uint32, WGPUVertexFormat_Float32,
                                        WGPUVertexFormat_Float32x2, WGPUVertexFormat_Float32x3,
                                        WGPUVertexFormat_Float32x4, WGPUVertexFormat_Float32x4,
                                        WGPUVertexFormat_Float32x4, WGPUVertexFormat_Float32x4,
                                        WGPUVertexFormat_Float32x3, WGPUVertexFormat_Float32x3,
                                        WGPUVertexFormat_Float32x3, WGPUVertexFormat_Float32};
    static_assert(std::size(attrs) == std::size(formats) && std::size(attrs) == std::size(offsets));
    for (unsigned i = 0; i < std::size(attrs); ++i)
    {
        attrs[i].shaderLocation = i;
        attrs[i].offset = offsets[i];
        attrs[i].format = formats[i];
    }
    WGPUVertexBufferLayout layout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    layout.arrayStride = sizeof(ViewportVertex);
    layout.attributeCount = std::size(attrs);
    layout.attributes = attrs;
    WGPUVertexAttribute meshAttrs[6]{};
    const size_t meshOffsets[] = {offsetof(MeshVertex, position), offsetof(MeshVertex, normal),
        offsetof(MeshVertex, uv), offsetof(MeshVertex, color), offsetof(MeshVertex, joints), offsetof(MeshVertex, weights)};
    for (unsigned i = 0; i < std::size(meshAttrs); ++i)
    {
        meshAttrs[i].shaderLocation = i;
        meshAttrs[i].offset = meshOffsets[i];
        meshAttrs[i].format = i < 2 ? WGPUVertexFormat_Float32x3 :
            i == 2 ? WGPUVertexFormat_Float32x2 : WGPUVertexFormat_Float32x4;
    }
    WGPUVertexBufferLayout meshLayout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
    meshLayout.arrayStride = sizeof(MeshVertex);
    meshLayout.attributeCount = std::size(meshAttrs);
    meshLayout.attributes = meshAttrs;
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    // Source over keeps opaque views opaque and accumulates coverage on transparent preview tiles.
    blend.alpha.srcFactor = WGPUBlendFactor_One;
    blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    for (int pass = pipelines[Opaque] ? Shadow : Opaque; pass < PassCount; ++pass)
    {
        if (pipelines[pass]) wgpuRenderPipelineRelease(pipelines[pass]);
        if (pass >= SunOnly && (!resident || !sources.empty()))
        {
            pipelines[pass] = nullptr;
            continue;
        }
        const bool plane = pass == Grid;
        const bool lines = pass == DepthLines || pass == Overlay;
        WGPUColorTargetState targets[2] = {WGPU_COLOR_TARGET_STATE_INIT, WGPU_COLOR_TARGET_STATE_INIT};
        targets[0].format = WGPUTextureFormat_RGBA16Float;
        targets[1].format = WGPUTextureFormat_R32Uint;
        if (pass != Opaque && pass != Material && pass < Albedo)
            targets[0].blend = &blend;
        if (plane || lines || pass == Trails || pass == Sky || pass == Albedo || pass == SunHistory)
            targets[1].writeMask = WGPUColorWriteMask_None;
        WGPUFragmentState frag = WGPU_FRAGMENT_STATE_INIT;
        frag.module = module;
        frag.entryPoint = {plane ? "ground" : (lines || pass == Trails) ? "lineColor" : pass >= Material ? "materialShade" : "shade", WGPU_STRLEN};
        // The player already sends translucent maps and vertex tints to
        // MaterialAlpha. Only custom programs can still discard opaque pixels.
        const bool useHistory = pass == Albedo || pass == SunHistory;
        if (pass >= Albedo && resident) frag.entryPoint = {useHistory ? "solidShade" : "freshShade", WGPU_STRLEN};
        // Specialize the two common sunlight-only passes without rebuilding
        // any pipeline when the first local light or probe appears.
        WGPUConstantEntry sun = WGPU_CONSTANT_ENTRY_INIT;
        if (pass == SunOnly || pass == SunHistory)
        {
            sun.key = {"canisSunOnly", WGPU_STRLEN};
            sun.value = 1;
            frag.constantCount = 1;
            frag.constants = &sun;
        }
        if (pass == Alpha || pass == AlphaDepth || (pass >= MaterialAlpha && pass <= MaterialDepthFront))
        {
            sun.key = {"canisBlended", WGPU_STRLEN};
            sun.value = 1;
            frag.constantCount = 1;
            frag.constants = &sun;
        }
        frag.targetCount = 2;
        if (samples > 1 && pass == Material)
        {
            sun.key = {"canisSmooth", WGPU_STRLEN};
            sun.value = 1;
            frag.constantCount = 1;
            frag.constants = &sun;
            targets[0].writeMask = WGPUColorWriteMask_Red | WGPUColorWriteMask_Green | WGPUColorWriteMask_Blue;
        }
        const bool smooth = samples > 1 && (pass == Sky || pass == Material || pass >= Albedo);
        if (smooth) frag.targetCount = 1; // IDs are for picking in the editor and cannot have samples
        frag.targets = targets;
        WGPUDepthStencilState z = WGPU_DEPTH_STENCIL_STATE_INIT;
        z.format = WGPUTextureFormat_Depth32Float;
        z.depthWriteEnabled = pass == Opaque || pass == AlphaDepth || pass == Material || pass == MaterialDepth ||
                              pass == MaterialDepthBack || pass == MaterialDepthFront || pass >= Albedo ? WGPUOptionalBool_True : WGPUOptionalBool_False;
        z.depthCompare = pass == Overlay ? WGPUCompareFunction_Always :
                         lines ? WGPUCompareFunction_LessEqual : WGPUCompareFunction_Less;
        WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        desc.vertex.module = module;
        desc.vertex.entryPoint = {plane ? "plane" : pass >= Material ? "model" : "plain", WGPU_STRLEN};
        desc.vertex.bufferCount = plane ? 0 : 1;
        desc.vertex.buffers = plane ? nullptr : &layout;
        if (resident && (pass == Shadow || pass >= Material)) desc.vertex.buffers = &meshLayout;
        desc.primitive.topology =
            plane ? WGPUPrimitiveTopology_TriangleStrip :
            lines ? WGPUPrimitiveTopology_LineList : WGPUPrimitiveTopology_TriangleList;
        if (pass == MaterialAlphaBack || pass == MaterialDepthBack) desc.primitive.cullMode = WGPUCullMode_Back;
        if (pass == MaterialAlphaFront || pass == MaterialDepthFront) desc.primitive.cullMode = WGPUCullMode_Front;
        desc.depthStencil = &z;
        desc.fragment = &frag;
        if (smooth)
        {
            desc.multisample.count = samples;
            desc.multisample.alphaToCoverageEnabled = pass == Material;
        }
        if (pass == PrimeDepth)
        {
            targets[0].writeMask = targets[1].writeMask = WGPUColorWriteMask_None;
            desc.vertex.entryPoint = {"prime", WGPU_STRLEN};
            frag.entryPoint = {"depthOnly", WGPU_STRLEN};
            z.depthBias = 8;
        }
        if (pass == Sky)
        {
            desc.vertex.entryPoint = {"skyVertex", WGPU_STRLEN};
            desc.vertex.bufferCount = 0;
            desc.vertex.buffers = nullptr;
            frag.entryPoint = {"skyColor", WGPU_STRLEN};
            z.depthCompare = WGPUCompareFunction_LessEqual;
        }
        if (pass == Shadow)
        {
            desc.vertex.entryPoint = {"shadow", WGPU_STRLEN};
            desc.fragment = nullptr;
            z.depthWriteEnabled = WGPUOptionalBool_True;
            z.depthBias = 1;
            z.depthBiasSlopeScale = 1.1f;
        }
#ifdef CANIS_XR_VULKAN
        if (xrChild && pass != Shadow) canis_xr_pass(multiview, ratePass, nullptr);
#endif
        pipelines[pass] = wgpuDeviceCreateRenderPipeline(device, &desc);
#ifdef CANIS_XR_VULKAN
        if (xrChild) canis_xr_pass(false, false, nullptr);
#endif
    }
    wgpuShaderModuleRelease(module);
    return finishShaderValidation(device);
}

void EditorViewport::releaseShadows()
{
    opaqueList.reset();
    for (auto &list : shadowLists) list.reset();
    for (auto &group : groups)
    {
        if (group) wgpuBindGroupRelease(group);
        group = nullptr;
    }
    for (auto &slice : slices)
    {
        if (slice) wgpuTextureViewRelease(slice);
        slice = nullptr;
    }
    if (shadowArray) wgpuTextureViewRelease(shadowArray);
    if (shadowMap) wgpuTextureRelease(shadowMap);
    shadowArray = nullptr;
    shadowMap = nullptr;
}

void EditorViewport::prepareShadows(uint32_t size, uint32_t count)
{
    // Even unlit frames need a valid texture for the shared fragment layout.
    size = count ? size : 1;
    count = std::max(count, 1u);
    if (mapSize == size && layers >= count) return; // a close-up comes and goes without new maps
    releaseShadows();
    mapSize = size;
    layers = count;
    WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.format = WGPUTextureFormat_Depth32Float;
    desc.size = {size, size, count};
    desc.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
    shadowMap = wgpuDeviceCreateTexture(device, &desc);
    WGPUTextureViewDescriptor view = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
    view.dimension = WGPUTextureViewDimension_2DArray;
    view.arrayLayerCount = count;
    shadowArray = wgpuTextureCreateView(shadowMap, &view);
    view.dimension = WGPUTextureViewDimension_2D;
    view.arrayLayerCount = 1;
    for (uint32_t layer = 0; layer < count; ++layer)
    {
        view.baseArrayLayer = layer;
        slices[layer] = wgpuTextureCreateView(shadowMap, &view);
    }
    for (int pass = 0; pass < PassCount; ++pass)
    {
        if (!pipelines[pass]) continue;
        WGPUBindGroupEntry entries[8] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT,
            WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        entries[2].binding = 2;
        entries[2].textureView = probes->view;
        entries[3].binding = 3;
        entries[3].sampler = probes->sampler;
        entries[0].buffer = uniform;
        entries[0].size = sizeof(ViewportCamera) * (multiview ? 2 : 1);
        entries[1].binding = 1;
        entries[1].textureView = shadowArray;
        WGPUBindGroupDescriptor group = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        group.layout = wgpuRenderPipelineGetBindGroupLayout(pipelines[pass], 0);
        group.entryCount = pass == PrimeDepth ? 1 : pass >= Material ? 4 : pass <= AlphaDepth ? 2 : 1;
        if (resident && (pass == Shadow || pass >= Material))
        {
            auto &objects = entries[group.entryCount++];
            objects = WGPU_BIND_GROUP_ENTRY_INIT;
            objects.binding = 4;
            objects.buffer = instanceData;
            objects.size = wgpuBufferGetSize(instanceData);
            auto &joints = entries[group.entryCount++];
            joints = WGPU_BIND_GROUP_ENTRY_INIT;
            joints.binding = 5;
            joints.buffer = jointData;
            joints.size = wgpuBufferGetSize(jointData);
            auto &shapes = entries[group.entryCount++];
            shapes = WGPU_BIND_GROUP_ENTRY_INIT;
            shapes.binding = 7;
            shapes.buffer = shapeData;
            shapes.size = wgpuBufferGetSize(shapeData);
        }
        if ((pass == Albedo || pass == SunHistory) && resident)
        {
            auto &image=entries[group.entryCount++];
            image=WGPU_BIND_GROUP_ENTRY_INIT;
            image.binding=6;
            image.textureView=sceneColorView;
        }
        group.entries = entries;
        groups[pass] = wgpuDeviceCreateBindGroup(device, &group);
        wgpuBindGroupLayoutRelease(group.layout);
    }
}
void EditorViewport::releaseTargets()
{
    particles.reset();
    history.reset();
    mapSize=0;
    rightPost.reset();
    for (auto views : {eyeColors, eyeDepths})
        for (int i = 0; i < 2; ++i)
        {
            if (views[i]) wgpuTextureViewRelease(views[i]);
            views[i] = nullptr;
        }
    if (resolvedView) wgpuTextureViewRelease(resolvedView);
    if (resolved) wgpuTextureRelease(resolved);
    resolvedView = nullptr;
    resolved = nullptr;
    post.reset();
    if (sceneColorView) wgpuTextureViewRelease(sceneColorView);
    if (sceneDepthView) wgpuTextureViewRelease(sceneDepthView);
    if (sceneColor) wgpuTextureRelease(sceneColor);
    if (sceneDepth) wgpuTextureRelease(sceneDepth);
    sceneColor = sceneDepth = nullptr;
    sceneColorView = sceneDepthView = nullptr;
    for (auto view : {&edgeColorView, &edgeDepthView})
    {
        if (*view) wgpuTextureViewRelease(*view);
        *view = nullptr;
    }
    for (auto texture : {&edgeColor, &edgeDepth})
    {
        if (*texture) wgpuTextureRelease(*texture);
        *texture = nullptr;
    }
    if (!color)
        return;
    for (auto v : {colorView, depthView, idView})
        wgpuTextureViewRelease(v);
    for (auto t : {color, depth, ids})
        wgpuTextureRelease(t);
}
EditorViewport::~EditorViewport()
{
    endPlayerPass();
    if (pending) wgpuCommandEncoderRelease(pending);
    if (packLighting) wgpuRenderPipelineRelease(packLighting);
    for (auto &bindings : spriteBindings)
        for (auto &entry : bindings) wgpuBindGroupRelease(entry.second.group);
    for (auto buffer : spriteBuffers) if (buffer) wgpuBufferRelease(buffer);
    releaseTargets();
    releaseShadows();
    for (auto p : pipelines)
        if (p)
            wgpuRenderPipelineRelease(p);
    if (joinDepth) wgpuRenderPipelineRelease(joinDepth);
    for (auto b : {uniform, vertices, indices, casters, instanceData, jointData, shapeData, quadIndices})
        if (b)
            wgpuBufferRelease(b);
    if (queue)
        wgpuQueueRelease(queue);
}
void EditorViewport::resize(uint32_t w, uint32_t h)
{
    releaseTargets();
    width = w;
    height = h;
    auto make =
        [&](WGPUTextureFormat format, WGPUTextureUsage usage, WGPUTexture &texture, WGPUTextureView &view)
    {
        WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
        desc.size = {w, h, multiview ? 2u : 1u};
        desc.format = format;
        desc.usage = WGPUTextureUsage_RenderAttachment | usage;
        texture = wgpuDeviceCreateTexture(device, &desc);
        view = wgpuTextureCreateView(texture, nullptr);
    };
    make(WGPUTextureFormat_RGBA16Float, WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc, color, colorView);
    make(WGPUTextureFormat_Depth32Float, WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc, depth, depthView);
    make(WGPUTextureFormat_R32Uint, WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopySrc, ids, idView);
    if (multiview)
    {
        WGPUTextureViewDescriptor layer = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
        layer.dimension = WGPUTextureViewDimension_2D;
        layer.arrayLayerCount = 1;
        for (unsigned i = 0; i < 2; ++i)
        {
            layer.baseArrayLayer = i;
            eyeColors[i] = wgpuTextureCreateView(color, &layer);
            eyeDepths[i] = wgpuTextureCreateView(depth, &layer);
        }
    }
}
// The targets with several samples, and the small pass that joins their depth. Colour joins by itself.
bool EditorViewport::makeEdges()
{
    if (!edgeColor)
    {
        auto make = [&](WGPUTextureFormat format, WGPUTextureUsage usage, WGPUTexture &texture, WGPUTextureView &view) {
            WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
            desc.size = {width, height, 1};
            desc.format = format;
            desc.sampleCount = samples;
            desc.usage = WGPUTextureUsage_RenderAttachment | usage;
            texture = wgpuDeviceCreateTexture(device, &desc);
            view = wgpuTextureCreateView(texture, nullptr);
        };
        make(WGPUTextureFormat_RGBA16Float, WGPUTextureUsage_None, edgeColor, edgeColorView);
        make(WGPUTextureFormat_Depth32Float, WGPUTextureUsage_TextureBinding, edgeDepth, edgeDepthView);
    }
    if (joinDepth) return true;
    static constexpr std::string_view code = R"WGSL(
@group(0) @binding(0) var samples: texture_depth_multisampled_2d;
@vertex fn cover(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    return vec4f(f32(i&1u)*4.-1.,f32(i>>1u)*4.-1.,0.,1.);
}
@fragment fn first(@builtin(position) at: vec4f) -> @builtin(frag_depth) f32 {
    return textureLoad(samples,vec2u(at.xy),0);
}
)WGSL";
    WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
    source.code = {code.data(), code.size()};
    WGPUShaderModuleDescriptor sm = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    sm.nextInChain = &source.chain;
    auto module = wgpuDeviceCreateShaderModule(device, &sm);
    WGPUFragmentState frag = WGPU_FRAGMENT_STATE_INIT;
    frag.module = module;
    frag.entryPoint = {"first", WGPU_STRLEN};
    WGPUDepthStencilState z = WGPU_DEPTH_STENCIL_STATE_INIT;
    z.format = WGPUTextureFormat_Depth32Float;
    z.depthWriteEnabled = WGPUOptionalBool_True;
    z.depthCompare = WGPUCompareFunction_Always;
    WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
    desc.vertex.module = module;
    desc.vertex.entryPoint = {"cover", WGPU_STRLEN};
    desc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    desc.depthStencil = &z;
    desc.fragment = &frag;
    joinDepth = wgpuDeviceCreateRenderPipeline(device, &desc);
    wgpuShaderModuleRelease(module);
    return joinDepth;
}

void EditorViewport::joinEdges(WGPUCommandEncoder encoder)
{
    WGPURenderPassDepthStencilAttachment z = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    z.view = depthView;
    z.depthClearValue = 1;
    z.depthLoadOp = WGPULoadOp_Clear;
    z.depthStoreOp = WGPUStoreOp_Store;
    WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    desc.depthStencilAttachment = &z;
    WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
    entry.textureView = edgeDepthView;
    WGPUBindGroupDescriptor group = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    group.layout = wgpuRenderPipelineGetBindGroupLayout(joinDepth, 0);
    group.entryCount = 1;
    group.entries = &entry;
    auto texture = wgpuDeviceCreateBindGroup(device, &group);
    wgpuBindGroupLayoutRelease(group.layout);
    auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &desc);
    wgpuRenderPassEncoderSetPipeline(pass, joinDepth);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, texture, 0, nullptr);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
    wgpuBindGroupRelease(texture);
}

void EditorViewport::upload(WGPUBuffer &buffer, WGPUBufferUsage usage, const void *data, size_t bytes)
{
    if (!buffer || wgpuBufferGetSize(buffer) < bytes)
    {
        if (buffer)
            wgpuBufferRelease(buffer);
        WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
        desc.size = bytes;
        desc.usage = usage | WGPUBufferUsage_CopyDst;
        buffer = wgpuDeviceCreateBuffer(device, &desc);
    }
    wgpuQueueWriteBuffer(queue, buffer, 0, data, bytes);
}
void EditorViewport::submit(WGPUCommandEncoder encoder)
{
    auto commands = wgpuCommandEncoderFinish(encoder, nullptr);
    wgpuQueueSubmit(queue, 1, &commands);
    wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(encoder);
}
void EditorViewport::beginPlayerFrame()
{
    // A minimized or out-of-date surface can skip presentation.
    endPlayerPass();
    if (pending) wgpuCommandEncoderRelease(pending);
    pending = nullptr;
    playerFrame = true;
    spritePass = 0;
}
void EditorViewport::endPlayerPass()
{
    if (!playerPass) return;
    wgpuRenderPassEncoderEnd(playerPass);
    wgpuRenderPassEncoderRelease(playerPass);
    playerPass = nullptr;
}
WGPUCommandEncoder EditorViewport::takePlayerFrame()
{
    endPlayerPass();
    playerFrame = false;
    const auto result = pending;
    pending = nullptr;
    return result;
}
uint64_t EditorViewport::draw(WGPUDevice d, uint32_t w, uint32_t h, const ViewportFrame &frame)
{
    if (pending)
    {
        // A second camera draw may reuse the same uniform buffer.
        endPlayerPass();
        submit(pending);
        pending = nullptr;
    }
    if (!w || !h || w > 8192 || h > 8192 ||
        frame.depthLineVertices + uint64_t(frame.overlayVertices) > frame.vertices.size())
        return 0;
#ifdef CANIS_XR_VULKAN
    if (!xrChild)
    {
        xrActive = false;
        // Refraction and soft particles sample a single-eye color/depth copy.
        const bool snapshot = !frame.alpha.empty() && (frame.surfaceUsed.empty() || frame.readsScene) && std::any_of(frame.surfaces.begin(), frame.surfaces.end(),
            [](const auto &program) {
                return program.find("sgSceneColor(") != std::string::npos ||
                       program.find("sgSceneDepthDifference(") != std::string::npos;
            });
        const bool stereo = frame.paired && !snapshot && !std::getenv("CANIS_XR_TWO_PASS") && canis_multiview_supported(d);
        const bool rates = frame.rateCapable && !snapshot && !frame.trailVertices &&
                           !frame.overlayVertices && !frame.depthLineVertices && (!frame.indices.empty() || !frame.meshes.empty());
        if (stereo || rates)
        {
            if (!xr || xr->multiview != stereo || xr->ratePass != rates)
            {
                xr = std::make_unique<EditorViewport>();
                xr->xrChild = true;
                xr->multiview = stereo;
                xr->ratePass = rates;
            }
            const auto result = xr->draw(d, w, h, frame);
            xrActive = result != 0;
            if (result) return result;
        }
    }
#endif
    // Expanded vertices can exceed a device's buffer limit before hitting
    // the geometry exporter's vertex count cap. Decline the whole view.
    if (frame.vertices.size() * sizeof(ViewportVertex) > 256ull * 1024 * 1024)
    {
        WGPULimits limits = WGPU_LIMITS_INIT;
        if (wgpuDeviceGetLimits(d, &limits) != WGPUStatus_Success ||
            frame.vertices.size() > limits.maxBufferSize / sizeof(ViewportVertex)) return 0;
    }
    auto camera = frame.camera;
    if (camera.lightCount > 32 || camera.cascades > 3 ||
        (camera.cascades && (!camera.shadowSize || camera.shadowSize > 2048))) return 0;
    if (!device)
        init(d);
    // WebGPU has one and four samples. Picking needs IDs, which cannot have samples, so only a player's view is smoothed.
    const uint32_t wanted = frame.antiAliasing > 1 && playerFrame && !xrChild && !frame.meshes.empty() ? 4 : 1;
    if (!pipelines[Opaque] || programs != frame.surfaces || resident != !frame.meshes.empty() || samples != wanted)
    {
        resident = !frame.meshes.empty();
        samples = wanted;
        programs = frame.surfaces;
        releaseShadows();
        mapSize = 0;
        valid = buildPipelines(programs);
    }
    if (!valid) return 0;
    if (!emptyProbes) emptyProbes = uploadProbes(device,1,nullptr);
    auto current = frame.probes ? frame.probes : emptyProbes;
    if (current != probes) { probes = current; mapSize = 0; }
    const bool reuseShadows = frame.reuseStereoShadows && shadowMap &&
        mapSize == camera.shadowSize && layers >= camera.cascades;
    if (frame.reuseGeometry || reuseShadows)
    {
        static bool loggedGeometry = false, loggedShadows = false;
        if (frame.reuseGeometry && !loggedGeometry)
            std::clog << "WebGPU stereo geometry shared" << std::endl;
        if (reuseShadows && !loggedShadows)
            std::clog << "WebGPU stereo shadows shared" << std::endl;
        loggedGeometry |= frame.reuseGeometry;
        loggedShadows |= reuseShadows;
    }

    if (!reuseShadows && camera.cascades && !frame.shadowIndices.empty())
        upload(casters, WGPUBufferUsage_Index, frame.shadowIndices.data(), frame.shadowIndices.size() * sizeof(uint32_t));
    if (width != w || height != h)
        resize(w, h);
    auto snapshot = [&](WGPUTextureFormat format, WGPUTexture &texture, WGPUTextureView &view) {
        if (texture) return;
        WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
        desc.size = {w, h, 1};
        desc.format = format;
        desc.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst | WGPUTextureUsage_RenderAttachment;
        texture = wgpuDeviceCreateTexture(device, &desc);
        view = wgpuTextureCreateView(texture, nullptr);
    };

    if (resident || needsColor) snapshot(WGPUTextureFormat_RGBA16Float, sceneColor, sceneColorView);
    if (needsDepth) snapshot(WGPUTextureFormat_Depth32Float, sceneDepth, sceneDepthView);
    bool recordLight=false;
    if (allowLightingHistory && camera.cascades < 3 && samples == 1 && resident && playerFrame && frame.surfaces.empty() && !frame.probes &&
        !frame.opaqueParts.empty() && frame.effects.empty() && !std::getenv("CANIS_NO_HISTORY"))
    {
        if (!history) history=std::make_shared<LightingHistory>();
        recordLight=history->prepare(frame,camera);
    }
    else history.reset();
    if (resident && !frame.reuseGeometry)
        updateInstances(frame, history && history->ready ? history->draws : frame.instances);
    prepareShadows(camera.shadowSize, camera.cascades);
    const bool second = multiview && frame.reuseGeometry;
    const unsigned eye = second ? 1 : 0;
    if (!frame.reuseGeometry && !frame.vertices.empty())
        upload(vertices, WGPUBufferUsage_Vertex, frame.vertices.data(),
           frame.vertices.size() * sizeof(ViewportVertex));
    if (!frame.reuseGeometry && !frame.indices.empty())
        upload(indices, WGPUBufferUsage_Index, frame.indices.data(), frame.indices.size() * sizeof(uint32_t));
    // Two eyes in one pass blend before any effect. The haze pass then hazes all of it.
    const size_t before = multiview ? 0 : std::min(frame.effectsBeforeBlending, frame.effects.size());
    if (!before) camera.fog[1] = 0;
    if (!second)
    {
        wgpuQueueWriteBuffer(queue, uniform, 0, &camera, sizeof(camera));
        if (multiview)
        {
            auto right = frame.rightCamera;
            right.fog[1] = 0;
            wgpuQueueWriteBuffer(queue, uniform, sizeof(right), &right, sizeof(right));
        }
    }
    WGPURenderPassColorAttachment outputs[2] = {WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT,
                                                WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    // Reuse the benchmark's effect implementations at the actual panel resolution.
    const bool process = !frame.effects.empty();
    activeColor = multiview ? eyeColors[eye] : colorView;
    activeDepth = multiview ? eyeDepths[eye] : depthView;
    auto &eyePost = second ? rightPost : post;
    if (process && multiview)
    {
        if (!resolved)
        {
            WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
            desc.size = {w,h,1};
            desc.format = WGPUTextureFormat_RGBA16Float;
            desc.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_CopySrc;
            resolved = wgpuDeviceCreateTexture(device,&desc);
            resolvedView = wgpuTextureCreateView(resolved,nullptr);
        }
        activeColor = resolvedView;
    }
    if (process)
    {
        // The slot is part of the entry point so repeated effects can have
        // different code and still share a single shader module.
        std::string functions;
        for (size_t i = 0; i < frame.effects.size(); ++i)
        {
            const auto &effect = frame.effects[i];
            if (effect.effect != Renderer::Effect::Custom) continue;
            auto slot = std::to_string(i);
            functions += "\nfn body" + slot + "(uv:vec2f,color:vec4f,depth:f32,exposure:f32)->vec4f {\n" +
                         effect.body + "\n}\n@fragment fn custom" + slot +
                         "(@location(0) uv:vec2f)->@location(0) vec4f { return body" + slot +
                         "(uv,sampleAt(uv),depthAt(uv),settings.correction.x); }\n";
        }
        if (functions != postFunctions)
        {
            post.reset();
            rightPost.reset();
            postFunctions = std::move(functions);
            postValid = true;
        }
        if (!postValid) return 0;
        if (!eyePost)
        {
            eyePost = std::make_unique<Renderer>();
            eyePost->device = device;
            eyePost->queue = queue;
            eyePost->colorFormat = WGPUTextureFormat_RGBA16Float;
            eyePost->postWidth = w;
            eyePost->postHeight = h;
            eyePost->color = activeColor;
            if (multiview) eyePost->postColors[0] = eyeColors[eye];
            eyePost->postDepth = activeDepth;
            wgpuDevicePushErrorScope(device, WGPUErrorFilter_Validation);
            eyePost->postModule = eyePost->compileShader((editorPostShader + postFunctions).c_str());
            postValid = finishShaderValidation(device);
            if (!postValid)
            {
                eyePost.reset();
                return 0;
            }
        }
        eyePost->setPostProcess(nullptr, frame.effects);
    }
    if (second)
    {
        // The first submission already populated both layers. Composite the
        // right slice only after OpenXR has consumed the left result.
        if (process)
        {
            auto commands = wgpuDeviceCreateCommandEncoder(device, nullptr);
            eyePost->composite(commands, Camera{}, nullptr, frame.inverseProjection, frame.inverseView);
            submit(commands);
        }
        static bool reported = false;
        if (!reported) std::clog << "WebGPU multiview right layer reused" << std::endl;
        reported = true;
        return reinterpret_cast<uintptr_t>(activeColor);
    }
    outputs[0].view = process && !multiview ? post->postColors[0] : colorView;
    outputs[0].clearValue = frame.clear;
    outputs[1].view = idView;
    outputs[1].clearValue = {0, 0, 0, 0};
    for (auto &out : outputs)
    {
        out.loadOp = WGPULoadOp_Clear;
        out.storeOp = WGPUStoreOp_Store;
    }
    // Picking is exclusive to the editor. Player views never read the ID target.
    if (resident && !recordLight) outputs[1].storeOp = WGPUStoreOp_Discard;
    WGPURenderPassDepthStencilAttachment z = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    z.view = depthView;
    z.depthClearValue = 1;
    z.depthLoadOp = WGPULoadOp_Clear;
    // Effects draw after the world in their own passes, so the pass must end first.
    const bool inlineHUD = playerFrame && resident && !process && !xrChild && !frame.renderParticles &&
                           !std::getenv("CANIS_SEPARATE_HUD");
    // After the final in-pass world label no player draw reads camera depth.
    // Preserve it across a pass break for a lighting snapshot or refraction.
    // A kept surface that nothing wears in this frame does not need the scene's copies.
    const bool readsScene = frame.surfaceUsed.empty() || frame.readsScene;
    const bool splitPass = recordLight || (readsScene && (needsColor || needsDepth) && !frame.alpha.empty());
    z.depthStoreOp = inlineHUD && !splitPass ? WGPUStoreOp_Discard : WGPUStoreOp_Store;
    WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    pass.colorAttachmentCount = 2;
    pass.colorAttachments = outputs;
    pass.depthStencilAttachment = &z;
    const bool smooth = samples > 1 && makeEdges();
    const auto afterDepth = z.depthStoreOp;
    if (smooth)
    {
        outputs[0].resolveTarget = outputs[0].view;
        outputs[0].view = edgeColorView;
        outputs[0].storeOp = WGPUStoreOp_Discard;
        pass.colorAttachmentCount = 1;
        z.view = edgeDepthView;
        z.depthStoreOp = WGPUStoreOp_Store;
    }
    auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    for (uint32_t layer = 0; !reuseShadows && layer < camera.cascades; ++layer)
    {
        WGPURenderPassDepthStencilAttachment target = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        target.view = slices[layer];
        target.depthClearValue = 1;
        target.depthLoadOp = WGPULoadOp_Clear;
        target.depthStoreOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor depthPass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        depthPass.depthStencilAttachment = &target;
        auto shadow = wgpuCommandEncoderBeginRenderPass(encoder, &depthPass);
        if (resident && !vertexTextures && !frame.shadowParts.empty())
            drawList(shadow, shadowLists[layer], frame, int(layer));
        else if (!frame.shadowIndices.empty() || !frame.shadowParts.empty())
        {
            wgpuRenderPassEncoderSetPipeline(shadow, pipelines[Shadow]);
            wgpuRenderPassEncoderSetBindGroup(shadow, 0, groups[Shadow], 0, nullptr);
            if (!resident)
            {
                wgpuRenderPassEncoderSetVertexBuffer(shadow, 0, vertices, 0, WGPU_WHOLE_SIZE);
                wgpuRenderPassEncoderSetIndexBuffer(shadow, casters, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
            }
            auto drawCaster = [&](const ViewportFrame::AlphaBatch &part) {
                if (resident)
                {
                    const auto &mesh = frame.meshes[part.first];
                    wgpuRenderPassEncoderSetVertexBuffer(shadow, 0, mesh->vertices, 0, WGPU_WHOLE_SIZE);
                    wgpuRenderPassEncoderSetIndexBuffer(shadow, mesh->indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
                    wgpuRenderPassEncoderDrawIndexed(shadow, part.count, 1, part.from, 0, 4*part.first+layer);
                }
                else wgpuRenderPassEncoderDrawIndexed(shadow, part.count, 1, part.first, 0, layer);
            };
            if (!vertexTextures)
                wgpuRenderPassEncoderDrawIndexed(shadow, uint32_t(frame.shadowIndices.size()), 1, 0, 0, layer);
            else
            {
                auto layout = wgpuRenderPipelineGetBindGroupLayout(pipelines[Shadow],1);
                std::map<uint32_t,WGPUBindGroup> shadowGroups;
                for (const auto &part : frame.shadowParts)
                {
                    auto &group = shadowGroups[part.material];
                    if (!group)
                    {
                        WGPUBindGroupEntry entries[12]{};
                        const auto &maps = frame.materials.at(part.material);
                        for (unsigned i=0;i<maps.size();++i)
                        {
                            const auto &image = maps[i] ? maps[i] : white;
                            entries[2*i].binding=2*i;
                            entries[2*i].textureView=image->view;
                            entries[2*i+1].binding=2*i+1;
                            entries[2*i+1].sampler=image->sampler;
                        }
                        WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                        desc.layout=layout;
                        desc.entryCount=12;
                        desc.entries=entries;
                        group=wgpuDeviceCreateBindGroup(device,&desc);
                    }
                    wgpuRenderPassEncoderSetBindGroup(shadow,1,group,0,nullptr);
                    drawCaster(part);
                }
                for (auto &entry : shadowGroups) wgpuBindGroupRelease(entry.second);
                wgpuBindGroupLayoutRelease(layout);
            }
        }
        wgpuRenderPassEncoderEnd(shadow);
        wgpuRenderPassEncoderRelease(shadow);
    }
#ifdef CANIS_XR_VULKAN
    if (xrChild) canis_xr_pass(multiview, false, nullptr);
#endif
    auto p = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
#ifdef CANIS_XR_VULKAN
    if (xrChild) canis_xr_pass(false, false, nullptr);
#endif
    auto bind = [&](Pass pass) {
        wgpuRenderPassEncoderSetPipeline(p, pipelines[pass]);
        wgpuRenderPassEncoderSetBindGroup(p, 0, groups[pass], 0, nullptr);
    };
    // Ends the pass of the opaque scene, freezes what materials sample, and runs the effects up to the haze.
    bool blending = false;
    auto beginBlended = [&](bool freeze) {
        if (blending || (!freeze && !before && !smooth)) return;
        blending = true;
        wgpuRenderPassEncoderEnd(p);
        wgpuRenderPassEncoderRelease(p);
        if (smooth)
        {
            joinEdges(encoder);
            outputs[0].view = outputs[0].resolveTarget;
            outputs[0].resolveTarget = nullptr;
            outputs[0].storeOp = WGPUStoreOp_Store;
            pass.colorAttachmentCount = 2;
            z.view = depthView;
            z.depthStoreOp = afterDepth;
        }
        auto copy = [&](WGPUTexture src, WGPUTexture dst) {
            WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            WGPUTexelCopyTextureInfo to = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            from.texture = src;
            to.texture = dst;
            WGPUExtent3D extent{w,h,1};
            wgpuCommandEncoderCopyTextureToTexture(encoder, &from, &to, &extent);
        };
        if (freeze)
        {
            if (recordLight) recordLighting(encoder);
            if (readsScene && needsColor) copy(process ? post->postSource : color, sceneColor);
            if (readsScene && needsDepth) copy(depth, sceneDepth);
        }
        if (before)
        {
            post->composite(encoder, Camera{}, nullptr, frame.inverseProjection, frame.inverseView, 0, before);
            outputs[0].view = before == frame.effects.size() ? activeColor : post->postColors[before % 2];
        }
        for (auto &output : outputs) output.loadOp = WGPULoadOp_Load;
        if (smooth) outputs[1].loadOp = WGPULoadOp_Clear;
        z.depthLoadOp = WGPULoadOp_Load;
        p = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
        if (!resident)
        {
            if (!frame.vertices.empty()) wgpuRenderPassEncoderSetVertexBuffer(p, 0, vertices, 0, WGPU_WHOLE_SIZE);
            if (!frame.indices.empty()) wgpuRenderPassEncoderSetIndexBuffer(p, indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
        }
    };
    // Fill only untouched depth, before transparent objects and editor lines.
    if (frame.materials.empty() && (frame.sky || frame.targetSky || frame.cloudNoise))
        drawSky(p, frame);
    if (!frame.vertices.empty())
        wgpuRenderPassEncoderSetVertexBuffer(p, 0, vertices, 0, WGPU_WHOLE_SIZE);
    if (resident || !frame.indices.empty())
    {
        if (!resident) wgpuRenderPassEncoderSetIndexBuffer(p, indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
        const uint32_t opaque = frame.alpha.empty() ? uint32_t(frame.indices.size()) : frame.alpha.front().first;
        if (frame.materials.empty())
        {
            if (opaque)
            {
                bind(Opaque);
                wgpuRenderPassEncoderDrawIndexed(p, opaque, 1, 0, 0, 0);
            }
            beginBlended(false);
            for (const auto &batch : frame.alpha)
            {
                bind(batch.depthWrite ? AlphaDepth : Alpha);
                wgpuRenderPassEncoderDrawIndexed(p, batch.count, 1, batch.first, 0, 0);
            }
        }
        else
        {
            if (!white)
            {
                const uint8_t rgba[] = {255, 255, 255, 255};
                white = uploadMaterialImage(device, 1, 1, rgba);
            }
            // Auto layouts are pipeline-specific. Reuse identical slot bindings
            // within this pass without retaining assets across editor reloads.
            std::map<std::pair<Pass, Maps>, WGPUBindGroup> bindings;
            auto drawPart = [&](Pass pass, const ViewportFrame::AlphaBatch &batch) {
                const auto &maps = frame.materials.at(batch.material);
                if (pass == Material && resident && frame.instances[batch.first].program == 0 &&
                    std::none_of(maps.begin()+1, maps.end(), [](const auto &map) { return bool(map); }))
                    pass = Albedo;
                auto &textures = bindings[{pass, maps}];
                if (!textures)
                {
                    WGPUBindGroupEntry entries[14]{};
                    for (unsigned i = 0; i < maps.size(); ++i)
                    {
                        const auto &image = maps[i] ? maps[i] : white;
                        entries[2*i].binding = 2*i;
                        entries[2*i].textureView = image->view;
                        entries[2*i+1].binding = 2*i+1;
                        entries[2*i+1].sampler = image->sampler;
                    }
                    WGPUBindGroupDescriptor desc = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                    desc.layout = wgpuRenderPipelineGetBindGroupLayout(pipelines[pass], 1);
                    desc.entryCount = pass == Albedo && !vertexTextures ? 2 : 12;
                    if (pass != Albedo && needsColor) {
                        auto &entry = entries[desc.entryCount++];
                        entry.binding = 12;
                        entry.textureView = sceneColorView;
                    }
                    if (pass != Albedo && needsDepth) {
                        auto &entry = entries[desc.entryCount++];
                        entry.binding = 13;
                        entry.textureView = sceneDepthView;
                    }
                    desc.entries = entries;
                    textures = wgpuDeviceCreateBindGroup(device, &desc);
                    wgpuBindGroupLayoutRelease(desc.layout);
                }
                bind(pass);
                wgpuRenderPassEncoderSetBindGroup(p, 1, textures, 0, nullptr);
                if (resident)
                {
                    const auto &mesh = frame.meshes[batch.first];
                    wgpuRenderPassEncoderSetVertexBuffer(p, 0, mesh->vertices, 0, WGPU_WHOLE_SIZE);
                    wgpuRenderPassEncoderSetIndexBuffer(p, mesh->indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
                    wgpuRenderPassEncoderDrawIndexed(p, batch.count, 1, batch.from, 0, batch.first);
                }
                else wgpuRenderPassEncoderDrawIndexed(p, batch.count, 1, batch.first, 0, 0);
            };
            if (resident && !needsColor && !needsDepth && !frame.opaqueParts.empty())
                drawList(p, opaqueList, frame, -1, !camera.history[0]);
            else
                for (const auto &batch : frame.opaqueParts) drawPart(Material, batch);
            if (frame.sky || frame.targetSky || frame.cloudNoise) drawSky(p, frame);
            // A material must never sample the attachment it writes. Freeze
            // the opaque scene once and resume with color, IDs and depth intact.
            beginBlended(splitPass);
            for (const auto &batch : frame.alpha)
                drawPart(Pass(MaterialAlpha + 2 * int(batch.cull) + (batch.depthWrite ? 1 : 0)), batch);
            for (const auto &entry : bindings) wgpuBindGroupRelease(entry.second);
        }
    }
    beginBlended(false);
    if (resident && !frame.vertices.empty())
        wgpuRenderPassEncoderSetVertexBuffer(p, 0, vertices, 0, WGPU_WHOLE_SIZE);
    if (frame.trailVertices)
    {
        // Camera-facing ribbons use unlit vertex color. Leave depth and the
        // selection buffer intact so a fading trail never steals a click.
        const uint32_t first = uint32_t(frame.vertices.size()) - frame.overlayVertices -
                               frame.depthLineVertices - frame.trailVertices;
        bind(Trails);
        wgpuRenderPassEncoderDraw(p, frame.trailVertices, 1, first, 0);
    }
    if (frame.camera.eyeSpacing[3] > 0)
    {
        bind(Grid);
        wgpuRenderPassEncoderDraw(p, 4, 1, 0, 0);
    }
    const auto overlayStart = uint32_t(frame.vertices.size()) - frame.overlayVertices;
    if (frame.depthLineVertices)
    {
        bind(DepthLines);
        wgpuRenderPassEncoderDraw(p, frame.depthLineVertices, 1, overlayStart - frame.depthLineVertices, 0);
    }
    if (frame.overlayVertices)
    {
        bind(Overlay);
        wgpuRenderPassEncoderDraw(p, frame.overlayVertices, 1, overlayStart, 0);
    }
    // With no intermediate post pass, player sprites can draw into the
    // existing camera attachments. Keep both color and depth on the GPU.
    if (inlineHUD)
    {
        playerPass = p;
        pending = encoder;
        return reinterpret_cast<uintptr_t>(activeColor);
    }
    wgpuRenderPassEncoderEnd(p);
    wgpuRenderPassEncoderRelease(p);
    auto submitWorld = [&] {
#ifdef CANIS_XR_VULKAN
        const float centers[] = {frame.rateX, frame.rateY, multiview ? frame.otherX : frame.rateX,
                                 multiview ? frame.otherY : frame.rateY};
        if (ratePass) canis_xr_pass(false, true, frame.useRates ? centers : nullptr);
#endif
        submit(encoder);
#ifdef CANIS_XR_VULKAN
        if (ratePass)
        {
            const auto count = canis_xr_pass(false, false, nullptr);
            static bool reported = false;
            if (!reported) std::clog << "WebGPU Vulkan shading-rate attachments=" << count << std::endl;
            reported = true;
        }
#endif
    };
    if (frame.renderParticles)
    {
        // Submit opaque geometry before queue writes for the first emitter.
        // Each emitter owns a submission so later atlases cannot overwrite it.
        submitWorld();
        if (!particles)
        {
            auto renderer = std::make_unique<Renderer>();
            renderer->liveStage = true;
            renderer->colorFormat = WGPUTextureFormat_RGBA16Float;
            renderer->stageWidth = width;
            renderer->stageHeight = height;
            renderer->stageZ = depth;
            renderer->stageDepth = depthView;
            renderer->initializeParticles(frame.particleShader, WGPUBackendType_Undefined, device);
            particles = std::move(renderer);
        }
        particles->target = !process || (before && before == frame.effects.size()) ? color : before % 2 ? post->postTarget : post->postSource;
        particles->color = outputs[0].view;
        frame.renderParticles(*particles);
        if (!process) return reinterpret_cast<uintptr_t>(colorView);
        encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    }
    if (process)
        post->composite(encoder, Camera{}, nullptr, frame.inverseProjection, frame.inverseView, before);
    if (frame.renderParticles) submit(encoder);
    else if (playerFrame && !xrChild) pending = encoder;
    else submitWorld();
    return reinterpret_cast<uintptr_t>(activeColor);
}
// Draw camera UI and HUD after post-processing. World labels retain the
// viewport depth test. Sprite positions already include the canvas projection.
void EditorViewport::sprites(const std::vector<Sprite> &data, const std::vector<uint32_t> &counts,
                             const std::vector<std::shared_ptr<MaterialImage>> &images, bool testDepth)
{
    if (xrActive) return xr->sprites(data, counts, images, testDepth);
    if (!activeColor || data.empty() || counts.size()!=images.size()) return;
    if (!overlay)
    {
        overlay = std::make_unique<Renderer>();
        overlay->device = device;
        overlay->queue = queue;
        overlay->colorFormat = WGPUTextureFormat_RGBA16Float;
        auto module = overlay->compileShader(R"WGSL(
@group(0) @binding(1) var grid:texture_2d<f32>;
@group(0) @binding(2) var filtering:sampler;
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
)WGSL");
        for (int i = 0; i < 2; ++i)
        {
            overlay->spritePipelines[i] = overlay->spritePipeline(module, i != 0);
            inlineSprites[i] = overlay->spritePipeline(module, i != 0, false, false, true);
        }
    }
    auto pipeline = playerPass ? inlineSprites[testDepth] : overlay->spritePipelines[testDepth];
    const size_t slot = pending ? spritePass++ : 0;
    if (spriteBuffers.size() <= slot) spriteBuffers.resize(slot+1);
    auto &spriteData = spriteBuffers[slot];
    upload(spriteData,WGPUBufferUsage_Vertex,data.data(),data.size()*sizeof(Sprite));
    if (!quadIndices || wgpuBufferGetSize(quadIndices)<data.size()/4*6*sizeof(uint32_t))
    {
        std::vector<uint32_t> quads;
        for (uint32_t i=0; i<data.size(); i+=4)
            quads.insert(quads.end(),{i,i+1,i+3,i+1,i+2,i+3});
        upload(quadIndices,WGPUBufferUsage_Index,quads.data(),quads.size()*sizeof(uint32_t));
    }
    auto encoder = pending ? pending : wgpuDeviceCreateCommandEncoder(device,nullptr);
    WGPURenderPassColorAttachment target = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    target.view=activeColor;
    target.loadOp=WGPULoadOp_Load;
    target.storeOp=WGPUStoreOp_Store;
    WGPURenderPassDepthStencilAttachment z = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    z.view=activeDepth;
    z.depthLoadOp=WGPULoadOp_Load;
    z.depthStoreOp=WGPUStoreOp_Store;
    WGPURenderPassDescriptor desc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    desc.colorAttachments=&target;
    desc.colorAttachmentCount=1;
    desc.depthStencilAttachment=&z;
    auto pass = playerPass ? playerPass : wgpuCommandEncoderBeginRenderPass(encoder,&desc);
    wgpuRenderPassEncoderSetPipeline(pass,pipeline);
    wgpuRenderPassEncoderSetVertexBuffer(pass,0,spriteData,0,WGPU_WHOLE_SIZE);
    wgpuRenderPassEncoderSetIndexBuffer(pass,quadIndices,WGPUIndexFormat_Uint32,0,WGPU_WHOLE_SIZE);
    auto &bindings = spriteBindings[(playerPass ? 2 : 0) + testDepth];
    // Expire old identities before lookup, including textures replaced by a reload.
    std::erase_if(bindings, [](const auto &entry) {
        const auto &binding = entry.second;
        if (!binding.image.expired()) return false;
        wgpuBindGroupRelease(binding.group);
        return true;
    });
    uint32_t first = 0;
    WGPUBindGroup previous = nullptr;
    for (size_t i = 0; i < counts.size(); ++i)
    {
        const auto &image = images[i];
        if (image)
        {
            auto &binding = bindings[image.get()];
            if (!binding.group)
            {
                WGPUBindGroupEntry entries[] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
                entries[0].binding = 1;
                entries[0].textureView = image->view;
                entries[1].binding = 2;
                entries[1].sampler = image->sampler;
                WGPUBindGroupDescriptor group = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
                group.layout = wgpuRenderPipelineGetBindGroupLayout(pipeline, 0);
                group.entries = entries;
                group.entryCount = 2;
                binding = {image, wgpuDeviceCreateBindGroup(device, &group)};
                wgpuBindGroupLayoutRelease(group.layout);
            }
            if (binding.group != previous)
                wgpuRenderPassEncoderSetBindGroup(pass, 0, binding.group, 0, nullptr);
            previous = binding.group;
            wgpuRenderPassEncoderDrawIndexed(pass, counts[i], 1, first, 0, 0);
        }
        first += counts[i];
    }
    if (!playerPass)
    {
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
    }
    if (!pending) submit(encoder);
}

std::vector<uint16_t> EditorViewport::readRadiance()
{
    // Probe faces are RGBA16F. Pad rows to the WebGPU copy alignment.
    const uint32_t pitch = (width * 8 + 255) & ~255u;
    WGPUBufferDescriptor desc = WGPU_BUFFER_DESCRIPTOR_INIT;
    desc.size = uint64_t(pitch) * height;
    desc.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
    std::vector<uint16_t> pixels(size_t(width)*height*4);
    auto buffer = wgpuDeviceCreateBuffer(device, &desc);
    auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture = color;
    WGPUTexelCopyBufferInfo to = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    to.buffer = buffer;
    to.layout.bytesPerRow = pitch;
    WGPUExtent3D size{width,height,1};
    wgpuCommandEncoderCopyTextureToBuffer(encoder,&from,&to,&size);
    submit(encoder);
    std::atomic<bool> ok{false};
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowSpontaneous;
    cb.userdata1 = &ok;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *out, void *)
    { *static_cast<std::atomic<bool> *>(out) = status == WGPUMapAsyncStatus_Success; };
    wgpuBufferMapAsync(buffer,WGPUMapMode_Read,0,desc.size,cb);
    wgpuDevicePoll(device,true,nullptr);
    if (!ok)
    {
        wgpuBufferRelease(buffer);
        throw std::runtime_error("WebGPU probe readback failed");
    }
    auto *source = static_cast<const uint16_t *>(wgpuBufferGetConstMappedRange(buffer,0,desc.size));
    for (uint32_t y=0; y<height; ++y)
        std::copy_n(source+y*(pitch/2),width*4,pixels.data()+y*width*4);
    wgpuBufferUnmap(buffer);
    wgpuBufferRelease(buffer);
    return pixels;
}

uint32_t EditorViewport::pick(uint32_t x, uint32_t y)
{
    if (x >= width || y >= height)
        return 0;
    WGPUBufferDescriptor b = WGPU_BUFFER_DESCRIPTOR_INIT;
    b.size = 4;
    b.usage = WGPUBufferUsage_CopyDst | WGPUBufferUsage_MapRead;
    auto buffer = wgpuDeviceCreateBuffer(device, &b);
    auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    WGPUTexelCopyTextureInfo from = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    from.texture = ids;
    from.origin = {x, y, 0};
    WGPUTexelCopyBufferInfo to = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
    to.buffer = buffer;
    WGPUExtent3D size{1, 1, 1};
    wgpuCommandEncoderCopyTextureToBuffer(encoder, &from, &to, &size);
    submit(encoder);
    std::atomic<bool> ok{false};
    WGPUBufferMapCallbackInfo cb = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
    cb.mode = WGPUCallbackMode_AllowSpontaneous;
    cb.userdata1 = &ok;
    cb.callback = [](WGPUMapAsyncStatus status, WGPUStringView, void *out, void *)
    { *static_cast<std::atomic<bool> *>(out) = status == WGPUMapAsyncStatus_Success; };
    wgpuBufferMapAsync(buffer, WGPUMapMode_Read, 0, 4, cb);
    wgpuDevicePoll(device, true, nullptr);
    uint32_t result = 0;
    if (ok)
    {
        result = *static_cast<const uint32_t *>(wgpuBufferGetConstMappedRange(buffer, 0, 4));
        wgpuBufferUnmap(buffer);
    }
    wgpuBufferRelease(buffer);
    return result;
}
} // namespace Canis::WebGPU
