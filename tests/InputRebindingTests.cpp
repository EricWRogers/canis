#include <Canis/InputActions.hpp>
#include <Canis/SteamInput.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstdlib>
using namespace Canis;
static void Check(bool ok,const std::string& message) {if(!ok){std::cerr<<message<<'\n';std::exit(1);}}
int main()
{
    SteamInputPlatform::ControllerActivity activity;
    activity.Sample(100,{0});activity.Sample(200,{0});
    Check(activity.Select({100,200},100)==100,"Neutral controller stole native ownership");
    activity.Sample(200,{1});
    Check(activity.Select({100,200},100)==200,"Second Steam controller activity ignored");
    activity.Sample(100,{1});activity.Sample(200,{1});
    Check(activity.Select({100,200},200)==100,"Held native controller stole latest activity");
    Check(activity.Select({200},100)==200,"Native disconnect fallback failed");
    Check(activity.Select({},200)==0,"Native final disconnect retained handle");
    Check(activity.Select({300,400},0)==300,"Unconfigured controller cannot open binding panel");
    activity.MarkUsed(400);
    Check(activity.Select({300,400},0)==400,"SDL activity ignored for unconfigured binding panel");
    InputDocument document;
    std::string error;
    Check(ParseInputDocument(R"(version: 1
reservedIds: [99]
maps:
- id: 10
  name: Gameplay
  actions:
  - id: 11
    name: Jump
    type: Button
    bindings:
    - {id: 12, scheme: KeyboardMouse, path: Keyboard/Space}
    - {id: 13, scheme: Gamepad, path: Gamepad/South}
  - id: 14
    name: Move
    type: Axis2D
    bindings:
    - {id: 15, scheme: Gamepad, path: Gamepad/LeftStick, deadZone: 0.2}
)",document,error),error);
    Check(AllocateInputId(document)==100,"Allocator reused retired IDs");
    InputDocument roundtrip;
    Check(ParseInputDocument(SerializeInputDocument(document),roundtrip,error),error);
    Check(SerializeInputDocument(document)==SerializeInputDocument(roundtrip),"Serialization changed IDs or bindings");
    InputActionSystem input;auto schema=document;for(auto& a:schema.actions)a.bindings.clear();
    Check(input.RegisterSchema(schema,error),error);Check(input.QueueDocument(document,error),error);input.EnableMap({10});input.Evaluate(true);
    input.BeginCapture(InputScheme::KeyboardMouse,ActionType::Button);input.Evaluate(true);
    input.Record("Keyboard/Enter",{1,0});input.Evaluate(true);
    Check(input.IsCapturing(),"Capture resumed before control release");
    Check(input.TakeCapturedControl()==std::optional<std::string>("Keyboard/Enter"),"Capture missed control");
    Check(!input.Action({11}).down,"Capture drove gameplay");
    input.Record("Keyboard/Enter",{0,0});input.Evaluate(true);input.Evaluate(true);
    Check(!input.IsCapturing(),"Capture failed to resume after neutral");
    input.BeginCapture(InputScheme::KeyboardMouse,ActionType::Button);input.Evaluate(true);
    input.Record("Keyboard/Escape",{1,0});input.Evaluate(true);
    Check(!input.IsCapturing() && !input.TakeCapturedControl(),"Escape did not cancel capture");
    input.Record("Keyboard/Escape",{0,0});input.Evaluate(true);
    auto rebound=input.Bindings({11}).front();rebound.path="Keyboard/Enter";rebound.iconOverride="custom.png";
    Check(input.Rebind({11},12,rebound,error),error);input.Evaluate(true);
    Check(input.Action({11}).key==40 && input.Action({11}).icon.texture=="custom.png","Rebind metadata/glyph missing");
    const auto snapshot=input.Action({11});
    const auto directory=std::filesystem::temp_directory_path()/std::filesystem::path("canis-input-rebinding-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);const auto file=(directory/"overrides.canis").string();
    Check(input.SaveOverrides(file,error),error);
    input.ResetBindings();input.Evaluate(true);Check(input.Action({11}).key==44,"Reset did not restore packaged default");
    Check(snapshot.icon.texture=="custom.png","Old snapshot prompt changed after reset");
    Check(input.LoadOverrides(file,error),error);input.Evaluate(true);Check(input.Action({11}).key==40,"Saved override was not restored by ID");
    {std::ofstream out(file);out<<"version: 1\noverrides:\n- action: 999\n  binding: {id: 998, path: Keyboard/A}\n";}
    Check(input.LoadOverrides(file,error),error);input.Evaluate(true);Check(input.Action({11}).key==44,"Obsolete overrides damaged defaults");
    {std::ofstream out(file);out<<"invalid: [";}
    Check(!input.LoadOverrides(file,error),"Malformed overrides accepted");input.Evaluate(true);Check(input.Action({11}).key==44,"Malformed overrides did not reset safely");
    // Explicit controller prompts retain their own last-used family, independently
    // of keyboard/mouse automatic prompt selection and connection order.
    const auto catalog=(directory/"glyphs.canis").string();
    {std::ofstream out(catalog);out<<R"(version: 1
glyphs:
- {family: xbox, path: Gamepad/South, texture: xbox-fixture.png, uv: [0, 0, 1, 1], label: A}
- {family: playstation, path: Gamepad/South, texture: ps-fixture.png, uv: [0, 0, 1, 1], label: Cross}
- {family: unknown, path: Gamepad/South, texture: generic-fixture.png, uv: [0, 0, 1, 1], label: South}
)";}
    input.SetGlyphCatalog(catalog);
    input.TrackController(10,"xbox");input.Evaluate(true);
    input.Record("Gamepad/South",{1,0},10);input.Evaluate(true);
    const auto xboxPrompt=input.Prompt({11},InputScheme::Gamepad);
    Check(!xboxPrompt.glyphs.empty(),"Xbox fixture glyph missing");
    input.TrackController(20,"playstation");input.Evaluate(true);
    Check(input.Prompt({11},InputScheme::Gamepad).glyphs.front().texture==xboxPrompt.glyphs.front().texture,"Connection stole controller family");
    input.Record("Gamepad/South",{1,0},20);input.Evaluate(true);
    const auto psPrompt=input.Prompt({11},InputScheme::Gamepad);
    Check(psPrompt.glyphs.front().texture!=xboxPrompt.glyphs.front().texture,"Last-used controller family did not switch");
    input.Record("Keyboard/Enter",{1,0});input.Evaluate(true);
    Check(input.Prompt({11},InputScheme::Gamepad).glyphs.front().texture==psPrompt.glyphs.front().texture,"Keyboard erased controller column family");
    input.ForgetController(20);input.Evaluate(true);
    Check(input.Prompt({11},InputScheme::Gamepad).glyphs.front().texture==xboxPrompt.glyphs.front().texture,"Disconnect did not restore previous used controller");
    input.ForgetController(10);input.RemoveSource(10,InputCancellation::Disconnected);input.RemoveSource(20,InputCancellation::Disconnected);
    input.Record("Keyboard/Enter",{0,0});input.Evaluate(true);
    Check(!input.Prompt({11},InputScheme::Gamepad).text.empty(),"No-controller fallback missing");
    input.SetNativeInput(true);input.RecordNative({11},{1,0});input.Evaluate(true);
    Check(!input.Action({11}).down,"Backend switch bypassed neutral gate");
    input.RecordNative({11},{0,0});input.Evaluate(true);
    input.RecordNative({11},{1,0});input.RecordNative({14},{0.1f,0});
    input.SetNativePrompt({11},{"Left touchpad",{}});input.Evaluate(true);
    Check(input.Action({11}).pressed && !input.Action({11}).button,"Steam logical button invented a physical button");
    Check(input.Action({14}).Read<Vector2>().x==0.1f,"Native analog value was dead-zoned twice");
    Check(input.Prompt({11},InputScheme::Gamepad).text=="Left touchpad","Steam origin prompt not used");
    const auto revision=input.PromptRevision();
    input.SetNativePrompt({11},{"Right bumper / Left trigger",{{"right.png",Vector4(0,0,1,1)},{"left.png",Vector4(0,0,1,1)}}});
    Check(input.PromptRevision()>revision && input.Prompt({11},InputScheme::Gamepad).glyphs.size()==2 &&
        input.Prompt({11},InputScheme::Gamepad).text=="Right bumper / Left trigger","Remapped native origins were cached or lost");
    input.SetNativeInput(false);input.Evaluate(true);
    Check(input.Action({11}).canceled && !input.Action({11}).released,"Backend loss invented release");
    std::filesystem::remove_all(directory);
    std::cout<<"Input capture, overrides, glyphs and native-provider tests passed\n";
}
