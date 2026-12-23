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

// Read compressed APK data directly into the validated desktop loaders.
// Avoid a second on-disk copy of the replay and allow cancellation during a large read.
class AssetStream final : public std::streambuf
{
    std::unique_ptr<AAsset, decltype(&AAsset_close)> input;
    const std::atomic<bool> &stop;

    std::streamsize xsgetn(char *dst, std::streamsize size) override
    {
        std::streamsize done = 0;
        while (done < size && !stop)
        {
            int n = AAsset_read(input.get(), dst + done, std::min<std::streamsize>(size - done, 256 * 1024));
            if (n <= 0)
                break;
            done += n;
        }
        return done;
    }

  public:
    AssetStream(ANativeActivity *activity, const char *name, const std::atomic<bool> &cancel)
        : input(AAssetManager_open(activity->assetManager, name, AASSET_MODE_STREAMING), AAsset_close),
          stop(cancel)
    {
        if (!input)
            throw std::runtime_error(std::string("Missing asset ") + name);
    }
};

struct Session
{
    std::thread worker;
    std::atomic<bool> stopped{false};
    std::atomic<bool> paused{true};
    unsigned pose = 0;

    template <class T> void load(ANativeActivity *activity, const char *name, T &data)
    {
        AssetStream source(activity, name, stopped);
        std::istream stream(&source);
        data.load(stream);
    }

    std::string shader(ANativeActivity *activity, const char *name)
    {
        std::unique_ptr<AAsset, decltype(&AAsset_close)> input(
            AAssetManager_open(activity->assetManager, name, AASSET_MODE_STREAMING), AAsset_close);
        if (!input)
            throw std::runtime_error("Missing WebGPU shader");
        const auto path = std::string(activity->internalDataPath) + "/" + name;
        std::ofstream file(path, std::ios::binary);
        file.exceptions(std::ios::badbit | std::ios::failbit);
        char chunk[4096];
        int n;
        while ((n = AAsset_read(input.get(), chunk, sizeof chunk)) > 0)
            file.write(chunk, n);
        if (n < 0)
            throw std::runtime_error("Shader asset read failed");
        file.close();
        return path;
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
            // This activity is locked to landscape. Android can deliver the old
            // portrait dimensions before the rotation animation has completed.
            const int firstWidth = ANativeWindow_getWidth(window);
            const int firstHeight = ANativeWindow_getHeight(window);
            const int w = std::max(firstWidth, firstHeight);
            const int h = std::min(firstWidth, firstHeight);
            if (w <= 0 || h <= 0)
                throw std::runtime_error("Invalid native surface size");
            const auto targetWidth =
                std::max(Renderer::width, uint32_t(std::lround(double(w) * Renderer::height / h)));
            const auto targetHeight =
                std::max(Renderer::height, uint32_t(std::lround(double(h) * Renderer::width / w)));
            if (ANativeWindow_setBuffersGeometry(window, targetWidth, targetHeight, 0) != 0)
                throw std::runtime_error("Cannot set native surface size");
            Scene scene;
            load(activity, "scene.bin", scene);
            if (stopped)
                return;
            load(activity, "combat.bin", scene.combat);
            if (stopped)
                return;
            load(activity, "sprites.bin", scene.sprites);
            if (scene.sprites.frames.size() != scene.combat.frames)
                throw std::runtime_error("Mismatched clips");
            WGPUSurfaceSourceAndroidNativeWindow surface = WGPU_SURFACE_SOURCE_ANDROID_NATIVE_WINDOW_INIT;
            surface.window = window;
            Renderer renderer;
            renderer.initialize(scene, shader(activity, "Blockout.wgsl").c_str(), WGPUBackendType_Vulkan,
                                &surface.chain, targetWidth, targetHeight);
            __android_log_print(ANDROID_LOG_INFO, tag, "Native display %dx%d buffer %ux%u", w, h, targetWidth,
                                targetHeight);
            if (auto *post =
                    AAssetManager_open(activity->assetManager, "PostProcess.wgsl", AASSET_MODE_STREAMING))
            {
                AAsset_close(post);
                renderer.setPostProcess(shader(activity, "PostProcess.wgsl").c_str(),
                                        Renderer::studyPasses());
                __android_log_print(ANDROID_LOG_INFO, tag, "Enabled SSAO, fog, bloom and color correction");
            }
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
