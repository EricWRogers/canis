#pragma once
#include <Canis/App.hpp>
#include <Canis/ConfigData.hpp>
#include <Canis/Components.hpp>
#include <Canis/Scene.hpp>
#include <Canis/Editor.hpp>
#include <Canis/EditorUI.hpp>
#include <Canis/Yaml.hpp>
#include <Canis/Math.hpp>

#include <algorithm>
#include <cstdio>
#include <type_traits>
#include <utility>
#include <cmath>
#include <vector>
#include <array>
#include <tuple>

#include <imgui.h>
#include <imgui_stdlib.h>

using namespace Canis;

#define DEFAULT_NAME(type) \
    name = type::ScriptName \

#define DEFAULT_COMPONENT_NAME(type) \
    name = type::ScriptName \

#define DEFAULT_ADD(type) \
    Add = [](Entity &_entity) -> void { (void)_entity.AddScript<type>(); } \

#define DEFAULT_COMPONENT_ADD(type)                                                \
    Add = [](Entity &_entity) -> void                                             \
    {                                                                             \
        (void)_entity.AddComponent<type>();                                      \
    }                                                                             \

#define DEFAULT_CONSTRUCT(type) \
    Construct = [](Entity &_entity, bool _callCreate) -> ScriptableEntity* { return _entity.AttachScript(type::ScriptName, new type(_entity), _callCreate); } \

template<typename... Ts>
inline void AddRequiredComponents(Entity& _entity)
{
    (_entity.scene.app->AddRequiredComponent(_entity, Ts::ScriptName), ...);
}

template<typename... Ts>
inline void AddRequiredScripts(Entity& _entity)
{
    AddRequiredComponents<Ts...>(_entity);
}

template <typename ScriptType>
inline void RegisterUIAction(ScriptConf& _conf, const std::string& _name, void (ScriptType::*_func)(const UIActionContext&))
{
    _conf.uiActions[_name] = [_func](ScriptableEntity& _script, const UIActionContext& _context) -> void
    {
        if (ScriptType* typedScript = dynamic_cast<ScriptType*>(&_script))
            (typedScript->*_func)(_context);
    };
}

template <typename ScriptType>
inline void RegisterAnimationEvent(ScriptConf& _conf, const std::string& _name, void (ScriptType::*_func)(const AnimationEventContext&))
{
    _conf.animationEvents[_name] = [_func](ScriptableEntity& _script, const AnimationEventContext& _context) -> void
    {
        if (ScriptType* typedScript = dynamic_cast<ScriptType*>(&_script))
            (typedScript->*_func)(_context);
    };
}

// Explicit registration is the editor-visible callable surface for both
// script instances and native ECS components. The registry's Get supplies T*.
template<class Component>
inline void RegisterSignalAction(ScriptConf& conf, const std::string& name, void(Component::*method)())
{
    conf.signalActions[name] = {typeid(void), "", [method](void* component, const void*)
    {
        if (component) (static_cast<Component*>(component)->*method)();
    }};
}

template<class Component, class Argument>
inline void RegisterSignalAction(ScriptConf& conf, const std::string& name, void(Component::*method)(Argument))
{
    using Value = std::remove_cvref_t<Argument>;
    static_assert(!std::is_reference_v<Argument> || std::is_const_v<std::remove_reference_t<Argument>>,
                  "Signal actions take values or const references");
    conf.signalActions[name] = {typeid(Value), SignalArgumentName<Value>(), [method](void* component, const void* value)
    {
        if (component && value) (static_cast<Component*>(component)->*method)(*static_cast<const Value*>(value));
    }};
}

template <typename Component>
inline Entity& GetRegisteredPropertyOwnerEntity(Component& _component)
{
    if constexpr (std::is_pointer_v<std::remove_reference_t<decltype(_component.entity)>>)
        return *_component.entity;
    else
        return _component.entity;
}

template<class Component, class T> requires std::is_base_of_v<Canis::SignalBase, T>
inline void SetRegisteredProperty(YAML::Node& node, Component& component, T& signal)
{
    Canis::DecodeSignal(node, GetRegisteredPropertyOwnerEntity(component).scene, signal);
}
template<class T> requires std::is_base_of_v<Canis::SignalBase, T>
inline YAML::Node GetRegisteredProperty(const T& signal) { return Canis::EncodeSignal(signal); }

template <typename Component, typename PropertyType>
inline void SetRegisteredProperty(YAML::Node& _node, Component& _component, PropertyType& _value)
{
    (void)_component;
    _value = _node.as<PropertyType>(_value);
}

template <typename Component>
void SetRegisteredProperty(YAML::Node&, Component&, Canis::Entity*&) = delete; // Persist Entity instead.

template <typename Component>
inline void SetRegisteredProperty(YAML::Node& node, Component& component, Entity& value)
{
    GetRegisteredPropertyOwnerEntity(component).scene.GetEntityAfterLoad(node.as<UUID>(UUID(0)), value);
}
inline YAML::Node GetRegisteredProperty(const Entity& value) { return YAML::Node(value.GetUUID()); }
template<typename Component>
inline void SetRegisteredProperty(YAML::Node& node,Component& component,std::vector<Entity>& values)
{
    if (!node.IsSequence())
        return;
    values.clear();values.resize(node.size());
    for(size_t i=0;i<values.size();i++)
        GetRegisteredPropertyOwnerEntity(component).scene.GetEntityAfterLoad(node[i].as<UUID>(UUID(0)),values[i]);
}
inline YAML::Node GetRegisteredProperty(const std::vector<Entity>& values)
{
    YAML::Node node(YAML::NodeType::Sequence);
    for(const auto& value:values)node.push_back(value.GetUUID());
    return node;
}
template <typename Component>
inline YAML::Node GetRegisteredProperty(Component&, const Entity& value) { return YAML::Node(value.GetUUID()); }

