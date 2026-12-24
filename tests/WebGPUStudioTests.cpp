// Exercise the same SDK surface used by CanisAssets without a catalog or GL.
#include <Canis/EditorGraphics.hpp>
#include <Canis/IOManager.hpp>
#include <Canis/ShaderGraph.hpp>
#include <Canis/StudioPreview.hpp>
#include <Canis/VfxGraph.hpp>
#include <Canis/Window.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <iostream>
#include <stdexcept>

using namespace Canis;
using namespace Canis::EditorGraphics;

static void require(bool condition, const char *message)
{
    if (!condition) throw std::runtime_error(message);
}

static void checkStudio()
{
    constexpr int w = 127, h = 95;
    auto read = [](uint64_t image) {
        std::vector<uint8_t> rgba(w*h*4);
        require(image && Capture(image,w,h,rgba.data()), "Cannot read native preview");
        return rgba;
    };
    DecodedImage pixels;
    pixels.width = pixels.height = 4;
    pixels.pixels.assign(64,255);
    auto handle = UploadDecodedImage(pixels);
    require(handle.id != 0, "Dynamic upload failed");
    ReleaseUploadedImage(handle);
    require(!handle.id, "Dynamic image was not released");

    StudioPreview studio;
    std::vector<StudioVertex> vertices{{{-.8f,-.8f,0},{0,0,1},{0,0}},
                                       {{.8f,-.8f,0},{0,0,1},{1,0}},
                                       {{0,.8f,0},{0,0,1},{.5f,1}}};
    std::vector<StudioPart> parts{{0,3,UploadStudioTexture(4,4,pixels.pixels.data()),Color(1)}};
    StudioView view{Matrix4(1),Matrix4(1),{0,0,2},{.4f,.4f,.4f},0,.5f,0,1,{}};
    studio.Compile(nullptr,{});
    // Capture before the first interactive frame, as the RPC preview does.
    auto plain = read(studio.Draw(w,h,view,vertices,parts));
    require(!plain[3] && plain[(w*(h/2)+w/2)*4+3]==255,"Wrong studio image bounds");
    std::vector<float> hdr(8*4*3, 2.f);
    view.environment = UploadStudioEnvironment(8,4,hdr.data());
    auto lit = read(studio.Draw(w,h,view,vertices,parts));
    require(plain!=lit,"HDR lighting missing");
    auto graph = MakeDefaultShaderGraphDocument();
    studio.Compile(&graph,{});
    auto shaded = read(studio.Draw(w,h,view,vertices,parts));
    require(shaded!=lit && shaded[(w*(h/2)+w/2)*4+3]==255,"Shader Graph preview missing");

    auto textured = graph;
    textured.nodes.front().type = "Texture2D";
    textured.nodes.front().texturePath = "assets/only-in-host.png";
    const auto uniform = "sg_texture_" + std::to_string(textured.nodes.front().id);
    auto rejected = [&](const auto &maps) {
        try { studio.Compile(&textured,maps); }
        catch (const std::runtime_error &) { return true; }
        return false;
    };
    std::vector<std::pair<std::string,StudioTexture>> maps;
    require(rejected(maps),"Missing studio texture accepted");
    maps.emplace_back(uniform,StudioTexture{});
    require(rejected(maps),"Null studio texture accepted");
    require(read(studio.Draw(w,h,view,vertices,parts))==shaded,"Failed compile lost the previous preview");
    maps.front().second = UploadStudioTexture(4,4,pixels.pixels.data());
    studio.Compile(&textured,maps);
    require(read(studio.Draw(w,h,view,vertices,parts))[(w*(h/2)+w/2)*4+3]==255,"Texture recovery failed");

    VfxSystem sim;
    sim.Load(VfxPreset("Aurora"));
    VfxPreview preview;
    const auto projection=glm::perspective(.75f,float(w)/h,.03f,200.f);
    const auto camera=glm::lookAt(Vector3(0,2,6),Vector3(0,1,0),Vector3(0,1,0));
    sim.Advance(.5f);
    auto first=read(preview.RenderNative(sim,w,h,projection,camera));
    sim.Advance(.25f);
    require(first!=read(preview.RenderNative(sim,w,h,projection,camera)),"Static VFX");
    std::cout << "Native studio passed: dynamic image, HDR, shader graph, animated VFX, GLcontext=0\n";
}

int main(int, char **)
try
{
    require(RequestNativeWindow(),"No native editor support");
    Window window("Canis studio test",384,256,true);
    HostContext host(ImGui::CreateContext());
    ImGui::GetIO().IniFilename=nullptr;
    require(Initialize(static_cast<SDL_Window *>(window.GetSDLWindow()),nullptr),"Cannot start WebGPU");
    require(UsesWebGPU() && !SDL_GL_GetCurrentContext(),"Unexpected GL context");
    checkStudio();
    Shutdown();
    ImGui::DestroyContext();
    return 0;
}
catch (const std::exception &e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
