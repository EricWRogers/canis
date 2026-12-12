namespace Canis;

/// <summary>Persistent per-user preferences shared with C++. Main thread only.</summary>
public static class PlayerPrefs
{
    public static bool HasKey(string _key) => NativeBridge.Call<bool>("PlayerPrefs.HasKey", _key);
    public static string GetString(string _key, string _fallback = "") => NativeBridge.Call<string>("PlayerPrefs.GetString", _key, _fallback);
    public static void SetString(string _key, string _value) => NativeBridge.Call("PlayerPrefs.SetString", _key, _value);
    public static int GetInt(string _key, int _fallback = 0) => NativeBridge.Call<int>("PlayerPrefs.GetInt", _key, _fallback);
    public static void SetInt(string _key, int _value) => NativeBridge.Call("PlayerPrefs.SetInt", _key, _value);
    public static float GetFloat(string _key, float _fallback = 0) => NativeBridge.Call<float>("PlayerPrefs.GetFloat", _key, _fallback);
    public static void SetFloat(string _key, float _value) => NativeBridge.Call("PlayerPrefs.SetFloat", _key, _value);
    public static bool GetBool(string _key, bool _fallback = false) => NativeBridge.Call<bool>("PlayerPrefs.GetBool", _key, _fallback);
    public static void SetBool(string _key, bool _value) => NativeBridge.Call("PlayerPrefs.SetBool", _key, _value);
    public static void DeleteKey(string _key) => NativeBridge.Call("PlayerPrefs.DeleteKey", _key);
    public static void DeleteAll() => NativeBridge.Call("PlayerPrefs.DeleteAll");
    public static void Save() => NativeBridge.Call("PlayerPrefs.Save");
}