template <typename PropertyType>
inline YAML::Node GetRegisteredProperty(const PropertyType& _value)
{
    return YAML::Node(_value);
}

template <typename Component, typename PropertyType>
inline YAML::Node GetRegisteredProperty(Component& _component, const PropertyType& _value)
{
    (void)_component;
    return GetRegisteredProperty(_value);
}

inline YAML::Node GetRegisteredProperty(Canis::Entity* const& _value)
{
    return YAML::Node(Entity(_value).GetUUID());
}

template <typename Component>
inline YAML::Node GetRegisteredProperty(Component& _component, Canis::Entity* const& _value)
{
    return YAML::Node(GetRegisteredPropertyOwnerEntity(_component).scene.GetLiveEntityUUID(_value));
}

template <typename PropertyType>
inline constexpr AnimationValueType GetRegisteredAnimationValueType()
{
    using ValueType = std::remove_cvref_t<PropertyType>;

    if constexpr (std::is_same_v<ValueType, float> || std::is_same_v<ValueType, double>)
        return AnimationValueType::FLOAT;
    else if constexpr (std::is_same_v<ValueType, int> || std::is_same_v<ValueType, unsigned int> ||
                       std::is_same_v<ValueType, short> || std::is_same_v<ValueType, unsigned short> ||
                       std::is_same_v<ValueType, long> || std::is_same_v<ValueType, unsigned long>)
        return AnimationValueType::INT;
    else if constexpr (std::is_same_v<ValueType, bool>)
        return AnimationValueType::BOOL;
    else if constexpr (std::is_same_v<ValueType, Vector2>)
        return AnimationValueType::VEC2;
    else if constexpr (std::is_same_v<ValueType, Vector3>)
        return AnimationValueType::VEC3;
    else if constexpr (std::is_same_v<ValueType, Vector4>)
        return AnimationValueType::VEC4;
    else if constexpr (std::is_same_v<ValueType, Quaternion>)
        return AnimationValueType::VEC3;
    else
        return AnimationValueType::NONE;
}

template <typename PropertyType>
inline constexpr bool CanAnimateRegisteredProperty()
{
    return GetRegisteredAnimationValueType<PropertyType>() != AnimationValueType::NONE;
}

template <typename PropertyType>
inline AnimationValue GetRegisteredAnimationValue(const PropertyType &_value)
{
    using ValueType = std::remove_cvref_t<PropertyType>;

    if constexpr (std::is_same_v<ValueType, float>)
        return AnimationValue::Float(_value);
    else if constexpr (std::is_same_v<ValueType, double>)
        return AnimationValue::Float(static_cast<float>(_value));
    else if constexpr (std::is_same_v<ValueType, bool>)
        return AnimationValue::Bool(_value);
    else if constexpr (std::is_integral_v<ValueType>)
        return AnimationValue::Int(static_cast<int>(_value));
    else if constexpr (std::is_same_v<ValueType, Vector2>)
        return AnimationValue::Vec2(_value);
    else if constexpr (std::is_same_v<ValueType, Vector3>)
        return AnimationValue::Vec3(_value);
    else if constexpr (std::is_same_v<ValueType, Vector4>)
        return AnimationValue::Vec4(_value);
    else if constexpr (std::is_same_v<ValueType, Quaternion>)
        return AnimationValue::Vec3(glm::eulerAngles(glm::normalize(_value)));
    else
        return {};
}

template <typename PropertyType>
inline void SetRegisteredAnimationValue(PropertyType &_property, const AnimationValue &_value)
{
    using ValueType = std::remove_cvref_t<PropertyType>;

    if constexpr (std::is_same_v<ValueType, float>)
        _property = _value.AsFloat(_property);
    else if constexpr (std::is_same_v<ValueType, double>)
        _property = static_cast<double>(_value.AsFloat(static_cast<float>(_property)));
    else if constexpr (std::is_same_v<ValueType, bool>)
        _property = _value.AsBool(_property);
    else if constexpr (std::is_integral_v<ValueType>)
        _property = static_cast<ValueType>(_value.AsInt(static_cast<int>(_property)));
    else if constexpr (std::is_same_v<ValueType, Vector2>)
        _property = _value.AsVec2(_property);
    else if constexpr (std::is_same_v<ValueType, Vector3>)
        _property = _value.AsVec3(_property);
    else if constexpr (std::is_same_v<ValueType, Vector4>)
        _property = _value.AsVec4(_property);
    else if constexpr (std::is_same_v<ValueType, Quaternion>)
        _property = glm::normalize(Quaternion(_value.AsVec3(glm::eulerAngles(_property))));
}

template <typename PropertyType>
inline constexpr AnimationInterpolation GetRegisteredAnimationInterpolation()
{
    return GetDefaultAnimationInterpolation(GetRegisteredAnimationValueType<PropertyType>());
}

