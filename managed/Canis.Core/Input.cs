using System.Numerics;
using System.Text.Json.Serialization;

namespace Canis;

public enum GamepadButton
{
    South = 1, East = 2, West = 4, North = 8, Back = 16, Guide = 32, Start = 64,
    LeftStickPress = 128, RightStickPress = 256, LeftShoulder = 512, RightShoulder = 1024,
    DpadUp = 2048, DpadDown = 4096, DpadLeft = 8192, DpadRight = 16384
}
public enum ActionType { Button, Axis1D, Axis2D }
public enum InputScheme { KeyboardMouse, Gamepad }
public enum InputCancellation { None, FocusLost, Capture, MapDisabled, Disconnected, Reload, BackendChanged }
public readonly record struct ActionId(uint value);
public readonly record struct InputMapId(uint value);

/// <summary>A copy of the native frame snapshot. Reading does not consume edges.</summary>
public readonly struct ActionSnapshot
{
    public readonly bool down, pressed, released, canceled;
    public readonly ActionType type;
    public readonly InputCancellation cancellation;
    public readonly Vector2 value;

    internal ActionSnapshot(Vector4 _packed)
    {
        int flags = (int)_packed.Z;
        down = (flags & 1) != 0; pressed = (flags & 2) != 0;
        released = (flags & 4) != 0; canceled = (flags & 8) != 0;
        type = (ActionType)((int)_packed.W % 4);
        cancellation = (InputCancellation)((int)_packed.W / 4);
        value = new(_packed.X, _packed.Y);
    }

    public T Read<T>() where T : struct
    {
        if (typeof(T) == typeof(float) && type == ActionType.Axis1D) return (T)(object)value.X;
        if (typeof(T) == typeof(Vector2) && type == ActionType.Axis2D) return (T)(object)value;
        throw new InvalidOperationException($"Cannot read {type} input as {typeof(T).Name}.");
    }
}

/// <summary>Input artwork with normalized left/top/right/bottom atlas coordinates.</summary>
public sealed class InputGlyph
{
    [JsonPropertyName("Texture")]
    public string texture {get;set;}="";
    [JsonPropertyName("Uv")]
    public float[] uv {get;set;}=[];
    [JsonPropertyName("Aspect")]
    public float aspect {get;set;}=1;
    [JsonPropertyName("SpriteUv")]
    public Vector4 spriteUv => uv.Length==4?new(uv[0],1-uv[3],uv[2]-uv[0],uv[3]-uv[1]):new(0,0,1,1);
}
public sealed class InputPrompt
{
    [JsonPropertyName("Text")]
    public string text {get;set;}="";
    [JsonPropertyName("Glyphs")]
    public InputGlyph[] glyphs {get;set;}=[];
}
/// <summary>Native input state, published once per frame. Main thread only.</summary>
public static class Input
{
    public static void CaptureMouse(bool _capture) => NativeBridge.Call("Input.CaptureMouse", _capture);
    public static bool mouseCaptureRequested => NativeBridge.Call<bool>("Input.MouseCaptureRequested");
    public static bool isMouseCaptured => NativeBridge.Call<bool>("Input.MouseCaptured");

    public static bool GetKey(Key _key) => KeyState(_key, 0);
    public static bool JustPressedKey(Key _key) => KeyState(_key, 1);
    public static bool JustReleasedKey(Key _key) => KeyState(_key, 2);
    private static bool KeyState(Key _key, int _edge) => NativeBridge.Call<bool>("Input.GetKey", (int)_key, _edge);

    public static bool GetButton(GamepadButton _button) => GetButton(-1, _button);
    public static bool JustPressedButton(GamepadButton _button) => JustPressedButton(-1, _button);
    public static bool JustReleasedButton(GamepadButton _button) => JustReleasedButton(-1, _button);
    public static bool GetButton(int _controllerIndex, GamepadButton _button) => ButtonState(_controllerIndex, _button, 0);
    public static bool JustPressedButton(int _controllerIndex, GamepadButton _button) => ButtonState(_controllerIndex, _button, 1);
    public static bool JustReleasedButton(int _controllerIndex, GamepadButton _button) => ButtonState(_controllerIndex, _button, 2);
    private static bool ButtonState(int _controllerIndex, GamepadButton _button, int _edge) =>
        NativeBridge.Call<bool>("Input.GetButton", _controllerIndex, (int)_button, _edge);

