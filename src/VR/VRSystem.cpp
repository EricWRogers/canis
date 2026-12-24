#include <Canis/VR/VRSystem.hpp>
#include "../GraphicsBackend.hpp"
#include <Canis/OpenGL.hpp>
#include <Canis/Window.hpp>
#include "OpenXRBackend.hpp"
#include "WebGPUXR.hpp"
#include "GLFoveation.hpp"
#include "GLComfortFade.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>

namespace Canis::VR
{
    struct System::Impl
    {
        Config config;
        GLFoveation foveation;
        GLComfortFade comfortFade;
        float fadeOpacity = 0;
        State state;
        Diagnostics diagnostics;
        Matrix4 origin{1.0f};
        std::unique_ptr<OpenXRBackend> backend;
        bool ratesAvailable = false;
        bool receivedGaze = false;
        bool lostGaze = false;
        bool direct = false;
        bool initialized = false;
        bool frameBegun = false;
        GLuint mirror = 0, color = 0, depth = 0;
        Pose simulatedHead{{0.0f, 1.65f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f}, true};
        std::array<Hand, 2> simulatedHands{};
        bool simulatedFocus = true;
        int width = 0, height = 0;
    };
    System::System() : m(std::make_unique<Impl>()) {}
    System::~System() { Shutdown(); }
    bool System::Initialize(Window& window, const Config& config, std::string& error)
    {
        Shutdown();
        m->config = config;
        m->state = {};
        m->diagnostics = {};
        m->origin = Matrix4(1.0f);
        try
        {
            if (!ValidatePlayerSettings(config.player,error)) throw std::runtime_error(error);
            if (!(config.nearClip > 0 && config.farClip > config.nearClip) ||
                !std::isfinite(config.player.localFloorHeight) || config.simulationEyeWidth < 16 || config.simulationEyeWidth > 4096 ||
                config.simulationEyeHeight < 16 || config.simulationEyeHeight > 4096)
                throw std::runtime_error("Invalid VR configuration");
#ifdef CANIS_WEBGPU_PREVIEW
            m->direct = GraphicsBackend::webGPUOnly && config.mode == Mode::Simulated;
#ifdef CANIS_XR_VULKAN
            m->direct = GraphicsBackend::webGPUOnly;
#endif
#endif
            if (!m->direct && !window.PrepareXRBinding()) throw std::runtime_error("Cannot initialize XR graphics binding");
            if (config.mode == Mode::OpenXR)
            {
                m->backend = CreateOpenXRBackend();
                m->backend->Initialize(window, config, m->diagnostics);
            }
            else
            {
                m->diagnostics.runtime = "Canis stereo simulation (not a headset runtime)";
                m->simulatedHead = {{0,config.player.localFloorHeight,0},{1,0,0,0},true};
                m->simulatedFocus = true;
                for (unsigned i = 0; i < 2; ++i)
                {
                    auto& hand = m->simulatedHands[i];
                    hand = {};
                    hand.active = true;
                    hand.grip.valid = hand.aim.valid = true;
                    hand.grip.position = Vector3(i == 0 ? -0.25f : 0.25f, 1.2f, -0.45f);
                    hand.aim = hand.grip;
                }
            }
            m->ratesAvailable = m->receivedGaze = m->lostGaze = false;
            if (config.foveation == FoveationMode::Auto)
                m->config.foveation = m->diagnostics.eyeGazeSupported ? FoveationMode::EyeTracked : FoveationMode::Fixed;
            if (config.foveation != FoveationMode::Off)
            {
                if (GraphicsBackend::webGPUOnly)
                {
                    m->diagnostics.foveation = "off: hardware shading rates unavailable";
#ifdef CANIS_WEBGPU_PREVIEW
                    m->ratesAvailable = m->direct && config.mode == Mode::OpenXR && GPU::SupportsRates();
                    if (m->ratesAvailable)
                        m->diagnostics.foveation = m->config.foveation == FoveationMode::Fixed
                            ? "Vulkan fixed" : "Vulkan gaze, fixed until first valid sample";
#endif
                }
                else if (config.mode == Mode::Simulated)
                    m->diagnostics.foveation = "off: simulation uses full-quality stereo";
                else if (!m->foveation.Supported())
                    m->diagnostics.foveation = "off: GL_NV_shading_rate_image is unavailable on this GPU";
                else if (m->config.foveation == FoveationMode::EyeTracked && !m->diagnostics.eyeGazeSupported)
                    m->diagnostics.foveation = "off: runtime has no supported eye-gaze input";
                else m->diagnostics.foveation = m->config.foveation == FoveationMode::Fixed ? "experimental fixed NVIDIA shading-rate image" : "experimental eye-tracked NVIDIA shading-rate image; invalid gaze uses full quality";
            }
            // Fixed-size spectator target, independent of runtime eye sizes.
            m->width = config.simulationEyeWidth * 2;
            m->height = config.simulationEyeHeight;
#ifdef CANIS_WEBGPU_PREVIEW
            if (m->direct)
            {
                GPU::Start(m->width, m->height);
                m->initialized = true;
                return true;
            }
#endif
            GLint oldFramebuffer = 0, oldTexture = 0, oldRenderbuffer = 0;
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &oldFramebuffer);
            glGetIntegerv(GL_TEXTURE_BINDING_2D, &oldTexture);
            glGetIntegerv(GL_RENDERBUFFER_BINDING, &oldRenderbuffer);
            glGenFramebuffers(1, &m->mirror);
            glBindFramebuffer(GL_FRAMEBUFFER, m->mirror);
            glGenTextures(1, &m->color);
            glBindTexture(GL_TEXTURE_2D, m->color);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m->width, m->height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m->color, 0);
            glGenRenderbuffers(1, &m->depth);
            glBindRenderbuffer(GL_RENDERBUFFER, m->depth);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, m->width, m->height);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, m->depth);
            bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
            // A headset may spend several frames idle before READY; never mirror
            // uninitialized texture contents while waiting for the first frame.
            if (complete)
            {
                GLfloat previousClear[4]; glGetFloatv(GL_COLOR_CLEAR_VALUE, previousClear);
                const bool scissor = glIsEnabled(GL_SCISSOR_TEST);
                glDisable(GL_SCISSOR_TEST); glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
                glClearColor(previousClear[0],previousClear[1],previousClear[2],previousClear[3]);
                if (scissor) glEnable(GL_SCISSOR_TEST);
            }
            glBindFramebuffer(GL_FRAMEBUFFER, oldFramebuffer);
            glBindTexture(GL_TEXTURE_2D, oldTexture);
            glBindRenderbuffer(GL_RENDERBUFFER, oldRenderbuffer);
            if (!complete) throw std::runtime_error("VR mirror framebuffer is incomplete");
            m->initialized = true;
            return true;
        }
        catch (const std::exception& e) { error = e.what(); Shutdown(); return false; }
    }
    void System::Shutdown()
    {
        m->comfortFade.Reset();
        m->fadeOpacity = 0;
        m->foveation.Reset();
        m->backend.reset();
#ifdef CANIS_WEBGPU_PREVIEW
        if (m->direct) GPU::Stop();
#endif
        m->direct = false;
        if (m->depth) glDeleteRenderbuffers(1, &m->depth);
        if (m->color) glDeleteTextures(1, &m->color);
        if (m->mirror) glDeleteFramebuffers(1, &m->mirror);
        m->depth = m->color = m->mirror = 0;
        m->initialized = m->frameBegun = false;
        m->state = {};
    }
    bool System::BeginFrame(std::string& error)
    {
        try
        {
            if (!m->initialized || m->frameBegun) throw std::runtime_error("VR BeginFrame lifecycle violation");
            if (m->backend) m->backend->Begin(m->state);
            else
            {
                m->state.running = true;
                m->state.focused = m->simulatedFocus;
                m->state.head = m->simulatedHead;
                m->state.shouldRender = m->state.head.valid;
                m->state.hands = m->simulatedFocus ? m->simulatedHands : std::array<Hand, 2>{};
                for (unsigned i = 0; i < 2; ++i)
                {
                    auto& eye = m->state.eyes[i];
                    eye.pose = m->simulatedHead;
                    eye.pose.position += eye.pose.orientation * Vector3(i == 0 ? -0.032f : 0.032f, 0, 0);
                    eye.projection = Projection(-PI / 4, PI / 4, -PI / 4, PI / 4, m->config.nearClip, m->config.farClip);
                    eye.width = m->config.simulationEyeWidth;
                    eye.height = m->config.simulationEyeHeight;
                }
            }
            // Preserve each runtime eye's asymmetric field of view while applying scene depth limits.
            SetClipPlanes(m->config.nearClip,m->config.farClip);
            m->frameBegun = m->state.running;
            return true;
        }
        catch (const std::exception& e) { error = e.what(); return false; }
    }
    bool System::RenderAndEndFrame(const RenderEye& render, std::string& error)
    {
        if (!m->frameBegun) return true;
        const auto start = std::chrono::steady_clock::now();
#ifdef CANIS_WEBGPU_PREVIEW
        if (m->direct)
        {
            m->frameBegun = false;
            try
            {
                GPU::fade = m->fadeOpacity;
                if (m->backend)
                    m->backend->RenderEnd(m->state, [&](const Eye &eye, const Matrix4 &view, unsigned fb) {
                        struct Reset { ~Reset() { GPU::useRates = GPU::allowStereo = GPU::rateCapable = false; } } reset;
                        const auto &pair = m->state.eyes;
                        GPU::allowStereo = pair[0].width == pair[1].width && pair[0].height == pair[1].height;
                        GPU::rateCapable = m->ratesAvailable;
                        GPU::useRates = false;
                        if (m->ratesAvailable)
                        {
                            Vector2 center(.5f);
                            const bool tracked = m->config.foveation == FoveationMode::EyeTracked;
                            // Decide once per pair. Never reuse a stale gaze or foveate only one eye.
                            Vector2 left, right;
                            const auto &eyes = m->state.eyes;
                            const bool valid = tracked && m->state.focused &&
                                GazeCenter(m->state.gaze, eyes[0].pose, eyes[0].projection, left) &&
                                GazeCenter(m->state.gaze, eyes[1].pose, eyes[1].projection, right);
                            if (valid)
                            {
                                center = &eye == &eyes[0] ? left : right;
                                if (!m->receivedGaze) std::clog << "OpenXR gaze foveation active\n";
                                m->receivedGaze = true;
                            }
                            else if (m->receivedGaze && !m->lostGaze)
                            {
                                m->lostGaze = true;
                                std::clog << "OpenXR gaze unavailable, restoring full rate until valid\n";
                            }
                            GPU::useRates = !tracked || valid || !m->receivedGaze;
                            GPU::otherX = valid ? right.x : .5f;
                            GPU::otherY = valid ? 1.f - right.y : .5f;
                            GPU::centerX = center.x;
                            GPU::centerY = 1.f - center.y;
                        }
                        render(eye, view, fb);
                    }, m->origin, 0, m->width, m->height);
                else if (m->state.shouldRender)
                    for (const auto &eye : m->state.eyes)
                        render(eye, glm::inverse(m->origin * PoseMatrix(eye.pose)), 0);
            }
            catch (const std::exception &e) { error = e.what(); return false; }
            ++m->diagnostics.frames;
            if (m->state.shouldRender) m->diagnostics.renderedEyes += 2;
            else ++m->diagnostics.skippedFrames;
            m->diagnostics.renderCpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
            return true;
        }
#endif
        GLint oldDraw = 0, oldRead = 0, viewport[4], scissor[4];
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oldDraw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &oldRead);
        glGetIntegerv(GL_VIEWPORT, viewport);
        glGetIntegerv(GL_SCISSOR_BOX, scissor);
        const bool scissorEnabled = glIsEnabled(GL_SCISSOR_TEST);
