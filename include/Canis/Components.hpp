#pragma once
#include <cmath>
#include <map>
#include <string>
#include <vector>
#include <Canis/AudioComponents.hpp>
#include <Canis/LOD.hpp>
#include <Canis/Entity.hpp>
#include <Canis/Scene.hpp>
#include <Canis/Signal.hpp>

namespace Canis
{
    enum RectAnchor
	{
		TOPLEFT = 0,
		TOPCENTER = 1,
		TOPRIGHT = 2,
		CENTERLEFT = 3,
		CENTER = 4,
		CENTERRIGHT = 5,
		BOTTOMLEFT = 6,
		BOTTOMCENTER = 7,
		BOTTOMRIGHT = 8
	};

    static const char *RectAnchorLabels[] = {
		"Top Left", "Top Center", "Top Right",
		"Center Left", "Center", "Center Right",
		"Bottom Left", "Bottom Center", "Bottom Right"};

    namespace CanvasRenderMode
    {
        constexpr unsigned int SCREEN_SPACE_OVERLAY = 0u;
        constexpr unsigned int SCREEN_SPACE_CAMERA = 1u;
        constexpr unsigned int WORLD_SPACE = 2u;
    }

    static const char *CanvasRenderModeLabels[] = {
        "Screen Space Overlay",
        "Screen Space Camera",
        "World Space"};

    namespace CanvasScaleMode
    {
        constexpr unsigned int CONSTANT_PIXEL_SIZE = 0u;
        constexpr unsigned int SCALE_WITH_SCREEN_WIDTH = 1u;
        constexpr unsigned int SCALE_WITH_SCREEN_HEIGHT = 2u;
        constexpr unsigned int SCALE_TO_FIT_SCREEN = 3u;
    }

    static const char *CanvasScaleModeLabels[] = {
        "Constant Pixel Size",
        "Scale With Screen Width",
        "Scale With Screen Height",
        "Scale To Fit Screen"};

    struct Canvas
    {
    public:
        static constexpr const char* ScriptName = "Canis::Canvas";

        Canvas() = default;
        explicit Canvas(Canis::Entity& _entity) : entity(&_entity) {}

        void Create() {}
        Entity* entity = nullptr;

        bool active = true;
        unsigned int renderMode = CanvasRenderMode::SCREEN_SPACE_OVERLAY;
        unsigned int scaleMode = CanvasScaleMode::SCALE_WITH_SCREEN_WIDTH;
        Vector2 screenSize = Vector2(1280.0f, 800.0f);
        bool receivesEvents = true;
        // World canvases normally use scene depth. Sprite effects may opt out.
        bool depthTest = true;
        bool navigationEnabled = true;
        unsigned int navigateAction = 0;
        unsigned int confirmAction = 0;
        unsigned int nextAction = 0, previousAction = 0, reverseNavigationAction = 0;
        float interactionDistance = 3.0f;
    };

    struct Transform;
    // Layout constraints only. Transform owns all spatial data and hierarchy.
    struct RectLayout
    {
        static constexpr const char* ScriptName = "Canis::RectLayout";
        Entity* entity = nullptr;
        bool active = true;
        Vector2 size = Vector2(32.0f);
        Vector2 anchorMin = Vector2(.5f), anchorMax = Vector2(.5f), pivot = Vector2(.5f);
        Vector2 originOffset = Vector2(0);
        Vector2 rotationOriginOffset = Vector2(0);

        // Multiplies sprite/text alpha throughout this UI subtree.
        float opacity = 1.0f;
        float GetOpacity() const;

        void EnsureDependencies();
        void Create() { EnsureDependencies(); }
        Transform& Spatial() const;
        Entity GetParent() const;
        std::vector<Entity>& GetChildren() const;
        Vector2 GetLocalPosition() const;
        void SetLocalPosition(Vector2 value);
        Vector2 GetLocalScale() const;
        void SetLocalScale(Vector2 value);
        float GetLocalRotation() const;
        void SetLocalRotation(float radians);
        float GetLocalDepth() const;
        void SetLocalDepth(float value);
        Vector2 GetPosition() const;
        void SetPosition(Vector2 globalPosition);
        Vector2 GetScale() const;
        void SetScale(const Vector2& globalScale);
        float GetRotation() const;
        float GetDepth() const;
        Vector2 GetRight() const;
        Vector2 GetUp() const;
        Vector2 GetLogicalSize() const;
        Vector2 GetResolvedSize() const;
        Vector2 GetRectMin() const;
        Matrix4 GetPlacementMatrix() const;
        Matrix4 GetCanvasLocalMatrix() const;
        unsigned int GetCanvasRenderMode() const;
        const Canvas* GetCanvas() const { return FindCanvas(); }
        bool IsActiveInHierarchy() const;
        void SetAnchorPreset(RectAnchor anchor);
        int GetAnchorPreset() const;
        void Move(Vector2 delta) { SetLocalPosition(GetLocalPosition() + delta); }
        void SetParentAtIndex(Entity* parent, std::size_t index);
        void SetParent(Entity* parent);
        void Unparent();
        bool HasParent() const;
        bool HasChildren() const;
        bool IsChildOf(Entity* parent) const;
        void AddChild(Entity* child);
        void RemoveChild(Entity* child);
        void RemoveAllChildren();
        struct LayoutData { Vector2 min{0}, size{0}, pivotPosition{0}; };
        LayoutData GetLayout() const;
        static Vector2 GetAnchor(const RectAnchor& anchor, float width, float height);
    private:
        bool IsWorldCanvasRoot() const;
        const Canvas* FindCanvas() const;
        float GetCanvasOverlayScaleFactor() const;
        Vector2 GetCanvasOverlayLogicalSize() const;
        static Vector2 GetNormalizedAnchor(const RectAnchor& anchor);
    };

    struct Transform
    {
    public:
        static constexpr const char* ScriptName = "Canis::Transform";

        Transform() = default;


