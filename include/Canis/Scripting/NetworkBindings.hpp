#pragma once

#include <cstdint>
#include <functional>

namespace Canis
{
    class App;
    class Entity;
    namespace Scripting
    {
        void RegisterNetworkBindings(App& _app, std::function<uint64_t(Entity*)> _handle);
    }
}
