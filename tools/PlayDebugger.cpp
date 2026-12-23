#include "ScriptDebugger.hpp"
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_opengl.h>
#include <imgui.h>
#include <imgui_impl_opengl3.h>
#include <imgui_impl_sdl3.h>
#include <imgui_stdlib.h>
#include <fstream>
#include <iostream>
#ifdef _WIN32
#include <windows.h>
#else
#include <poll.h>
#include <unistd.h>
#endif
using namespace Canis::ScriptEditing;
using Json = nlohmann::json;
namespace
{
bool InputReady()
{
#ifdef _WIN32
    DWORD bytes = 0;
    return !PeekNamedPipe(GetStdHandle(STD_INPUT_HANDLE), nullptr, 0, nullptr, &bytes, nullptr) || bytes;
#else
    pollfd pipe{0, POLLIN, 0};
    return poll(&pipe, 1, 0) > 0;
#endif
}
void UpdateBreakpoints(Debugger &debug, const Json &command)
{
    auto desired = command.at("breakpoints").get<decltype(debug.breakpoints)>();
    const auto previous = debug.breakpoints;
    for (const auto &[file, lines] : previous)
        for (int line : lines)
            if (!desired[file].contains(line))
                debug.Toggle(file, line);
    for (const auto &[file, lines] : desired)
        for (int line : lines)
            if (!debug.breakpoints[file].contains(line))
                debug.Toggle(file, line);
}
int Run()
{
    std::string message;
    if (!std::getline(std::cin, message))
        return 1;
    auto config = Json::parse(message);
    if (config.at("pid").get<int>() <= 0)
        return 1;
#ifdef __linux__
    if (config.at("pid").get<int>() != getppid())
        return 1;
#endif
    Debugger debug;
    debug.managed = config.at("managed");
    debug.watches = config.at("watches").get<decltype(debug.watches)>();
    UpdateBreakpoints(debug, config);
#ifdef __linux__
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO))
        return 1;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    auto *window = SDL_CreateWindow("Canis  |  Play Debugger", 820, 520, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (!window)
        return 1;
    auto context = SDL_GL_CreateContext(window);
    if (!context)
        return 1;
    ImGui::CreateContext();
    ImGui::GetIO().IniFilename = nullptr;
    if (const char *base = SDL_GetBasePath())
    {
        auto font = std::filesystem::path(base) / "editor_resources/FiraSans-Regular.ttf";
        if (std::filesystem::is_regular_file(font))
            ImGui::GetIO().Fonts->AddFontFromFileTTF(font.string().c_str(), 16);
    }
    ImGui::StyleColorsDark();
    auto &style = ImGui::GetStyle();
    style.FontSizeBase = 16;
    style.FramePadding = {9, 5};
    style.WindowPadding = {14, 12};
    style.FrameRounding = 4;
    style.Colors[ImGuiCol_WindowBg] = {.09f, .105f, .135f, 1};
    ImGui_ImplSDL3_InitForOpenGL(window, context);
    ImGui_ImplOpenGL3_Init("#version 150");
    debug.Start(config.at("pid").get<int>());
    bool running = true;
    std::string source;
    std::vector<std::string> lines;
    while (running)
    {
        SDL_Event event;
        while (SDL_PollEvent(&event))
        {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
                running = false;
        }
        if (InputReady())
        {
            if (!std::getline(std::cin, message))
                break;
            auto command = Json::parse(message);
            if (command.empty())
                break;
            UpdateBreakpoints(debug, command);
        }
        debug.Poll();
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos({0, 0});
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        ImGui::Begin("Play", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove);
        ImGui::BeginDisabled(!debug.paused);
        if (ImGui::Button("Continue  F5") || ImGui::IsKeyPressed(ImGuiKey_F5, false))
            debug.Resume(false);
        ImGui::SameLine();
        if (ImGui::Button("Step over  F10") || ImGui::IsKeyPressed(ImGuiKey_F10, false))
            debug.Resume(true);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Detach"))
            running = false;
        ImGui::SameLine();
        ImGui::TextDisabled("%s", debug.managed ? "C# / NetCoreDbg" : "C++ / GDB");
        ImGui::TextWrapped("%s", debug.status.c_str());
        if (debug.navigate)
        {
            debug.navigate = false;
            source = debug.location;
            lines.clear();
            std::ifstream file(source);
            std::string line;
            while (std::getline(file, line))
                lines.push_back(line);
        }
        if (debug.paused)
            ImGui::Text("%s:%d", debug.location.c_str(), debug.line);
        else
            ImGui::TextDisabled("Breakpoints follow the Script Editor. Press F9 on a line in Play.");
        ImGui::BeginChild("Code", {0, ImGui::GetContentRegionAvail().y * .48f}, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar);
        if (debug.paused && !lines.empty())
        {
            int radius = std::max(2, int(ImGui::GetContentRegionAvail().y / ImGui::GetTextLineHeightWithSpacing()) / 2);
            for (int row = std::max(1, debug.line - radius + 1);
                 row <= std::min(int(lines.size()), debug.line + radius - 1); ++row)
            {
                if (row == debug.line)
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, .8f, .32f, 1));
                ImGui::Text("%5d %s %s", row, row == debug.line ? ">" : " ", lines[row - 1].c_str());
                if (row == debug.line)
                    ImGui::PopStyleColor();
            }
        }
        else
            for (auto &[path, rows] : debug.breakpoints)
                if ((std::filesystem::path(path).extension() == ".cs") == debug.managed)
                    for (int row : rows)
                        ImGui::Text("%s:%d", path.c_str(), row);
        ImGui::EndChild();
        if (ImGui::BeginTable("Variables", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
        {
            ImGui::TableNextColumn();
            ImGui::SeparatorText("Locals");
            for (auto &[key, value] : debug.locals)
                ImGui::TextWrapped("%s = %s", key.c_str(), value.c_str());
            ImGui::TableNextColumn();
            ImGui::SeparatorText("Watches");
            ImGui::SetNextItemWidth(-1);
            if (ImGui::InputTextWithHint("##watch", "Expression + Enter", &debug.expression,
                                         ImGuiInputTextFlags_EnterReturnsTrue))
            {
                debug.Evaluate(debug.expression);
                debug.expression.clear();
            }
            std::string remove;
            for (auto &[key, value] : debug.watches)
            {
                ImGui::PushID(key.c_str());
                if (ImGui::SmallButton("x"))
                    remove = key;
                ImGui::SameLine();
                ImGui::TextWrapped("%s = %s", key.c_str(), value.c_str());
                ImGui::PopID();
            }
            if (!remove.empty())
                debug.watches.erase(remove);
            ImGui::EndTable();
        }
        ImGui::End();
        ImGui::Render();
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window);
        SDL_Delay(12);
    }
    debug.Stop();
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    return 0;
}
}
int main(int, char **)
{
    try
    {
        return Run();
    }
    catch (const std::exception &error)
    {
        SDL_Log("Play debugger: %s", error.what());
        return 1;
    }
}