        explicit Transform(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create() {}
        void Destroy()
        {
            Unparent();
            RemoveAllChildren();
        }

        void BeforeRemove();

        bool active = true;
        // Runtime quality visibility never overwrites authored activation.
        bool qualityActive = true;
        Vector3 position = Vector3(0.0f);
        Quaternion rotation = Quaternion(Vector3(0.0f));
        Vector3 scale = Vector3(1.0f);
        Entity parent = nullptr;
        std::vector<Entity> children = {};

        // Optional runtime-authored space inserted between the parent and this
        // transform's local TRS. Bone attachments use this for the animated
        // bone pose while leaving position/rotation/scale editable as offsets.
        Matrix4 localMatrixPrefix = Matrix4(1.0f);
        bool useLocalMatrixPrefix = false;

        void SetLocalMatrixPrefix(const Matrix4& _matrix)
        {
            localMatrixPrefix = _matrix;
            useLocalMatrixPrefix = true;
        }

        void ClearLocalMatrixPrefix()
        {
            localMatrixPrefix = Matrix4(1.0f);
            useLocalMatrixPrefix = false;
        }

        void Rotate(const Vector3 &_eulerRadians)
        {
            Canis::Rotate(*this, _eulerRadians);
        }

        void LookAt(const Vector3 &_target, const Vector3 &_up = Vector3(0.0f, 1.0f, 0.0f))
        {
            Canis::LookAt(*this, _target, _up);
        }

        Matrix4 GetLocalMatrix() const;

        Matrix4 GetModelMatrix() const
        {
            Matrix4 local = GetLocalMatrix();

            if (parent != nullptr)
            {
                if (parent->HasComponent<Transform>())
                {
                    const Transform& parentTransform = parent->GetComponent<Transform>();
                    return parentTransform.GetModelMatrix() * local;
                }
            }

            return local;
        }

        Vector3 GetGlobalPosition() const
        {
            const Matrix4 model = GetModelMatrix();
            const Vector4 world = model * Vector4(0.0f, 0.0f, 0.0f, 1.0f);
            return Vector3(world.x, world.y, world.z);
        }

        // Convert world-space gameplay positions to the editable local offset.
        void SetGlobalPosition(const Vector3 &worldPosition);

        Quaternion GetGlobalRotation() const
        {
            const Matrix4 model = GetModelMatrix();
            glm::mat3 rotationMatrix(model);
            for (int column = 0; column < 3; ++column)
            {
                const float length = glm::length(Vector3(rotationMatrix[column]));
                if (length > 0.000001f)
                    rotationMatrix[column] /= length;
            }
            if (glm::determinant(rotationMatrix) < 0.0f)
                rotationMatrix[0] = -rotationMatrix[0];
            return glm::normalize(glm::quat_cast(rotationMatrix));
        }

        void SetGlobalRotation(const Quaternion &worldRotation)
        {
            rotation =
                parent ? glm::normalize(glm::inverse(parent.GetComponent<Transform>().GetGlobalRotation()) *
                                        worldRotation)
                       : glm::normalize(worldRotation);
        }

        Vector3 GetGlobalScale() const
        {
            const Matrix4 model = GetModelMatrix();
            return Vector3(
                glm::length(Vector3(model[0])),
                glm::length(Vector3(model[1])),
                glm::length(Vector3(model[2])));
        }

        Vector3 GetForward() const
        {
            const Matrix4 matrix = GetModelMatrix();
            Vector4 forward4 = matrix * Vector4(0.0f, 0.0f, -1.0f, 0.0f);
            return glm::normalize(Vector3(forward4.x, forward4.y, forward4.z));
        }

        Vector3 GetUp() const
        {
            const Matrix4 matrix = GetModelMatrix();
            Vector4 up4 = matrix * Vector4(0.0f, 1.0f, 0.0f, 0.0f);
            return glm::normalize(Vector3(up4.x, up4.y, up4.z));
        }

        Vector3 GetRight() const
        {
            const Matrix4 matrix = GetModelMatrix();
            Vector4 right4 = matrix * Vector4(1.0f, 0.0f, 0.0f, 0.0f);
            return glm::normalize(Vector3(right4.x, right4.y, right4.z));
        }

        bool HasParent() const
        {
            return parent != nullptr;
        }

        bool IsActiveInHierarchy() const
        {
            if (!active || !qualityActive || (entity != nullptr && !entity->Active()))
                return false;

            if (parent != nullptr && parent->HasComponent<Transform>())
                return parent->GetComponent<Transform>().IsActiveInHierarchy();

            return true;
        }

        void SetParentAtIndex(Entity* newParent, std::size_t index)
        {
            Entity* self = entity;
            if (self == nullptr)
                return;

            if (newParent && &newParent->scene != &self->scene)
                throw std::runtime_error("Cannot parent entities from different scenes");
            std::vector<Entity*> visited;
            for (Entity* ancestor = newParent; ancestor;) {
                if (ancestor == self || std::find(visited.begin(), visited.end(), ancestor) != visited.end())
                    throw std::runtime_error("Entity hierarchy cycle rejected");
                visited.push_back(ancestor);
                auto* transform = ancestor->TryGetComponent<Transform>();
                ancestor = transform ? transform->parent.TryGet() : nullptr;
            }

            if (parent == newParent)
            {
                if (!parent)
                    return;

                if (parent->HasComponent<Transform>())
                {
                    Transform& parentTransform = parent->GetComponent<Transform>();
                    auto& list = parentTransform.children;
                    auto it = std::find(list.begin(), list.end(), self);
                    if (it == list.end())
                        return;

                    std::size_t currentIndex = std::distance(list.begin(), it);
                    if (currentIndex == index)
                        return;

                    list.erase(it);
                    index = std::clamp(index, static_cast<size_t>(0), list.size());
                    list.insert(list.begin() + index, self);
                }
                return;
            }

            const Vector3 oldWorldPosition = GetGlobalPosition();
            const Quaternion oldWorldRotation = GetGlobalRotation();
            const Vector3 oldWorldScale = GetGlobalScale();

            if (parent)
            {
                if (parent->HasComponent<Transform>())
                {
                    Transform& oldParentTransform = parent->GetComponent<Transform>();
                    auto& list = oldParentTransform.children;
                    list.erase(std::remove(list.begin(), list.end(), self), list.end());
                }
            }

            parent = newParent;

            if (newParent)
            {
                if (newParent->HasComponent<Transform>())
                {
                    Transform& newParentTransform = newParent->GetComponent<Transform>();
                    auto& list = newParentTransform.children;
                    index = std::clamp(index, static_cast<size_t>(0), list.size());
                    list.insert(list.begin() + index, self);

                    const Quaternion parentWorldRotation = newParentTransform.GetGlobalRotation();
                    const Vector3 parentWorldScale = newParentTransform.GetGlobalScale();
                    SetGlobalPosition(oldWorldPosition);
                    rotation = glm::normalize(glm::inverse(parentWorldRotation) * oldWorldRotation);
                    scale.x = (parentWorldScale.x != 0.0f) ? (oldWorldScale.x / parentWorldScale.x) : oldWorldScale.x;
                    scale.y = (parentWorldScale.y != 0.0f) ? (oldWorldScale.y / parentWorldScale.y) : oldWorldScale.y;
                    scale.z = (parentWorldScale.z != 0.0f) ? (oldWorldScale.z / parentWorldScale.z) : oldWorldScale.z;
                    return;
                }
            }

            SetGlobalPosition(oldWorldPosition);
            rotation = oldWorldRotation;
            scale = oldWorldScale;
            if (entity) if (auto* layout = entity->TryGetComponent<RectLayout>()) {
                const Matrix4 placement = layout->GetPlacementMatrix();
                for (int axis = 0; axis < 3; ++axis) {
                    const float factor = glm::length(Vector3(placement[axis]));
                    if (factor > 0) scale[axis] /= factor;
                }
            }
        }

        void SetParent(Entity* newParent)
        {
            if (newParent && newParent->HasComponent<Transform>())
            {
                Transform& parentTransform = newParent->GetComponent<Transform>();
                SetParentAtIndex(newParent, parentTransform.children.size());
            }
            else
            {
                Unparent();
            }
        }

        // Use preserveWorld=false to attach authored local offsets, such as a
        // magazine pouch on a holster. The one-argument API preserves world TRS.
        void SetParent(Entity *newParent, bool preserveWorld)
        {
            if (parent == newParent)
                return;
            const Vector3 localPosition = position, localScale = scale;
            const Quaternion localRotation = rotation;
            SetParent(newParent);
            if (!preserveWorld)
            {
                position = localPosition;
                rotation = localRotation;
                scale = localScale;
            }
        }

        void Unparent()
        {
            SetParentAtIndex(nullptr, 0);
        }

        bool IsChildOf(Entity* potentialParent) const
        {
            return parent == potentialParent;
        }

        bool HasChildren() const
        {
            return !children.empty();
        }

        void AddChild(Entity* child)
        {
            if (!child)
                return;
            if (!child->HasComponent<Transform>())
                return;

            if (entity != nullptr)
            {
                Transform& childTransform = child->GetComponent<Transform>();
                childTransform.SetParent(entity);
            }
        }

        void RemoveChild(Entity* child)
        {
            if (!child)
                return;

            children.erase(std::remove(children.begin(), children.end(), child), children.end());

            if (child->HasComponent<Transform>())
            {
                Transform& childTransform = child->GetComponent<Transform>();
                childTransform.parent = nullptr;
            }
        }

        void RemoveAllChildren()
        {
            for (Entity* child : children)
            {
                if (child != nullptr && child->HasComponent<Transform>())
                {
                    Transform& childTransform = child->GetComponent<Transform>();
                    childTransform.parent = nullptr;
                }
            }

            children.clear();
        }
    };

