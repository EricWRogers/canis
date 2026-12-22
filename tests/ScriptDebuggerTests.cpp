#include "../src/ScriptDebugger.hpp"
#include <iostream>
using namespace Canis::ScriptEditing;
int main(int argc, char **argv)
{
    if (argc != 4)
        return 2;
    SDL_Init(0);
    Debugger debug;
    debug.managed = std::string(argv[1]) == "managed";
    debug.program = argv[2];
    debug.Toggle(argv[3], 5);
    debug.Evaluate("speed");
    debug.Start();
    auto wait = [&](auto ready) {
        auto end = SDL_GetTicks() + 12000;
        while (debug.Active() && !ready() && SDL_GetTicks() < end)
        {
            debug.Poll();
            SDL_Delay(4);
        }
        std::cout << debug.status << " " << debug.location << ":" << debug.line << " speed=" << debug.watches["speed"]
                  << " locals=" << debug.locals["speed"] << std::endl;
        return ready();
    };
    if (!wait([&] {
            return debug.paused && debug.line == 5 && debug.watches["speed"] == "42" && debug.locals["speed"] == "42";
        }))
        return 1;
    debug.Resume(true);
    if (!wait([&] { return debug.line == 6 && debug.watches["speed"] == "43" && debug.locals["speed"] == "43"; }))
        return 1;
    if (debug.locals.contains("eflags") || debug.locals.contains("globalCounter")) return 1;
    debug.Resume(false);
    return wait([&] { return !debug.Active(); }) ? 0 : 1;
}