#ifndef __EMSCRIPTEN__
        const bool srgbEnabled = glIsEnabled(GL_FRAMEBUFFER_SRGB);
        glDisable(GL_FRAMEBUFFER_SRGB);
#endif
        bool ok = true;
        try
        {
            glDisable(GL_SCISSOR_TEST);
            if (m->backend)
            {
                auto foveatedRender = [&](const Eye& eye, const Matrix4& view, unsigned int framebuffer)
                {
                    Vector2 center(0.5f);
                    bool enabled = m->config.foveation == FoveationMode::Fixed;
                    if (m->config.foveation == FoveationMode::EyeTracked)
                        enabled = m->state.focused && GazeCenter(m->state.gaze, eye.pose, eye.projection, center);
                    if (enabled && !GraphicsBackend::webGPUOnly) m->foveation.Begin(eye.width, eye.height, center);
                    try { render(eye, view, framebuffer); }
                    catch (...) { m->foveation.End(); throw; }
                    m->foveation.End();
                    m->comfortFade.Draw(m->fadeOpacity);
                };
                m->backend->RenderEnd(m->state, foveatedRender, m->origin, m->mirror, m->width, m->height);
            }
            else if (m->state.shouldRender)
            {
                glBindFramebuffer(GL_FRAMEBUFFER, m->mirror);
                glClearColor(0.05f, 0.06f, 0.08f, 1);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
                for (unsigned i = 0; i < 2; ++i)
                {
                    const auto& eye = m->state.eyes[i];
                    glViewport(i * eye.width, 0, eye.width, eye.height);
                    glEnable(GL_SCISSOR_TEST);
                    glScissor(i * eye.width, 0, eye.width, eye.height);
                    render(eye, glm::inverse(m->origin * PoseMatrix(eye.pose)), m->mirror);
                    m->comfortFade.Draw(m->fadeOpacity);
                }
            }
            ++m->diagnostics.frames;
            if (m->state.shouldRender) m->diagnostics.renderedEyes += 2;
            else ++m->diagnostics.skippedFrames;
        }
        catch (const std::exception& e) { error = e.what(); ok = false; }
        m->frameBegun = false;
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, oldDraw);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, oldRead);
        glViewport(viewport[0], viewport[1], viewport[2], viewport[3]);
        glScissor(scissor[0], scissor[1], scissor[2], scissor[3]);
        if (scissorEnabled) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