    struct PrefabInstance
    {
    public:
        static constexpr const char* ScriptName = "Canis::PrefabInstance";

        PrefabInstance() = default;
        explicit PrefabInstance(Canis::Entity& _entity) : entity(&_entity) {}

        void Create() {}

        Entity* entity = nullptr;
        SceneAssetHandle prefab = {};
        Entity firstEntity = nullptr;
    };

    namespace RigidbodyMotionType
    {
        constexpr int STATIC = 0;
        constexpr int KINEMATIC = 1;
        constexpr int DYNAMIC = 2;
    }

    namespace Rigidbody3DForceMode
    {
        // Applies a continuous force. Acceleration depends on the rigidbody's mass.
        constexpr int FORCE = 0;

        // Applies continuous acceleration directly, ignoring the rigidbody's mass.
        constexpr int ACCELERATION = 1;

        // Applies an instantaneous impulse. The velocity change depends on mass.
        constexpr int IMPULSE = 2;

        // Applies an instantaneous velocity change directly, ignoring mass.
        constexpr int VELOCITY_CHANGE = 3;
    }

    struct Rigidbody
    {
    public:
        static constexpr const char* ScriptName = "Canis::Rigidbody";
        static constexpr Mask DefaultLayer = Mask(1u);
        static constexpr Mask DefaultMask = Mask(u32_max);

        Rigidbody() = default;
        explicit Rigidbody(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create() {}

        void AddForce(const Vector3& _force, int _forceMode = Rigidbody3DForceMode::FORCE)
        {
            if (!active || motionType != RigidbodyMotionType::DYNAMIC)
                return;

            switch (_forceMode)
            {
            case Rigidbody3DForceMode::ACCELERATION:
                pendingAcceleration += _force;
                break;
            case Rigidbody3DForceMode::IMPULSE:
                pendingImpulse += _force;
                break;
            case Rigidbody3DForceMode::VELOCITY_CHANGE:
                pendingVelocityChange += _force;
                break;
            case Rigidbody3DForceMode::FORCE:
            default:
                pendingForce += _force;
                break;
            }
        }

        void SetLinearVelocity(const Vector3 &_velocity)
        {
            if (!active || motionType != RigidbodyMotionType::DYNAMIC)
                return;

            pendingLinearVelocity = _velocity;
            hasPendingLinearVelocity = true;
        }

        void SetAngularVelocity(const Vector3 &_velocity)
        {
            if (!active || motionType != RigidbodyMotionType::DYNAMIC)
                return;

            pendingAngularVelocity = _velocity;
            hasPendingAngularVelocity = true;
        }

        void Move(const Vector3 &_translation)
        {
            if (!active || motionType != RigidbodyMotionType::KINEMATIC)
                return;

            pendingTranslation += _translation;
        }

        void StopKinematicMotion()
        {
            if (!active || motionType != RigidbodyMotionType::KINEMATIC)
                return;
            pendingTranslation = Vector3(0.0f);
            pendingRotation = Quaternion(Vector3(0.0f));
            hasPendingKinematicStop = true;
        }

        void Rotate(const Vector3 &_eulerRadians)
        {
            if (!active || motionType != RigidbodyMotionType::KINEMATIC)
                return;

            pendingRotation = glm::normalize(Quaternion(_eulerRadians) * pendingRotation);
        }

        bool active = true;
        int motionType = RigidbodyMotionType::DYNAMIC;
        float mass = 1.0f;
        float friction = 0.2f;
        float restitution = 0.0f;
        float linearDamping = 0.05f;
        float angularDamping = 0.05f;
        bool useGravity = true;
        float gravityFactor = 1.0f;
        bool isSensor = false;
        Mask layer = DefaultLayer;
        Mask mask = DefaultMask;
        bool allowSleeping = true;
        bool lockRotationX = false;
        bool lockRotationY = false;
        bool lockRotationZ = false;
        Vector3 linearVelocity = Vector3(0.0f);
        Vector3 angularVelocity = Vector3(0.0f);
        Vector3 pendingForce = Vector3(0.0f);
        Vector3 pendingAcceleration = Vector3(0.0f);
        Vector3 pendingImpulse = Vector3(0.0f);
        Vector3 pendingVelocityChange = Vector3(0.0f);
        Vector3 pendingLinearVelocity = Vector3(0.0f);
        bool hasPendingLinearVelocity = false;
        Vector3 pendingAngularVelocity = Vector3(0.0f);
        bool hasPendingAngularVelocity = false;
        bool hasPendingKinematicStop = false;
        Vector3 pendingTranslation = Vector3(0.0f);
        Quaternion pendingRotation = Quaternion(Vector3(0.0f));
    };

    // Shape dimensions and center offset are local to the owner's Transform.
    // Contacts use world XY bounds. Quarter-turns preserve exact box geometry.
    struct BoxCollider2D
    {
        static constexpr const char* ScriptName = "Canis::BoxCollider2D";
        Entity* entity = nullptr;
        bool active = true;
        bool isTrigger = false;
        Vector2 offset{0};
        Vector2 size{1};
        Mask layer{1u};
        Mask mask{u32_max};
        Signal<Entity> bodyEntered;
        Signal<Entity> bodyExited;

        void EnsureDependencies();
    };

    struct CharacterBody2D
    {
        static constexpr const char* ScriptName = "Canis::CharacterBody2D";
        Entity* entity = nullptr;
        bool active = true;
        Vector2 velocity{0};
        bool onFloor = false;
        bool onWall = false;
        bool onCeiling = false;

        void EnsureDependencies();
        // Motion and velocity use world-space units, with +Y up.
        bool TestMove(Vector2 motion) const;
        void MoveAndSlide(float dt);
    };

    struct BoxCollider
    {
    public:
        static constexpr const char* ScriptName = "Canis::BoxCollider";

        BoxCollider() = default;
        explicit BoxCollider(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create() {}

        bool active = true;
        Vector3 offset = Vector3(0.0f);
        Vector3 size = Vector3(1.0f);
        std::vector<Entity> entered = {};
        std::vector<Entity> exited = {};
        std::vector<Entity> stayed = {};
    };

