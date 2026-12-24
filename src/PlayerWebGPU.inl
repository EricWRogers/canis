// Shared Game camera path for a desktop player and each tracked XR eye.
// The XR runtime owns its asymmetric projection and swapchain viewport.
namespace
{
    uint64_t DrawPlayerCamera(Scene &scene, Window &window, float delta, bool eye)
    {
        auto &target = scene.GetRegistry().ctx().emplace<SceneGrid>();
        const auto previous = target;
        target = {};
        target.mode = SceneGrid::Mode::Materials;
        target.requested = true;
        const int w = window.GetScreenWidth(), h = window.GetScreenHeight();
        if (eye)
        {
            if (auto *mesh = scene.GetSystem<MeshRenderer3DSystem>())
                mesh->Update(scene.GetRegistry(),delta);
            if (auto *ui = scene.GetSystem<SpriteRenderer2DSystem>())
                ui->Update(scene.GetRegistry(),delta);
        }
        else
        {
            WebGPU::beginPlayerFrame(!VR::GPU::mirror && !std::getenv("CANIS_IMGUI_PRESENT"));
            scene.GetRegistry().ctx().emplace<PlayerUILayers>().combined = false;
            scene.Render(delta,true);
        }

        if (!target.gameImage)
        {
            WebGPU::ViewportFrame empty;
            auto bg = window.GetClearColor();
            empty.clear = {bg.r,bg.g,bg.b,1};
            target.gameImage = WebGPU::drawViewport(false,w,h,empty);
        }
        if (!eye)
        {
            auto &context = scene.GetRegistry().ctx();
            if (!context.get<PlayerUILayers>().combined && target.gameImage)
                scene.CompositeScreenSpaceUI(0,w,h);
            context.erase<PlayerUILayers>();
        }
        const auto image = target.gameImage;
        target = previous;
        return image;
    }

    // XR_KHR_opengl_enable exposes GL framebuffers. Transfer the completed
    // WebGPU eye, preserving the viewport offset of side-by-side simulation.
    void SubmitWebGPUEye(uint64_t image, const VR::Eye &eye, unsigned framebuffer,
                          RenderTarget &transfer, std::vector<unsigned char> &rgba)
    {
        const int w = eye.width, h = eye.height;
        rgba.resize(size_t(w)*h*4);
        if (!image || !EditorGraphics::Capture(image,w,h,rgba.data()))
            throw std::runtime_error("Could not read WebGPU eye");
        GLint viewport[4], texture;
        glGetIntegerv(GL_VIEWPORT,viewport);
        glGetIntegerv(GL_TEXTURE_BINDING_2D,&texture);
        EnsureRenderTarget(transfer,w,h);
        glBindTexture(GL_TEXTURE_2D,transfer.colorTexture);
        glTexSubImage2D(GL_TEXTURE_2D,0,0,0,w,h,GL_RGBA,GL_UNSIGNED_BYTE,rgba.data());
        glBindTexture(GL_TEXTURE_2D,texture);
        glBindFramebuffer(GL_READ_FRAMEBUFFER,transfer.framebuffer);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER,framebuffer);
        glBlitFramebuffer(0,0,w,h,viewport[0],viewport[1],viewport[0]+viewport[2],
                          viewport[1]+viewport[3],GL_COLOR_BUFFER_BIT,GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER,framebuffer);
    }

    void PresentPlayer(uint64_t image, bool mirror)
    {
        if (!mirror && !VR::GPU::mirror && !std::getenv("CANIS_IMGUI_PRESENT"))
        {
            WebGPU::presentPlayer(image);
            return;
        }
        EditorGraphics::NewFrame();
        ImGui::NewFrame();
        ImGui::GetBackgroundDrawList()->AddImage(ImTextureRef(ImTextureID(image)),{0,0},
            ImGui::GetIO().DisplaySize,{0,mirror ? 1.f : 0.f},{1,mirror ? 0.f : 1.f});
        ImGui::Render();
        EditorGraphics::Render();
    }
}
