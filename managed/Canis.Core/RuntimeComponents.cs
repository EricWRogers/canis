using System.Numerics;

namespace Canis;

// These components use the native scene codec through NativeComponent.ReadFields and ApplyFields.
public sealed class CombineMeshCollider : NativeComponent { }
public sealed class CombineModel : NativeComponent { }
public sealed class WheeledVehicle : NativeComponent { }
public sealed class Ragdoll : NativeComponent { }
public sealed class TileMap2D : NativeComponent { }
public sealed class BoxCollider2D : NativeComponent { }
public sealed class CharacterBody2D : NativeComponent { }
public sealed class BakeLight : NativeComponent { }

public sealed partial class Animator
{
    /// <summary>Fit a two-legged rig with independent foot controls to upright terrain.
    /// The pelvis must directly parent both thighs. Each ankle marker is a child
    /// of the shin. Sole height is the ankle height above level ground in metres.</summary>
    public void SetFootPlacement(Terrain _terrain, string _pelvis, string _leftAnkle,
        string _leftFoot, string _rightAnkle, string _rightFoot, float _soleHeight)
    {
        Validate();
        NativeBridge.Call("Animator.SetFootPlacement", entity.handle, _terrain.entity.handle,
            _pelvis, _leftAnkle, _leftFoot, _rightAnkle, _rightFoot, _soleHeight);
    }

    /// <summary>Blend between authored motion (zero) and terrain contact (one).</summary>
    public void SetFootPlacementWeight(float _weight)
    {
        Validate();
        NativeBridge.Call("Animator.SetFootPlacementWeight", entity.handle, _weight);
    }

    public void SetBool(string _name, bool _value)
    {
        Validate();
        NativeBridge.Call("Animator.SetBool", entity.handle, _name, _value);
    }

    public void SetFloat(string _name, float _value)
    {
        Validate();
        NativeBridge.Call("Animator.SetFloat", entity.handle, _name, _value);
    }

    public float GetFloat(string _name)
    {
        Validate();
        return NativeBridge.Call<float>("Animator.GetFloat", entity.handle, _name);
    }

    /// <summary>Plays a state on the base layer, optionally restarting it if already active.</summary>
    public void Play(string _state, bool _restart = false)
    {
        Validate();
        NativeBridge.Call("Animator.Play", entity.handle, _state, _restart);
    }

    public string currentState
    {
        get
        {
            Validate();
            return NativeBridge.Call<string>("Animator.CurrentState", entity.handle);
        }
    }
}

public sealed partial class UIInputField
{
    /// <summary>Request text focus. The UI system owns starting/stopping platform text input.</summary>
    public bool Focus()
    {
        Validate();
        return NativeBridge.Call<bool>("UIInputField.Focus", entity.handle);
    }

    public void Blur()
    {
        Validate();
        NativeBridge.Call("UIInputField.Blur", entity.handle);
    }

    public bool focused
    {
        get
        {
            Validate();
            return NativeBridge.Call<bool>("UIInputField.Focused", entity.handle);
        }
    }

    public string text
    {
        get
        {
            Validate();
            return NativeBridge.Call<string>("UIInputField.Text", entity.handle);
        }
        set
        {
            Validate();
            NativeBridge.Call("UIInputField.SetText", entity.handle, value);
        }
    }

    /// <summary>Append validated text, respecting allowed characters and the character limit.</summary>
    public void InsertText(string _text)
    {
        Validate();
        NativeBridge.Call("UIInputField.InsertText", entity.handle, _text);
    }

    public void Backspace()
    {
        Validate();
        NativeBridge.Call("UIInputField.Backspace", entity.handle);
    }
}

public sealed partial class Canvas
{
    /// <summary>Raycast the pointer (or captured mouse's crosshair) onto this world canvas.</summary>
    public bool TryGetPointer(Entity _camera, out Vector2 _localPoint, float _maxDistance = 3f, float _occlusionTolerance = .01f)
    {
        Validate();
        var point = NativeBridge.Call<Vector3>("Canvas.Pointer", entity.handle, _camera.handle, _maxDistance, _occlusionTolerance);
        _localPoint = new(point.X, point.Y);
        return point.Z > 0;
    }

    /// <summary>Project a canvas-local point into top-left-origin render pixels using the last rendered camera.</summary>
    public bool TryGetScreenPoint(Vector3 _localPoint, out Vector2 _screenPoint)
    {
        Validate();
        var point = NativeBridge.Call<Vector3>("Canvas.ScreenPoint", entity.handle, _localPoint);
        _screenPoint = new(point.X, point.Y);
        return point.Z > 0;
    }
}

public static class SceneExtensions
{
    public static void LookAt(this Transform _transform, Vector3 _target, Vector3? _up = null) =>
        NativeBridge.Call("Transform.LookAt", _transform.entity.handle, _target, _up ?? Vector3.UnitY);

    public static void Play(this ParticleEmitter _emitter) =>
        NativeBridge.Call("ParticleEmitter.Play", _emitter.entity.handle);

    public static void Stop(this ParticleEmitter _emitter) =>
        NativeBridge.Call("ParticleEmitter.Stop", _emitter.entity.handle);
}

public static class SpriteExtensions
{
    /// <summary>Replace a sprite's texture without changing its UV rectangle, tint or layout.</summary>
    public static void SetTexture(this Sprite2D _sprite, TextureAsset _texture)
    {
        ArgumentNullException.ThrowIfNull(_texture);
        NativeBridge.Call("Presentation.SetSpriteTexture", _sprite.entity.handle, _texture.uuid);
    }
}

/// <summary>Crop a bottom-anchored sprite using its authored layout and UV rectangle.</summary>
public sealed class VerticalFill
{
    private readonly RectLayout m_layout;
    private readonly Sprite2D m_sprite;
    private readonly Vector2 m_size;
    private readonly Vector4 m_uv;
    private float m_fraction = -1;

    public VerticalFill(Entity _entity)
    {
        m_layout = _entity.GetComponent<RectLayout>() ?? throw new ArgumentException("Missing RectLayout.");
        m_sprite = _entity.GetComponent<Sprite2D>() ?? throw new ArgumentException("Missing Sprite2D.");
        m_size = m_layout.size;
        m_uv = m_sprite.uv;
    }

    public void Set(float _fraction)
    {
        if (!float.IsFinite(_fraction)) throw new ArgumentOutOfRangeException(nameof(_fraction));
        float value = Math.Clamp(_fraction, 0, 1);
        if (value == m_fraction) return;
        m_layout.active = value > 0;
        m_layout.size = new(m_size.X, m_size.Y * value);
        m_sprite.uv = new(m_uv.X, m_uv.Y, m_uv.Z, m_uv.W * value);
        m_fraction = value;
    }
}
