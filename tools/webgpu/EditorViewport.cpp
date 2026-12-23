#include "EditorViewport.hpp"
#include "EditorPostShader.hpp"
#include <algorithm>
#include <atomic>
#include <map>
#include <stdexcept>
namespace Canis::WebGPU
{
namespace
{
constexpr char shader[] = R"WGSL(
struct LocalLight {
    positionRange:vec4f, colorIntensity:vec4f, directionOuter:vec4f, cone:vec4f,
}
struct Camera {
    vp:mat4x4f, eyeSpacing:vec4f, light:vec4f, sun:vec4f, ambient:vec4f,
    shadowVP:array<mat4x4f,2>,
    lightCount:u32, cascades:u32, shadowSize:u32, softness:f32,
    viewDepth:vec4f, ranges:vec4f, scale:vec4f,
    lights:array<LocalLight,32>,
    skyRay:mat4x4f, skyMix:vec4f, cloudMin:vec4f, cloudMax:vec4f, cloudWind:vec4f, cloudSun:vec4f,
}
@group(0) @binding(0) var<uniform> camera:Camera;
@group(0) @binding(1) var shadows:texture_depth_2d_array;
@vertex fn shadow(@location(0) position:vec3f, @builtin(instance_index) layer:u32)->@builtin(position) vec4f {
    let p = camera.shadowVP[layer] * vec4f(position,1);
    return vec4f(p.xy,(p.z+p.w)*.5,p.w);
}
// Orthographic shadow maps use the same receiver-plane depth correction,
// cascade transition and distance fade as ShadowSamplingGLSL.hpp.
fn shadowUV(world:vec3f, layer:u32)->vec3f {
    let p = camera.shadowVP[layer] * vec4f(world,1);
    return p.xyz / p.w * vec3f(.5,-.5,.5) + .5;
}
fn slopeAt(p:vec3f)->vec2f {
    let dx = dpdx(p);
    let dy = dpdy(p);
    let det = dx.x*dy.y - dx.y*dy.x;
    if (abs(det) <= .0001*length(dx.xy)*length(dy.xy)) { return vec2f(0); }
    return clamp(vec2f(dx.z*dy.y-dy.z*dx.y, dx.x*dy.z-dy.x*dx.z)/det,vec2f(-4),vec2f(4));
}
fn weights(t:f32)->vec3f {
    return vec3f(.5*(.5-t)*(.5-t),.75-t*t,.5*(.5+t)*(.5+t));
}
fn gap(p:vec3f, slope:vec2f, layer:i32, tap:vec2f)->f32 {
    let size = f32(camera.shadowSize);
    let xy = floor(p.xy*size + tap);
    if (any(xy < vec2f(0)) || any(xy >= vec2f(size))) { return -1.; }
    let receiver = p.z + dot(slope,(xy+.5)/size-p.xy);
    return receiver - textureLoad(shadows,vec2i(xy),layer,0);
}
fn filterMap(p:vec3f, slope:vec2f, layer:i32, scale:vec2f, biasTexels:f32)->f32 {
    if (any(p < vec3f(0)) || any(p >= vec3f(1))) { return 0.; }
    let bias = biasTexels * scale.x / max(scale.y,.0001);
    var radius = 1.;
    if (camera.softness > 0. && scale.x > 0.) {
        let ratio = scale.y * camera.softness / scale.x;
        let search = .7071 * clamp(p.z * ratio,1.,4.);
        var total = 0.;
        var hits = 0.;
        for (var i=0; i<5; i++) {
            let corner = vec2f(f32(i%2), f32(i/2))*2.-1.;
            let depth = gap(p,slope,layer,select(corner*search,vec2f(0),i==4));
            if (depth > bias) { total += depth; hits += 1.; }
        }
        radius = clamp(total * ratio / max(hits,1.),1.,4.);
    }
    let phase = fract(p.xy*f32(camera.shadowSize))-.5;
    let wx = weights(phase.x);
    let wy = weights(phase.y);
    var blocked = 0.;
    for (var y = -1; y <= 1; y++) {
        for (var x = -1; x <= 1; x++) {
            let depth = gap(p,slope,layer,vec2f(f32(x),f32(y))*radius);
            if (depth > bias) { blocked += select(wx[x+1]*wy[y+1],1./9.,radius>1.); }
        }
    }
    return blocked;
}
fn sunlight(world:vec3f, cosine:f32)->f32 {
    if (camera.cascades == 0u) { return 1.; }
    let farUV = shadowUV(world,0u);
    let nearUV = shadowUV(world,1u);
    let farSlope = slopeAt(farUV);
    let nearSlope = slopeAt(nearUV);
    let depth = dot(camera.viewDepth,vec4f(world,1));
    let range = camera.ranges;
    let bias = .55 * clamp(.0008*(1.-cosine)/.0006,1.,3.);
    var fade = 1.;
    if (range.w > 0.) { fade -= smoothstep(range.z,range.w,depth); }
    var nearWeight = 0.;
    var blocked = 0.;
    if (camera.cascades == 2u && depth < range.y && all(nearUV >= vec3f(0)) && all(nearUV < vec3f(1))) {
        nearWeight = 1.-smoothstep(range.x,range.y,depth);
        blocked = nearWeight * filterMap(nearUV,nearSlope,1,camera.scale.zw,bias);
    }
    if (nearWeight < 1.) {
        blocked += (1.-nearWeight)*filterMap(farUV,farSlope,0,camera.scale.xy,bias);
    }
    return 1.-blocked*fade;
}
struct Vertex {
    @builtin(position) clip:vec4f,
    @location(0) world:vec3f,
    @location(1) color:vec3f,
    @location(2) @interpolate(flat) id:u32,
    @location(3) alpha:f32,
    @location(4) uv:vec2f,
    @location(5) normal:vec3f,
    @location(6) surface:vec4f,
    @location(7) glow:vec4f,
    @location(8) baked:vec4f,
}
fn project(world:vec3f) -> vec4f {
    let p = camera.vp * vec4f(world,1);
    return vec4f(p.xy, (p.z+p.w)*0.5, p.w);
}
@vertex fn model(@location(0) p:vec3f,@location(1) color:vec3f,@location(2) id:u32,@location(3) alpha:f32,
                 @location(4) uv:vec2f,@location(5) normal:vec3f,@location(6) surface:vec4f,
                 @location(7) glow:vec4f,@location(8) baked:vec4f)->Vertex{
    var clip = project(p);
    // Line lists have no hardware depth bias. IDs start at one for meshes.
    if (id == 0u) { clip.z -= 0.00001 * clip.w; }
    return Vertex(clip,p,color,id,alpha,uv,normal,surface,glow,baked);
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

fn mappedNormal(v:Vertex)->vec3f {
    let dx = dpdx(v.world);
    let dy = dpdy(v.world);
    let a = dpdx(v.uv);
    let b = dpdy(v.uv);
    let sampled = textureSample(normalMap,normalSampler,v.uv).xyz*2.-1.;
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
fn contribution(n:vec3f, view:vec3f, dir:vec3f, params:vec3f, base:vec3f)->vec3f {
    let diffuse = max(dot(n,dir),0.)*(1.-.4*params.x);
    let shine = pow(max(dot(n,normalize(view+dir)),0.),32.);
    return base*diffuse*mix(1.,.65,params.z) + vec3f(params.y*shine*(1.-.5*params.x));
}
@fragment fn materialShade(v:Vertex)->Result {
    let texel = textureSample(baseMap,baseSampler,v.uv);
    let base = pow(max(texel.rgb*v.color,vec3f(0)),vec3f(2.2));
    let n = mappedNormal(v);
    let view = normalize(camera.eyeSpacing.xyz-v.world);
    let sun = -camera.light.xyz;
    let roughness = textureSample(roughnessMap,roughnessSampler,v.uv)[u32(round(v.surface.w))];
    let spec = textureSample(specularMap,specularSampler,v.uv).r;
    let metal = textureSample(metalMap,metalSampler,v.uv).r;
    let params = saturate(v.surface.xyz*vec3f(roughness,spec,metal));
    let emission = v.glow.xyz*pow(textureSample(glowMap,glowSampler,v.uv).rgb,vec3f(2.2));
    let baked = v.baked.w > .5;
    let indirect = select(camera.ambient.xyz, max(v.baked.rgb,vec3f(0)), baked);
    var lit = base*indirect + emission;
    if (directVisible(camera.sun.w, baked)) {
        lit += contribution(n,view,sun,params,base)*camera.sun.xyz*sunlight(v.world,dot(n,sun));
    }
    lit += localLighting(v,n,view,base,params,true);
    let alpha = v.alpha*texel.a;
    if (alpha <= 0.) { discard; }
    let mapped = saturate((lit*(2.51*lit+.03))/(lit*(2.43*lit+.59)+.14));
    return Result(vec4f(pow(mapped,vec3f(1./2.2)),alpha),v.id);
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
    return Result(vec4f(select(lit, normal*0.5+0.5, camera.light.w>0.5),v.alpha),v.id);
}
@fragment fn lineColor(v:Vertex)->Result{
    return Result(vec4f(v.color,v.alpha),0u);
}
fn radius()->f32 {return max(64.,abs(camera.eyeSpacing.y)*12.);}
@vertex fn plane(@builtin(vertex_index) i:u32)->Vertex{
    let corner = vec2f(f32(i & 1u),f32((i>>1u)&1u));
    let xz = camera.eyeSpacing.xz + (corner*2.-1.)*radius();
    let p=vec3f(xz.x,0,xz.y);
    return Vertex(project(p),p,vec3f(0),0u,1.,vec2f(0),vec3f(0),vec4f(0),vec4f(0),vec4f(0));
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
    b.size = sizeof(ViewportCamera);
    b.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    uniform = wgpuDeviceCreateBuffer(device, &b);
    WGPUShaderSourceWGSL src = WGPU_SHADER_SOURCE_WGSL_INIT;
    src.code = {shader, WGPU_STRLEN};
    WGPUShaderModuleDescriptor sm = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
    sm.nextInChain = &src.chain;
    auto module = wgpuDeviceCreateShaderModule(device, &sm);
    WGPUVertexAttribute attrs[9]{};
    const size_t offsets[] = {offsetof(ViewportVertex, position), offsetof(ViewportVertex, color),
                              offsetof(ViewportVertex, id), offsetof(ViewportVertex, alpha),
                              offsetof(ViewportVertex, uv), offsetof(ViewportVertex, normal),
                              offsetof(ViewportVertex, surface), offsetof(ViewportVertex, emission),
                              offsetof(ViewportVertex, baked)};
    const WGPUVertexFormat formats[] = {WGPUVertexFormat_Float32x3, WGPUVertexFormat_Float32x3,
                                        WGPUVertexFormat_Uint32, WGPUVertexFormat_Float32,
                                        WGPUVertexFormat_Float32x2, WGPUVertexFormat_Float32x3,
                                        WGPUVertexFormat_Float32x4, WGPUVertexFormat_Float32x4,
                                        WGPUVertexFormat_Float32x4};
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
    WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
    // Keep the framebuffer opaque when compositing antialiased grid lines.
    blend.alpha.srcFactor = WGPUBlendFactor_Zero;
    blend.alpha.dstFactor = WGPUBlendFactor_One;
    blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    for (int pass = 0; pass < PassCount; ++pass)
    {
        const bool plane = pass == Grid;
        const bool lines = pass == DepthLines || pass == Overlay;
        WGPUColorTargetState targets[2] = {WGPU_COLOR_TARGET_STATE_INIT, WGPU_COLOR_TARGET_STATE_INIT};
        targets[0].format = WGPUTextureFormat_RGBA16Float;
        targets[1].format = WGPUTextureFormat_R32Uint;
        if (pass != Opaque && pass != Material)
            targets[0].blend = &blend;
        if (plane || lines || pass == Sky)
            targets[1].writeMask = WGPUColorWriteMask_None;
        WGPUFragmentState frag = WGPU_FRAGMENT_STATE_INIT;
        frag.module = module;
        frag.entryPoint = {plane ? "ground" : lines ? "lineColor" : pass >= Material ? "materialShade" : "shade", WGPU_STRLEN};
        frag.targetCount = 2;
        frag.targets = targets;
        WGPUDepthStencilState z = WGPU_DEPTH_STENCIL_STATE_INIT;
        z.format = WGPUTextureFormat_Depth32Float;
        z.depthWriteEnabled = pass == Opaque || pass == AlphaDepth || pass == Material || pass == MaterialDepth ? WGPUOptionalBool_True : WGPUOptionalBool_False;
        z.depthCompare = pass == Overlay ? WGPUCompareFunction_Always :
                         lines ? WGPUCompareFunction_LessEqual : WGPUCompareFunction_Less;
        WGPURenderPipelineDescriptor desc = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        desc.vertex.module = module;
        desc.vertex.entryPoint = {plane ? "plane" : "model", WGPU_STRLEN};
        desc.vertex.bufferCount = plane ? 0 : 1;
        desc.vertex.buffers = plane ? nullptr : &layout;
        desc.primitive.topology =
            plane ? WGPUPrimitiveTopology_TriangleStrip :
            lines ? WGPUPrimitiveTopology_LineList : WGPUPrimitiveTopology_TriangleList;
        desc.depthStencil = &z;
        desc.fragment = &frag;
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
        pipelines[pass] = wgpuDeviceCreateRenderPipeline(device, &desc);
    }
    wgpuShaderModuleRelease(module);
}

void EditorViewport::releaseShadows()
{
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
    if (mapSize == size && layers == count) return;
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
        WGPUBindGroupEntry entries[] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        entries[0].buffer = uniform;
        entries[0].size = sizeof(ViewportCamera);
        entries[1].binding = 1;
        entries[1].textureView = shadowArray;
        WGPUBindGroupDescriptor group = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        group.layout = wgpuRenderPipelineGetBindGroupLayout(pipelines[pass], 0);
        group.entryCount = pass <= AlphaDepth || pass >= Material ? 2 : 1;
        group.entries = entries;
        groups[pass] = wgpuDeviceCreateBindGroup(device, &group);
        wgpuBindGroupLayoutRelease(group.layout);
    }
}
void EditorViewport::releaseTargets()
{
    post.reset();
    if (!color)
        return;
    for (auto v : {colorView, depthView, idView})
        wgpuTextureViewRelease(v);
    for (auto t : {color, depth, ids})
        wgpuTextureRelease(t);
}
EditorViewport::~EditorViewport()
{
    releaseTargets();
    releaseShadows();
    for (auto p : pipelines)
        if (p)
            wgpuRenderPipelineRelease(p);
    for (auto b : {uniform, vertices, indices, casters})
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
        desc.size = {w, h, 1};
        desc.format = format;
        desc.usage = WGPUTextureUsage_RenderAttachment | usage;
        texture = wgpuDeviceCreateTexture(device, &desc);
        view = wgpuTextureCreateView(texture, nullptr);
    };
    make(WGPUTextureFormat_RGBA16Float, WGPUTextureUsage_TextureBinding, color, colorView);
    make(WGPUTextureFormat_Depth32Float, WGPUTextureUsage_TextureBinding, depth, depthView);
    make(WGPUTextureFormat_R32Uint, WGPUTextureUsage_CopySrc, ids, idView);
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
uint64_t EditorViewport::draw(WGPUDevice d, uint32_t w, uint32_t h, const ViewportFrame &frame)
{
    if (!w || !h || w > 8192 || h > 8192 ||
        frame.depthLineVertices + uint64_t(frame.overlayVertices) > frame.vertices.size())
        return 0;
    // Expanded vertices can exceed a device's buffer limit before hitting
    // the geometry exporter's vertex count cap. Decline the whole view.
    if (frame.vertices.size() * sizeof(ViewportVertex) > 256ull * 1024 * 1024)
    {
        WGPULimits limits = WGPU_LIMITS_INIT;
        if (wgpuDeviceGetLimits(d, &limits) != WGPUStatus_Success ||
            frame.vertices.size() > limits.maxBufferSize / sizeof(ViewportVertex)) return 0;
    }
    const auto &camera = frame.camera;
    if (camera.lightCount > 32 || camera.cascades > 2 ||
        (camera.cascades && (!camera.shadowSize || camera.shadowSize > 2048))) return 0;
    if (!device)
        init(d);
    prepareShadows(camera.shadowSize, camera.cascades);
    if (camera.cascades && !frame.shadowIndices.empty())
        upload(casters, WGPUBufferUsage_Index, frame.shadowIndices.data(), frame.shadowIndices.size() * sizeof(uint32_t));
    if (width != w || height != h)
        resize(w, h);
    if (!frame.vertices.empty())
        upload(vertices, WGPUBufferUsage_Vertex, frame.vertices.data(),
           frame.vertices.size() * sizeof(ViewportVertex));
    if (!frame.indices.empty())
        upload(indices, WGPUBufferUsage_Index, frame.indices.data(), frame.indices.size() * sizeof(uint32_t));
    wgpuQueueWriteBuffer(queue, uniform, 0, &frame.camera, sizeof(frame.camera));
    WGPURenderPassColorAttachment outputs[2] = {WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT,
                                                WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT};
    // Reuse the benchmark's effect implementations at the actual panel resolution.
    const bool process = !frame.effects.empty();
    if (process)
    {
        if (!post)
        {
            post = std::make_unique<Renderer>();
            post->device = device;
            post->queue = queue;
            post->colorFormat = WGPUTextureFormat_RGBA16Float;
            post->postWidth = w;
            post->postHeight = h;
            post->color = colorView;
            post->postDepth = depthView;
            post->postModule = post->compileShader(editorPostShader);
        }
        post->setPostProcess(nullptr, frame.effects);
    }
    outputs[0].view = process ? post->postColors[0] : colorView;
    outputs[0].clearValue = frame.clear;
    outputs[1].view = idView;
    outputs[1].clearValue = {0, 0, 0, 0};
    for (auto &out : outputs)
    {
        out.loadOp = WGPULoadOp_Clear;
        out.storeOp = WGPUStoreOp_Store;
    }
    WGPURenderPassDepthStencilAttachment z = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
    z.view = depthView;
    z.depthClearValue = 1;
    z.depthLoadOp = WGPULoadOp_Clear;
    z.depthStoreOp = process ? WGPUStoreOp_Store : WGPUStoreOp_Discard;
    WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    pass.colorAttachmentCount = 2;
    pass.colorAttachments = outputs;
    pass.depthStencilAttachment = &z;
    auto encoder = wgpuDeviceCreateCommandEncoder(device, nullptr);
    for (uint32_t layer = 0; layer < camera.cascades; ++layer)
    {
        WGPURenderPassDepthStencilAttachment target = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
        target.view = slices[layer];
        target.depthClearValue = 1;
        target.depthLoadOp = WGPULoadOp_Clear;
        target.depthStoreOp = WGPUStoreOp_Store;
        WGPURenderPassDescriptor depthPass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        depthPass.depthStencilAttachment = &target;
        auto shadow = wgpuCommandEncoderBeginRenderPass(encoder, &depthPass);
        if (!frame.shadowIndices.empty())
        {
            wgpuRenderPassEncoderSetPipeline(shadow, pipelines[Shadow]);
            wgpuRenderPassEncoderSetBindGroup(shadow, 0, groups[Shadow], 0, nullptr);
            wgpuRenderPassEncoderSetVertexBuffer(shadow, 0, vertices, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderSetIndexBuffer(shadow, casters, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderDrawIndexed(shadow, uint32_t(frame.shadowIndices.size()), 1, 0, 0, layer);
        }
        wgpuRenderPassEncoderEnd(shadow);
        wgpuRenderPassEncoderRelease(shadow);
    }
    auto p = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
    auto bind = [&](Pass pass) {
        wgpuRenderPassEncoderSetPipeline(p, pipelines[pass]);
        wgpuRenderPassEncoderSetBindGroup(p, 0, groups[pass], 0, nullptr);
    };
    // Fill only untouched depth, before transparent objects and editor lines.
    if (frame.materials.empty() && (frame.sky || frame.targetSky || frame.cloudNoise))
        drawSky(p, frame);
    if (!frame.vertices.empty())
        wgpuRenderPassEncoderSetVertexBuffer(p, 0, vertices, 0, WGPU_WHOLE_SIZE);
    if (!frame.indices.empty())
    {
        wgpuRenderPassEncoderSetIndexBuffer(p, indices, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
        const uint32_t opaque = frame.alpha.empty() ? uint32_t(frame.indices.size()) : frame.alpha.front().first;
        if (frame.materials.empty())
        {
            if (opaque)
            {
                bind(Opaque);
                wgpuRenderPassEncoderDrawIndexed(p, opaque, 1, 0, 0, 0);
            }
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
                auto &textures = bindings[{pass, maps}];
                if (!textures)
                {
                    WGPUBindGroupEntry entries[12]{};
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
                    desc.entryCount = 12;
                    desc.entries = entries;
                    textures = wgpuDeviceCreateBindGroup(device, &desc);
                    wgpuBindGroupLayoutRelease(desc.layout);
                }
                bind(pass);
                wgpuRenderPassEncoderSetBindGroup(p, 1, textures, 0, nullptr);
                wgpuRenderPassEncoderDrawIndexed(p, batch.count, 1, batch.first, 0, 0);
            };
            for (const auto &batch : frame.opaqueParts) drawPart(Material, batch);
            if (frame.sky || frame.targetSky || frame.cloudNoise) drawSky(p, frame);
            for (const auto &batch : frame.alpha)
                drawPart(batch.depthWrite ? MaterialDepth : MaterialAlpha, batch);
            for (const auto &entry : bindings) wgpuBindGroupRelease(entry.second);
        }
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
    wgpuRenderPassEncoderEnd(p);
    wgpuRenderPassEncoderRelease(p);
    if (process)
        post->composite(encoder, Camera{}, nullptr, frame.inverseProjection, frame.inverseView);
    submit(encoder);
    return reinterpret_cast<uintptr_t>(colorView);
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
