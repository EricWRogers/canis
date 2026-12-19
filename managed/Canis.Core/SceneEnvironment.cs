using System.Numerics;

namespace Canis;

/// <summary>Runtime lighting and surface settings of the current scene.</summary>
public static class SceneEnvironment
{
    public static Vector4 AmbientLight {
        get => NativeBridge.Call<Vector4>("Scene.AmbientLight");
        set => NativeBridge.Call("Scene.SetAmbientLight", value);
    }

    public static float AmbientIntensity {
        get => NativeBridge.Call<float>("Scene.AmbientIntensity");
        set => NativeBridge.Call("Scene.SetAmbientIntensity", value);
    }

    public static bool WetnessEnabled {
        get => NativeBridge.Call<bool>("Scene.WetnessEnabled");
        set => NativeBridge.Call("Scene.SetWetnessEnabled", value);
    }

    /// <summary>Surface saturation between dry (0) and fully wet (1).</summary>
    public static float Wetness {
        get => NativeBridge.Call<float>("Scene.Wetness");
        set => NativeBridge.Call("Scene.SetWetness", value);
    }
}