    struct SphereCollider
    {
    public:
        static constexpr const char* ScriptName = "Canis::SphereCollider";

        SphereCollider() = default;
        explicit SphereCollider(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create() {}

        bool active = true;
        Vector3 offset = Vector3(0.0f);
        float radius = 0.5f;
        std::vector<Entity> entered = {};
        std::vector<Entity> exited = {};
        std::vector<Entity> stayed = {};
    };

    struct CapsuleCollider
    {
    public:
        static constexpr const char* ScriptName = "Canis::CapsuleCollider";

        CapsuleCollider() = default;
        explicit CapsuleCollider(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create() {}

        bool active = true;
        Vector3 offset = Vector3(0.0f);
        float halfHeight = 0.5f;
        float radius = 0.25f;
        std::vector<Entity> entered = {};
        std::vector<Entity> exited = {};
        std::vector<Entity> stayed = {};
    };

    struct CombineModel
    {
        static constexpr const char* ScriptName = "Canis::CombineModel";
        CombineModel() = default;
        explicit CombineModel(Entity& owner) : entity(&owner) {}
        Entity* entity = nullptr;
        bool active = true;
        std::string cachePath;
        // Zero combines the full hierarchy by material. Positive values keep
        // independent root-local cells for useful frustum-culling granularity.
        float cellSize = 0.0f;
        int sourceModels = 0, combinedModels = 0, triangleCount = 0;
        std::string status;
        void Create() {}
    };
    void RegisterCombineModel(class App& app);

    struct CombineMeshCollider
    {
        static constexpr const char* ScriptName = "Canis::CombineMeshCollider";
        CombineMeshCollider() = default;
        explicit CombineMeshCollider(Entity& owner) : entity(&owner) {}
        Entity* entity = nullptr;
        bool active = true;
        float friction = .9f;
        float weldDistance = .001f;
        uint64_t rebuildVersion = 0;
        int sourceModels = 0, triangleCount = 0;
        uint64_t rebuildCount = 0;
        std::vector<Entity> entered, exited, stayed;
        void Create() {}
    };
    void RegisterCombineMeshCollider(class App& app);
    struct WheeledVehicle
    {
        static constexpr const char* ScriptName="Canis::WheeledVehicle";
        WheeledVehicle()=default;
        explicit WheeledVehicle(Entity& owner):entity(&owner){}
        Entity* entity=nullptr;
        std::vector<Entity> wheels;
        // Optional descendant Transform defining the body's mass centre.
        Entity centerOfMass=nullptr;
        float wheelRadius=.58f, wheelWidth=.42f;
        float axleWidth=2.4f, wheelbase=3.1f;
        float suspensionMin=.18f, suspensionMax=.55f;
        float springFrequency=2.2f, springDamping=.8f;
        float steeringDegrees=42.f, rearSteerRatio=-.25f;
        float engineTorque=850.f;
        float engineMaxRPM=6000.f;
        float brakeTorque=1500.f, handbrakeTorque=4000.f;
        float longitudinalGrip=1.f, lateralGrip=1.f;
        float rearLateralGrip=1.f, handbrakeLateralGrip=1.f;
        float antiRollStiffness=0.f;
        // Zero speed limits disable the torque governor; collision impulses are never clamped.
        float maxSpeedKph=0.f, reverseSpeedKph=0.f;
        float gearSwitchTime=.5f, clutchReleaseTime=.3f;
        // Response rates are per second; zero keeps immediate input.
        float throttleResponse=0.f, steeringResponse=0.f;
        float highSpeedSteeringRatio=1.f, steeringFadeSpeedKph=90.f;
        float throttle=0, steering=0, brake=0, handbrake=0;
        float appliedThrottle=0, appliedSteering=0;
        Vector3 effectiveCenterOfMass{0};
        uint64_t rebuildCount=0;
        int groundedWheels=0;
        float speed=0;
        void Create(){}
    };
    void RegisterWheeledVehicle(class App& app);
    struct Ragdoll
    {
        static constexpr const char* ScriptName="Canis::Ragdoll";
        Ragdoll()=default;
        explicit Ragdoll(Entity& owner):entity(&owner){}
        Entity* entity=nullptr;
        bool active=false;
        std::string definitionPath;
        // Keep the final bone pose when disabling physics, instead of restoring a clip.
        bool freezePoseOnDisable=false;
        Vector3 initialVelocity{0},initialAngularVelocity{0};
        int bodyCount=0;
        bool simulated=false;
        void Create(){}
    };
    void RegisterRagdoll(class App& app);

    struct MeshCollider
    {
    public:
        static constexpr const char* ScriptName = "Canis::MeshCollider";

        MeshCollider() = default;
        explicit MeshCollider(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create() {}

        bool active = true;
        bool useAttachedModel = true;
        i32 modelId = -1;
        std::string modelPath = "";
        std::vector<Entity> entered = {};
        std::vector<Entity> exited = {};
        std::vector<Entity> stayed = {};
    };

    struct ConvexMeshCollider
    {
    public:
        static constexpr const char* ScriptName = "Canis::ConvexMeshCollider";

        ConvexMeshCollider() = default;
        explicit ConvexMeshCollider(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create() {}

        bool active = true;
        bool useAttachedModel = true;
        i32 modelId = -1;
        std::string modelPath = "";
        Vector3 offset = Vector3(0.0f);
        Vector3 scale = Vector3(1.0f);
        float convexRadius = 0.05f;
        std::vector<Entity> entered = {};
        std::vector<Entity> exited = {};
        std::vector<Entity> stayed = {};
    };

    struct NavMeshSurface
    {
    public:
        static constexpr const char* ScriptName = "Canis::NavMeshSurface";

        NavMeshSurface() = default;
        explicit NavMeshSurface(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create() {}
        void MarkDirty() { ++revision; }

        bool active = true;
        bool buildOnReady = true;
        bool showDebug = true;
        bool meshCollidersOnly = true;
        Vector3 size = Vector3(48.0f, 6.0f, 32.0f);
        float cellSize = 1.5f;
        float agentRadius = 0.5f;
        float agentHeight = 1.8f;
        float maxFloorDelta = 0.65f; // Maximum discontinuous step height between samples.
        float maxSlopeAngle = 50.0f; // Degrees from horizontal.
        Mask collisionMask = Rigidbody::DefaultMask;
        u64 revision = 1u;
    };

    // A three-dimensional navigation volume for flying agents. Points are
    // sampled throughout the box and connected when a spherical agent has a
    // clear path between them.
    struct CloudNavSurface
    {
    public:
        static constexpr const char* ScriptName = "Canis::CloudNavSurface";

        CloudNavSurface() = default;
        explicit CloudNavSurface(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create() {}
        void MarkDirty() { ++revision; }

        bool active = true;
        bool buildOnReady = true;
        bool showDebug = true;
        Vector3 size = Vector3(48.0f, 8.0f, 48.0f);
        float nodeSpacing = 3.0f;
        float agentRadius = 0.5f;
        Mask collisionMask = Rigidbody::DefaultMask;
        u64 revision = 1u;
    };

