// Node tiles have their own target so drawing them never replaces either
// editor camera's color or object ID buffer.
bool DrawGraphViewport(ShaderGraphRenderedPreviewCacheEntry &entry, ModelAsset &model,
                       const Matrix4 &projection, const Matrix4 &view, const Matrix4 &matrix, Vector3 eye, int w, int h)
{
    std::vector<ModelAsset::PrimitiveBuild3D> parts;
    if (!model.ExportInspectionPrimitives(parts,nullptr)) return false;
    WebGPU::ViewportFrame frame;
    frame.surfaces.push_back(entry.program);
    auto &camera = frame.camera;
    const auto vp = projection * view;
    const auto inverseProjection = glm::inverse(projection);
    for (int i=0; i<16; ++i)
    {
        camera.vp[i] = vp[i/4][i%4];
        camera.inverseProjection[i] = inverseProjection[i/4][i%4];
    }
    camera.viewport[0]=float(w);
    camera.viewport[1]=float(h);
    camera.viewport[2]=float(Time::TimeSinceLaunch())/1000.f;
    const auto sun=glm::normalize(Vector3(-.4f,-1.f,-.6f));
    for (int c=0; c<3; ++c)
    {
        camera.eyeSpacing[c]=eye[c];
        camera.ambient[c]=Vector3(.24f,.26f,.32f)[c];
        camera.light[c]=sun[c];
        camera.sun[c]=Vector3(1,.95f,.85f)[c]*.85f;
    }
    auto &maps=frame.materials.emplace_back();
    for (size_t i=0; i<maps.size(); ++i)
    {
        if (entry.images[i]<0) continue;
        auto *asset=AssetManager::GetTexture(entry.images[i]);
        if (!asset || !(maps[i]=asset->GetInspectionImage())) return false;
    }
    for (const auto &part : parts)
    {
        const auto offset=uint32_t(frame.vertices.size());
        for (const auto &v : part.vertices)
        {
            const auto p=matrix*Vector4(v.position,1);
            const auto n=glm::mat3(matrix)*v.normal;
            WebGPU::ViewportVertex out{{p.x,p.y,p.z},{1,1,1},1};
            out.uv[0]=v.uv.x; out.uv[1]=v.uv.y;
            for (int c=0;c<3;++c) {out.normal[c]=n[c];out.object[c]=v.position[c];}
            out.object[3]=1;
            for (int axis=0; axis<3; ++axis)
                for (int c=0; c<3; ++c) out.basis[axis][c]=matrix[axis][c];
            frame.vertices.push_back(out);
        }
        for (auto i : part.indices) frame.indices.push_back(offset+i);
    }
    // Scene readers need the cleared studio backdrop copied before the mesh draws.
    auto &batches = entry.program.find("sgScene") != std::string::npos ? frame.alpha : frame.opaqueParts;
    batches.push_back({0,uint32_t(frame.indices.size()),true,0});
    if (!entry.native) entry.native=std::make_unique<WebGPU::EditorViewport>();
    entry.view=entry.native->draw(WebGPU::editorDevice(),w,h,frame);
    if (!entry.view) return false;
    entry.lastDraw=ImGui::GetTime();
    static bool reported=false;
    if (!reported) {Debug::Log("WebGPU native Shader Graph preview");reported=true;}
    return true;
}
