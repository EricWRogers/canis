using System.Text.Json;

namespace Canis;

public enum NetworkMode { Offline, Host, Client }
public enum NetworkPhase { None, Start, Lobby, Match }

public readonly record struct NetworkPlayer(uint id, string name, bool host, bool ready, bool connected);
public readonly record struct NetworkRequest(uint sender, string key, int value);

/// <summary>The application's native session persists across lobby and match scene loads.</summary>
public static class NetworkSession
{
    public static NetworkMode mode => (NetworkMode)NativeBridge.Call<int>("Network.Mode");
    public static NetworkPhase phase => (NetworkPhase)NativeBridge.Call<int>("Network.Phase");
    public static bool isHost => mode == NetworkMode.Host;
    public static bool isOffline => mode == NetworkMode.Offline;
    public static uint localClientId => (uint)NativeBridge.Call<ulong>("Network.LocalClientId");
    public static int lobbyCode => NativeBridge.Call<int>("Network.LobbyCode");
    public static string lastError => NativeBridge.Call<string>("Network.LastError");

    public static bool HostRelay(string _address, int _port, string _playerName, SceneAsset _lobby, int _capacity = 4) =>
        NativeBridge.Call<bool>("Network.HostRelay", _address, _port, _playerName, _lobby.uuid, _capacity);

    public static bool JoinRelay(string _address, int _code, int _port, string _playerName, SceneAsset _lobby) =>
        NativeBridge.Call<bool>("Network.JoinRelay", _address, _code, _port, _playerName, _lobby.uuid);

    public static NetworkPlayer[] GetPlayers() =>
        JsonSerializer.Deserialize<NetworkPlayer[]>(NativeBridge.Call<string>("Network.Players"))!;

    public static bool StartMatch(SceneAsset _scene, float _durationSeconds) =>
        NativeBridge.Call<bool>("Network.StartMatch", _scene.uuid, _durationSeconds);

    public static void ReturnToLobby() => NativeBridge.Call("Network.ReturnToLobby");
    public static void Disconnect() => NativeBridge.Call("Network.Disconnect");

    public static void SendRequest(string _key, int _value) =>
        NativeBridge.Call("Network.SendRequest", _key, _value);

    /// <summary>Drain the host's integer requests once per tick. Sender IDs come from the session.</summary>
    public static NetworkRequest[] ConsumeRequests() =>
        JsonSerializer.Deserialize<NetworkRequest[]>(NativeBridge.Call<string>("Network.ConsumeRequests"))!;
}
