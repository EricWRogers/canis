using System.Reflection.Metadata;
using System.Reflection.Metadata.Ecma335;
using System.Numerics;
using System.Reflection;
using System.Text.Json;
using System.Text.Json.Nodes;
namespace Canis;

// Stores belong to one active gameplay generation. Clear before unloading its ALC.
internal static class ComponentStore
{
    internal sealed record Description(Type type,string id,string[] aliases,FieldInfo[] fields,MethodInfo[] uiActions);
    private sealed class State(Component _component) {internal Component component=_component;internal bool awoken,active,started,failed,restored;internal JsonObject authored=[];}
    private static Dictionary<string,Description> m_types=[];
    private static readonly Dictionary<(ulong,ulong),State> m_instances=[];
    private static readonly HashSet<string> m_reportedMissing=[];
    internal static bool running;
    private static ScriptAssetAttribute? AssetIdentity(Type _type) =>
        _type.Assembly.GetCustomAttributes<ScriptAssetAttribute>().SingleOrDefault(asset => asset.type == _type);
    internal static string Id(Type _type) => _type.GetCustomAttribute<ScriptIdAttribute>()?.id
        ?? AssetIdentity(_type)?.id ?? _type.FullName!;
    private static string[] Aliases(Type _type)
    {
        var aliases = _type.GetCustomAttributes<ScriptAliasAttribute>().Select(alias => alias.id);
        var legacy = AssetIdentity(_type)?.legacyId;
        if (!string.IsNullOrEmpty(legacy)) aliases = aliases.Append(legacy);
        return aliases.Distinct(StringComparer.Ordinal).ToArray();
    }
    private static IEnumerable<string> ReferenceTypes(Type _type) {
        for(Type? t=_type;t is not null && typeof(Component).IsAssignableFrom(t);t=t.BaseType)yield return Id(t);
    }
    private static IEnumerable<FieldInfo> Fields(Type _type)
    {
        for(Type? t=_type;t is not null && t!=typeof(Component) && t!=typeof(Behaviour) && t!=typeof(ScriptableEntity);t=t.BaseType)
            foreach(var f in t.GetFields(BindingFlags.Public|BindingFlags.NonPublic|BindingFlags.Instance|BindingFlags.DeclaredOnly))
                if(!f.IsStatic && !f.IsInitOnly && f.GetCustomAttribute<NonSerializedAttribute>() is null && (f.IsPublic || f.IsDefined(typeof(SerializeFieldAttribute))))yield return f;
    }
    // A button can call user-authored synchronous public void methods with no arguments.
    // Exclude lifecycle hooks, accessors and engine methods from both discovery and dispatch.
    private static MethodInfo[] UIActions(Type _type)
    {
        if (!typeof(ScriptableEntity).IsAssignableFrom(_type)) return [];
        var lifecycle = new HashSet<string> { "Awake", "OnCreate", "OnEnable", "Start", "Update", "OnDisable", "OnDestroy", "Destroy" };
        return _type.GetMethods(BindingFlags.Public | BindingFlags.Instance)
            .Where(m => m.ReturnType == typeof(void) && m.GetParameters().Length == 0 &&
                !m.IsSpecialName && !m.ContainsGenericParameters && !lifecycle.Contains(m.Name) &&
                m.DeclaringType?.Assembly != typeof(Component).Assembly &&
                !m.IsDefined(typeof(System.Runtime.CompilerServices.AsyncStateMachineAttribute)))
            .GroupBy(m => m.Name, StringComparer.Ordinal).Where(g => g.Count() == 1)
            .Select(g => g.Single()).OrderBy(m => m.Name, StringComparer.Ordinal).ToArray();
    }

    internal static bool InvokeUIAction(string _payload)
    {
        if (!running) return false;
        using var request = JsonDocument.Parse(_payload);
        ulong token = ulong.Parse(request.RootElement.GetProperty("token").GetString()!);
        string name = request.RootElement.GetProperty("action").GetString()!;
        var state = m_instances.FirstOrDefault(pair => pair.Key.Item2 == token).Value;
        if (state == null || state.failed || !state.started ||
            state.component is not ScriptableEntity script || !script.isActiveAndEnabled) return false;
        if (!m_types.TryGetValue(Id(script.GetType()), out var description)) return false;
        var method = description.uiActions.FirstOrDefault(m => m.Name == name);
        if (method == null) return false;
        Try(state, method.CreateDelegate<Action>(script));
        return !state.failed;
    }