template <typename PropertyType>
inline bool RegisteredAnimationValuesDiffer(const PropertyType &_left, const PropertyType &_right)
{
    using ValueType = std::remove_cvref_t<PropertyType>;

    if constexpr (std::is_same_v<ValueType, float> || std::is_same_v<ValueType, double>)
        return std::fabs(static_cast<double>(_left) - static_cast<double>(_right)) > 0.00001;
    else if constexpr (std::is_same_v<ValueType, bool> || std::is_integral_v<ValueType>)
        return _left != _right;
    else if constexpr (std::is_same_v<ValueType, Vector2>)
        return std::fabs(_left.x - _right.x) > 0.00001f || std::fabs(_left.y - _right.y) > 0.00001f;
    else if constexpr (std::is_same_v<ValueType, Vector3>)
        return std::fabs(_left.x - _right.x) > 0.00001f ||
               std::fabs(_left.y - _right.y) > 0.00001f ||
               std::fabs(_left.z - _right.z) > 0.00001f;
    else if constexpr (std::is_same_v<ValueType, Vector4>)
        return std::fabs(_left.x - _right.x) > 0.00001f ||
               std::fabs(_left.y - _right.y) > 0.00001f ||
               std::fabs(_left.z - _right.z) > 0.00001f ||
               std::fabs(_left.w - _right.w) > 0.00001f;
    else if constexpr (std::is_same_v<ValueType, Quaternion>)
        return 1.0f - std::fabs(glm::dot(glm::normalize(_left), glm::normalize(_right))) > 0.00001f;
    else
        return false;
}

inline std::string BuildInspectorFieldLabel(const char *_label, const char *_idSuffix)
{
    if (_idSuffix == nullptr || _idSuffix[0] == '\0')
        return std::string(_label);

    return std::string(_label) + "##" + _idSuffix;
}

inline std::string BuildInspectorFieldWidgetID(const char *_label, const char *_idSuffix)
{
    std::string id = "##";
    id += (_label != nullptr) ? _label : "field";

    if (_idSuffix != nullptr && _idSuffix[0] != '\0')
    {
        id += "_";
        id += _idSuffix;
    }

    return id;
}

inline float GetInspectorFieldLabelWidth()
{
    return EditorUI::LabelWidth();
}

inline void DrawInspectorFieldLabel(const char *_label)
{
    EditorUI::PropertyLabel(_label);
}

inline void SetNextInspectorFieldItemWidth()
{
    EditorUI::PropertyWidth();
}

inline bool DrawInspectorComboField(const char *_label, const char *_idSuffix, int *_currentItem, const char *const _items[], int _itemsCount)
{
    DrawInspectorFieldLabel(_label);
    SetNextInspectorFieldItemWidth();
    const std::string widgetId = BuildInspectorFieldWidgetID(_label, _idSuffix);
    return ImGui::Combo(widgetId.c_str(), _currentItem, _items, _itemsCount);
}

template <typename Component>
inline void InvokeRegisteredDestroy(Component& _component)
{
    if constexpr (requires(Component& component) { component.Destroy(); })
        _component.Destroy();
}

template <typename T>
inline constexpr bool IsInspectorVector = false;
template <typename T, typename Allocator>
inline constexpr bool IsInspectorVector<std::vector<T, Allocator>> = true;

