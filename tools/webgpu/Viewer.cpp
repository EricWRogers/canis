#include "Window.hpp"
#include <chrono>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <iomanip>
#include <iostream>

using namespace Canis::WebGPU;
using Clock = std::chrono::steady_clock;
int main(int argc, char **argv)
try
{
    if (argc < 3)
        throw std::runtime_error(
            "CanisWebGPUViewer scene.bin Blockout.wgsl [presented frames] [combat.bin] [sprites.bin]");
    int limit = argc > 3 ? std::stoi(argv[3]) : 0;
    if (limit < 0 || limit > 100000)
        throw std::runtime_error("Expected 0..100000 frames");
    std::vector<double> intervals;
    intervals.reserve(limit);
    Scene scene;
    scene.load(argv[1]);
    if (argc > 4)
        scene.combat.load(argv[4]);
    if (argc > 5)
    {
        scene.sprites.load(argv[5]);
        if (scene.sprites.frames.size() != scene.combat.frames)
            throw std::runtime_error("Sprite and combat clips have different lengths");
    }
    if (!SDL_Init(SDL_INIT_VIDEO))
        throw std::runtime_error(SDL_GetError());
    struct Quit
    {
        ~Quit()
        {
            SDL_Quit();
        }
    } quit;
    Window window;
    window.open(scene, argv[2]);
    if (auto path = std::getenv("CANIS_WEBGPU_POST_STUDY"))
        window.renderer.setPostProcess(path, Renderer::studyPasses());
    auto path = Path::Bundle;
    bool orbit = true;
    glm::vec3 eye(-4, 1.65f, 21);
    float yaw = 0, pitch = 0;
    auto start = Clock::now(), last = start;
    auto lastPresented = start;
    int frames = 0;
    SDL_SetWindowTitle(window.handle.get(),
                       "Canis WebGPU | Space: free camera | WASD + mouse | 1-4: draw mode | Esc: close");
    while (!limit || frames < limit)
    {
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
                return limit ? 1 : 0;
            if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat && !limit)
            {
                switch (event.key.key)
                {
                case SDLK_ESCAPE:
                    return 0;
                case SDLK_SPACE:
                    orbit = !orbit;
                    SDL_SetWindowRelativeMouseMode(window.handle.get(), !orbit);
                    break;
                case SDLK_1:
                    path = Path::PerMesh;
                    break;
                case SDLK_2:
                    path = Path::Merged;
                    break;
                case SDLK_4:
                    path = Path::Bundle;
                    break;
                case SDLK_3:
                    path = Path::Indirect;
                    break;
                }
            }
            if (!orbit && event.type == SDL_EVENT_MOUSE_MOTION)
            {
                yaw += .0025f * event.motion.xrel;
                pitch = std::clamp(pitch - .0025f * event.motion.yrel, -1.54f, 1.54f);
            }
        }
        auto now = Clock::now();
        float dt = std::min(.1f, std::chrono::duration<float>(now - last).count());
        last = now;
        Camera frame = scene.cameras.front();
        if (orbit && scene.combat.frames)
            frame = scene.spectator;
        else if (orbit)
        {
            float a = limit ? float(frames) * 6.2831853f / 180
                            : std::chrono::duration<float>(now - start).count() * .25f;
            const glm::vec3 orbitEye(14 * sin(a), 8 + 5 * cos(2 * a), 21 * cos(a));
            std::copy_n(glm::value_ptr(orbitEye), 3, frame.eye);
            auto view = glm::lookAt(orbitEye, glm::vec3(0, 1, 0), glm::vec3(0, 1, 0));
            auto clip = glm::perspectiveRH_ZO(glm::radians(65.f), 1280.f / 720.f, .1f, 150.f) * view;
            std::copy_n(glm::value_ptr(clip), 16, frame.vp);
        }
        else
        {
            auto keys = SDL_GetKeyboardState(nullptr);
            glm::vec3 look(sin(yaw) * cos(pitch), sin(pitch), -cos(yaw) * cos(pitch));
            auto right = glm::normalize(glm::cross(look, glm::vec3(0, 1, 0)));
            eye += dt * 8.f *
                   (look * float(keys[SDL_SCANCODE_W] - keys[SDL_SCANCODE_S]) +
                    right * float(keys[SDL_SCANCODE_D] - keys[SDL_SCANCODE_A]) +
                    glm::vec3(0, 1, 0) * float(keys[SDL_SCANCODE_E] - keys[SDL_SCANCODE_Q]));
            std::copy_n(glm::value_ptr(eye), 3, frame.eye);
            auto clip = glm::perspectiveRH_ZO(glm::radians(65.f), 1280.f / 720.f, .1f, 150.f) *
                        glm::lookAt(eye, eye + look, glm::vec3(0, 1, 0));
            std::copy_n(glm::value_ptr(clip), 16, frame.vp);
        }
        const auto pose = limit ? frames : uint32_t(std::chrono::duration<double>(now - start).count() * 60);
        if (window.renderer.draw(frame, path, false, pose))
        {
            ++frames;
            if (limit)
            {
                const auto presented = Clock::now();
                intervals.push_back(
                    std::chrono::duration<double, std::milli>(presented - lastPresented).count());
                lastPresented = presented;
            }
        }
        else
            SDL_Delay(10);
        if (limit && std::chrono::duration<float>(now - start).count() > 90.f)
            throw std::runtime_error("Presentation timeout");
    }
    window.renderer.wait();
    double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
    std::sort(intervals.begin(), intervals.end());
    auto percentile = [&](double p) { return intervals[size_t(std::ceil(p * intervals.size())) - 1]; };
    std::cout << std::fixed << std::setprecision(3) << "Intervals ms p50=" << percentile(.50)
              << " p95=" << percentile(.95) << " p99=" << percentile(.99) << " max=" << intervals.back()
              << std::endl
              << "present " << window.renderer.presentationMode()
              << (scene.combat.frames ? " combat bundle + redraw shadows frames="
                                      : " bundle + cached shadows frames=")
              << frames << " ms/frame=" << elapsed * 1000 / frames << " fps=" << frames / elapsed
              << std::endl;
}
catch (const std::exception &e)
{
    std::cerr << e.what() << std::endl;
    return 1;
}