#ifndef __EMSCRIPTEN__
        if (srgbEnabled) glEnable(GL_FRAMEBUFFER_SRGB);
#endif
        m->diagnostics.renderCpuMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        return ok;
    }
    bool System::Haptic(unsigned hand, float amplitude, float seconds)
    {
        if (hand >= 2 || !m->state.focused || !std::isfinite(amplitude) || !std::isfinite(seconds) || seconds <= 0) return false;
        return m->backend && m->backend->Haptic(hand, std::clamp(amplitude, 0.0f, 1.0f), std::min(seconds, 1.0f));
    }
    const State& System::GetState() const { return m->state; }
    const Diagnostics& System::GetDiagnostics() const { return m->diagnostics; }
    const PlayerSettings& System::GetPlayerSettings() const { return m->config.player; }
    bool System::IsSimulated() const { return m->config.mode == Mode::Simulated; }
    void System::SetComfortFade(float opacity) { m->fadeOpacity = std::isfinite(opacity) ? std::clamp(opacity,0.0f,1.0f) : 0.0f; }
    void System::SetOrigin(const Vector3& position, float yaw)
    {
        m->origin = glm::translate(Matrix4(1.0f), position) * glm::rotate(Matrix4(1.0f), yaw, Vector3(0, 1, 0));
    }
    void System::SetOrigin(const Vector3& position, const Quaternion& orientation)
    {
        m->origin = glm::translate(Matrix4(1.0f), position) * glm::mat4_cast(glm::normalize(orientation));
    }
    void System::SetClipPlanes(float nearClip, float farClip)
    {
        if(!std::isfinite(nearClip) || !std::isfinite(farClip) || nearClip<=0 || farClip<=nearClip)
            throw std::invalid_argument("Invalid VR clip planes");
        m->config.nearClip=nearClip;m->config.farClip=farClip;
        for(auto& eye:m->state.eyes)
        {
            eye.projection[2][2]=-(farClip+nearClip)/(farClip-nearClip);
            eye.projection[3][2]=-2*farClip*nearClip/(farClip-nearClip);
        }
    }
    Vector2 System::GetClipPlanes() const { return {m->config.nearClip,m->config.farClip}; }
    const Matrix4& System::GetOrigin() const { return m->origin; }
    Pose System::WorldPose(const Pose& pose) const { return TransformPose(m->origin, pose); }
    void System::SetSimulatedInput(const Pose& head, const std::array<Hand, 2>& hands, bool focused)
    { m->simulatedHead = head; m->simulatedHands = hands; m->simulatedFocus = focused; }
    unsigned int System::MirrorFramebuffer() const { return m->mirror; }
    unsigned int System::MirrorTexture() const { return m->color; }
    int System::MirrorWidth() const { return m->width; }
    int System::MirrorHeight() const { return m->height; }
}
