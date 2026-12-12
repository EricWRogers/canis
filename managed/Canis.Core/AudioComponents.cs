namespace Canis;

public enum AudioRolloffMode { Logarithmic, Linear, None }

/// <summary>The active listening point. With multiple enabled listeners, the lowest entity UUID wins.</summary>
public sealed class AudioListener : NativeComponent
{
    public bool enabled { get => GetField<bool>("enabled"); set => SetField("enabled", value); }
    public float volume { get => GetField<float>("volume"); set => SetField("volume", value); }
    public bool followHeadset { get => GetField<bool>("followHeadset"); set => SetField("followHeadset", value); }
}

/// <summary>A native, entity-owned sound emitter. Removing it stops all of its voices.</summary>
public sealed class AudioSource : NativeComponent
{
    public bool enabled { get => GetField<bool>("enabled"); set => SetField("enabled", value); }
    public bool playOnAwake { get => GetField<bool>("playOnAwake"); set => SetField("playOnAwake", value); }
    public bool loop { get => GetField<bool>("loop"); set => SetField("loop", value); }
    public bool mute { get => GetField<bool>("mute"); set => SetField("mute", value); }
    public float volume { get => GetField<float>("volume"); set => SetField("volume", value); }
    public float pitch { get => GetField<float>("pitch"); set => SetField("pitch", value); }
    public float spatialBlend { get => GetField<float>("spatialBlend"); set => SetField("spatialBlend", value); }
    public float minDistance { get => GetField<float>("minDistance"); set => SetField("minDistance", value); }
    public float maxDistance { get => GetField<float>("maxDistance"); set => SetField("maxDistance", value); }
    public AudioRolloffMode rolloffMode { get => (AudioRolloffMode)GetField<int>("rolloffMode"); set => SetField("rolloffMode", (int)value); }
    public AssetReference clip
    {
        get { Validate(); return new(NativeBridge.Call<ulong>("AudioSource.ClipUUID", owner!.handle)); }
        set { Validate(); NativeBridge.Call("AudioSource.SetClipUUID", owner!.handle, value.uuid); }
    }
    public string clipPath
    {
        get { Validate(); return NativeBridge.Call<string>("AudioSource.ClipPath", owner!.handle); }
        set { Validate(); NativeBridge.Call("AudioSource.SetClipPath", owner!.handle, value); }
    }
    public bool isPlaying { get { Validate(); return NativeBridge.Call<bool>("AudioSource.IsPlaying", owner!.handle); } }
    public bool Play() { Validate(); return NativeBridge.Call<bool>("AudioSource.Play", owner!.handle); }
    public bool PlayOneShot(AssetReference _clip, float _volumeScale = 1) => PlayOneShot(_clip.path, _volumeScale);
    public bool PlayOneShot(string _path, float _volumeScale = 1)
    {
        Validate(); return NativeBridge.Call<bool>("AudioSource.PlayOneShot", owner!.handle, _path, _volumeScale);
    }
    public void Stop() { Validate(); NativeBridge.Call("AudioSource.Stop", owner!.handle); }
    public void Pause() { Validate(); NativeBridge.Call("AudioSource.Pause", owner!.handle); }
    public void UnPause() { Validate(); NativeBridge.Call("AudioSource.UnPause", owner!.handle); }
}
