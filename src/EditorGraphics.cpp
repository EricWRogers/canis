#include "GraphicsBackend.hpp"
#if CANIS_EDITOR || defined(CANIS_WEBGPU_PREVIEW)
#include <Canis/EditorGraphics.hpp>
#include <Canis/StudioPreview.hpp>
#include <Canis/ShaderGraph.hpp>
#include <Canis/Asset.hpp>
#include <glm/gtc/packing.hpp>
#include <cstring>
#include <stdexcept>
#include <Canis/OpenGL.hpp>
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>
#ifdef CANIS_WEBGPU_PREVIEW
#include "EditorGPU.hpp"
#include "EditorViewport.hpp"
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <unordered_map>
#include <vector>
#endif

namespace Canis::EditorGraphics
{
#ifdef CANIS_WEBGPU_PREVIEW
// Compatibility boundary for panels still producing GL textures. Font atlas
// and native views are owned by WebGPU and never pass through this path.
class PanelImages
{
    struct Edit
    {
        ImDrawCmd *command;
        ImTextureRef saved;
    };
    std::vector<Edit> edits;
    bool importing = false;
    std::unordered_map<GLuint, ImTextureID> views;
    std::vector<unsigned char> bytes;
    GLint texture, pbo, row, rows, pixels, alignment;

  public:
    // Native-only frames never need to query or disturb GL state.
    void beginImport()
    {
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &texture);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &pbo);
        glGetIntegerv(GL_PACK_ROW_LENGTH, &row);
        glGetIntegerv(GL_PACK_SKIP_ROWS, &rows);
        glGetIntegerv(GL_PACK_SKIP_PIXELS, &pixels);
        glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
        glPixelStorei(GL_PACK_ROW_LENGTH, 0);
        glPixelStorei(GL_PACK_SKIP_ROWS, 0);
        glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
    }
    ~PanelImages()
    {

        for (auto &edit : edits)
            edit.command->TexRef = edit.saved;
        if (!importing) return;
        glBindTexture(GL_TEXTURE_2D, texture);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
        glPixelStorei(GL_PACK_ROW_LENGTH, row);
        glPixelStorei(GL_PACK_SKIP_ROWS, rows);
        glPixelStorei(GL_PACK_SKIP_PIXELS, pixels);
        glPixelStorei(GL_PACK_ALIGNMENT, alignment);
    }
    void import(ImDrawData *data)
    {
        for (auto *list : data->CmdLists)
            for (auto &cmd : list->CmdBuffer)
            {
                if (cmd.UserCallback || cmd.TexRef._TexData || cmd.TexRef._TexID > UINT32_MAX)
                    continue;
                const bool mirror = GraphicsBackend::webGPUOnly && GraphicsBackend::xrMirror &&
                                    cmd.TexRef._TexID == GraphicsBackend::mirrorToken;
                const auto id = mirror ? GraphicsBackend::xrMirror : GLuint(cmd.TexRef._TexID);
                if (auto native = WebGPU::spriteImage(id); !mirror && native)
                {
                    edits.push_back({&cmd,cmd.TexRef});
                    cmd.TexRef = ImTextureRef(ImTextureID(reinterpret_cast<uintptr_t>(native->view)));
                    continue;
                }
                if (GraphicsBackend::webGPUOnly && !mirror)
                {
                    static bool reported = false;
                    if (!reported)
                        std::cerr << "Unregistered image in native editor panel: " << id << std::endl;
                    reported = true;
                    const uint32_t missing = 0xffff00ff;
                    edits.push_back({&cmd, cmd.TexRef});
                    cmd.TexRef = ImTextureRef(WebGPU::editorImage(0, 1, 1, &missing));
                    continue;
                }
                if (!importing) { beginImport(); importing = true; }
                auto &view = views[id];
                if (!view)
                {
                    GLint w = 0, h = 0;
                    if (id && glIsTexture(id))
                    {
                        glBindTexture(GL_TEXTURE_2D, id);
                        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
                        glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
                    }
                    if (w > 0 && h > 0 && w <= 8192 && h <= 8192)
                    {
                        bytes.resize(size_t(w) * h * 4);
                        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, bytes.data());
                        view = WebGPU::editorImage(id, w, h, bytes.data());
                    }
                    else
                    {
                        const uint32_t blank = 0;
                        view = WebGPU::editorImage(0, 1, 1, &blank);
                    }
                }
                edits.push_back({&cmd, cmd.TexRef});
                cmd.TexRef = ImTextureRef(view);
            }
    }
    size_t count() const
    {
        return views.size();
    }
};
#endif

