namespace Canis {
#ifdef CANIS_WEBGPU_PREVIEW
bool BuildWebGPUSurface(const ShaderGraphDocument &, const MaterialFields &, std::string &, std::array<int,6> &, bool, bool *);
#endif
namespace EditorGraphics {
HostContext::HostContext(ImGuiContext *context)
    : previous(ImGui::GetCurrentContext()), changed(previous != context)
{
    if (!context) throw std::runtime_error("Missing host ImGui context");
    if (changed) ImGui::SetCurrentContext(context);
}

HostContext::~HostContext()
{
    if (changed) ImGui::SetCurrentContext(previous);
}

bool RequestNativeWindow()
{
#ifdef CANIS_WEBGPU_PREVIEW
    GraphicsBackend::webGPUOnly = true;
    return true;
#else
    return false;
#endif
}
struct StudioImage {
#ifdef CANIS_WEBGPU_PREVIEW
    std::shared_ptr<WebGPU::MaterialImage> image;
#endif
};
struct StudioPreview::State {
#ifdef CANIS_WEBGPU_PREVIEW
    WebGPU::EditorViewport viewport;
    WebGPU::Maps images;
    std::string body;
    bool graph = false;
    bool painted = false;
#endif
};
StudioPreview::StudioPreview() : state(std::make_unique<State>()) {}
StudioPreview::~StudioPreview() = default;

StudioTexture UploadStudioTexture(int w, int h, const unsigned char *rgba)
{
#ifdef CANIS_WEBGPU_PREVIEW
    auto image = WebGPU::uploadMaterialImage(WebGPU::editorDevice(), w, h, rgba);
    if (image) return std::make_shared<StudioImage>(StudioImage{image});
#endif
    throw std::runtime_error("Cannot upload studio texture");
}

StudioTexture UploadStudioEnvironment(int w, int h, const float *rgb)
{
#ifdef CANIS_WEBGPU_PREVIEW
    auto device = WebGPU::editorDevice();
    if (!device || !rgb || w<=0 || h<=0 || w>8192 || h>8192 || size_t(w)*h>32000000)
        throw std::runtime_error("Unsupported studio environment");
    auto image = std::make_shared<WebGPU::MaterialImage>();
    image->device = device;
    WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
    desc.format = WGPUTextureFormat_RGBA16Float;
    desc.size = {unsigned(w), unsigned(h), 1};
    desc.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    desc.mipLevelCount = 1;
    for (int n=std::max(w,h); n>1; n/=2) ++desc.mipLevelCount;
    std::vector<uint32_t> packed(size_t(w)*h*2);
    std::vector<float> mip;
    auto texture = wgpuDeviceCreateTexture(device,&desc);
    auto queue = wgpuDeviceGetQueue(device);
    for (unsigned level=0; level<desc.mipLevelCount; ++level)
    {
        for (int i=0;i<w*h;++i)
        {
            packed[2*i] = glm::packHalf2x16({rgb[3*i],rgb[3*i+1]});
            packed[2*i+1] = glm::packHalf2x16({rgb[3*i+2],1.f});
        }
        WGPUTexelCopyTextureInfo dest = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        dest.texture = texture;
        dest.mipLevel = level;
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.bytesPerRow = w*8;
        layout.rowsPerImage = h;
        WGPUExtent3D size{unsigned(w),unsigned(h),1};
        wgpuQueueWriteTexture(queue,&dest,packed.data(),size_t(w)*h*8,&layout,&size);
        if (level+1 == desc.mipLevelCount) break;
        int nw=std::max(1,w/2), nh=std::max(1,h/2);
        std::vector<float> next(size_t(nw)*nh*3);
        for (int y=0;y<nh;++y) for (int x=0;x<nw;++x)
        {
            int count=0;
            auto *out = next.data()+3*(y*nw+x);
            for (int j=y*h/nh;j<(y+1)*h/nh;++j) for (int i=x*w/nw;i<(x+1)*w/nw;++i)
            {
                for (int k=0;k<3;++k) out[k]+=rgb[3*(j*w+i)+k];
                ++count;
            }
            for (int k=0;k<3;++k) out[k]/=count;
        }
        mip.swap(next);
        rgb=mip.data();
        w=nw; h=nh;
    }
    wgpuQueueRelease(queue);
    image->view=wgpuTextureCreateView(texture,nullptr);
    wgpuTextureRelease(texture);
    WGPUSamplerDescriptor sampler=WGPU_SAMPLER_DESCRIPTOR_INIT;
    sampler.addressModeU=WGPUAddressMode_Repeat;
    sampler.minFilter=sampler.magFilter=WGPUFilterMode_Linear;
    sampler.mipmapFilter=WGPUMipmapFilterMode_Linear;
    image->sampler=wgpuDeviceCreateSampler(device,&sampler);
    return std::make_shared<StudioImage>(StudioImage{image});
#else
    throw std::runtime_error("WebGPU unavailable");
#endif
}

void StudioPreview::Compile(const ShaderGraphDocument *graph,
                            const std::vector<std::pair<std::string,StudioTexture>> &textures)
{
#ifdef CANIS_WEBGPU_PREVIEW
    WebGPU::Maps images{};
    std::string body;
    bool painted = false;
    if (graph)
    {
        MaterialFields fields;
        for (size_t i=0;i<textures.size();++i)
        {
            if (!textures[i].second || !textures[i].second->image)
                throw std::runtime_error("Invalid studio texture " + textures[i].first);
            fields.SetTexture(textures[i].first,int(i));
        }
        std::array<int,6> ids{};
        if (!BuildWebGPUSurface(*graph,fields,body,ids,false,&painted)) throw std::runtime_error("Cannot compile studio graph");
        for (size_t i=0;i<ids.size();++i)
            if (ids[i]>=0) images[i]=textures.at(ids[i]).second->image;
    }
    else body=R"WGSL(
    let c=vec4f(v.color,v.alpha)*textureSample(baseMap,baseSampler,v.uv);
    if c.a<.1 {discard;}
    let n=normalize(v.normal);
    let l=normalize(vec3f(.4,.85,.55));
    let diffuse=max(dot(n,l),0.);
    let highlight=pow(max(dot(n,normalize(l+vec3f(.4,.3,.85))),0.),mix(160.,4.,v.surface.x));
    let f0=mix(vec3f(.04),c.rgb,v.surface.z);
    var envLight=c.rgb*.32;
    if v.surface.y>0. {
        let view=normalize(cameraPosition-v.world);
        let fresnel=f0+(1.-f0)*pow(1.-clamp(dot(view,n),0.,1.),5.);
        let r=reflect(-view,n);
        let un=vec2f(.5+atan2(n.z,n.x)/6.2831853,.5-asin(clamp(n.y,-1.,1.))/3.14159265);
        let ur=vec2f(.5+atan2(r.z,r.x)/6.2831853,.5-asin(clamp(r.y,-1.,1.))/3.14159265);
        let a=max(textureSampleLevel(glowMap,glowSampler,un,8.).rgb*v.surface.y,vec3f(0));
        let b=max(textureSampleLevel(glowMap,glowSampler,ur,v.surface.x*8.).rgb*v.surface.y,vec3f(0));
        envLight=c.rgb*(1.-v.surface.z)*a/(1.+a)+fresnel*b/(1.+b);
    }
    return vec4f(envLight+camera.sun.xyz*(c.rgb*(1.-v.surface.z)*diffuse*.78+highlight*f0),c.a);
)WGSL";
    state->graph=graph!=nullptr;
    state->painted=painted;
    state->body=std::move(body);
    state->images=std::move(images);
#endif
}

uint64_t StudioPreview::Draw(int w,int h,const StudioView &settings,const std::vector<StudioVertex> &vertices,
                             const std::vector<StudioPart> &parts)
{
#ifdef CANIS_WEBGPU_PREVIEW
    WebGPU::ViewportFrame frame;
    frame.clear={.055,.078,.11,0};
    auto &camera=frame.camera;
    const auto vp=settings.projection*settings.view;
    const auto inv=glm::inverse(settings.projection);
    std::memcpy(camera.vp,&vp[0][0],64);
    std::memcpy(camera.inverseProjection,&inv[0][0],64);
    camera.viewport[0]=float(w); camera.viewport[1]=float(h); camera.viewport[2]=settings.time;
    const auto direction=glm::normalize(Vector3(-.55f,-1,.1f));
    for (int i=0;i<3;++i) {
        camera.eyeSpacing[i]=settings.eye[i];
        camera.ambient[i]=.26f;
        camera.light[i]=direction[i];
        camera.sun[i]=settings.light[i];
    }
    frame.surfaces.push_back(state->body);
    frame.vertices.reserve(vertices.size());
    frame.indices.reserve(vertices.size());
    for (const auto &part: parts)
    {
        if (part.start<0 || part.count<0 || size_t(part.start)+part.count>vertices.size())
            throw std::runtime_error("Invalid studio mesh range");
        auto &maps=frame.materials.emplace_back(state->images);
        const bool material = !state->graph || state->painted;
        if (material && part.base) maps[0]=part.base->image;
        if (!state->graph && settings.environment) maps[5]=settings.environment->image;
        const auto first=uint32_t(frame.indices.size());
        for (int j=0;j<part.count;++j)
        {
            const auto &v=vertices[part.start+j];
            WebGPU::ViewportVertex out{};
            out.id=1;
            out.alpha=material?part.tint.a:1.f;
            out.uv[0]=v.uv.x; out.uv[1]=v.uv.y;
            out.surface[0]=settings.roughness;
            out.surface[1]=settings.environment?settings.intensity:0;
            out.surface[2]=settings.metallic;
            out.object[3]=1;
            for (int k=0;k<3;++k) {
                out.position[k]=out.object[k]=v.p[k];
                out.normal[k]=v.n[k];
                out.color[k]=material?part.tint[k]:1.f;
                out.basis[k][k]=1;
            }
            frame.indices.push_back(uint32_t(frame.vertices.size()));
            frame.vertices.push_back(out);
        }
        frame.opaqueParts.push_back({first,uint32_t(part.count),true,uint32_t(frame.materials.size()-1)});
    }
    return state->viewport.draw(WebGPU::editorDevice(),w,h,frame);
#else
    return 0;
#endif
}
}
}
