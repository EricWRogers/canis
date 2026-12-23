#include "../Renderer.hpp"
#include <android/asset_manager.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <android/native_window.h>
#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

namespace
{
using namespace Canis::WebGPU;
using Clock = std::chrono::steady_clock;
constexpr const char *tag = "CanisSwitchyard";

// Use the same validated files as the desktop renderer. Stream one at a
// time so the APK need not be unpacked into an extra in-memory copy.
std::string extract(ANativeActivity *activity, const char *name, const std::atomic<bool> &stop)
{
    std::unique_ptr<AAsset, decltype(&AAsset_close)> input(
        AAssetManager_open(activity->assetManager, name, AASSET_MODE_STREAMING), AAsset_close);
    if (!input)
        throw std::runtime_error(std::string("Missing asset ") + name);
    auto path = std::string(activity->internalDataPath) + "/" + name;
    std::ofstream out(path, std::ios::binary);
    out.exceptions(std::ios::badbit | std::ios::failbit);
    std::vector<char> buffer(256 * 1024);
    for (;;)
    {
        if (stop)
            throw std::runtime_error("Surface closed during asset loading");
        int count = AAsset_read(input.get(), buffer.data(), buffer.size());
        if (count < 0)
            throw std::runtime_error("Android asset read failed");
        if (!count)
            break;
        out.write(buffer.data(), count);
    }
    out.close();
    return path;
}

struct Session
{
    std::thread worker;
    std::atomic<bool> stopped{false};
    std::atomic<bool> paused{true};
    unsigned pose = 0;
    bool extracted = false;

    std::string asset(ANativeActivity *activity, const char *name)
    {
        // Reuse only files written by this activity, never a prior APK version.
        return extracted ? std::string(activity->internalDataPath) + "/" + name
                         : extract(activity, name, stopped);
    }

    void stop()
    {
        stopped = true;
        if (worker.joinable())
            worker.join();
    }
    ~Session()
    {
        stop();
    }

    void run(ANativeActivity *activity, ANativeWindow *window)
    {
        try
        {
            // Keep every rendered pixel and expand the surface for black bars.
            // A fixed 16:9 buffer alone would stretch on a wider phone.
            const auto w = ANativeWindow_getWidth(window), h = ANativeWindow_getHeight(window);
            if (w <= 0 || h <= 0)
                throw std::runtime_error("Invalid native surface size");
            const auto targetWidth =
                std::max(Renderer::width, uint32_t(std::lround(double(w) * Renderer::height / h)));
            const auto targetHeight =
                std::max(Renderer::height, uint32_t(std::lround(double(h) * Renderer::width / w)));
            if (ANativeWindow_setBuffersGeometry(window, targetWidth, targetHeight, 0) != 0)
                throw std::runtime_error("Cannot set native surface size");
            Scene scene;
            scene.load(asset(activity, "scene.bin").c_str());
            if (stopped)
                return;
            scene.combat.load(asset(activity, "combat.bin").c_str());
            if (stopped)
                return;
            scene.sprites.load(asset(activity, "sprites.bin").c_str());
            if (scene.sprites.frames.size() != scene.combat.frames)
                throw std::runtime_error("Mismatched clips");
            WGPUSurfaceSourceAndroidNativeWindow surface = WGPU_SURFACE_SOURCE_ANDROID_NATIVE_WINDOW_INIT;
            surface.window = window;
            Renderer renderer;
            renderer.initialize(scene, asset(activity, "Blockout.wgsl").c_str(), WGPUBackendType_Vulkan,
                                &surface.chain, targetWidth, targetHeight);
            extracted = true;
            __android_log_print(ANDROID_LOG_INFO, tag, "Native display %dx%d buffer %ux%u", w, h, targetWidth,
                                targetHeight);
            const unsigned length = scene.combat.frames;
            __android_log_print(ANDROID_LOG_INFO, tag,
                                "Ready Vulkan %ux%u %s poses=%u materials=%zu HUD=%zu resume=%u",
                                Renderer::width, Renderer::height, renderer.presentationMode(), length,
                                scene.combat.batches.size(), scene.sprites.frames.size(), pose);
            // The renderer owns GPU copies and the animation streams.
            const Camera sceneCamera = scene.spectator;
            scene = {};
            std::vector<double> intervals;
            intervals.reserve(length);
            auto last = Clock::now();
            while (!stopped)
            {
                if (paused)
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    intervals.clear();
                    last = Clock::now();
                    continue;
                }
                if (!renderer.draw(sceneCamera, Path::Bundle, true, pose))
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    continue;
                }
                pose = (pose + 1) % length;
                auto now = Clock::now();
                intervals.push_back(std::chrono::duration<double, std::milli>(now - last).count());
                last = now;
                if (intervals.size() == length)
                {
                    double sum = 0;
                    for (auto value : intervals)
                        sum += value;
                    std::sort(intervals.begin(), intervals.end());
                    __android_log_print(ANDROID_LOG_INFO, tag,
                                        "Presented frames=%u fps=%.3f p50_ms=%.3f p99_ms=%.3f max_ms=%.3f",
                                        length, length * 1000. / sum, intervals[length / 2],
                                        intervals[(length * 99 - 1) / 100], intervals.back());
                    intervals.clear();
                }
            }
            renderer.wait();
        }
        catch (const std::exception &e)
        {
            if (!stopped)
                __android_log_print(ANDROID_LOG_ERROR, tag, "Preview failed: %s", e.what());
        }
    }
};

Session &session(ANativeActivity *activity)
{
    return *static_cast<Session *>(activity->instance);
}
} // namespace

extern "C" void ANativeActivity_onCreate(ANativeActivity *activity, void *, size_t)
{
    activity->instance = new Session;
    auto &callbacks = *activity->callbacks;
    callbacks.onResume = [](ANativeActivity *a) { session(a).paused = false; };
    callbacks.onPause = [](ANativeActivity *a) { session(a).paused = true; };
    callbacks.onNativeWindowCreated = [](ANativeActivity *a, ANativeWindow *window) {
        auto &s = session(a);
        s.stop();
        s.stopped = false;
        s.worker = std::thread([a, window] { session(a).run(a, window); });
    };
    // Android guarantees the surface only until this callback returns.
    callbacks.onNativeWindowDestroyed = [](ANativeActivity *a, ANativeWindow *) { session(a).stop(); };
    callbacks.onDestroy = [](ANativeActivity *a) {
        delete &session(a);
        a->instance = nullptr;
    };
}