bool Initialize(SDL_Window *window, void *context)
{
    if (!ImGui::GetCurrentContext()) return false;
#ifdef CANIS_WEBGPU_PREVIEW
    const char *choice = std::getenv("CANIS_RENDERER");
    if (!choice || !*choice) choice = std::getenv("CANIS_EDITOR_RENDERER");
    if (GraphicsBackend::webGPUOnly || (choice && std::string_view(choice) == "webgpu"))
    {
        if (!ImGui_ImplSDL3_InitForOther(window))
            return false;
        if (WebGPU::startEditor(window))
        {
            std::cout << "CANIS_EDITOR_RENDERER=webgpu" << std::endl;
            return true;
        }
        ImGui_ImplSDL3_Shutdown();
        if (GraphicsBackend::webGPUOnly) return false;
        std::cerr << "Falling back to OpenGL editor" << std::endl;
    }
#endif
    return ImGui_ImplSDL3_InitForOpenGL(window, static_cast<SDL_GLContext>(context)) &&
           ImGui_ImplOpenGL3_Init(OPENGLVERSION);
}
bool UsesWebGPU()
{
#ifdef CANIS_WEBGPU_PREVIEW
    return WebGPU::editorActive();
#else
    return false;
#endif
}
uint32_t PickViewport(uint32_t x, uint32_t y)
{
#ifdef CANIS_WEBGPU_PREVIEW
    return WebGPU::pickViewport(x, y);
#else
    return 0;
#endif
}
void NewFrame()
{
#ifdef CANIS_WEBGPU_PREVIEW
    if (UsesWebGPU())
        WebGPU::editorFrame();
    else
#endif
        ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
}
bool Capture(uint64_t image, unsigned w, unsigned h, unsigned char *pixels)
{
#ifdef CANIS_WEBGPU_PREVIEW
    if (UsesWebGPU())
    {
        if (image || WebGPU::hasPlayerDisplay())
            return WebGPU::captureEditor(nullptr, image, w, h, pixels);

        auto *draw = ImGui::GetDrawData();
        if (!draw)
            return false;
        PanelImages images;
        images.import(draw);
        return WebGPU::captureEditor(draw, 0, w, h, pixels);
    }
#endif
    return false;
}
void Render()
{
#ifdef CANIS_WEBGPU_PREVIEW
    if (UsesWebGPU())
    {
        PanelImages images;
        images.import(ImGui::GetDrawData());
        if (WebGPU::presentEditor(ImGui::GetDrawData()))
        {
            static unsigned frames = 0;
            if (++frames == 1 || frames % 120 == 0)
                std::cout << "WebGPU editor frames=" << frames << " imported textures=" << images.count()
                          << std::endl;
        }
        if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_ViewportsEnable)
        {
            ImGui::UpdatePlatformWindows();
            auto &windows = ImGui::GetPlatformIO().Viewports;
            for (int i = 1; i < windows.Size; ++i)
                if (windows[i]->DrawData)
                    images.import(windows[i]->DrawData);
            ImGui::RenderPlatformWindowsDefault();
        }
        return;
    }
#endif
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}
uint64_t CreateImage(unsigned w, unsigned h, const void *rgba)
{
#ifdef CANIS_WEBGPU_PREVIEW
    if (UsesWebGPU())
        return WebGPU::createEditorImage(w, h, rgba);
#endif
    GLint previous = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &previous);
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glBindTexture(GL_TEXTURE_2D, previous);
    return texture;
}
void ReleaseImage(uint64_t id)
{
    if (!id)
        return;
#ifdef CANIS_WEBGPU_PREVIEW
    if (id > UINT32_MAX)
    {
        WebGPU::releaseEditorImage(id);
        return;
    }
#endif
    if (SDL_GL_GetCurrentContext())
    {
        const GLuint texture = GLuint(id);
        glDeleteTextures(1, &texture);
    }
}
void Shutdown()
{
#ifdef CANIS_WEBGPU_PREVIEW
    if (UsesWebGPU())
    {
        WebGPU::clearSpriteImages();
        WebGPU::stopEditor();
    }
    else
#endif
        ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
}
} // namespace Canis::EditorGraphics
#include "StudioPreview.inl"
#endif
