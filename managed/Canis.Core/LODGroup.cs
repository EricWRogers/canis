namespace Canis;

/// <summary>Renderer-only level of detail. The authored model remains the collision source.</summary>
public sealed class LODGroup : NativeComponent
{
    public bool enabled { get => GetField<bool>("enabled"); set => SetField("enabled", value); }
    public string profilePath { get => GetField<string>("profilePath"); set => SetField("profilePath", value); }
    public float bias { get => GetField<float>("bias"); set => SetField("bias", value); }
    public float hysteresis { get => GetField<float>("hysteresis"); set => SetField("hysteresis", value); }
    public float cullHeight { get => GetField<float>("cullHeight"); set => SetField("cullHeight", value); }
    public int shadowBias { get => GetField<int>("shadowBias"); set => SetField("shadowBias", value); }
    public int forcedLevel { get => GetField<int>("forcedLevel"); set => SetField("forcedLevel", value); }
    public bool debugColors { get => GetField<bool>("debugColors"); set => SetField("debugColors", value); }
    public int activeLevel { get { Validate(); return NativeBridge.Call<int>("LODGroup.Level", owner!.handle); } }
    public float screenHeight { get { Validate(); return NativeBridge.Call<float>("LODGroup.ScreenHeight", owner!.handle); } }
}
