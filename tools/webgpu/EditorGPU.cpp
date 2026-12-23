#include "EditorGPU.hpp"
#include "Renderer.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_metal.h>
#include <iostream>
#include <memory>
#include <unordered_map>

// This ImGui revision selects the current WebGPU C header layout (chained
// attributes and WGPUComputeState) under its Dawn compatibility define.
// The actual device and library are wgpu-native v29.
#define IMGUI_IMPL_WEBGPU_BACKEND_DAWN
// The vendored backend leaves nextInChain uninitialized on its vertex layout.
// Supply a zero-initialized layout without modifying the ImGui submodule.
struct EditorVertexLayout : WGPUVertexBufferLayout
{
    EditorVertexLayout() : WGPUVertexBufferLayout{}
    {
    }
};
#define WGPUVertexBufferLayout EditorVertexLayout
#include "imgui_impl_wgpu.cpp"
#undef WGPUVertexBufferLayout

namespace Canis::WebGPU
{
namespace
{
void clearBindings()
{
    auto &groups = ImGui_ImplWGPU_GetBackendData()->renderResources.ImageBindGroups;
    for (auto &entry : groups.Data)
        if (entry.val_p)
            wgpuBindGroupRelease(static_cast<WGPUBindGroup>(entry.val_p));
    groups.Clear();
}
struct Image
{
    WGPUTexture texture{};
    WGPUTextureView view{};
    unsigned width{}, height{};
    bool used{};
    ~Image()
    {
        if (view)
            wgpuTextureViewRelease(view);
        if (texture)
            wgpuTextureRelease(texture);
    }
};
} // namespace
struct EditorSurface
{
#ifdef __APPLE__
    std::unique_ptr<void, decltype(&SDL_Metal_DestroyView)> metal{nullptr, SDL_Metal_DestroyView};
#endif
    Renderer gpu;
    WGPUDevice device() const
    {
        return gpu.device;
    }
    SDL_Window *window{};
    std::unordered_map<uint64_t, std::unique_ptr<Image>> images, persistent;
    std::vector<std::unique_ptr<Image>> retired;
    void open(SDL_Window *win)
    {
        window = win;
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(win, &w, &h);
        if (w < 1 || h < 1)
            throw std::runtime_error("Empty editor window");
        auto p = SDL_GetWindowProperties(win);
        auto ptr = [p](const char *key) { return SDL_GetPointerProperty(p, key, nullptr); };
#ifdef __APPLE__
        metal.reset(SDL_Metal_CreateView(win));
        if (!metal)
            throw std::runtime_error(SDL_GetError());
        WGPUSurfaceSourceMetalLayer src = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
        src.layer = SDL_Metal_GetLayer(metal.get());
        gpu.initializeDevice(WGPUBackendType_Metal, &src.chain, w, h);
#elif defined(_WIN32)
        WGPUSurfaceSourceWindowsHWND src = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
        src.hinstance = ptr(SDL_PROP_WINDOW_WIN32_INSTANCE_POINTER);
        src.hwnd = ptr(SDL_PROP_WINDOW_WIN32_HWND_POINTER);
        gpu.initializeDevice(WGPUBackendType_D3D12, &src.chain, w, h);
#else
        if (auto display = ptr(SDL_PROP_WINDOW_WAYLAND_DISPLAY_POINTER))
        {
            WGPUSurfaceSourceWaylandSurface src = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
            src.display = display;
            src.surface = ptr(SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER);
            gpu.initializeDevice(WGPUBackendType_Vulkan, &src.chain, w, h);
        }
        else
        {
            WGPUSurfaceSourceXlibWindow src = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
            src.display = ptr(SDL_PROP_WINDOW_X11_DISPLAY_POINTER);
            src.window = SDL_GetNumberProperty(p, SDL_PROP_WINDOW_X11_WINDOW_NUMBER, 0);
            if (!src.display || !src.window)
                throw std::runtime_error("Expected X11 or Wayland");
            gpu.initializeDevice(WGPUBackendType_Vulkan, &src.chain, w, h);
        }
#endif
        ImGui_ImplWGPU_InitInfo init;
        init.Device = gpu.device;
        init.RenderTargetFormat = gpu.colorFormat;
        if (!ImGui_ImplWGPU_Init(&init))
            throw std::runtime_error("Cannot initialize ImGui WebGPU");
        ImGui::GetIO().BackendRendererName = "Canis WebGPU (wgpu-native)";
    }

    uint64_t upload(uint64_t key, unsigned w, unsigned h, const void *rgba)
    {
        auto &image = images[key];
        if (!image || image->width != w || image->height != h)
        {
            image = std::make_unique<Image>();
            image->width = w;
            image->height = h;
            WGPUTextureDescriptor desc = WGPU_TEXTURE_DESCRIPTOR_INIT;
            desc.format = WGPUTextureFormat_RGBA8Unorm;
            desc.size = {w, h, 1};
            desc.usage = WGPUTextureUsage_CopyDst | WGPUTextureUsage_TextureBinding;
            image->texture = wgpuDeviceCreateTexture(gpu.device, &desc);
            image->view = wgpuTextureCreateView(image->texture, nullptr);
        }
        if (!image->used)
        {
            WGPUTexelCopyTextureInfo dest = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
            dest.texture = image->texture;
            WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
            layout.bytesPerRow = w * 4;
            layout.rowsPerImage = h;
            WGPUExtent3D size{w, h, 1};
            wgpuQueueWriteTexture(gpu.queue, &dest, rgba, size_t(w) * h * 4, &layout, &size);
            image->used = true;
        }
        return reinterpret_cast<uintptr_t>(image->view);
    }