    struct Terrain
    {
    public:
        static constexpr const char* ScriptName = "Canis::Terrain";

        Terrain() = default;
        explicit Terrain(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create() {}

        TerrainAssetHandle terrain = {};
        i32 runtimeModelId = -1;
        u64 runtimeRevision = 0u;
    };

    namespace BlockoutShapeType
    {
        constexpr int BOX = 0;
        constexpr int PLANE = 1;
        constexpr int RAMP = 2;
        constexpr int CYLINDER = 3;
        constexpr int STAIRS = 4;
    }

    // Indices are stable IDs: edits append vertices/faces and leave removed face slots empty.
    struct BlockoutFace
    {
        std::vector<u32> vertices;
        std::vector<Vector2> uv;
    };

    struct EditableBlockoutMesh
    {
        std::vector<Vector3> vertices;
        std::vector<BlockoutFace> faces;
    };

    struct BlockoutShape
    {
    public:
        static constexpr const char* ScriptName = "Canis::BlockoutShape";

        BlockoutShape() = default;
        explicit BlockoutShape(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create() {}
        void MarkDirty() { ++revision; }

        bool active = true;
        int type = BlockoutShapeType::BOX;
        Vector3 size = Vector3(1.0f);
        int sides = 16;
        int stepCount = 6;
        Vector2 uvScale = Vector2(1.0f);
        int loopCutsX = 0;
        int loopCutsY = 0;
        int loopCutsZ = 0;
        Vector3 extrudeNegative = Vector3(0.0f);
        Vector3 extrudePositive = Vector3(0.0f);
        bool meshEdited = false;
        EditableBlockoutMesh editMesh;
        bool generateCollision = true;
        bool visibleInGame = true;
        bool castShadow = true;
        u64 revision = 1u;

        // Runtime geometry is rebuilt from the serialized parameters.
        i32 runtimeModelId = -1;
        u64 runtimeRevision = 0u;
    };

    struct Camera
    {
    public:
        static constexpr const char* ScriptName = "Canis::Camera";

        Camera() = default;


        explicit Camera(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}


        bool primary = true;
        float fovDegrees = 60.0f;
        float nearClip = 0.1f;
        float farClip = 1000.0f;
    };

    namespace LightMode
    {
        constexpr int Realtime = 0, Mixed = 1, Baked = 2;
        inline constexpr const char* Labels[] = {"Realtime", "Mixed", "Baked"};
    }

    struct DirectionalLight
    {
    public:
        static constexpr const char* ScriptName = "Canis::DirectionalLight";

        DirectionalLight() = default;


        explicit DirectionalLight(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}


        int mode = LightMode::Realtime;
        bool enabled = true;
        Color color = Color(1.0f);
        float intensity = 1.0f;
        Vector3 direction = Vector3(-0.4f, -1.0f, -0.25f);
    };

    struct PointLight
    {
    public:
        static constexpr const char* ScriptName = "Canis::PointLight";

        PointLight() = default;


        explicit PointLight(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}


        int mode = LightMode::Realtime;
        bool enabled = true;
        Color color = Color(1.0f);
        float intensity = 1.2f;
        float range = 12.0f;
    };

    struct SpotLight
    {
    public:
        static constexpr const char* ScriptName = "Canis::SpotLight";

        SpotLight() = default;


        explicit SpotLight(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}


        int mode = LightMode::Realtime;
        bool enabled = true;
        Color color = Color(1.0f);
        float intensity = 1.2f;
        float range = 35.0f;
        // Full cone angles in degrees; forward follows Transform's local -Z.
        float spotAngle = 55.0f;
        float innerAngle = 35.0f;
    };

    struct Model
    {
    public:
        static constexpr const char* ScriptName = "Canis::Model";

        Model() = default;


        explicit Model(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}


        i32 modelId = -1;
        i32 nodeIndex = -1;
        bool applyNodeTransform = true;
        bool staticModel = false;
        // Shared scene wetness affects only explicitly exposed surfaces.
        bool weatherSurface = false;
        // Opt-in contract: baked mesh remains opaque, rigid and undeformed.
        bool bakedVisibility = false;
        bool castShadow = true;
        Color color = Color(1.0f);
    };

    struct Material
    {
    public:
        static constexpr const char* ScriptName = "Canis::Material";

        Material() = default;


        explicit Material(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}


        i32 materialId = -1;
        std::vector<i32> materialIds = {};
        Color color = Color(1.0f);
        // Light in living skin: depth, pores, oil and water, each 0 to 1. A depth of 0 keeps the plain material.
        // Below 0 is the usual skin, unless materialId replaces the surface. A model without a Material has it too.
        // Only surfaces that the model names human_skin, human_face or human_lips use it. A game can wet a swimmer.
        Vector4 skin = Vector4(-1.0f, 0.0f, 0.0f, 0.0f);
        // What both renderers use, in the steps that the WebGPU one can store.
        static Vector4 SkinOf(const Material* _material)
        {
            if (_material && _material->skin.x < 0.0f && _material->materialId >= 0) return Vector4(0.0f); // replaced as a whole
            if (!_material || _material->skin.x < 0.0f) return Vector4(11.0f, 12.0f, 4.0f, 0.0f) / 15.0f;
            return glm::round(glm::clamp(_material->skin, 0.0f, 1.0f) * 15.0f) / 15.0f;
        }
        MaterialFields materialFields = {};
    };

    struct ModelAnimation
    {
    public:
        static constexpr const char* ScriptName = "Canis::ModelAnimation";

        ModelAnimation() = default;


        explicit ModelAnimation(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}


        bool playAnimation = true;
        bool loop = true;
        float animationSpeed = 1.0f;
        // Clip pose evaluations per second; zero evaluates every frame.
        // Playback time still advances every frame. External poses bypass this limit.
        float updateRate = 0.0f;
        // Hidden skeleton sampling; playback, AI, physics and events keep ticking.
        // Zero disables visibility throttling. Visible poses retain updateRate.
        float offscreenUpdateRate = 8.0f;
        float animationTime = 0.0f;
        i32 animationIndex = 0;
        // Locks selected animated skeleton-root translation axes to their
        // first-frame values. A value of 1 removes motion on that axis.
        Vector3 rootMotionMask = Vector3(0.0f);
        // Optional short crossfade from a previously sampled compatible
        // skeleton pose into the current animation.
        // Capture the base before overlays so transitions never apply a layer twice.
        std::vector<Matrix4> baseLocalNodeMatrices = {};
        std::vector<float> baseShapeWeights = {}; // kept with the matrices above
        std::vector<Matrix4> transitionLocalNodeMatrices = {};
        std::vector<float> transitionShapeWeights = {};
        float transitionDuration = 0.0f;
        float transitionElapsed = 0.0f;
        std::vector<AnimatorMotionSample> blendMotions;
        AnimatorContacts footContacts;

        // Animator controllers may sample a compatible animation from another
        // imported model while the renderer keeps its original mesh/material.
        // A negative value samples animations from the attached Model.
        i32 sourceModelId = -1;