    internal static Description[] Describe(IEnumerable<Type> _all)
    {
        var result=_all.Where(t=>t.IsSubclassOf(typeof(Component)) && !typeof(NativeComponent).IsAssignableFrom(t) && !t.IsAbstract).OrderBy(t=>t.FullName,StringComparer.Ordinal)
            .Select(t=>new Description(t,Id(t),Aliases(t),Fields(t).ToArray(),UIActions(t))).ToArray();
        var ids=new HashSet<string>();
        foreach(var d in result) {
            if(!d.type.IsPublic || d.type.ContainsGenericParameters || d.type.GetConstructor(Type.EmptyTypes) is null)throw new InvalidOperationException($"{d.type} needs a public parameterless constructor.");
            foreach(var id in d.aliases.Prepend(d.id))if(string.IsNullOrWhiteSpace(id) || !ids.Add(id))throw new InvalidOperationException($"Duplicate or empty script UUID/ScriptId/ScriptAlias: {id}");
            var fields=new HashSet<string>();foreach(var f in d.fields){Kind(f.FieldType);if(!fields.Add(f.Name))throw new InvalidOperationException($"Hidden serialized field: {d.type}.{f.Name}");}
        }
        return result;
    }
    internal static string Kind(Type _t) => _t.IsArray && _t.GetArrayRank()==1 && !_t.GetElementType()!.IsArray ? Kind(_t.GetElementType()!) + "-array" : _t==typeof(Color)?"color": _t==typeof(bool)?"bool":_t==typeof(int)?"int":_t==typeof(float)?"float":_t==typeof(double)?"double":_t==typeof(string)?"string":_t.IsEnum?"enum":_t==typeof(Vector3)?"vector3":_t==typeof(Vector4)?"vector4":_t==typeof(Quaternion)?"quaternion":_t==typeof(Entity)?"entity":typeof(Component).IsAssignableFrom(_t)?"component":_t==typeof(AssetReference) || typeof(Asset).IsAssignableFrom(_t)?"asset":throw new InvalidOperationException($"Unsupported serialized field type {_t}. Mark runtime-only fields [NonSerialized].");
    internal static JsonNode? Encode(object? _value,Type _t)
    {
        if(_t.IsArray) {
            if(_value is not Array array)return null;
            var elements=new JsonArray();
            foreach(var item in array)elements.Add(Encode(item,_t.GetElementType()!));
            return elements;
        }
        if(_t==typeof(Entity))return new JsonObject{{"entity",(_value is Entity e && e.isValid?e.uuid:0).ToString()}};
        if(typeof(Component).IsAssignableFrom(_t))return new JsonObject{{"entity",(_value is Component c && c.isValid?c.entity.uuid:0).ToString()}};
        if(typeof(Asset).IsAssignableFrom(_t))return JsonValue.Create((_value is Asset asset?asset.uuid:0).ToString());
        if(_t==typeof(AssetReference))return JsonValue.Create(((AssetReference?)_value)?.uuid.ToString()??"0");
        if (_value is Color color)
            return new JsonArray(color.r, color.g, color.b, color.a);
        if(_value is Vector3 v)return new JsonArray(v.X,v.Y,v.Z);
        if(_value is Vector4 v4)return new JsonArray(v4.X,v4.Y,v4.Z,v4.W);
        if(_value is Quaternion q)return new JsonArray(q.X,q.Y,q.Z,q.W);
        if(_t.IsEnum)return JsonValue.Create(_value?.ToString()??Enum.GetNames(_t).FirstOrDefault()??"0");
        return JsonSerializer.SerializeToNode(_value,_t);
    }
    private static object? Decode(JsonNode? _value,Type _t, bool _resolveReferences = true)
    {
        if(_t.IsArray) {
            if(_value is null)return null;
            var elements=_value.AsArray();var elementType=_t.GetElementType()!;
            var array=Array.CreateInstance(elementType,elements.Count);
            for(int index=0;index<elements.Count;++index)array.SetValue(Decode(elements[index],elementType,_resolveReferences),index);
            return array;
        }
        if(typeof(Component).IsAssignableFrom(_t)) {
            var id=ulong.Parse(_value?["entity"]?.ToString()??"0");
            return _resolveReferences ? Entity.FromUuid(id)?.GetComponent(_t) : null;
        }
        if(typeof(Asset).IsAssignableFrom(_t)) {
            var id=ulong.Parse(_value?.ToString()??"0");
            if(id==0)return null;
            var kind=NativeBridge.Call<string>("Assets.Kind",id);
            if(kind!="" && kind!=Asset.Kind(_t))throw new InvalidOperationException($"Asset {id} is {kind}, expected {Asset.Kind(_t)}");
            return Activator.CreateInstance(_t,id);
        }
        if(_t==typeof(Entity))return Entity.FromUuid(ulong.Parse(_value?["entity"]?.GetValue<string>()??"0"));
        if(_t==typeof(AssetReference))return new AssetReference(ulong.Parse(_value?.GetValue<string>()??"0"));
        if (_t == typeof(Color))
            return new Color(_value![0]!.GetValue<float>(), _value[1]!.GetValue<float>(), _value[2]!.GetValue<float>(), _value[3]!.GetValue<float>());
        if(_t==typeof(Vector3))return new Vector3(_value![0]!.GetValue<float>(),_value[1]!.GetValue<float>(),_value[2]!.GetValue<float>());
        if(_t==typeof(Vector4))return new Vector4(_value![0]!.GetValue<float>(),_value[1]!.GetValue<float>(),_value[2]!.GetValue<float>(),_value[3]!.GetValue<float>());
        if(_t==typeof(Quaternion))return new Quaternion(_value![0]!.GetValue<float>(),_value[1]!.GetValue<float>(),_value[2]!.GetValue<float>(),_value[3]!.GetValue<float>());
        if(_t.IsEnum)return Enum.Parse(_t,_value!.GetValue<string>());
        return _value is null ? (_t.IsValueType?Activator.CreateInstance(_t):null) : _value.Deserialize(_t);
    }
    private static string Source(Type _type)
    {
        var file=Path.ChangeExtension(_type.Assembly.Location,".pdb");if(!File.Exists(file))return "";
        using var stream=File.OpenRead(file);using var provider=MetadataReaderProvider.FromPortablePdbStream(stream);var reader=provider.GetMetadataReader();
        foreach(var method in _type.GetMethods(BindingFlags.Public|BindingFlags.NonPublic|BindingFlags.Instance|BindingFlags.DeclaredOnly).Cast<MethodBase>().Concat(_type.GetConstructors())) {
            var info=reader.GetMethodDebugInformation(MetadataTokens.MethodDefinitionHandle(method.MetadataToken&0xffffff));
            foreach(var point in info.GetSequencePoints())if(!point.IsHidden){var doc=point.Document.IsNil?info.Document:point.Document;if(!doc.IsNil)return reader.GetString(reader.GetDocument(doc).Name);}
        }
        return "";
    }
    internal static string Manifest(Description[] _descriptions)
    {
        var list=new JsonArray();
        foreach(var d in _descriptions) {
            object defaults;
            NativeBridge.metadataMode=true;try {defaults=Activator.CreateInstance(d.type)!;}finally{NativeBridge.metadataMode=false;}
            var fields=new JsonArray();
            foreach(var f in d.fields) {
                var valueType=f.FieldType.IsArray?f.FieldType.GetElementType()!:f.FieldType;
                fields.Add(new JsonObject{{"name",f.Name},{"aliases",new JsonArray(f.GetCustomAttributes<FormerlySerializedAsAttribute>().Select(a=>(JsonNode?)JsonValue.Create(a.name)).ToArray())},{"kind",Kind(f.FieldType)},{"assetType",typeof(Asset).IsAssignableFrom(valueType)?Asset.Kind(valueType):""},{"componentType",typeof(Component).IsAssignableFrom(valueType)?(typeof(NativeComponent).IsAssignableFrom(valueType)?"Canis::"+valueType.Name:Id(valueType)):""},{"header",f.GetCustomAttribute<HeaderAttribute>()?.text??""},{"tooltip",f.GetCustomAttribute<TooltipAttribute>()?.text??""},{"default",Encode(f.GetValue(defaults),f.FieldType)},{"options",new JsonArray((valueType.IsEnum?Enum.GetNames(valueType):[]).Select(n=>(JsonNode?)JsonValue.Create(n)).ToArray())}});
            }
            list.Add(new JsonObject{{"id",d.id},{"name",d.type.FullName},{"source",Source(d.type)},{"assignableTo",new JsonArray(ReferenceTypes(d.type).Select(a=>(JsonNode?)JsonValue.Create(a)).ToArray())},{"aliases",new JsonArray(d.aliases.Select(a=>(JsonNode?)JsonValue.Create(a)).ToArray())},{"uiActions",new JsonArray(d.uiActions.Select(m => (JsonNode?)JsonValue.Create(m.Name)).ToArray())},{"fields",fields}});
        }
        return list.ToJsonString();
    }
    internal static void Configure(Description[] _descriptions,string _manifest)
    {
        Clear();m_types=[];foreach(var d in _descriptions)foreach(var id in d.aliases.Prepend(d.id))m_types.Add(id,d);
        try {NativeBridge.Call("Managed.Publish",_manifest);}
        catch(InvalidOperationException error) when(_descriptions.Length==0 && error.Message.Contains("Native binding unavailable: Managed.Publish")) { }
    }
    internal static void Start(){running=true;Time.elapsed=0;Synchronize();}
    internal static void SynchronizeSpawned(){if(running)Synchronize();}
    private static void Restore(Component _c,Description _d,JsonObject _fields)
    {
        foreach(var f in _d.fields) {
            string? key=_fields.ContainsKey(f.Name)?f.Name:f.GetCustomAttributes<FormerlySerializedAsAttribute>().Select(a=>a.name).FirstOrDefault(_fields.ContainsKey);
            if(key is not null)f.SetValue(_c,Decode(_fields[key],f.FieldType));
        }
    }
    internal static void Synchronize(JsonArray? _overrides=null)
    {
        if(m_types.Count==0)return;
        var snapshot=_overrides??JsonNode.Parse(NativeBridge.Call<string>("Managed.ScriptSnapshot"))!.AsArray();
        var seen=new HashSet<(ulong,ulong)>();var added=new List<(State,Description,JsonObject)>();
        foreach(var node in snapshot) {
            ulong entity=ulong.Parse(node!["handle"]!.GetValue<string>());
            foreach(var script in node["scripts"]!.AsArray()) {
                var id=script!["type"]!.GetValue<string>();if(!m_types.TryGetValue(id,out var d)){if(m_reportedMissing.Add(id))Log.Info($"C# missing script '{id}'; saved data retained.");continue;}
                var token=ulong.Parse(script["token"]!.GetValue<string>());var key=(entity,token);seen.Add(key);
                if(!m_instances.TryGetValue(key,out var state)) {
                    try {var c=(Component)Activator.CreateInstance(d.type)!;c.owner=Entity.FromHandle(entity);c.attachment=token;state=new State(c);m_instances.Add(key,state);added.Add((state,d,script["fields"]!.AsObject()));}
                    catch(Exception error){Log.ReportException(error, $"C# {d.id} constructor");continue;}
                }
                var authored=script["fields"]!.AsObject();
                if(state.restored) {
                    var changed=new JsonObject();foreach(var field in authored)if(!state.authored.TryGetPropertyValue(field.Key,out var before) || !JsonNode.DeepEquals(before,field.Value))changed[field.Key]=field.Value?.DeepClone();
                    if(changed.Count>0)Try(state,()=>Restore(state.component,d,changed));
                }
                state.authored=(JsonObject)authored.DeepClone();
                if(state.component is Behaviour b)b.m_enabled=script["enabled"]!.GetValue<bool>();
            }
        }
        foreach(var entry in m_instances.ToArray())if(!seen.Contains(entry.Key) || entry.Value.component.detached){Detach(entry.Value);m_instances.Remove(entry.Key);}
        foreach(var (s,d,fields) in added){Try(s,()=>Restore(s.component,d,fields));s.restored=true;}
    }
    internal static void Update(float _dt)
    {
        Synchronize();Time.deltaTime=_dt;Time.elapsed+=_dt;
        foreach(var s in m_instances.Values.ToArray()) {
            if(s.component is not ScriptableEntity b || !b.isValid)continue;
            if(!s.awoken){s.awoken=true;Try(s,b.Awake);if(b.isValid)Try(s,b.OnCreate);}
            bool active=b.isActiveAndEnabled && !s.failed;
            if(active!=s.active){s.active=active;Try(s,active?b.OnEnable:b.OnDisable);}
            if(!s.active || s.failed || !b.isValid)continue;
            if(!s.started){s.started=true;Try(s,b.Start);}
            if(b.isActiveAndEnabled && !s.failed)Try(s,()=>b.Update(_dt));
        }
    }
    private static void Try(State _s,Action _action){try{_action();}catch(Exception error){
        _s.failed=true;
        string owner=_s.component.owner is { isValid:true } e ? $"{e.name} (UUID {e.uuid})" : "destroyed entity";
        Log.ReportException(error,$"{_s.component.GetType().FullName} on {owner}");
    }}
    private static void Detach(State _s){if(_s.component is ScriptableEntity b){if(_s.active)Try(_s,b.OnDisable);Try(_s,b.OnDestroy);}_s.component.detached=true;}
    internal static void Stop(){foreach(var s in m_instances.Values.ToArray())Detach(s);m_instances.Clear();running=false;Entity.ClearCache();}
    internal static void Clear(){Stop();m_types.Clear();m_reportedMissing.Clear();}
    internal static T? Get<T>(Entity _owner) where T:Component
    {
        var matches=m_instances.Values.Select(s=>s.component).OfType<T>().Where(c=>c.owner==_owner && c.isValid).ToArray();
        if(matches.Length>1)throw new InvalidOperationException($"Ambiguous {typeof(T).Name}; use GetComponents<T>().");return matches.SingleOrDefault();
    }
    internal static T[] GetAll<T>(Entity _owner) where T:Component=>m_instances.Values.Select(s=>s.component).OfType<T>().Where(c=>c.owner==_owner && c.isValid).ToArray();
    internal static Component? Get(Entity _owner,Type _type) => m_instances.Values.Select(s=>s.component)
        .Where(c=>c.owner==_owner && c.isValid && _type.IsInstanceOfType(c)).SingleOrDefault();
    internal static T Add<T>(Entity _owner) where T:Component,new()
    {
        if(!running)throw new InvalidOperationException("Add components during gameplay, after attachment.");
        var id=Id(typeof(T));if(!m_types.ContainsKey(id))throw new InvalidOperationException($"Unregistered component {id}");
        var c=new T{owner=_owner,attachment=NativeBridge.Call<ulong>("Managed.Add",_owner.handle,id)};
        m_instances.Add((_owner.handle,c.attachment),new State(c){restored=true});return c;
    }
    internal static bool Remove<T>(Entity _owner) where T:Component
    {var c=Get<T>(_owner);if(c is null)return false;NativeBridge.Call("Managed.Remove",_owner.handle,c.attachment);c.detached=true;return true;}
    internal static T[] Query<T>() where T:Component=>typeof(NativeComponent).IsAssignableFrom(typeof(T))?Entity.All().Select(e=>e.GetComponent<T>()).OfType<T>().ToArray():m_instances.Values.Select(s=>s.component).OfType<T>().Where(c=>c.isValid).ToArray();
    internal static JsonArray Capture()
    {
        var snapshot=JsonNode.Parse(NativeBridge.Call<string>("Managed.ScriptSnapshot"))!.AsArray();
        foreach(var e in snapshot)foreach(var a in e!["scripts"]!.AsArray()) {
            var key=(ulong.Parse(e["handle"]!.GetValue<string>()),ulong.Parse(a!["token"]!.GetValue<string>()));
            if(m_instances.TryGetValue(key,out var state) && m_types.TryGetValue(a["type"]!.GetValue<string>(),out var d)) {
                var fields=a["fields"]!.AsObject();foreach(var f in d.fields)fields[f.Name]=Encode(f.GetValue(state.component),f.FieldType);
            }
        }
        return snapshot;
    }
    internal static void ValidateSnapshot(Description[] _candidate,JsonArray _snapshot)
    {
        foreach(var e in _snapshot)foreach(var a in e!["scripts"]!.AsArray()) {
            var id=a!["type"]!.GetValue<string>();var d=_candidate.FirstOrDefault(d=>d.id==id || d.aliases.Contains(id));
            if(d is null)throw new InvalidOperationException($"Reload would remove attached script {id}; stop Play to change attachments.");
            var fields=a["fields"]!.AsObject();foreach(var f in d.fields){var key=fields.ContainsKey(f.Name)?f.Name:f.GetCustomAttributes<FormerlySerializedAsAttribute>().Select(a=>a.name).FirstOrDefault(fields.ContainsKey);if(key is not null)_ = Decode(fields[key],f.FieldType,false);}
        }
    }
    internal static void StartRestored(JsonArray _snapshot){
        running=true;Synchronize(_snapshot);
        foreach(var state in m_instances.Values)state.component.restoredFromReload=true;
        var authored=JsonNode.Parse(NativeBridge.Call<string>("Managed.ScriptSnapshot"))!.AsArray();
        foreach(var e in authored)foreach(var a in e!["scripts"]!.AsArray())if(m_instances.TryGetValue((ulong.Parse(e["handle"]!.GetValue<string>()),ulong.Parse(a!["token"]!.GetValue<string>())),out var state))state.authored=(JsonObject)a["fields"]!.DeepClone();
    }
}
