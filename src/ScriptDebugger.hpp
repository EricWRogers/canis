#pragma once
#include <Canis/External/tinygltf/json.hpp>
#include <SDL3/SDL.h>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace Canis::ScriptEditing
{
// The editor must keep rendering while the target is stopped. Both adapters
// speak the Debug Adapter Protocol over SDL's non-blocking process pipes.
class Debugger
{
    using Json = nlohmann::json;
    SDL_Process *process = nullptr;
    std::string input, output;
    int sequence = 0, thread = 0, frame = -1, attachPid = 0;
    bool initialized = false, launched = false, configured = false, stopping = false;
    Uint64 deadline = 0;
    std::map<int, std::string> evaluations;
    std::set<int> frameRequests;
    int Send(const std::string &command, const Json &arguments = Json::object())
    {
        Json message = {{"seq", ++sequence}, {"type", "request"}, {"command", command}, {"arguments", arguments}};
        std::string body = message.dump();
        output += "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
        return sequence;
    }
    void ResetFrame()
    {
        frame = -1;
        locals.clear();
        evaluations.clear();
        frameRequests.clear();
        location.clear();
        for (auto &[key, value] : watches)
            value.clear();
    }
    void Close()
    {
        if (process)
        {
            if (!SDL_WaitProcess(process, false, nullptr) && SDL_KillProcess(process, true))
                SDL_WaitProcess(process, true, nullptr);
            SDL_DestroyProcess(process);
            process = nullptr;
        }
        paused = initialized = launched = configured = stopping = false;
        ResetFrame();
        input.clear();
        output.clear();
    }
    void Sync(const std::string &file)
    {
        if (!configured || (std::filesystem::path(file).extension() == ".cs") != managed)
            return;
        Json rows = Json::array();
        for (int line : breakpoints[file])
            rows.push_back({{"line", line}});
        Send("setBreakpoints", {{"source", {{"path", file}}}, {"breakpoints", rows}});
    }
    void Configure()
    {
        if (!initialized || !launched || configured)
            return;
        configured = true;
        for (auto &[file, lines] : breakpoints)
            if (!lines.empty())
                Sync(file);
        Send("configurationDone");
        status = "Running";
    }
    void Handle(const Json &message)
    {
        auto body = message.value("body", Json::object());
        auto event = message.value("event", "");
        auto cmd = message.value("command", "");
        int id = message.value("request_seq", -1);
        if (event == "initialized")
        {
            initialized = true;
            Configure();
        }
        if (event == "terminated" || event == "exited")
        {
            status = "Target exited";
            Stop();
            return;
        }
        if (event == "stopped")
        {
            ResetFrame();
            paused = true;
            thread = body.at("threadId");
            if (attachPid && body.value("reason", "") == "attach")
            {
                Resume(false);
                return;
            }
            status = "Paused / " + body.value("reason", "breakpoint");
            frameRequests.insert(Send("stackTrace", {{"threadId", thread}, {"levels", 1}}));
        }
        if (event == "continued")
        {
            paused = false;
            ResetFrame();
            status = "Running";
        }
        if (message.value("type", "") != "response")
            return;
        if (cmd == "disconnect")
        {
            deadline = SDL_GetTicks();
            return;
        }
        if (cmd == "evaluate")
        {
            if (auto it = evaluations.find(id); it != evaluations.end())
            {
                if (watches.contains(it->second))
                    watches[it->second] = body.value("result", message.value("message", "Unavailable"));
                evaluations.erase(it);
            }
            return;
        }
        if ((cmd == "stackTrace" || cmd == "scopes" || cmd == "variables") && !frameRequests.erase(id))
            return;
        if (!message.value("success", false))
        {
            status = cmd + ": " + message.value("message", "request failed");
            if (cmd == "launch" || cmd == "attach" || cmd == "initialize")
                Stop();
            return;
        }
        if (cmd == "initialize")
        {
            if (attachPid)
                Send("attach", {{managed ? "processId" : "pid", attachPid}, {"justMyCode", false}});
            else
                Send("launch", {{"program", program},
                                {"cwd", std::filesystem::path(program).parent_path().string()},
                                {"args", Json::array()},
                                {"stopOnEntry", false},
                                {"justMyCode", false}});
            launched = true;
            Configure();
        }
        if (cmd == "setBreakpoints")
            for (const auto &bp : body.at("breakpoints"))
                if (!bp.value("verified", false))
                    status = bp.value("message", "Breakpoint pending symbols");
        if (cmd == "stackTrace" && !body.at("stackFrames").empty())
        {
            auto top = body.at("stackFrames").at(0);
            frame = top.at("id");
            location = top.value("source", Json::object()).value("path", "");
            line = top.value("line", 1);
            navigate = !location.empty();
            frameRequests.insert(Send("scopes", {{"frameId", frame}}));
            for (auto &[expression, value] : watches)
                Evaluate(expression);
        }
        if (cmd == "scopes")
            for (const auto &scope : body.at("scopes"))
                if (!scope.value("expensive", false) && scope.value("presentationHint", "") != "registers" &&
                    scope.value("presentationHint", "") != "globals" && scope.value("variablesReference", 0) > 0)
                    frameRequests.insert(Send("variables", {{"variablesReference", scope.at("variablesReference")}}));
        if (cmd == "variables")
            for (const auto &variable : body.at("variables"))
                locals[variable.value("name", "")] = variable.value("value", "");
    }

  public:
    std::string program, status = "Choose an executable with debug symbols", expression, location;
    bool managed = false, paused = false, navigate = false;
    int line = 1;
    std::map<std::string, std::set<int>> breakpoints;
    std::map<std::string, std::string> locals, watches;
    Debugger() = default;
    Debugger(const Debugger &) = delete;
    Debugger &operator=(const Debugger &) = delete;
    bool Active() const
    {
        return process != nullptr;
    }
    void Toggle(const std::string &path, int row)
    {
        auto &lines = breakpoints[path];
        if (!lines.erase(row))
            lines.insert(row);
        Sync(path);
    }
    void Evaluate(const std::string &key)
    {
        if (key.empty())
            return;
        watches[key] = "";
        if (frame >= 0)
            evaluations[Send("evaluate", {{"expression", key}, {"frameId", frame}, {"context", "watch"}})] = key;
    }
    void Resume(bool step)
    {
        if (!paused)
            return;
        Send(step ? "next" : "continue", {{"threadId", thread}});
    }
    void Start(int pid = 0)
    {
        if (process)
            return;
        attachPid = pid;
        if (!attachPid)
        {
            std::error_code ec;
            auto target = std::filesystem::absolute(program, ec);
            if (ec || !std::filesystem::is_regular_file(target, ec))
            {
                status = "Choose an existing target file";
                return;
            }
            program = target.lexically_normal().string();
        }
        const char *native[] = {"gdb", "-q", "-nx", "--interpreter=dap", nullptr};
        const char *dotnet[] = {"netcoredbg", "--interpreter=vscode", nullptr};
        process = SDL_CreateProcess(managed ? dotnet : native, true);
        if (!process)
        {
            status = std::string(managed ? "NetCoreDbg" : "GDB") + " unavailable: " + SDL_GetError();
            return;
        }
        status = "Starting debugger";
        Send("initialize", {{"adapterID", managed ? "coreclr" : "gdb"},
                            {"clientID", "Canis"},
                            {"pathFormat", "path"},
                            {"linesStartAt1", true},
                            {"columnsStartAt1", true},
                            {"supportsRunInTerminalRequest", false}});
    }
    void Stop()
    {
        if (!process || stopping)
            return;
        if (status.starts_with("Paused") || status == "Running")
            status = "Stopped";
        stopping = true;
        deadline = SDL_GetTicks() + 2000;
        Send("disconnect", {{"terminateDebuggee", attachPid == 0}});
    }
    void Poll()
    {
        if (!process)
            return;
        if (stopping && SDL_GetTicks() >= deadline)
        {
            Close();
            return;
        }
        if (!output.empty())
        {
            auto *stream = SDL_GetProcessInput(process);
            size_t written = SDL_WriteIO(stream, output.data(), output.size());
            output.erase(0, written);
            if (written)
                SDL_FlushIO(stream);
        }
        char chunk[16384];
        auto *stream = SDL_GetProcessOutput(process);
        auto count = SDL_ReadIO(stream, chunk, sizeof(chunk));
        if (!count && SDL_GetIOStatus(stream) != SDL_IO_STATUS_NOT_READY)
        {
            if (!stopping)
                status = "Debugger disconnected. Check adapter and target.";
            Close();
            return;
        }
        input.append(chunk, count);
        try
        {
            while (true)
            {
                size_t end = input.find("\r\n\r\n");
                if (end == std::string::npos)
                {
                    if (input.size() > 8192)
                        throw std::runtime_error("invalid header");
                    break;
                }
                size_t start = input.find("Content-Length:");
                if (start > end)
                    throw std::runtime_error("no length");
                auto length = std::stoull(input.substr(start + 15, end - start - 15));
                if (length > 32 * 1024 * 1024)
                    throw std::runtime_error("message too large");
                if (input.size() < end + 4 + length)
                    break;
                auto body = input.substr(end + 4, length);
                input.erase(0, end + 4 + length);
                Handle(Json::parse(body));
            }
        }
        catch (const std::exception &e)
        {
            status = e.what();
            Stop();
        }
    }
    ~Debugger()
    {
        Stop();
        while (process && SDL_GetTicks() < deadline)
        {
            Poll();
            SDL_Delay(2);
        }
        Close();
    }
};
}