        // Runtime pose cache for this entity's model instance.
        i32 poseModelId = -1;
        u64 poseGeometryRevision = 0u;
        ModelAsset::Pose3D pose = {};
        // Runtime-only full local pose supplied by tracking/procedural animation.
        // Empty restores normal clip playback. Each entity owns its own data.
        std::vector<Matrix4> externalLocalNodeMatrices = {};
        // Shape keys the game sets itself, over whatever the clips say. Runtime only.
        void SetShapeKey(const std::string& _name, float _weight)
        {
            auto [it, fresh] = shapeKeys.try_emplace(_name, _weight);
            shapeKeysChanged |= fresh || it->second != _weight;
            it->second = _weight;
        }
        void ClearShapeKeys() { shapeKeysChanged |= !shapeKeys.empty(); shapeKeys.clear(); }
        std::map<std::string, float> shapeKeys = {};
        bool shapeKeysChanged = false;
        // Immutable sampled base for procedural edits. Never derive scale from last frame's output.
        std::vector<Matrix4> proceduralBaseLocalNodeMatrices = {};
        i32 proceduralBaseModelId = -1;
        u64 proceduralBaseGeometryRevision = 0;

        // Runtime caching to skip redundant animation evaluation.
        bool poseInitialized = false;
        double poseUpdateAccumulator = 0.0;
        bool wasOffscreen = false;
        i32 lastEvaluatedSourceId = -1;
        u64 lastEvaluatedSourceRevision = 0;
        i32 lastEvaluatedAnimationIndex = -1;
        float lastEvaluatedAnimationTime = 0.0f;
        Vector3 lastEvaluatedRootMotionMask = Vector3(0.0f);

        struct LayerSample
        {
            i32 sourceModelId = -1;
            i32 animationIndex = 0;
            float animationTime = 0.0f;
            float weight = 1.0f;
            bool additive = false;
            std::vector<std::string> maskRoots = {};
            std::vector<std::string> maskBones = {};
            std::vector<AnimatorMaskBoneWeight> maskWeights = {};
            i32 transitionSourceModelId = -1;
            i32 transitionAnimationIndex = -1;
            float transitionAnimationTime = 0.0f;
            float transitionTargetWeight = 1.0f;
        };
        std::vector<LayerSample> layers = {};
    };

    // Attaches an entity to the final animated pose of a named skeleton node.
    // This lives in the engine so weapons, VFX, cameras, and gameplay objects
    // all observe the pose after animator layers have been composed.
    struct BoneAttachment
    {
        static constexpr const char* ScriptName = "Canis::BoneAttachment";
        BoneAttachment() = default;
        explicit BoneAttachment(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        Entity target = nullptr;
        std::string boneName = "";
        bool parentToTarget = true;
        bool followPosition = true;
        bool followRotation = true;
        void Create() {}
        void Destroy()
        {
            if (entity != nullptr && entity->HasComponent<Transform>())
                entity->GetComponent<Transform>().ClearLocalMatrixPrefix();
        }
        i32 cachedModelId = -1;
        i32 cachedNodeIndex = -1;
        std::string cachedBoneName = "";
    };

    struct AnimationPlayer
    {
    public:
        static constexpr const char* ScriptName = "Canis::AnimationPlayer";

        AnimationPlayer() = default;
        explicit AnimationPlayer(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}

        AnimationClipAssetHandle clip = {};
        bool playing = true;
        bool loop = true;
        float speed = 1.0f;
        float time = 0.0f;

        float lastEventSampleTime = 0.0f;
        bool lastEventSampleValid = false;
        std::string lastEventClipPath = "";
    };

    struct AnimatorParameterRuntime
    {
        std::string name = "";
        AnimationValue value = AnimationValue::Float(0.0f);
        bool triggerActive = false;
    };

    struct AnimatorLayerRuntime
    {
        std::string name = "";
        std::string currentState = "";
        std::string requestedState = "";
        float requestedNormalizedTime = 0.0f;
        bool restartRequested = false;
        float time = 0.0f;
        std::string appliedState = "";
        float weightOverride = -1.0f;
        i32 transitionSourceModelId = -1;
        i32 transitionAnimationIndex = -1;
        float transitionAnimationTime = 0.0f;
        float transitionDuration = 0.0f;
        float transitionElapsed = 0.0f;
    };

    struct Animator
    {
    public:
        static constexpr const char* ScriptName = "Canis::Animator";

        Animator() = default;
        explicit Animator(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}

        AnimatorParameterRuntime* GetParameter(const std::string& _name)
        {
            for (AnimatorParameterRuntime& parameter : parameters)
            {
                if (parameter.name == _name)
                    return &parameter;
            }

            return nullptr;
        }

        const AnimatorParameterRuntime* GetParameter(const std::string& _name) const
        {
            for (const AnimatorParameterRuntime& parameter : parameters)
            {
                if (parameter.name == _name)
                    return &parameter;
            }

            return nullptr;
        }

        AnimatorParameterRuntime& GetOrCreateParameter(const std::string& _name)
        {
            if (AnimatorParameterRuntime* parameter = GetParameter(_name))
                return *parameter;

            AnimatorParameterRuntime parameter = {};
            parameter.name = _name;
            parameters.push_back(parameter);
            return parameters.back();
        }

        void SetFloat(const std::string& _name, float _value)
        {
            if (_name.empty())
                return;
            GetOrCreateParameter(_name).value = AnimationValue::Float(_value);
        }

        void SetInt(const std::string& _name, int _value)
        {
            if (_name.empty())
                return;
            GetOrCreateParameter(_name).value = AnimationValue::Int(_value);
        }

        void SetBool(const std::string& _name, bool _value)
        {
            if (_name.empty())
                return;
            GetOrCreateParameter(_name).value = AnimationValue::Bool(_value);
        }

        void SetTrigger(const std::string& _name)
        {
            if (_name.empty())
                return;
            AnimatorParameterRuntime& parameter = GetOrCreateParameter(_name);
            parameter.triggerActive = true;
            parameter.value = AnimationValue::Bool(true);
        }

        void ResetTrigger(const std::string& _name)
        {
            if (AnimatorParameterRuntime* parameter = GetParameter(_name))
            {
                parameter->triggerActive = false;
                parameter->value = AnimationValue::Bool(false);
            }
        }

        // Selects a state immediately. Normalized time is clamped to [0, 1]
        // and applied when the clip duration is resolved. Replaying the same
        // state keeps its time unless restart is requested.
        // "Base Layer" addresses the legacy
        // top-level state machine; other names address additional layers.
        void Play(
            const std::string& _state,
            const std::string& _layer = "Base Layer",
            float _normalizedTime = 0.0f,
            bool _restart = false)
        {
            if (_state.empty())
                return;
            if (_layer.empty() || _layer == "Base Layer")
            {
                if (_restart || currentState != _state)
                {
                    currentState = _state;
                    time = 0.0f;
                    requestedNormalizedTime = std::isfinite(_normalizedTime)
                        ? std::clamp(_normalizedTime, 0.0f, 1.0f) : 0.0f;
                    appliedState.clear();
                }
                return;
            }
            for (AnimatorLayerRuntime& layer : layers)
            {
                if (layer.name != _layer)
                    continue;
                layer.requestedState = _state;
                layer.requestedNormalizedTime = (std::isfinite(_normalizedTime) ? std::clamp(_normalizedTime, 0.0f, 1.0f) : 0.0f);
                layer.restartRequested = _restart;
                return;
            }
            AnimatorLayerRuntime layer = {};
            layer.name = _layer;
            layer.requestedState = _state;
            layer.requestedNormalizedTime = (std::isfinite(_normalizedTime) ? std::clamp(_normalizedTime, 0.0f, 1.0f) : 0.0f);
            layer.restartRequested = _restart;
            layers.push_back(layer);
        }