    public static bool GetLeftClick() => MouseButton(false, 0);
    public static bool JustLeftClicked() => MouseButton(false, 1);
    public static bool LeftClickReleased() => MouseButton(false, 2);
    public static bool GetRightClick() => MouseButton(true, 0);
    public static bool JustRightClicked() => MouseButton(true, 1);
    public static bool RightClickReleased() => MouseButton(true, 2);
    private static bool MouseButton(bool _right, int _edge) => NativeBridge.Call<bool>("Input.MouseButton", _right, _edge);

    public static Vector2 mouseDelta => XY(NativeBridge.Call<Vector3>("Input.MouseDelta"));
    public static Vector2 mousePosition => XY(NativeBridge.Call<Vector3>("Input.MousePosition"));
    public static int verticalScroll => NativeBridge.Call<int>("Input.Scroll");
    public static string textInput => NativeBridge.Call<string>("Input.Text");
    public static Vector2 GetLeftStick(int _controllerIndex = -1) => XY(NativeBridge.Call<Vector3>("Input.Stick", _controllerIndex, false));
    public static Vector2 GetRightStick(int _controllerIndex = -1) => XY(NativeBridge.Call<Vector3>("Input.Stick", _controllerIndex, true));
    public static float GetLeftTrigger(int _controllerIndex = -1) => NativeBridge.Call<float>("Input.Trigger", _controllerIndex, false);
    public static float GetRightTrigger(int _controllerIndex = -1) => NativeBridge.Call<float>("Input.Trigger", _controllerIndex, true);
    private static Vector2 XY(Vector3 _value) => new(_value.X, _value.Y);

    public static bool focused => NativeBridge.Call<bool>("Input.Focused");
    public static bool gamepadConnected => NativeBridge.Call<bool>("Input.GamepadConnected");
    public static InputScheme currentScheme => (InputScheme)NativeBridge.Call<int>("Input.Scheme");
    public static ActionSnapshot Action(ActionId _action, int _controllerIndex = -1) =>
        new(NativeBridge.Call<Vector4>("Input.Action", (ulong)_action.value, _controllerIndex));
    public static ActionSnapshot Action<T>(T _action, int _controllerIndex = -1) where T : struct, Enum =>
        Action(new ActionId(Convert.ToUInt32(_action)), _controllerIndex);
    public static string Prompt(ActionId _action, InputScheme? _scheme = null) =>
        NativeBridge.Call<string>("Input.Prompt", (ulong)_action.value, _scheme.HasValue ? (int)_scheme.Value : -1);
    /// <summary>Changes when bindings, controller family, key layout, catalog or native origins change.</summary>
    public static ulong promptRevision => NativeBridge.Call<ulong>("Input.PromptRevision");
    /// <summary>Resolve the current binding and device-family artwork, including native Steam origins.</summary>
    public static InputPrompt PromptDetails(ActionId _action, InputScheme? _scheme=null) =>
        System.Text.Json.JsonSerializer.Deserialize<InputPrompt>(NativeBridge.Call<string>("Input.PromptData",(ulong)_action.value,_scheme.HasValue?(int)_scheme.Value:-1))!;
    public static InputPrompt PromptDetails<T>(T _action, InputScheme? _scheme=null) where T:struct,Enum =>
        PromptDetails(new ActionId(Convert.ToUInt32(_action)),_scheme);
    public static string Prompt<T>(T _action, InputScheme? _scheme = null) where T : struct, Enum =>
        Prompt(new ActionId(Convert.ToUInt32(_action)), _scheme);

    /// <summary>Install this game's schema/bindings; replaces the current action document. Maps start disabled.</summary>
    public static void LoadActions(string _assetPath) => NativeBridge.Call("Input.LoadActions", _assetPath);
    public static void EnableMap(InputMapId _map) => NativeBridge.Call("Input.Map", (ulong)_map.value, true);
    public static void DisableMap(InputMapId _map) => NativeBridge.Call("Input.Map", (ulong)_map.value, false);
    public static bool IsMapEnabled(InputMapId _map) => NativeBridge.Call<bool>("Input.MapEnabled", (ulong)_map.value);
    public static void EnableMap<T>(T _map) where T : struct, Enum => EnableMap(new InputMapId(Convert.ToUInt32(_map)));
    public static void DisableMap<T>(T _map) where T : struct, Enum => DisableMap(new InputMapId(Convert.ToUInt32(_map)));
    public static bool IsMapEnabled<T>(T _map) where T : struct, Enum => IsMapEnabled(new InputMapId(Convert.ToUInt32(_map)));
}
