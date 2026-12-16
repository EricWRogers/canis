#pragma once
#include <Canis/EditorExport.hpp>
#include <string>

#include <Canis/External/GetNameOfType.hpp>
#include <Canis/External/entt.hpp>

namespace Canis
{
    class Scene;
    class Entity;
    //class Time;
    //class Camera;
    class Window;
    class InputManager;

    class System
    {
    protected:
        std::string m_name = "ChangeMe";
    public:
        bool m_isCreated = false;

        System(){};
        virtual ~System() = default;

        virtual void Create() {}
        virtual void Ready() {}
        virtual void Update(entt::registry &_registry, float _deltaTime) {}
        virtual bool UsesFixedUpdate() const { return false; }
        virtual void FixedUpdate(entt::registry& registry, float dt) {}
        // Runs after systems and scripts finish their FixedUpdate calls for the tick.
        virtual void PostFixedUpdate(entt::registry& registry, float dt) {}
        virtual void OnDestroy() {}
        virtual bool UpdateWhenPaused() const { return false; }
        virtual bool UpdateAfterScripts() const { return false; }
        // Opt in when a system must evaluate authoring-time state such as
        // animation poses, bone sockets, or editor-only previews.
        virtual bool UpdateInEditor() const { return false; }

        bool IsCreated() { return m_isCreated; }
        std::string GetName() { return m_name; }

        Scene &GetScene() { return *scene; }
        Window &GetWindow() { return *window; }
        //InputManager &GetInputManager() { return *inputManager; }

        Scene *scene = nullptr;
        Window *window = nullptr;
        InputManager *inputManager = nullptr;
        //Time *time = nullptr;
        //Camera *camera = nullptr;
    };
} // end of Canis namespace
