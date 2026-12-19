using System.Numerics;

namespace Canis;

public enum ForceMode { Force, Acceleration, Impulse, VelocityChange }

/// <summary>Commands are consumed on the next native physics step.</summary>
public static class RigidbodyMotion
{
    public static void AddForce(this Rigidbody _body, Vector3 _force, ForceMode _mode = ForceMode.Force) =>
        NativeBridge.Call("Rigidbody.AddForce", _body.entity.handle, _force, (int)_mode);

    /// <summary>Queue a relative displacement on a kinematic body.</summary>
    public static void Move(this Rigidbody _body, Vector3 _translation) =>
        NativeBridge.Call("Rigidbody.Move", _body.entity.handle, _translation);

    public static void StopKinematicMotion(this Rigidbody _body) =>
        NativeBridge.Call("Rigidbody.StopKinematicMotion", _body.entity.handle);

    public static Vector3 GetPendingTranslation(this Rigidbody _body) =>
        NativeBridge.Call<Vector3>("Rigidbody.PendingTranslation", _body.entity.handle);

    /// <summary>Optionally include queued VelocityChange commands when several updates share one step.</summary>
    public static Vector3 GetLinearVelocity(this Rigidbody _body, bool _includeVelocityChanges = false) =>
        NativeBridge.Call<Vector3>("Rigidbody.LinearVelocity", _body.entity.handle, _includeVelocityChanges);

    public static Vector3 GetAngularVelocity(this Rigidbody _body) =>
        NativeBridge.Call<Vector3>("Rigidbody.AngularVelocity", _body.entity.handle);
}
