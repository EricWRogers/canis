namespace Canis.Tweening;

// Native requests contain only integer registration/action codes. No delegate
// pointer crosses the bridge, including on WebAssembly. Clear before ALC unload.
internal static class TweenCallbacks
{
    private sealed class Entry(Action? _read, Action? _write)
    {
        internal readonly Action? read = _read, write = _write;
        internal readonly Action?[] events = new Action?[5];
    }
    private static readonly Dictionary<int, Entry> m_entries = [];
    private static int m_serial;
    internal static int Add(Action? _read = null, Action? _write = null)
    {
        int id = checked(++m_serial);
        m_entries.Add(id, new(_read, _write));
        return id;
    }
    internal static void Remove(int _id) => m_entries.Remove(_id);
    internal static void Set(int _id, int _action, Action _callback) => m_entries[_id].events[_action] = _callback;
    internal static void Invoke(int _id, int _action)
    {
        if (!m_entries.TryGetValue(_id, out var entry)) return;
        try
        {
            if (_action == 0) entry.read?.Invoke();
            else if (_action == 1) entry.write?.Invoke();
            else entry.events[_action - 2]?.Invoke();
        }
        catch (Exception error) { Log.ReportException(error, $"Tween callback {_id}"); throw; }
        finally { if (_action == 6) m_entries.Remove(_id); }
    }
    internal static void Clear()
    {
        if (m_entries.Count == 0) return;
        try { NativeBridge.Call("Tween.ClearManaged"); }
        finally { m_entries.Clear(); }
    }
}
