// Included in Editor.cpp alongside the preview renderer.
void Editor::UpdateAssetBrowser()
{
    namespace fs = std::filesystem;
    if (!m_browser) m_browser = std::make_shared<AssetBrowser>();
    auto &b = *m_browser;
    double now = ImGui::GetTime();
    using namespace std::chrono_literals;
    if (b.scan.valid() && b.scan.wait_for(0s) == std::future_status::ready)
    {
        auto next = b.scan.get();
        if (next->incomplete)
        {
            b.status = "Asset scan incomplete. Retrying...";
            return;
        }
        // Drop obsolete GPU targets before any panel submits this frame's draw commands.
        auto prune = [&](auto &cache) {
            for (auto it = cache.begin(); it != cache.end();)
            {
                if (next->files.contains(it->first))
                {
                    ++it;
                    continue;
                }
#ifdef CANIS_WEBGPU_PREVIEW
                Studio::discard(it->first);
#endif
                DestroyRenderTarget(it->second.renderTarget);
                it = cache.erase(it);
            }
        };
        prune(m_materialPreviewCache);
        prune(m_modelPreviewCache);
        std::set<std::string> changed;
        for (auto &[p, f] : next->files)
        {
            auto old = b.index->files.find(p);
            if (old == b.index->files.end() || old->second.time != f.time || old->second.metaTime != f.metaTime ||
                old->second.uses != f.uses)
                changed.insert(p);
        }
        // Propagate changed texture and shader inputs through serialized handles.
        Browser::Paths work(changed.begin(), changed.end());
        for (size_t i = 0; i < work.size(); ++i)
            for (auto &owner : next->files.at(work[i]).usedBy)
                if (changed.insert(owner).second) work.push_back(owner);
        bool shaderChanged = false;
        for (auto &p : changed)
            if (p.ends_with(".vs") || p.ends_with(".fs") || p.ends_with(".wgsl")) shaderChanged = true;
        for (auto &[p, f] : next->files)
        {
            if (f.type != "MODEL" && f.type != "MATERIAL") continue;
            auto bin = fs::path(p);
            bin.replace_extension(".bin");
            if (shaderChanged || changed.contains(p) ||
                (f.type == "MODEL" && (changed.contains(bin.generic_string()) ||
                                       changed.contains("assets/defaults/materials/default.material"))))
            {
                if (!b.index->files.contains(p) && f.fresh) continue;
                if (b.index->files.contains(p)) b.force.insert(p);
                b.queue.push(p);
            }
        }
        b.index = next;
        if (!next->folders.contains(b.folder)) b.navigate("assets");
    }
    if (!b.scan.valid() && now >= b.nextScan)
    {
        b.nextScan = now + 1.5;
        b.scan = std::async(std::launch::async, Browser::scan, b.index);
    }
    if (b.encoding.valid())
    {
        if (b.encoding.wait_for(0s) != std::future_status::ready) return;
        if (!b.encoding.get()) b.status = "Could not save a thumbnail";
    }
    if (b.spin || m_mode != EditorMode::EDIT || ImGui::IsAnyMouseDown()) return;
    bool prepared = b.decoding.valid();
    if (prepared && b.decoding.wait_for(0s) != std::future_status::ready) return;
    if (!prepared && b.queue.order.empty()) return;
    auto p = prepared ? std::exchange(b.decodingPath, {}) : b.queue.take(b.visible);
    std::map<std::string, DecodedImage> inputs;
    if (prepared) inputs = b.decoding.get();
    if (!b.index->files.contains(p) || !Browser::projectPath(p)) return;
    auto &f = b.index->files.at(p);
    bool model = f.type == "MODEL";
    if (f.invalid)
    {
        b.failed.insert(p);
        return;
    }
    auto &cache = (model ? m_modelPreviewCache : m_materialPreviewCache)[p];
    bool force = b.force.erase(p);
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) return;
    auto png = model ? GetModelPreviewCachePath(p) : GetMaterialPreviewCachePath(p);
    // Load an older image first, then replace it on a subsequent frame.
    if (cache.lastRenderSeconds < 0 && fs::exists(png, ec))
    {
        bool loaded = false;
#ifdef CANIS_WEBGPU_PREVIEW
        if (EditorGraphics::UsesWebGPU())
            loaded = Studio::load(p, png);
        else
#endif
        {
            AssetPreviewGLState state;
            EnsureRenderTarget(cache.renderTarget, 256, 256);
            loaded = LoadPngIntoRenderTarget(png, cache.renderTarget);
        }
        if (loaded)
        {
            cache.lastRenderSeconds = 0;
            if (f.fresh && !force)
            {
                b.failed.erase(p);
                return;
            }
            b.force.insert(p);
            b.queue.push(p);
            return;
        }
    }
    if (!prepared && !AssetManager::Has(p))
    {
        Browser::Paths textures;
        for (auto &input : f.uses)
            if (b.index->files.at(input).type == "TEXTURE" && !AssetManager::Has(input)) textures.push_back(input);
        if (!textures.empty())
        {
            b.decodingPath = p;
            if (force) b.force.insert(p);
            b.decoding = std::async(std::launch::async, [textures] {
                std::map<std::string, DecodedImage> images;
                for (auto &path : textures)
                {
                    auto image = DecodeImageRGBA(path);
                    if (image.pixels.empty()) continue;
                    // Keep just a preview-sized working set for this draw.
                    int step = (std::max(image.width, image.height) + 511) / 512;
                    if (step > 1)
                    {
                        DecodedImage small;
                        small.width = (image.width + step - 1) / step;
                        small.height = (image.height + step - 1) / step;
                        small.pixels.resize(size_t(small.width) * small.height * 4);
                        for (int y = 0; y < small.height; y++)
                            for (int x = 0; x < small.width; x++)
                                std::copy_n(image.pixels.data() + 4 * size_t(step) * (y * size_t(image.width) + x),
                                            4, small.pixels.data() + 4 * (y * small.width + x));
                        image = std::move(small);
                    }
                    images.emplace(path, std::move(image));
                }
                return images;
            });
            return;
        }
    }
    if (force)
    {
        cache.diskCacheChecked = true;
        cache.lastSourceCheckSeconds = -1;
        cache.writeTime = fs::file_time_type::min();
    }
    try
    {
        // Shared studio inputs live outside the temporary source's lifetime.
        AssetPreviewGLState state;
        if (model)
            AssetManager::GetMaterial("assets/defaults/materials/default.material");
        else
            AssetManager::GetModel("assets/defaults/models/sphere.glb");
        Browser::PreviewResources resources(p, model);
        resources.decoded = std::move(inputs);
#ifdef CANIS_WEBGPU_PREVIEW
        if (EditorGraphics::UsesWebGPU())
        {
            // Only read back a generated thumbnail when persisting its PNG.
            // The visible gallery samples persistent WebGPU images directly.
            const auto view = Studio::asset(Studio::Thumbnail, p, model);
            std::vector<unsigned char> pixels(256 * 256 * 4);
            if (view && EditorGraphics::Capture(view, 256, 256, pixels.data()))
            {
                constexpr int stride = 256 * 4;
                for (int y=0; y<128; ++y)
                    std::swap_ranges(pixels.begin()+y*stride, pixels.begin()+(y+1)*stride,
                                     pixels.begin()+(255-y)*stride);
                if (Studio::replace(p, pixels.data(), 256, 256))
                {
                    cache.lastRenderSeconds = now;
                    cache.diskCacheChecked = true;
                    b.failed.erase(p);
                    b.encoding = std::async(std::launch::async, [png, pixels=std::move(pixels)] {
                        std::error_code error;
                        std::filesystem::create_directories(png.parent_path(), error);
                        return !error && stbi_write_png(png.string().c_str(),256,256,4,pixels.data(),256*4) != 0;
                    });
                    return;
                }
            }
            Studio::discard(p);
        }
#endif
        unsigned int id = 0;
        if (model ? GetModelPreviewTexture(p, id) : GetMaterialPreviewTexture(p, id))
            b.failed.erase(p);
        else
            b.failed.insert(p);
    }
    catch (const std::exception &e)
    {
        b.failed.insert(p);
        Debug::Warning("Preview failed for %s: %s", p.c_str(), e.what());
    }
}