template <typename T>
inline void DrawInspectorField(Editor *_editor, const char *_label, const char *_idSuffix, T &_value)
{
#if CANIS_EDITOR
    if (_editor != nullptr && _editor->DrawRegisteredInspectorField(_label, _idSuffix, _value))
        return;

    const std::string widgetId = BuildInspectorFieldWidgetID(_label, _idSuffix);
    const char *fullLabel = widgetId.c_str();

    if constexpr (std::is_base_of_v<Canis::SignalBase, T>)
        Canis::DrawSignalInspector(_editor, _label, _idSuffix, _value);
    else if constexpr (IsInspectorVector<T>)
    {
        ImGui::PushID(fullLabel);
        if (ImGui::TreeNode("Array", "%s (%zu)", _label, _value.size()))
        {
            for (size_t i = 0; i < _value.size(); ++i)
            {
                ImGui::PushID(static_cast<int>(i));
                const std::string label = std::to_string(i);
                // vector<bool> exposes a proxy rather than a bool reference.
                if constexpr (std::is_same_v<typename T::value_type, bool>)
                {
                    bool value = _value[i];
                    DrawInspectorField<bool>(_editor, label.c_str(), nullptr, value);
                    _value[i] = value;
                }
                else
                    DrawInspectorField<typename T::value_type>(_editor, label.c_str(), nullptr, _value[i]);
                if (ImGui::Button("Remove"))
                {
                    _value.erase(_value.begin() + i);
                    ImGui::PopID();
                    break;
                }
                ImGui::PopID();
            }
            if (ImGui::Button("Add"))
                _value.emplace_back();
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
    else if constexpr (std::is_same_v<T, bool>)
    {
        DrawInspectorFieldLabel(_label);
        ImGui::Checkbox(fullLabel, &_value);
    }
    else if constexpr (std::is_same_v<T, int>)
    {
        DrawInspectorFieldLabel(_label);
        SetNextInspectorFieldItemWidth();
        ImGui::InputInt(fullLabel, &_value);
    }
    else if constexpr (std::is_same_v<T, float>)
    {
        DrawInspectorFieldLabel(_label);
        SetNextInspectorFieldItemWidth();
        ImGui::InputFloat(fullLabel, &_value);
    }
    else if constexpr (std::is_same_v<T, double>)
    {
        DrawInspectorFieldLabel(_label);
        SetNextInspectorFieldItemWidth();
        ImGui::InputScalar(fullLabel, ImGuiDataType_Double, &_value);
    }
    else if constexpr (std::is_same_v<T, Vector2>)
    {
        DrawInspectorFieldLabel(_label);
        SetNextInspectorFieldItemWidth();
        ImGui::InputFloat2(fullLabel, &_value.x);
    }
    else if constexpr (std::is_same_v<T, Vector3>)
    {
        DrawInspectorFieldLabel(_label);
        SetNextInspectorFieldItemWidth();
        ImGui::InputFloat3(fullLabel, &_value.x);
    }
    else if constexpr (std::is_same_v<T, Vector4>)
    {
        DrawInspectorFieldLabel(_label);
        SetNextInspectorFieldItemWidth();
        ImGui::InputFloat4(fullLabel, &_value.x);
    }
    else if constexpr (std::is_same_v<T, Quaternion>)
    {
        Vector3 degrees = glm::degrees(glm::eulerAngles(glm::normalize(_value)));
        DrawInspectorFieldLabel(_label);
        SetNextInspectorFieldItemWidth();
        if (ImGui::InputFloat3(fullLabel, &degrees.x))
            _value = glm::normalize(Quaternion(glm::radians(degrees)));
    }
    else if constexpr (std::is_same_v<T, Canis::Color>)
    {
        DrawInspectorFieldLabel(_label);
        SetNextInspectorFieldItemWidth();
        ImGui::ColorEdit4(fullLabel, &_value.r);
    }
    else if constexpr (std::is_same_v<T, std::string>)
    {
        DrawInspectorFieldLabel(_label);
        SetNextInspectorFieldItemWidth();
        ImGui::InputText(fullLabel, &_value);
    }
    else if constexpr (std::is_same_v<T, Mask>)
    {
        ImGui::PushID(_label);
        if (_idSuffix != nullptr && _idSuffix[0] != '\0')
            ImGui::PushID(_idSuffix);

        DrawInspectorFieldLabel(_label);
        ImGui::TextDisabled("0x%08X", static_cast<u32>(_value));

        const ImVec4 activeColor = ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive);
        const ImVec4 hoveredColor = ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered);
        const float buttonWidth = ImGui::CalcTextSize("32").x + (ImGui::GetStyle().FramePadding.x * 2.0f);
        const float groupSpacing = ImGui::GetStyle().ItemSpacing.x * 2.0f;

        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 2.0f));

        for (int group = 0; group < 4; ++group)
        {
            if (group > 0)
                ImGui::SameLine(0.0f, groupSpacing);

            ImGui::BeginGroup();
            for (int row = 0; row < 2; ++row)
            {
                for (int col = 0; col < 4; ++col)
                {
                    if (col > 0)
                        ImGui::SameLine();

                    const int bitIndex = (group * 8) + (row * 4) + col;
                    const bool enabled = _value.HasBit(bitIndex);

                    if (enabled)
                    {
                        ImGui::PushStyleColor(ImGuiCol_Button, activeColor);
                        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, hoveredColor);
                        ImGui::PushStyleColor(ImGuiCol_ButtonActive, activeColor);
                    }

                    char bitLabel[8];
                    std::snprintf(bitLabel, sizeof(bitLabel), "%d", bitIndex + 1);

                    if (ImGui::Button(bitLabel, ImVec2(buttonWidth, 0.0f)))
                        _value.ToggleBit(bitIndex);

                    if (enabled)
                        ImGui::PopStyleColor(3);

                    if (ImGui::IsItemHovered())
                    {
                        ImGui::BeginTooltip();
                        ImGui::Text("Bit %d, value %u", bitIndex + 1, u32(1u) << bitIndex);
                        ImGui::EndTooltip();
                    }
                }
            }
            ImGui::EndGroup();
        }

        ImGui::PopStyleVar();
        if (_idSuffix != nullptr && _idSuffix[0] != '\0')
            ImGui::PopID();
        ImGui::PopID();
    }
    else if constexpr (std::is_integral_v<T>)
    {
        long long value = static_cast<long long>(_value);
        DrawInspectorFieldLabel(_label);
        SetNextInspectorFieldItemWidth();
        if (ImGui::InputScalar(fullLabel, ImGuiDataType_S64, &value))
            _value = static_cast<T>(value);
    }
    else if constexpr (std::is_floating_point_v<T>)
    {
        double value = static_cast<double>(_value);
        DrawInspectorFieldLabel(_label);
        SetNextInspectorFieldItemWidth();
        if (ImGui::InputScalar(fullLabel, ImGuiDataType_Double, &value))
            _value = static_cast<T>(value);
    }
    else
    {
        ImGui::TextDisabled("%s (unsupported type)", _label);
    }
#else
    if (_editor != nullptr)
        (void)_editor->DrawRegisteredInspectorField(_label, _idSuffix, _value);

    (void)_label;
    (void)_idSuffix;
    (void)_value;
#endif
}

template <typename T>
inline void DrawInspectorField(Editor &_editor, const char *_label, T &_value)
{
    DrawInspectorField<T>(&_editor, _label, nullptr, _value);
}

template <typename T>
inline void DrawInspectorField(Editor &_editor, const char *_label, const char *_idSuffix, T &_value)
{
    DrawInspectorField<T>(&_editor, _label, _idSuffix, _value);
}

template <typename T>
inline void DrawInspectorField(const char *_label, T &_value)
{
    DrawInspectorField<T>(nullptr, _label, nullptr, _value);
}

template <typename T>
inline void DrawInspectorField(const char *_label, const char *_idSuffix, T &_value)
{
    DrawInspectorField<T>(nullptr, _label, _idSuffix, _value);
}

inline void DrawRegisteredProperties(Editor &_editor, const PropertyRegistry &_registry, void *_component, const std::string &_idSuffix)
{
#if CANIS_EDITOR
    for (const std::string &propertyName : _registry.propertyOrder)
    {
        auto drawerIt = _registry.drawers.find(propertyName);
        if (drawerIt == _registry.drawers.end())
            continue;

        drawerIt->second(_editor, propertyName, _component, _idSuffix);
    }
#else
    (void)_editor;
    (void)_registry;
    (void)_component;
    (void)_idSuffix;
#endif
}

