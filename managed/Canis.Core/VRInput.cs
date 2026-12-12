using System.Numerics;
namespace Canis;

/// <summary>Tracked input and a full orientation origin for seated vehicles.</summary>
public static class VRInput
{
    public static bool available => NativeBridge.Call<bool>("VR.Available");
    public static bool focused => NativeBridge.Call<bool>("VR.Focused");
    public static bool simulated => NativeBridge.Call<bool>("VR.Simulated");
    public static Vector3 headTrackingPosition => NativeBridge.Call<Vector3>("VR.HeadTrackingPosition");
    public static Quaternion headTrackingRotation => NativeBridge.Call<Quaternion>("VR.HeadTrackingRotation");
    /// <summary>Current near/far depth range. An active scene Camera supplies this
    /// before rendering; set that component's clips for persistent scene changes.</summary>
    public static Vector2 clipPlanes
    {
        get { var planes=NativeBridge.Call<Vector3>("VR.ClipPlanes");return new(planes.X,planes.Y); }
        set => NativeBridge.Call("VR.SetClipPlanes",value.X,value.Y);
    }
    public static bool Tracked(int _hand) => NativeBridge.Call<bool>("VR.Tracked",_hand);
    public static Vector3 Position(int _hand) => NativeBridge.Call<Vector3>("VR.Position",_hand);
    public static Quaternion Rotation(int _hand) => NativeBridge.Call<Quaternion>("VR.Rotation",_hand);
    public static float Grip(int _hand) => NativeBridge.Call<float>("VR.Squeeze",_hand);
    public static float Trigger(int _hand) => NativeBridge.Call<float>("VR.Trigger",_hand);
    public static bool Button(int _hand,int _button) => NativeBridge.Call<bool>("VR.Button",_hand,_button);
    public static bool grappleToggle => Button(0,4) || Button(1,4);
    public static bool weaponSwitch => Button(0,3) || Button(1,3);
    public static Vector3 Stick(int _hand) => NativeBridge.Call<Vector3>("VR.Stick",_hand);
    public static bool interact => Button(0,0) || Button(1,2);
    public static void SetOrigin(Vector3 _position,Quaternion _rotation) => NativeBridge.Call("VR.SetOrigin",_position,_rotation);
    public static bool Haptic(int _hand,float _strength,float _seconds) => NativeBridge.Call<bool>("VR.Haptic",_hand,_strength,_seconds);
}
