using System.Numerics;

namespace Canis;

/// <summary>Supply a world-space subject sphere to this camera's mesh shaders.</summary>
public static class CameraFocus
{
    /// <summary>Sets canisCameraFocus.xyz to the centre and .w to the radius in metres.
    /// The shader decides how to respond. Does not rotate or move the camera.</summary>
    public static void SetFocusSphere(this Camera _camera, Vector3 _center, float _radius) {
        NativeBridge.Call("Camera.SetFocusSphere", _camera.entity.handle, new Vector4(_center, _radius));
    }

    /// <summary>Restore the zero vector for an unfocused view.</summary>
    public static void ClearFocusSphere(this Camera _camera) {
        _camera.SetFocusSphere(Vector3.Zero, 0);
    }
}
