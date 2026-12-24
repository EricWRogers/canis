// Render all faces into a private target. Nested camera renders must leave
// the Scene and Game image handles and their picking targets untouched.
void MeshRenderer3DSystem::CaptureNativeProbe(const LightingProbe &probe, const LightingScenario *scenario,
    std::vector<float> &cube, std::array<Vector3,9> &sh)
{
    constexpr unsigned size = 64;
    constexpr Vector3 directions[] = {{1,0,0},{-1,0,0},{0,1,0},{0,-1,0},{0,0,1},{0,0,-1}};
    constexpr Vector3 up[] = {{0,-1,0},{0,-1,0},{0,0,1},{0,0,-1},{0,-1,0},{0,-1,0}};
    auto &registry = scene->GetRegistry();
    auto &grid = registry.ctx().emplace<SceneGrid>();
    const auto saved = grid;
    auto reset = [&] {
        grid = saved;
        m_capturingProbe = false;
        m_probeCaptureScenario = nullptr;
    };
    WebGPU::EditorViewport target;
    cube.resize(6 * size * size * 4);
    sh = {};
    float total = 0;
    m_capturingProbe = true;
    m_probeCaptureScenario = scenario;
    m_probePosition = probe.position;
    m_probeNear = probe.nearClip;
    m_probeFar = probe.farClip;
    m_probeProjection = glm::perspective(glm::radians(90.f),1.f,m_probeNear,m_probeFar);
    grid = {};
    grid.mode = SceneGrid::Mode::Materials;
    grid.requested = true;
    try
    {
        for (unsigned face=0; face<6; ++face)
        {
            WebGPU::ViewportFrame frame;
            grid.probeFrame = &frame;
            m_probeView = glm::lookAt(probe.position, probe.position + directions[face], up[face]);
            Update(registry, 0);
            if (!frame.camera.viewport[3] || !target.draw(WebGPU::editorDevice(),size,size,frame))
                throw std::runtime_error("WebGPU probe face render failed");
            auto half = target.readRadiance();
            for (unsigned y=0; y<size; ++y)
                for (unsigned x=0; x<size; ++x)
                {
                    // WebGPU readback starts at the top. Canis stores cube faces bottom-up.
                    const auto src = ((size-1-y)*size+x)*4;
                    auto *out = cube.data()+((face*size+y)*size+x)*4;
                    for (int c=0;c<4;++c)
                    {
                        const float value = glm::unpackHalf1x16(half[src+c]);
                        out[c] = std::isfinite(value) ? std::max(0.f,value) : 0.f;
                    }
                    const float u=2*(x+.5f)/size-1, v=2*(y+.5f)/size-1;
                    const float weight=1/std::pow(1+u*u+v*v,1.5f);
                    const auto basis=ProbeSHBasis(ProbeTexelDirection(face,u,v));
                    for (int j=0;j<9;++j)
                        sh[j] += Vector3(out[0],out[1],out[2])*(basis[j]*weight);
                    total += weight;
                }
        }
    }
    catch (...) { reset(); throw; }
    reset();
    for (int j=0;j<9;++j)
        sh[j] *= (4*glm::pi<float>()/total)*(j==0 ? 1.f : j<4 ? 2.f/3.f : .25f);
    Debug::Log("WebGPU captured six HDR reflection probe faces");
}

static void SaveNativeProbe(const std::string &path, uint64_t fingerprint, const std::vector<float> &cube,
                            const std::array<Vector3,9> &sh)
{
    if (path.empty()) return;
    const auto parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) std::filesystem::create_directories(parent);
    const auto temporary = path+".tmp";
    std::ofstream file(temporary,std::ios::binary);
    const uint64_t header[] = {0x43414e4953505231ULL,fingerprint,64};
    file.write(reinterpret_cast<const char*>(header),sizeof(header));
    file.write(reinterpret_cast<const char*>(cube.data()),cube.size()*sizeof(float));
    file.write(reinterpret_cast<const char*>(sh.data()),sizeof(sh));
    file.close();
    if (!file) throw std::runtime_error("Could not write WebGPU lighting probe: "+path);
    std::filesystem::rename(temporary,path);
}