    bool present(ImDrawData *draw)
    {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        if (w <= 0 || h <= 0 || SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)
            return false;
        if (unsigned(w) != gpu.config.width || unsigned(h) != gpu.config.height)
        {
            gpu.config.width = w;
            gpu.config.height = h;
            wgpuSurfaceConfigure(gpu.surface, &gpu.config);
        }
        WGPUSurfaceTexture frame = WGPU_SURFACE_TEXTURE_INIT;
        wgpuSurfaceGetCurrentTexture(gpu.surface, &frame);
        if (frame.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal &&
            frame.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal)
        {
            if (frame.texture)
                wgpuTextureRelease(frame.texture);
            if (frame.status == WGPUSurfaceGetCurrentTextureStatus_Outdated)
                wgpuSurfaceConfigure(gpu.surface, &gpu.config);
            else if (frame.status != WGPUSurfaceGetCurrentTextureStatus_Timeout &&
                     unsigned(frame.status) != unsigned(WGPUSurfaceGetCurrentTextureStatus_Occluded))
                throw std::runtime_error("Lost editor surface");
            return false;
        }
        auto encoder = wgpuDeviceCreateCommandEncoder(gpu.device, nullptr);
        WGPURenderPassColorAttachment color = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        color.view = wgpuTextureCreateView(frame.texture, nullptr);
        color.loadOp = WGPULoadOp_Clear;
        color.storeOp = WGPUStoreOp_Store;
        color.clearValue = {.07, .09, .12, 1};
        WGPURenderPassDescriptor passDesc = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        passDesc.colorAttachmentCount = 1;
        passDesc.colorAttachments = &color;
        auto pass = wgpuCommandEncoderBeginRenderPass(encoder, &passDesc);
        ImGui_ImplWGPU_RenderDrawData(draw, pass);
        wgpuRenderPassEncoderEnd(pass);
        wgpuRenderPassEncoderRelease(pass);
        gpu.submit(encoder);
        auto status = wgpuSurfacePresent(gpu.surface);
        wgpuTextureViewRelease(color.view);
        wgpuTextureRelease(frame.texture);
        if (status != WGPUStatus_Success)
            throw std::runtime_error("Could not present editor");
        return true;
    }
};
static thread_local std::unique_ptr<EditorSurface> editor;
bool startEditor(SDL_Window *window)
{
    if (editor)
        return false;
    try
    {
        auto state = std::make_unique<EditorSurface>();
        state->open(window);
        editor = std::move(state);
        return true;
    }
    catch (const std::exception &e)
    {
        std::cerr << "WebGPU editor initialization failed: " << e.what() << std::endl;
        return false;
    }
}
WGPUDevice editorDevice()
{
    return editor ? editor->device() : nullptr;
}
bool editorActive()
{
    return bool(editor);
}
void editorFrame()
{
    // This ImGui version caches raw view addresses without retaining a
    // generation. Release bindings before replacing images or font atlases.
    clearBindings();
    editor->retired.clear();
    for (auto it = editor->images.begin(); it != editor->images.end();)
    {
        if (!it->second->used)
            it = editor->images.erase(it);
        else
        {
            it->second->used = false;
            ++it;
        }
    }
    ImGui_ImplWGPU_NewFrame();
}
uint64_t editorImage(uint64_t key, unsigned w, unsigned h, const void *rgba)
{
    return editor->upload(key, w, h, rgba);
}
uint64_t createEditorImage(unsigned w, unsigned h, const void *rgba)
{
    if (!editor || !w || !h || w > 8192 || h > 8192 || !rgba)
        throw std::runtime_error("Invalid editor image");
    constexpr auto scratch = UINT64_MAX;
    auto id = editor->upload(scratch, w, h, rgba);
    editor->persistent.emplace(id, std::move(editor->images.at(scratch)));
    editor->images.erase(scratch);
    return id;
}
void releaseEditorImage(uint64_t view)
{
    if (!editor)
        return;
    auto entry = editor->persistent.find(view);
    if (entry == editor->persistent.end())
        return;
    // The application may evict a thumbnail after ImGui has queued its image.
    editor->retired.push_back(std::move(entry->second));
    editor->persistent.erase(entry);
}
bool presentEditor(ImDrawData *draw)
{
    return editor->present(draw);
}
void stopEditor()
{
    if (!editor)
        return;
    clearBindings();
    ImGui_ImplWGPU_Shutdown();
    editor.reset();
}
} // namespace Canis::WebGPU
