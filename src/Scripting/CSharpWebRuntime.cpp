#include <Canis/External/tinygltf/json.hpp>
#include <Canis/Scripting/CSharpRuntime.hpp>
#include <Canis/Scripting/NativeBindings.hpp>
#include <Canis/Scripting/WebBindings.hpp>
#include <emscripten.h>
#include <stdexcept>
#include <limits>

extern "C" EMSCRIPTEN_KEEPALIVE const char* canis_web_dispatch(const char* request)
{
    static std::string response;
    response = Canis::Scripting::DispatchWebBinding(request ? request : "");
    return response.c_str();
}

// Hot-path tween values use typed numbers rather than per-sample JSON.
extern "C" EMSCRIPTEN_KEEPALIVE double canis_tween_exchange(int action,double x,double y,double z,double w)
{
    using namespace Canis::Scripting;
    try {
        auto& bindings=NativeBindingRegistry::Get();
        if(action==0)return Decode<double>(bindings.Invoke("Tween.ReadNumber",{}));
        if(action>=1&&action<=4)return Decode<Canis::Vector4>(bindings.Invoke("Tween.ReadVector",{}))[action-1];
        if(action==5){auto value=Encode(x);bindings.Invoke("Tween.WriteNumber",{&value,1});return 0;}
        if(action==6){auto value=Encode(Canis::Vector4(x,y,z,w));bindings.Invoke("Tween.WriteVector",{&value,1});return 0;}
    }catch(...) { }
    return std::numeric_limits<double>::quiet_NaN();
}

EM_JS(int, CanisManagedCommand, (int operation, double delta), {
    try {
        if (!Module.canisManaged) throw new Error('C# browser host was not loaded');
        const error = Module.canisManaged.Command(operation, delta);
        if (error) throw new Error(error);
        return 0;
    } catch (error) {
        console.error(error);
        if (Module.setStatus) Module.setStatus('C# runtime failed: ' + error.message);
        return -1;
    }
});

EM_JS(int, CanisManagedUIAction, (const char* payload), {
    return Module.canisManaged && Module.canisManaged.UIAction(UTF8ToString(payload)) ? 1 : 0;
});

EM_JS(int, CanisManagedBindingsMatch, (const char* bindings), {
    if (Module.canisManagedBindings === UTF8ToString(bindings)) return 1;
    const message = 'Packaged C# bindings do not match this native web build.';
    console.error(message);
    if (Module.setStatus) Module.setStatus(message);
    return 0;
});

namespace Canis::Scripting
{
    struct CSharpRuntime::Impl
    {
        bool initialized = false, failed = false, playing = false;
        std::string status = "C#: browser host awaiting initialization", output;
        bool Call(int operation, double delta = 0)
        {
            if (CanisManagedCommand(operation, delta) == 0) return true;
            failed = true;
            output = status = "C#: browser runtime failed; see browser console";
            return false;
        }
    };
    CSharpRuntime::CSharpRuntime(const std::filesystem::path&, const std::filesystem::path&) : impl(std::make_unique<Impl>()) {}
    CSharpRuntime::~CSharpRuntime() { StopSession(); }
    void CSharpRuntime::Tick(bool playSession, bool paused, float dt, bool executeCallbacks)
    {
        auto& s = *impl;
        if (!s.initialized && !s.failed)
        {
            if (!CanisManagedBindingsMatch(NativeBindingRegistry::Get().GenerateCSharp().c_str()))
            {
                s.failed = true;
                s.output = s.status = "Packaged C# bindings do not match this native web build.";
                return;
            }
            s.initialized = s.Call(0);
            if (s.initialized) s.status = "C#: packaged browser player ready";
        }
        if (s.playing && !playSession) StopSession();
        if (executeCallbacks && playSession) RunGameplay(paused, dt);
    }
    void CSharpRuntime::RunGameplay(bool paused, float dt)
    {
        auto& s = *impl;
        if (!ReadyToPlay()) return;
        if (!s.playing) s.playing = s.Call(1);
        if (s.playing && !s.failed && !paused) s.Call(2, dt);
    }
    bool CSharpRuntime::RunUIAction(uint64_t attachment, const std::string& action) {
        if (!impl->playing) return false;
        const auto payload = nlohmann::json({{"token", std::to_string(attachment)}, {"action", action}}).dump();
        return CanisManagedUIAction(payload.c_str()) == 1;
    }
    void CSharpRuntime::RunTween(int registration,int action) {
        if(CanisManagedCommand(4,double(action)*4294967296.0+registration)!=0)throw std::runtime_error("Managed tween callback failed");
    }
    void CSharpRuntime::StopSession()
    {
        if (impl->playing) { impl->Call(3); impl->playing = false; }
    }
    bool CSharpRuntime::ReadyToPlay() const { return impl->initialized && !impl->failed; }
    bool CSharpRuntime::HasBuildError() const { return impl->failed; }
    std::uint64_t CSharpRuntime::AssemblyRevision() const { return ReadyToPlay() ? 1 : 0; }
    bool CSharpRuntime::Busy() const { return false; }
    const std::string& CSharpRuntime::Status() const { return impl->status; }
    const std::string& CSharpRuntime::BuildOutput() const { return impl->output; }
    std::string CSharpRuntime::ProjectPath() const { return {}; }
    void CSharpRuntime::RequestLanguage(const std::string&, const std::string&, const std::string&, int, const std::map<std::string,std::string>&, const std::string&) {}
    std::vector<ScriptEditing::LanguageReply> CSharpRuntime::PollLanguage() { return {}; }
    void CSharpRuntime::ExportPlayer(const std::filesystem::path&) const { throw std::runtime_error("Export C# browser scripts on the desktop before deployment."); }
    void CSharpRuntime::SetLiveReload(bool) {}
    bool CSharpRuntime::LiveReload() const { return false; }
    void CSharpRuntime::RequestBuild() { impl->output = "Browser scripts are precompiled; rebuild the web export to change scripts."; }
    void CSharpRuntime::RefreshSources() {}
    bool CSharpRuntime::ReloadOnSave() const { return false; }
    void CSharpRuntime::SetReloadOnSave(bool) {}
    int CSharpRuntime::CollectRetiredContexts() { return 0; }
}