namespace Canis::SignalActionDetail
{
    template<class Value> Value ReadArgument(const YAML::Node& node, Scene& scene)
    {
        Value value{};
        if (!node || node.IsNull()) return value;
        if constexpr (std::is_base_of_v<SignalBase, Value>) {
            if (!DecodeSignal(node, scene, value)) throw std::invalid_argument("Invalid callback signal");
        }
        else value = node.as<Value>();
        return value;
    }
    template<class Value> YAML::Node WriteArgument(const Value& value)
    {
        if constexpr (std::is_base_of_v<SignalBase, Value>) return EncodeSignal(value);
        else return YAML::Node(value);
    }
    template<class Tuple, size_t... I>
    Tuple ReadArguments(const YAML::Node& node, Scene& scene,
                        const std::array<std::string, sizeof...(I)>& names, std::index_sequence<I...>)
    {
        if (node && !node.IsNull() && !node.IsMap()) throw std::invalid_argument("Expected method arguments map");
        return Tuple{ReadArgument<std::tuple_element_t<I, Tuple>>(node && node.IsMap() ? node[names[I]] : YAML::Node{}, scene)...};
    }
    template<class Tuple, size_t... I>
    YAML::Node WriteArguments(const Tuple& values, const std::array<std::string, sizeof...(I)>& names, std::index_sequence<I...>)
    {
        YAML::Node node(YAML::NodeType::Map);
        ((node[names[I]] = WriteArgument(std::get<I>(values))), ...);
        return node;
    }
    template<class Value> void DrawArgument(Editor* editor, const char* name, Value& value)
    {
        if constexpr (std::is_base_of_v<SignalBase, Value>) DrawSignalInspector(editor, name, nullptr, value);
        else DrawInspectorField(editor, name, nullptr, value);
    }
    template<class Tuple, size_t... I>
    void DrawArguments(Editor* editor, Tuple& values, const std::array<std::string, sizeof...(I)>& names, std::index_sequence<I...>)
    {
        (DrawArgument(editor, names[I].c_str(), std::get<I>(values)), ...);
    }
}

// Multiple-argument actions expose named, serialized settings in the Signal
// inspector. Their callback Signals use the same listener editor and remapping.
template<class Component, class... Arguments> requires(sizeof...(Arguments) > 1)
inline void RegisterSignalAction(ScriptConf& conf, const std::string& name,
                                void(Component::*method)(Arguments...),
                                std::array<std::string, sizeof...(Arguments)> names)
{
    using Values = std::tuple<std::remove_cvref_t<Arguments>...>;
    static_assert(((!std::is_reference_v<Arguments> || std::is_const_v<std::remove_reference_t<Arguments>>) && ...),
                  "Signal actions take values or const references");
    constexpr auto indices = std::index_sequence_for<Arguments...>{};
    SignalAction action;
    action.argumentType = typeid(Values);
    action.argumentName = "parameters";
    action.defaultArguments = Canis::SignalActionDetail::WriteArguments(Values{}, names, indices);
    action.prepareArguments = [names](Scene& scene, YAML::Node& node) {
        try {
            auto values = Canis::SignalActionDetail::ReadArguments<Values>(node, scene, names, std::index_sequence_for<Arguments...>{});
            node = Canis::SignalActionDetail::WriteArguments(values, names, std::index_sequence_for<Arguments...>{});
            return true;
        } catch (const YAML::Exception&) { return false; }
          catch (const std::invalid_argument&) { return false; }
    };
    action.invokeConfigured = [names, method](void* component, Scene& scene, const YAML::Node& node) {
        if (!component) return;
        auto values = Canis::SignalActionDetail::ReadArguments<Values>(node, scene, names, std::index_sequence_for<Arguments...>{});
        std::apply([&](auto&&... args) { (static_cast<Component*>(component)->*method)(std::forward<decltype(args)>(args)...); }, std::move(values));
    };
    action.drawArguments = [names](Editor* editor, Scene& scene, YAML::Node& node) {
        auto values = Canis::SignalActionDetail::ReadArguments<Values>(node, scene, names, std::index_sequence_for<Arguments...>{});
        Canis::SignalActionDetail::DrawArguments(editor, values, names, std::index_sequence_for<Arguments...>{});
        node = Canis::SignalActionDetail::WriteArguments(values, names, std::index_sequence_for<Arguments...>{});
    };
    conf.signalActions[name] = std::move(action);
}

#define DEFAULT_ADD_AND_REQUIRED(type, ...)                               \
    Add = [](Entity &_entity)   -> void                                   \
    {                                                                     \
        AddRequiredComponents<__VA_ARGS__>(_entity);                      \
        (void)_entity.AddScript<type>();                                  \
    }                                                                     \

#define DEFAULT_COMPONENT_ADD_AND_REQUIRED(type, ...)                     \
    Add = [](Entity &_entity) -> void                                     \
    {                                                                     \
        AddRequiredComponents<__VA_ARGS__>(_entity);                      \
        (void)_entity.AddComponent<type>();                               \
    }                                                                     \

#define DEFAULT_HAS(type) \
    Has = [](Entity &_entity) -> bool { return _entity.HasScript<type>(); } \

#define DEFAULT_COMPONENT_HAS(type) \
    Has = [](Entity &_entity) -> bool { return _entity.HasComponent<type>(); } \

