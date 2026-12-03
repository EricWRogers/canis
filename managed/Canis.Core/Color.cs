using System.Numerics;

namespace Canis;

/// <summary>RGBA color with floating-point channels, editable in the inspector.</summary>
public struct Color
{
    public float r;
    public float g;
    public float b;
    public float a;

    public Color(float _r, float _g, float _b, float _a = 1f)
    {
        r = _r;
        g = _g;
        b = _b;
        a = _a;
    }

    public static implicit operator Vector4(Color _color) => new(_color.r, _color.g, _color.b, _color.a);
    public static implicit operator Color(Vector4 _value) => new(_value.X, _value.Y, _value.Z, _value.W);
}