        void SetLayerWeight(const std::string& _layer, float _weight)
        {
            if (_layer.empty() || _layer == "Base Layer" || !std::isfinite(_weight))
                return;
            for (AnimatorLayerRuntime& layer : layers)
            {
                if (layer.name == _layer)
                {
                    layer.weightOverride = glm::clamp(_weight, 0.0f, 1.0f);
                    return;
                }
            }
            AnimatorLayerRuntime layer = {};
            layer.name = _layer;
            layer.weightOverride = glm::clamp(_weight, 0.0f, 1.0f);
            layers.push_back(layer);
        }

        float GetFloat(const std::string& _name, float _default = 0.0f) const
        {
            if (const AnimatorParameterRuntime* parameter = GetParameter(_name))
                return parameter->value.AsFloat(_default);

            return _default;
        }

        int GetInt(const std::string& _name, int _default = 0) const
        {
            if (const AnimatorParameterRuntime* parameter = GetParameter(_name))
                return parameter->value.AsInt(_default);

            return _default;
        }

        bool GetBool(const std::string& _name, bool _default = false) const
        {
            if (const AnimatorParameterRuntime* parameter = GetParameter(_name))
                return parameter->value.AsBool(_default);

            return _default;
        }

        AnimatorControllerAssetHandle controller = {};
        bool playing = true;
        std::string currentState = "";
        float time = 0.0f;
        std::vector<AnimatorParameterRuntime> parameters = {};
        std::vector<AnimatorLayerRuntime> layers = {};

        float requestedNormalizedTime = -1.0f;
        bool parametersInitialized = false;
        bool drivesModelAnimation = false;
        std::string transitionFrom, transitionTo;
        int transitionIndex = -1;
        float transitionElapsed = 0, transitionDuration = 0, normalizedTime = 0;
        std::string appliedState = "";
        float lastEventSampleTime = 0.0f;
        bool lastEventSampleValid = false;
        std::string lastEventClipPath = "";
    };

    struct Sprite2D
    {
    public:
        static constexpr const char* ScriptName = "Canis::Sprite2D";

        Sprite2D() = default;


        explicit Sprite2D(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}


        void GetSpriteFromTextureAtlas(u8 _offsetX, u8 _offsetY, u16 _indexX, u16 _indexY, u16 _spriteWidth, u16 _spriteHeight)
        {
            uv.x = (flipX) ? (((_indexX+1) * _spriteWidth) + _offsetX)/(f32)textureHandle.texture.width : (_indexX == 0) ? 0.0f : ((_indexX * _spriteWidth) + _offsetX)/(f32)textureHandle.texture.width;
            uv.y = (flipY) ? (((_indexY+1) * _spriteHeight) + _offsetY)/(f32)textureHandle.texture.height : (_indexY == 0) ? 0.0f : ((_indexY * _spriteHeight) + _offsetY)/(f32)textureHandle.texture.height;
            uv.z = (flipX) ? (_spriteWidth*-1.0f)/(float)textureHandle.texture.width : _spriteWidth/(float)textureHandle.texture.width;
            uv.w = (flipY) ? (_spriteHeight*-1.0f)/(float)textureHandle.texture.height : _spriteHeight/(float)textureHandle.texture.height;
        }

        TextureHandle textureHandle;
        Color   color = Color(1.0f);
        Vector4 uv = Vector4(0.0f, 0.0f, 1.0f, 1.0f);
        bool flipX = false;
        bool flipY = false;
    };

    struct ParticleEmitter
    {
      public:
        static constexpr const char *ScriptName = "Canis::ParticleEmitter";

        ParticleEmitter() = default;
        explicit ParticleEmitter(Entity &_entity) : entity(&_entity)
        {
        }
        Entity *entity = nullptr;

        void Create()
        {
        }
        void Destroy()
        {
        }

        bool playOnStart = true;
        bool playing = false;
        bool paused = false;
        float simulationSpeed = 1.f;
        bool looping = false;
        bool burstMode = true;
        bool destroyEntityWhenDone = true;
        bool localSpace = false;
        // 0 retains the existing box volume, 1 is a point, 2 is the local XZ plane.
        int spawnShape = 0;
        bool useAgeUniforms = true;
        int maxParticles = 2048;
        int maxSpawnPerFrame = 512;
        // Zero chooses a new seed on Play; positive values reproduce the effect.
        int randomSeed = 0;
        // 0: none, 1: world horizontal plane, 2: native physics sweep.
        int collisionMode = 0;
        float collisionPlaneHeight = 0;
        Entity impactEmitter;
        int burstCount = 18;
        int spawnCount = 2;
        float emissionDuration = 0.08f;
        float spawnInterval = 0.03f;
        float particleLifetime = 0.6f;
        float gravity = -3.5f;
        float drag = 1.8f;
        float speedMin = 1.2f;
        float speedMax = 3.8f;
        Vector3 spawnExtents = Vector3(0.15f);
        // Authored in emitter-local axes. Canis forward is negative Z.
        Vector3 minVelocity = Vector3(-1.0f, -0.2f, -1.0f);
        Vector3 maxVelocity = Vector3(1.0f, 1.3f, 1.0f);
        Vector3 startScaleMin = Vector3(0.08f);
        Vector3 startScaleMax = Vector3(0.18f);
        Vector3 endScale = Vector3(0.01f);
        Color startColor = Color(1.0f, 0.45f, 0.35f, 1.0f);
        Color endColor = Color(0.15f, 0.02f, 0.02f, 0.0f);
        std::string modelPath = "assets/defaults/models/cube.glb";
        std::string materialPath = "assets/defaults/materials/default.material";
        bool castShadow = false;

        // A stationary animated sprite burst on the emitter entity. Mesh
        // particles retain their existing simulation and allocation path.
        bool spriteBurst = false;
        std::string spriteTexturePath;
        int spriteColumns = 1;
        int spriteRows = 1;
        int spriteFrameCount = 1;
        float spriteFrameRate = 30.0f;
        bool spriteBlankLastFrame = false;
        bool spriteDepthTest = true;
        Vector2 spriteSize = Vector2(1.0f);
        Vector2 spriteScaleRange = Vector2(1.0f);
        Vector2 spriteRotationRange = Vector2(0.0f);

        void Play();
        void Stop();

        // Runtime-only registry handles. Individual particles deliberately do
        // not have Canis::Entity wrappers, UUIDs, hierarchy rows, or scene
        // serialization state.
        std::vector<entt::entity> particles = {};
        float elapsed = 0.0f;
        float spawnAccumulator = 0.0f;
        bool initialized = false;
        bool hasTriggeredBurst = false;
        bool pendingDestroy = false;
        bool editorPreviewSelected = false;
        bool editorPreviewPaused = false;
        int cachedModelId = -1;
        int cachedMaterialId = -1;
        std::string cachedModelPath, cachedMaterialPath;
        uint32_t randomState = 0;
        uint64_t totalSpawned = 0, totalDropped = 0, totalImpacts = 0;
        int spawnedThisFrame = 0;
        std::string cachedSpritePath;
        float spriteScale = 1.0f;
        float appliedSpriteRotation = 0.0f;
        bool spriteInitialized = false;
    };