#define DEFAULT_REMOVE(type) \
    Remove = [](Entity &_entity) -> void { _entity.RemoveScript<type>(); } \

#define DEFAULT_COMPONENT_REMOVE(type)                                     \
    Remove = [](Entity &_entity) -> void                                   \
    {                                                                      \
        if (!_entity.HasComponent<type>())                                 \
            return;                                                        \
                                                                           \
        type& component = _entity.GetComponent<type>();                    \
        InvokeRegisteredDestroy(component);                                \
        _entity.RemoveComponent<type>();                                   \
    }                                                                      \

#define DEFAULT_GET(type) \
    Get = [](Entity& _entity) -> void* { return (void*)_entity.GetScript<type>(); } \

#define DEFAULT_COMPONENT_GET(type) \
    Get = [](Entity& _entity) -> void* { return _entity.HasComponent<type>() ? static_cast<void*>(&_entity.GetComponent<type>()) : nullptr; } \

#define DEFAULT_DRAW_INSPECTOR(type, ...)                                             \
    DrawInspector = [](Editor &_editor, Entity &_entity, const ScriptConf &_conf) -> void \
    {                                                                                 \
        (void)_editor;                                                                \
        if (type *component = _entity.GetScript<type>())                              \
        {                                                                             \
            DrawRegisteredProperties(_editor, _conf.registry, component, _conf.name); \
            __VA_ARGS__                                                               \
        }                                                                             \
    }                                                                                 \

#define DEFAULT_DRAW_COMPONENT_INSPECTOR(type, ...)                                   \
    DrawInspector = [](Editor &_editor, Entity &_entity, const ScriptConf &_conf) -> void \
    {                                                                                 \
        (void)_editor;                                                                \
        if (type *component = (_entity.HasComponent<type>() ? &_entity.GetComponent<type>() : nullptr)) \
        {                                                                             \
            DrawRegisteredProperties(_editor, _conf.registry, component, _conf.name); \
            __VA_ARGS__                                                               \
        }                                                                             \
    }                                                                                 \

