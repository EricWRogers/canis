using System.Numerics;

namespace Canis;

public sealed partial class Animator
{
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
