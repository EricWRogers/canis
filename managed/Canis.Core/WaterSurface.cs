using System.Numerics;

namespace Canis;

/// <summary>A horizontal wave field shared by simulation and the water material.</summary>
public sealed class WaterSurface : NativeComponent
{
    /// <summary>Scale of all bands in the rendered and sampled wave field.</summary>
    public float amplitude {
        get => NativeBridge.Call<float>("WaterSurface.Amplitude", entity.handle);
        set => NativeBridge.Call("WaterSurface.SetAmplitude", entity.handle, value);
    }

    public float Sample(Vector3 _point, out Vector3 _normal) {
        Vector4 surface = NativeBridge.Call<Vector4>("WaterSurface.Sample", entity.handle, _point);
        _normal = new Vector3(surface.X, surface.Y, surface.Z);
        return surface.W;
    }

    /// <summary>Return the mean surface height and hull orientation for a heading in radians.</summary>
    public float SampleHull(Vector3 _center, float _heading, float _length, float _beam, out Quaternion _rotation) {
        Vector3 pose = NativeBridge.Call<Vector3>("WaterSurface.SampleHull", entity.handle, _center,
            _heading, _length, _beam);
        _rotation = Quaternion.CreateFromYawPitchRoll(_heading, pose.Y, pose.Z);
        return pose.X;
    }

    /// <summary>Emit a visual impact at a world position. Shaders receive up to eight
    /// waterRipples (world XZ, simulation time, strength 0–1) for 1.6 seconds.</summary>
    public void AddRipple(Vector3 _point, float _strength = 1) =>
        NativeBridge.Call("WaterSurface.AddRipple", entity.handle, _point, _strength);

    /// <summary>Set the position and horizontal velocity of a single wake emitter.</summary>
    public void SetWake(Vector3 _position, Vector3 _velocity) =>
        NativeBridge.Call("WaterSurface.SetWake", entity.handle, _position, _velocity);
}