#define DECODE(node, component, property) \
    component->property = node[#property].as<decltype(component->property)>(component->property); \

#define DEFAULT_REGISTER_SCRIPT(type)           \
void Register##type##Script(Canis::App& _app)   \
{                                               \
    _app.RegisterScript(conf);                  \
}

#define DEFAULT_UNREGISTER_SCRIPT(_conf, type)   \
void UnRegister##type##Script(Canis::App& _app)  \
{                                                \
    _app.UnregisterScript(_conf);                \
}

#define DEFAULT_UNREGISTER_COMPONENT(_conf, type)     \
void UnRegister##type##Component(Canis::App& _app)    \
{                                                     \
    _app.UnregisterComponent(_conf);                  \
}

#define DEFAULT_UNREGISTER_SYSTEM(_conf, type)        \
void UnRegister##type##System(Canis::App& _app)       \
{                                                     \
    _app.UnregisterSystem(_conf);                     \
}

#define REGISTER_PROPERTY(config, component, property)                                            \
{                                                                                                   \
    using PropertyType = std::remove_cvref_t<decltype(std::declval<component>().property)>;       \
    config.registry.setters[#property] = [](YAML::Node &node, void *componentPtr) {             	        \
        auto *typedComponent = static_cast<component *>(componentPtr);                              \
        SetRegisteredProperty(node, *typedComponent, typedComponent->property);                     \
    };                                                                                              \
                                                                                                    \
    config.registry.getters[#property] = [](void *componentPtr) -> YAML::Node {                     		\
        auto *typedComponent = static_cast<component *>(componentPtr);                              \
        return GetRegisteredProperty(*typedComponent, typedComponent->property);                     \
    };                                                                                         		\
                                                                                                    \
    config.registry.drawers[#property] = [](Editor &_editor, const std::string &propertyName, void *componentPtr, const std::string &idSuffix) { \
        auto *typedComponent = static_cast<component *>(componentPtr);                              \
        if constexpr (CanAnimateRegisteredProperty<PropertyType>())                                 \
        {                                                                                           \
            const PropertyType beforeValue = typedComponent->property;                              \
            DrawInspectorField<PropertyType>(_editor, propertyName.c_str(), idSuffix.c_str(), typedComponent->property); \
            if (RegisteredAnimationValuesDiffer(beforeValue, typedComponent->property))             \
            {                                                                                       \
                _editor.NotifyAnimationPropertyEdited(                                              \
                    GetRegisteredPropertyOwnerEntity(*typedComponent),                              \
                    idSuffix,                                                                       \
                    propertyName,                                                                   \
                    GetRegisteredAnimationValueType<PropertyType>(),                                \
                    GetRegisteredAnimationInterpolation<PropertyType>(),                            \
                    GetRegisteredAnimationValue(typedComponent->property));                         \
            }                                                                                       \
        }                                                                                           \
        else                                                                                        \
            DrawInspectorField<PropertyType>(_editor, propertyName.c_str(), idSuffix.c_str(), typedComponent->property); \
    };                                                                                               \
    if constexpr (CanAnimateRegisteredProperty<PropertyType>())                                     \
    {                                                                                               \
        config.registry.animationTypes[#property] = GetRegisteredAnimationValueType<PropertyType>();\
        config.registry.animationInterpolations[#property] = GetRegisteredAnimationInterpolation<PropertyType>(); \
        config.registry.animationGetters[#property] = [](void *componentPtr) -> AnimationValue {    \
            auto *typedComponent = static_cast<component *>(componentPtr);                          \
            return GetRegisteredAnimationValue(typedComponent->property);                           \
        };                                                                                          \
        config.registry.animationSetters[#property] = [](void *componentPtr, const AnimationValue &value) { \
            auto *typedComponent = static_cast<component *>(componentPtr);                          \
            SetRegisteredAnimationValue(typedComponent->property, value);                           \
        };                                                                                          \
    }                                                                                               \
	                                                                                               		\
    config.registry.propertyOrder.push_back(#property);                                             		\
}

template <typename Component, typename Accessor>
inline void RegisterAccessorPropertyImpl(ScriptConf& _config, const char* _propertyName, Accessor&& _accessor)
{
    using AccessorType = std::decay_t<Accessor>;
    using PropertyType = std::remove_cvref_t<decltype(_accessor(std::declval<Component&>()))>;
    AccessorType accessor = std::forward<Accessor>(_accessor);


    _config.registry.setters[_propertyName] =
        [accessor](YAML::Node& _node, void* _componentPtr)
        {
            auto* typedComponent = static_cast<Component*>(_componentPtr);
            auto& value = accessor(*typedComponent);
            SetRegisteredProperty(_node, *typedComponent, value);
        };

    _config.registry.getters[_propertyName] =
        [accessor](void* _componentPtr) -> YAML::Node
        {
            auto* typedComponent = static_cast<Component*>(_componentPtr);
            auto& value = accessor(*typedComponent);
            return GetRegisteredProperty(*typedComponent, value);
        };

    _config.registry.drawers[_propertyName] =
        [accessor](Editor& _editor, const std::string& _propertyNameValue, void* _componentPtr, const std::string& _idSuffix)
        {
            auto* typedComponent = static_cast<Component*>(_componentPtr);
            const PropertyType beforeValue = accessor(*typedComponent);
            auto& value = accessor(*typedComponent);
            DrawInspectorField<PropertyType>(_editor, _propertyNameValue.c_str(), _idSuffix.c_str(), value);
            if constexpr (CanAnimateRegisteredProperty<PropertyType>())
            {
                if (RegisteredAnimationValuesDiffer(beforeValue, value))
                {
                    _editor.NotifyAnimationPropertyEdited(
                        GetRegisteredPropertyOwnerEntity(*typedComponent),
                        _idSuffix,
                        _propertyNameValue,
                        GetRegisteredAnimationValueType<PropertyType>(),
                        GetRegisteredAnimationInterpolation<PropertyType>(),
                        GetRegisteredAnimationValue(value));
                }
            }
        };

    if constexpr (CanAnimateRegisteredProperty<PropertyType>())
    {
        _config.registry.animationTypes[_propertyName] = GetRegisteredAnimationValueType<PropertyType>();
        _config.registry.animationInterpolations[_propertyName] = GetRegisteredAnimationInterpolation<PropertyType>();
        _config.registry.animationGetters[_propertyName] =
            [accessor](void* _componentPtr) -> AnimationValue
            {
                auto* typedComponent = static_cast<Component*>(_componentPtr);
                auto& value = accessor(*typedComponent);
                return GetRegisteredAnimationValue(value);
            };
        _config.registry.animationSetters[_propertyName] =
            [accessor](void* _componentPtr, const AnimationValue& _value)
            {
                auto* typedComponent = static_cast<Component*>(_componentPtr);
                auto& value = accessor(*typedComponent);
                SetRegisteredAnimationValue(value, _value);
            };
    }

    _config.registry.propertyOrder.push_back(_propertyName);
}

#define RegisterAccessorProperty(config, component, member, property)                              \
    RegisterAccessorPropertyImpl<component>(                                                       \
        (config),                                                                                  \
        #property,                                                                                 \
        [](component& _component) -> decltype(auto)                                                \
        {                                                                                          \
            return (_component.member.property);                                                   \
        })

#define UNREGISTER_PROPERTY(registry, component, property)                          \
{                                                                                   \
    registry.setters.erase(#property);                                              \
    registry.getters.erase(#property);                                              \
    registry.drawers.erase(#property);                                              \
    registry.animationSetters.erase(#property);                                     \
    registry.animationGetters.erase(#property);                                     \
    registry.animationTypes.erase(#property);                                       \
    registry.animationInterpolations.erase(#property);                              \
                                                                                    \
    auto &order = registry.propertyOrder;                                           \
    order.erase(std::remove(order.begin(), order.end(), std::string(#property)),    \
                order.end());                                                       \
}                                                                                   \

template <typename T>
inline void EncodeComponent(PropertyRegistry& _registry, YAML::Node &_node, Entity &_entity, const std::string& _scriptName)
{
    if (ScriptableEntity* component = static_cast<ScriptableEntity*>(_entity.GetScript<T>()))
    {
        YAML::Node comp;

        for (const auto &propertyName : _registry.propertyOrder)
        {
            comp[propertyName] = _registry.getters[propertyName](component);
        }

        _node[_scriptName] = comp;
    }
}

#define DEFAULT_ENCODE(config, type) \
    Encode = [](YAML::Node &_node, Entity &_entity) -> void { EncodeComponent<type>(config.registry, _node, _entity, type::ScriptName); } \

template <typename T>
inline void EncodeNativeComponent(PropertyRegistry& _registry, YAML::Node &_node, Entity &_entity, const std::string& _componentName)
{
    if (_entity.HasComponent<T>())
    {
        T& component = _entity.GetComponent<T>();
        YAML::Node comp;

        for (const auto &propertyName : _registry.propertyOrder)
            comp[propertyName] = _registry.getters[propertyName](&component);

        _node[_componentName] = comp;
    }
}

#define DEFAULT_COMPONENT_ENCODE(config, type) \
    Encode = [](YAML::Node &_node, Entity &_entity) -> void { EncodeNativeComponent<type>(config.registry, _node, _entity, type::ScriptName); } \

template <typename T>    
inline void DecodeComponent(PropertyRegistry& _registry, const YAML::Node &_node, Canis::Entity &_entity, const std::string& _scriptName, bool _callCreate)
{
    if (const auto componentNode = _node[_scriptName])
    {
        ScriptableEntity* script = static_cast<ScriptableEntity*>(_entity.AddScript<T>(false));
        if (script == nullptr)
            return;

        for (const auto &[propertyName, setter] : _registry.setters)
        {
            if (componentNode[propertyName])
            {
                YAML::Node propertyNode = componentNode[propertyName];
                setter(propertyNode, script);
            }
        }
        if (_callCreate)
            script->Create();
    }
}

#define DEFAULT_DECODE(config, type) \
    Decode = [](YAML::Node &_node, Entity &_entity, bool _callCreate) -> void { DecodeComponent<type>(config.registry, _node, _entity, type::ScriptName, _callCreate); } \

template <typename T>
inline void DecodeNativeComponent(PropertyRegistry& _registry, const YAML::Node &_node, Canis::Entity &_entity, const std::string& _componentName, bool _callCreate)
{
    if (const auto componentNode = _node[_componentName])
    {
        ComponentCreateScope creates(_entity.scene, _callCreate);
        T* component = _entity.AddComponent<T>();
        if (component == nullptr)
            return;

        for (const auto &[propertyName, setter] : _registry.setters)
        {
            if (componentNode[propertyName])
            {
                YAML::Node propertyNode = componentNode[propertyName];
                setter(propertyNode, component);
            }
        }


    }
}

#define DEFAULT_COMPONENT_DECODE(config, type) \
    Decode = [](YAML::Node &_node, Entity &_entity, bool _callCreate) -> void { DecodeNativeComponent<type>(config.registry, _node, _entity, type::ScriptName, _callCreate); } \

#define DEFAULT_CONFIG(config, type)                \
{                                                   \
    config.kind = Canis::RegistryEntryKind::Script; \
    config.DEFAULT_NAME(type);                      \
    config.DEFAULT_CONSTRUCT(type);                 \
    config.DEFAULT_ADD(type);                       \
    config.DEFAULT_HAS(type);                       \
    config.DEFAULT_GET(type);                       \
    config.DEFAULT_REMOVE(type);                    \
    config.DEFAULT_ENCODE(config, type);            \
    config.DEFAULT_DECODE(config, type);            \
}

#define DEFAULT_COMPONENT_CONFIG(config, type)          \
{                                                      \
    config.kind = Canis::RegistryEntryKind::Component; \
    config.DEFAULT_COMPONENT_NAME(type);               \
    config.Construct = nullptr;                        \
    config.DEFAULT_COMPONENT_ADD(type);                \
    config.DEFAULT_COMPONENT_HAS(type);                \
    config.DEFAULT_COMPONENT_GET(type);                \
    config.DEFAULT_COMPONENT_REMOVE(type);             \
    config.DEFAULT_COMPONENT_ENCODE(config, type);     \
    config.DEFAULT_COMPONENT_DECODE(config, type);     \
}

#define DEFAULT_CONFIG_AND_REQUIRED(config, type, ...)  \
{                                                       \
    config.kind = Canis::RegistryEntryKind::Script;     \
    config.DEFAULT_NAME(type);                          \
    config.DEFAULT_CONSTRUCT(type);                     \
    config.Add = [](Entity &_entity) -> void            \
    {                                                   \
        AddRequiredScripts<__VA_ARGS__>(_entity);       \
        (void)_entity.AddScript<type>();                \
    };                                                  \
    config.DEFAULT_HAS(type);                           \
    config.DEFAULT_GET(type);                           \
    config.DEFAULT_REMOVE(type);                        \
    config.DEFAULT_ENCODE(config, type);                \
    config.DEFAULT_DECODE(config, type);                \
}

#define DEFAULT_COMPONENT_CONFIG_AND_REQUIRED(config, type, ...) \
{                                                                \
    config.kind = Canis::RegistryEntryKind::Component;           \
    config.DEFAULT_COMPONENT_NAME(type);                         \
    config.Construct = nullptr;                                  \
    config.DEFAULT_COMPONENT_ADD_AND_REQUIRED(type, __VA_ARGS__);\
    config.DEFAULT_COMPONENT_HAS(type);                          \
    config.DEFAULT_COMPONENT_GET(type);                          \
    config.DEFAULT_COMPONENT_REMOVE(type);                       \
    config.DEFAULT_COMPONENT_ENCODE(config, type);               \
    config.DEFAULT_COMPONENT_DECODE(config, type);               \
}

#define DEFAULT_SYSTEM_CONFIG(config, type, pipelineType)                  \
{                                                                          \
    config.name = type_name<type>();                                       \
    config.pipeline = pipelineType;                                        \
    config.Construct = []() -> Canis::System* { return new type(); };      \
    config.autoCreate = true;                                              \
}

/*#define CHECK_SCRIPTABLE_ENTITY(type) \
    Canis::Entity e; \
    type v(e); \
    if ((void*)dynamic_cast<Canis::ScriptableEntity*>(&v) == nullptr) { \
        Debug::Error("%s does NOT publicly inherit ScriptableEntity!", type_name<type>().data()); \
    } else { \
        Debug::Log("I Checked!"); \
    }*/
