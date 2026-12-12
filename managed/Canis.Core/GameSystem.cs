namespace Canis;

/// <summary>Scene-wide processor; use World.Query for managed component classes.</summary>
public abstract class GameSystem
{
    public virtual void Start() { }
    public virtual void Update(float _deltaTime) { }
    public virtual void Destroy() { }
}

public static class Log
{
    // The stable host owns this callback. Gameplay must not retain callbacks across reloads.
    internal static Action<string>? sink;
    public static void Info(string _message) => sink?.Invoke(_message);
    internal static void ReportException(Exception _error, string _context)
    {
        var frame=new System.Diagnostics.StackTrace(_error,true).GetFrames()?.FirstOrDefault(f=>f.GetFileLineNumber()>0);
        try { NativeBridge.Call("Managed.ReportError",frame?.GetFileName()??"",frame?.GetFileLineNumber()??0,$"{_context}: {_error}"); }
        catch { Info($"{_context}: {_error}"); }
    }
}
