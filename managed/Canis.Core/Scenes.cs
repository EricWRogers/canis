namespace Canis;

public static class Scenes
{
    /// <summary>Queues a scene replacement at the next frame boundary.</summary>
    public static void Load(SceneAsset _scene)
    {
        ArgumentNullException.ThrowIfNull(_scene);
        NativeBridge.Call("Scene.Load", _scene.uuid);
    }
}
