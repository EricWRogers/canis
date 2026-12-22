#pragma once
#include "ScriptDebugger.hpp"
#if defined(__linux__)
#include <sys/prctl.h>
#endif
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace Canis::ScriptEditing
{
// Only the companion owns the adapter. At a native breakpoint all threads
// in the editor (including this polling loop) can be suspended.
class PlayDebugger
{
    SDL_Process *child = nullptr;
    std::string pending;
    bool detaching = false;
#if defined(__linux__)
    bool authorized = false;
#endif
    std::map<std::string, std::set<int>> sent;
    void Release()
    {
#if defined(__linux__)
        if (authorized)
            prctl(PR_SET_PTRACER, 0);
        authorized = false;
#endif
        SDL_DestroyProcess(child);
        child = nullptr;
        pending.clear();
        sent.clear();
        detaching = false;
    }

  public:
    bool Active() const
    {
        return child != nullptr;
    }
    void Attach(Debugger &debug)
    {
        if (child || debug.Active())
            return;
        const char *base = SDL_GetBasePath();
        if (!base)
        {
            debug.status = SDL_GetError();
            return;
        }
#ifdef _WIN32
        auto path = (std::filesystem::path(base) / "CanisPlayDebugger.exe").string();
        const int pid = _getpid();
#else
        auto path = (std::filesystem::path(base) / "CanisPlayDebugger").string();
        const int pid = getpid();
#endif
        const char *args[] = {path.c_str(), nullptr};
        child = SDL_CreateProcess(args, true);
        if (!child)
        {
            debug.status = "Could not open Play debugger: " + std::string(SDL_GetError());
            return;
        }
#if defined(__linux__)
        // Scope Linux's tracing exception to this one editor-owned process
        // and its adapter. Revoke it as soon as the companion exits.
        if (!debug.managed)
        {
            auto id = SDL_GetNumberProperty(SDL_GetProcessProperties(child), SDL_PROP_PROCESS_PID_NUMBER, 0);
            if (id <= 0 || prctl(PR_SET_PTRACER, id) != 0)
            {
                debug.status = "Could not authorize the Play debugger on Linux";
                SDL_KillProcess(child, true);
                SDL_WaitProcess(child, true, nullptr);
                Release();
                return;
            }
            authorized = true;
        }
#endif
        sent = debug.breakpoints;
        pending =
            nlohmann::json{{"pid", pid}, {"managed", debug.managed}, {"breakpoints", sent}, {"watches", debug.watches}}
                .dump() +
            "\n";
        debug.status = "Play debugger open";
    }
    void Detach()
    {
        if (!child || detaching)
            return;
        detaching = true;
        pending += "{}\n";
        Flush();
    }
    void Flush()
    {
        if (!pending.empty())
        {
            auto *pipe = SDL_GetProcessInput(child);
            pending.erase(0, SDL_WriteIO(pipe, pending.data(), pending.size()));
            SDL_FlushIO(pipe);
        }
    }
    void Tick(Debugger &debug, bool playing)
    {
        if (!child)
            return;
        int code = 0;
        if (SDL_WaitProcess(child, false, &code))
        {
            Release();
            debug.status = code ? "Play debugger disconnected with an error" : "Detached from Play";
            return;
        }
        if (!playing)
            Detach();
        if (!detaching && sent != debug.breakpoints)
        {
            sent = debug.breakpoints;
            pending += nlohmann::json{{"breakpoints", sent}}.dump() + "\n";
        }
        Flush();
    }
    ~PlayDebugger()
    {
        if (!child)
            return;
        Detach();
        auto deadline = SDL_GetTicks() + 3000;
        while (SDL_GetTicks() < deadline && !SDL_WaitProcess(child, false, nullptr))
        {
            Flush();
            SDL_Delay(10);
        }
        Release();
    }
};
}
