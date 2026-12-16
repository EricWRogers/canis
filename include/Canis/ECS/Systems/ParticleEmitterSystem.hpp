#pragma once

#include <Canis/Components.hpp>
#include <Canis/System.hpp>

#include <vector>

namespace Canis
{
    class ParticleEmitterSystem : public System
    {
      public:
        ParticleEmitterSystem();
        void Create() override;
        void Update(entt::registry &_registry, float _deltaTime) override;
        void UpdateEditorPreview(entt::registry &_registry, float _deltaTime,
                                 Entity *_selectedEntity);

      private:
        struct Impact
        {
            entt::entity emitter;
            Vector3 position, normal;
        };
        std::vector<entt::entity> m_expiredParticles;
        std::vector<Impact> m_impacts;
        void UpdateInternal(entt::registry &_registry, float _deltaTime, Entity *_previewEmitter,
                            bool _editorPreview);
    };

    void RegisterParticleEmitterComponent(App &_app);
    void UnRegisterParticleEmitterComponent(App &_app);

    void RegisterParticleEmitterSystem(App &_app);
    void UnRegisterParticleEmitterSystem(App &_app);
} // namespace Canis