    namespace TextAlignment
    {
        constexpr unsigned int LEFT = 0u;
        constexpr unsigned int RIGHT = 1u;
        constexpr unsigned int CENTER = 2u;
    }

    namespace TextBoundary
    {
        constexpr unsigned int TB_OVERFLOW = 0u;
        constexpr unsigned int WRAP = 1u;
    }

    struct Text
    {
    public:
        static constexpr const char* ScriptName = "Canis::Text";

        Text() = default;
        explicit Text(Canis::Entity &_entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}


        void SetText(const std::string &_text)
        {
            if (text == _text)
                return;

            text = _text;
            _status |= BIT::ONE;
        }

        i32 assetId = -1;
        std::string text = "";
        Color color = Color(1.0f);
        unsigned int alignment = TextAlignment::LEFT;
        unsigned int horizontalBoundary = TextBoundary::TB_OVERFLOW;
        unsigned int _status = BIT::ONE;
    };

    struct UIButton
    {
    public:
        static constexpr const char* ScriptName = "Canis::UIButton";

        UIButton() = default;
        explicit UIButton(Canis::Entity &_entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}

        bool active = true;
        // Runtime events are consumed by native owners; authored script dispatch remains supported.
        bool activated = false;
        int adjustment = 0;
        bool adjustable = false, continuous = false;
        bool defaultSelected = false;
        Entity up = nullptr;
        Entity down = nullptr;
        Entity left = nullptr;
        Entity right = nullptr;
        Entity targetEntity = nullptr;
        std::string targetScript = "";
        std::string actionName = "";
        
        Color baseColor = Color(1.0f); // set the first update in UIInteractionSystem
        Color hoverColor = Color(1.0f);
        Color pressedColor = Color(0.85f, 0.85f, 0.85f, 1.0f);
        Color disabledColor = Color(0.4f, 0.4f, 0.4f, 1.0f);
        
        float baseScale = 1.0f; // set the first update in UIInteractionSystem
        float hoverScale = 1.03f;
        float pressedScale = 0.98f;
        bool hovered = false;
        bool pressed = false;
        bool baseValuesSaved = false;
    };

    struct UIInputField
    {
    public:
        static constexpr const char* ScriptName = "Canis::UIInputField";

        UIInputField() = default;
        explicit UIInputField(Canis::Entity &_entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}

        bool active = true;
        Entity displayEntity = nullptr;
        Entity targetEntity = nullptr;
        std::string targetScript = "";
        std::string targetProperty = "";
        std::string text = "";
        std::string placeholder = "";
        std::string allowedCharacters = "";
        int maxLength = 64;
        unsigned int backspaceAction = 0;
        bool submitOnEnter = true;

        Color baseColor = Color(1.0f);
        Color hoverColor = Color(0.95f, 0.95f, 0.95f, 1.0f);
        Color focusedColor = Color(1.0f);
        Color baseTextColor = Color(1.0f);
        Color textColor = Color(1.0f);
        Color placeholderColor = Color(0.7f, 0.7f, 0.7f, 1.0f);

        bool hovered = false;
        bool focused = false;
        bool baseValuesSaved = false;
        float caretBlinkTimer = 0.0f;
        bool caretVisible = true;
    };

    struct UIDragSource
    {
    public:
        static constexpr const char* ScriptName = "Canis::UIDragSource";

        UIDragSource() = default;
        explicit UIDragSource(Canis::Entity &_entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}

        bool active = true;
        std::string payloadType = "";
        std::string payloadValue = "";
        bool dragging = false;
        Vector2 dragOffset = Vector2(0.0f);
        Vector2 originalPosition = Vector2(0.0f);
        float originalDepth = 0.0f;
    };

    struct UIDropTarget
    {
    public:
        static constexpr const char* ScriptName = "Canis::UIDropTarget";

        UIDropTarget() = default;
        explicit UIDropTarget(Canis::Entity &_entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        void Create() {}

        bool active = true;
        Entity targetEntity = nullptr;
        std::string targetScript = "";
        std::string actionName = "";
        std::string acceptedPayloadType = "";
        Color baseColor = Color(1.0f);
        Color hoverColor = Color(1.0f);
        bool hovered = false;
    };

    struct Camera2D
    {
    public:
        static constexpr const char* ScriptName = "Canis::Camera2D";

        Camera2D() = default;
        explicit Camera2D(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;

        void Create();
        void Destroy();

        void SetPosition(const Vector2 &newPosition)
        {
            m_position = newPosition;
            UpdateMatrix();
        }
        void SetScale(float newScale)
        {
            m_scale = newScale;
            UpdateMatrix();
        }


        Vector2 GetPosition() const { return m_position; }
        // A positive size fits this many world units into the output at scale 1.
        // The default uses the existing screen-pixel camera projection.
        Vector2 logicalSize = Vector2(0);
        bool HasLogicalViewport() const { return logicalSize.x > 0 && logicalSize.y > 0 &&
            std::isfinite(logicalSize.x) && std::isfinite(logicalSize.y); }
        glm::ivec4 GetPixelViewport(int width, int height) const;
        Matrix4 GetCameraMatrix() const { return m_cameraMatrix; }
        Matrix4 GetViewMatrix() const { return m_view; }
        Matrix4 GetProjectionMatrix() const { return m_projection; }
        float GetScale() const { return m_scale; }
        void UpdateMatrix();


    private:
        int m_screenWidth = 500;
        int m_screenHeight = 500;
        bool m_needsMatrixUpdate = true;
        float m_scale = 1.0f;
        Vector2 m_position = Vector2(0.0f);
        Matrix4 m_cameraMatrix = Matrix4(1.0f);
        Matrix4 m_view = Matrix4(1.0f);
        Matrix4 m_projection = Matrix4(1.0f);
    };

    struct SpriteAnimation
    {
    public:
        static constexpr const char* ScriptName = "Canis::SpriteAnimation";

        SpriteAnimation() = default;


        explicit SpriteAnimation(Canis::Entity& _entity) : entity(&_entity) {}
        Entity* entity = nullptr;
        ~SpriteAnimation() {}

        void Create() {}
        void Destroy() {}
        void Update(float _dt) {}

        void Play(std::string _path);

        void Pause()
        {
            speed = 0.0f;
        }

        i32 id = 0u;
        f32 speed = 1.0f;

        // hidden in editor
        double countDown = 0.0;
        u16 index = 0u;
        bool redraw = true;
        bool finished = false;
        i32 activeId = -1;
        bool hasPivot = false;
        Vector2 framePivot{0.0f};

        // Resolve only the sprite quad. Never change the entity's layout or its children.
        Vector2 EffectivePivot(Vector2 layoutPivot, bool flipX, bool flipY) const
        {
            if (!hasPivot || activeId != id)
                return layoutPivot;
            return Vector2(flipX ? 1.0f - framePivot.x : framePivot.x,
                           flipY ? 1.0f - framePivot.y : framePivot.y);
        }
    private:
    };
}
