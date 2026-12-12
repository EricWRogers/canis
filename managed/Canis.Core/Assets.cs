namespace Canis;

public abstract record Asset(ulong uuid)
{
    public string path => uuid == 0 ? "" : NativeBridge.Call<string>("Assets.Path", uuid);
    public bool isValid => uuid != 0 && NativeBridge.Call<string>("Assets.Kind", uuid) == Kind(GetType());
    public static implicit operator AssetReference(Asset? _value) => new(_value?.uuid ?? 0);
    internal static string Kind(Type _type) => _type == typeof(AudioClip) ? "audio" :
        _type == typeof(SceneAsset) || _type == typeof(PrefabAsset) ? "scene" :
        _type == typeof(ModelAsset) ? "model" : _type == typeof(MaterialAsset) ? "material" :
        _type == typeof(TextureAsset) ? "texture" : throw new ArgumentException("Unsupported asset type", nameof(_type));
}
public sealed record AudioClip(ulong uuid) : Asset(uuid);
public sealed record SceneAsset(ulong uuid) : Asset(uuid);
public sealed record PrefabAsset(ulong uuid) : Asset(uuid);
public sealed record ModelAsset(ulong uuid) : Asset(uuid);
public sealed record MaterialAsset(ulong uuid) : Asset(uuid);
public sealed record TextureAsset(ulong uuid) : Asset(uuid);

public static class Assets
{
    public static T Load<T>(string _path) where T : Asset {
        ArgumentException.ThrowIfNullOrWhiteSpace(_path);
        var id=NativeBridge.Call<ulong>("Assets.UUID",_path);
        var asset=(T)Activator.CreateInstance(typeof(T),id)!;
        if(!asset.isValid)throw new ArgumentException($"Asset '{_path}' is not a {typeof(T).Name}",nameof(_path));
        return asset;
    }
}

[AttributeUsage(AttributeTargets.Field)]
public sealed class TooltipAttribute(string _text) : Attribute { public string text { get; } = _text; }
[AttributeUsage(AttributeTargets.Field)]
public sealed class HeaderAttribute(string _text) : Attribute { public string text { get; } = _text; }
