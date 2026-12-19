using System.Globalization;
using System.Text.Json;

namespace Canis;

/// <summary>One stream per match and key. Native Canis chunks and validates each revision.
/// Only a complete, newer snapshot accepted by the game's validator advances the reader.</summary>
public sealed class NetworkStateStream<T>(string _key) where T : class
{
    public ulong revision { get; private set; }

    public void Publish(T _state) {
        ArgumentNullException.ThrowIfNull(_state);
        ulong next = checked(revision + 1);
        NativeBridge.Call("Network.Publish", _key, next, JsonSerializer.Serialize(_state));
        revision = next;
    }

    public bool TryRead(Func<T, bool> _accept) {
        string packet = NativeBridge.Call<string>("Network.Read", _key, revision);
        if (packet.Length == 0)
            return false;

        int separator = packet.IndexOf('\n');
        if (separator <= 0 || !ulong.TryParse(packet.AsSpan(0, separator), CultureInfo.InvariantCulture, out ulong next))
            return false;

        T? state;
        try
        {
            state = JsonSerializer.Deserialize<T>(packet.AsSpan(separator + 1));
        }
        catch (JsonException)
        {
            return false;
        }
        if (state is null || !_accept(state))
            return false;

        revision = next;
        return true;
    }
}
