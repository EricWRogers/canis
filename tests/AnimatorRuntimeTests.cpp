#include "../src/AnimatorMotion.hpp"
#include <Canis/FootPlacement.hpp>
#include <Canis/App.hpp>
#include <Canis/AssetManager.hpp>
#include <Canis/Components.hpp>
#include <Canis/ECS/Systems/AnimatorSystem.hpp>
#include <Canis/ECS/Systems/ModelAnimation3DSystem.hpp>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace Canis;
static void Check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
static void Near(float a, float b, const char* message) { Check(std::isfinite(a) && std::abs(a-b)<.0001f, message); }
static constexpr float NaN = std::numeric_limits<float>::quiet_NaN();
static constexpr float Inf = std::numeric_limits<float>::infinity();

struct Fixture
{
    App app;
    AnimatorSystem system;
    Entity owner;
    Animator* animator;
    AnimatorControllerAsset* controller;
    std::filesystem::path root;
    std::string modelPath;
    Fixture()
    {
        root = std::filesystem::temp_directory_path() / ("canis-animator-" +
            std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        std::filesystem::create_directories(root);
        AnimationClipAsset clip; clip.length = 2;
        Check(clip.Save((root/"clip.anim").string()), "save clip fixture");
        AnimatorControllerAsset data; data.entryState = "Idle";
        for (auto name : {"Idle", "Run"})
        {
            AnimatorState state; state.name = name; state.clip.path = (root/"clip.anim").string();
            data.states.push_back(state);
        }
        data.parameters.push_back({"Speed", AnimatorParameterType::FLOAT, AnimationValue::Float(1)});
        Check(data.Save((root/"controller.animator").string()), "save controller fixture");
        controller = AssetManager::GetAnimatorController((root/"controller.animator").string());
        Check(controller != nullptr, "load controller fixture");
        app.scene.app = &app; system.scene = &app.scene;
        owner = app.scene.CreateEntity("Animated");
        animator = owner.AddComponent<Animator>();
        animator->controller.path = (root/"controller.animator").string();
        // An imported animation with no render primitives needs no GPU context.
        const float buffer[] = {0, 2, 0, 0, 0, 2, 0, 0, 0, 0, 0, 0, 4, 0};
        { std::ofstream out(root/"motion.bin", std::ios::binary); out.write(reinterpret_cast<const char*>(buffer), sizeof(buffer)); }
        { std::ofstream out(root/"motion.gltf"); out << R"({"asset":{"version":"2.0"},"buffers":[{"uri":"motion.bin","byteLength":56}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":8},{"buffer":0,"byteOffset":8,"byteLength":24},{"buffer":0,"byteOffset":32,"byteLength":24}],"accessors":[{"bufferView":0,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[2]},{"bufferView":1,"componentType":5126,"count":2,"type":"VEC3"},{"bufferView":2,"componentType":5126,"count":2,"type":"VEC3"}],"nodes":[{"name":"Root"}],"scenes":[{"nodes":[0]}],"scene":0,"animations":[{"name":"Motion","samplers":[{"input":0,"output":1,"interpolation":"LINEAR"}],"channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]},{"name":"Rise","samplers":[{"input":0,"output":2,"interpolation":"LINEAR"}],"channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]}]})"; }
        modelPath = (root/"motion.gltf").string();
    }
    ~Fixture() { std::filesystem::remove_all(root); }
    void Tick(float dt) { system.Update(app.scene.GetRegistry(), dt); }
    void AddLayer()
    {
        owner.AddComponent<ModelAnimation>();
        AnimatorLayer layer; layer.name="Upper"; layer.entryState="Idle";
        layer.states=controller->states;
        for(auto& state:layer.states) { state.modelPath=modelPath; state.clip={}; }
        layer.maskRoots={"Root"}; layer.maskBones={"Hand"}; layer.maskWeights={{"Root",.5f}};
        layer.blendMode=AnimatorLayerBlendMode::ADDITIVE;
        controller->layers.push_back(layer);
    }
};

static void PublicAPI()
{
    Animator a;
    a.Create();
    Check(!a.GetParameter("missing"), "missing parameter");
    Near(a.GetFloat("missing", 7),7,"float fallback");
    Check(a.GetInt("missing",8)==8 && a.GetBool("missing",true),"typed fallbacks");
    a.SetFloat("speed",2.5f); a.SetInt("mode",3); a.SetBool("grounded",true);
    Near(a.GetFloat("speed"),2.5f,"set/get float");
    Check(a.GetInt("mode")==3 && a.GetBool("grounded"),"set/get int/bool");
    a.SetFloat("speed",4); Check(a.parameters.size()==3,"setter must update existing parameter");
    const Animator& c=a; Check(c.GetParameter("mode") && !c.GetParameter("absent"),"const lookup");
    a.GetOrCreateParameter("extra"); a.GetOrCreateParameter("extra");
    Check(a.parameters.size()==4,"create parameter is idempotent");
    a.SetTrigger("fire"); Check(a.GetBool("fire") && a.GetParameter("fire")->triggerActive,"set trigger");
    a.ResetTrigger("fire"); Check(!a.GetBool("fire") && !a.GetParameter("fire")->triggerActive,"reset trigger");
    a.ResetTrigger("unknown");
    auto count=a.parameters.size(); a.SetFloat("",1); a.SetInt("",1); a.SetBool("",true); a.SetTrigger("");
    Check(a.parameters.size()==count,"empty parameter names ignored");
    a.Play(""); Check(a.currentState.empty(),"empty play ignored");
    a.SetLayerWeight("Upper",2); Near(a.layers[0].weightOverride,1,"weight upper clamp");
    a.SetLayerWeight("Upper",-2); Near(a.layers[0].weightOverride,0,"weight lower clamp");
    a.SetLayerWeight("Upper",NaN); a.SetLayerWeight("",.4f); a.SetLayerWeight("Base Layer",.4f);
    Check(a.layers.size()==1 && a.layers[0].weightOverride==0,"invalid weights/layers ignored");
}

static void Playback()
{
    Fixture f; auto& a=*f.animator;
    a.SetFloat("Speed",3); f.Tick(0); Near(a.GetFloat("Speed"),3,"defaults preserve script-set values");
    Check(a.currentState=="Idle" && a.parametersInitialized,"entry state and defaults");
    a.Play("Run","Base Layer",.5f,true); f.Tick(0); Near(a.time,1,"base normalized start");
    a.Play("Run","",.1f); f.Tick(.2f); Near(a.time,1.2f,"same-state play preserves phase");
    a.Play("Run","",.25f,true); f.Tick(0); Near(a.time,.5f,"explicit restart seeks");
    a.playing=false; f.Tick(.5f); Near(a.time,.5f,"pause time");
    a.playing=true; f.Tick(Inf); f.Tick(NaN); f.Tick(-1); Near(a.time,.5f,"invalid delta ignored");
    f.controller->states[1].speed=-1; f.Tick(1); Near(a.time,1.5f,"reverse loop wraps");
    f.controller->states[1].speed=1; f.Tick(1000000); Near(a.time,1.5f,"large step constant-time wrap");
    f.controller->states[1].speed=Inf; f.Tick(1); Near(a.time,1.5f,"invalid speed holds time");
    f.controller->states[1].speed=1; f.controller->states[1].loop=false;
    a.Play("Run","",2,true); f.Tick(.5f); Near(a.time,2,"nonloop normalized clamp and endpoint");
    a.Play("Run","",NaN,true); f.Tick(0); Near(a.time,0,"invalid normalized start");
    f.controller->states[1].speedParameter="Speed"; a.SetFloat("Speed",2);
    f.Tick(.25f); Near(a.time,.5f,"speed parameter multiplier");
    a.SetFloat("Speed",0); f.Tick(1); Near(a.time,.5f,"zero speed holds");
    f.owner.Active()=false; f.Tick(.5f); Near(a.time,.5f,"inactive entity not advanced");
}

static AnimatorTransition Transition(const std::string& target, AnimatorConditionMode mode, AnimationValue value)
{
    AnimatorTransition t; t.toState=target; t.conditions.push_back({"p",mode,value}); return t;
}
static void ConditionsAndTransitions()
{
    for(auto mode : {AnimatorConditionMode::GREATER,AnimatorConditionMode::LESS,AnimatorConditionMode::EQUAL,
                    AnimatorConditionMode::NOT_EQUAL,AnimatorConditionMode::IF_TRUE,AnimatorConditionMode::IF_FALSE,
                    AnimatorConditionMode::TRIGGERED})
    {
        Fixture f; auto& a=*f.animator;
        const bool less=mode==AnimatorConditionMode::LESS;
        const bool eq=mode==AnimatorConditionMode::EQUAL;
        auto t=Transition("Run",mode,AnimationValue::Float(less?3.f:eq?2.f:1.f));
        f.controller->states[0].transitions={t};
        f.Tick(0); Check(a.currentState=="Idle","missing parameter cannot match");
        a.SetFloat("p",2);
        if(mode==AnimatorConditionMode::IF_FALSE) a.SetBool("p",false);
        if(mode==AnimatorConditionMode::TRIGGERED) a.SetTrigger("p");
        a.playing=false; f.Tick(.2f); Check(a.currentState=="Idle","paused base transition");
        a.playing=true; f.Tick(0); Check(a.currentState=="Run","condition matched");
        if(mode==AnimatorConditionMode::TRIGGERED) Check(!a.GetParameter("p")->triggerActive,"trigger consumed once");
    }
    Fixture f; auto& a=*f.animator;
    a.SetTrigger("p");
    auto bad=Transition("Absent",AnimatorConditionMode::TRIGGERED,{});
    f.controller->states[0].transitions={bad}; f.Tick(.1f);
    Check(a.currentState=="Idle" && a.GetParameter("p")->triggerActive,"bad target preserves state and trigger");
    auto good=bad; good.toState="Run"; good.hasExitTime=true; good.exitTimeNormalized=1;
    f.controller->states[0].transitions.push_back(good);
    a.Play("Idle","",.95f,true); f.Tick(.2f);
    Check(a.currentState=="Run" && !a.GetParameter("p")->triggerActive,"exit at loop boundary, skip invalid priority");
    // Every condition must match, with integer and boolean equality branches.
    good.hasExitTime=false; good.conditions={{"mode",AnimatorConditionMode::EQUAL,AnimationValue::Int(2)},
                                            {"ready",AnimatorConditionMode::EQUAL,AnimationValue::Bool(true)}};
    f.controller->states[0].transitions={good}; a.Play("Idle","",0,true);
    a.SetInt("mode",2); a.SetBool("ready",false); f.Tick(0);
    Check(a.currentState=="Idle","AND conditions reject partial match");
    a.SetBool("ready",true); f.Tick(0); Check(a.currentState=="Run","integer and boolean equality");
    good.conditions={{"mode",AnimatorConditionMode::NOT_EQUAL,AnimationValue::Int(2)},
                     {"ready",AnimatorConditionMode::NOT_EQUAL,AnimationValue::Bool(true)}};
    f.controller->states[0].transitions={good}; a.Play("Idle","",0,true); f.Tick(0);
    Check(a.currentState=="Idle","inequality rejects equal values");
    a.SetInt("mode",3); a.SetBool("ready",false); f.Tick(0); Check(a.currentState=="Run","typed inequality");
    a.Play("Idle","",.25f,true); good.hasExitTime=false; good.conditions.clear(); good.preserveNormalizedTime=true;
    f.controller->states[0].transitions={good}; f.Tick(0); Near(a.time,.5f,"property clip transition preserves phase");
}

static void Layers()
{
    Fixture f; f.AddLayer(); auto& a=*f.animator;
    a.Play("Run","Upper",.5f,true); f.Tick(0);
    auto& layer=a.layers[0]; Near(layer.time,1,"layer normalized start");
    auto& samples=f.owner.GetComponent<ModelAnimation>().layers;
    Check(samples.size()==1 && samples[0].additive && samples[0].maskRoots.size()==1 &&
          samples[0].maskBones.size()==1 && samples[0].maskWeights[0].weight==.5f,"layer mode and masks delivered");
    Near(samples[0].animationTime,1,"layer sample time");
    f.controller->layers[0].blendMode=AnimatorLayerBlendMode::OVERRIDE; f.Tick(0);
    Check(!samples[0].additive,"override layer sample");
    a.Play("Run","Upper",.1f); f.Tick(.2f); Near(layer.time,1.2f,"same layer state retains time");
    a.Play("Missing","Upper",0,true); f.Tick(0); Check(layer.currentState=="Run","bad play request preserves layer");
    a.Play("Run","Upper",.25f,true); f.Tick(0); Near(layer.time,.5f,"layer restart");
    a.SetLayerWeight("Upper",.3f); f.Tick(0); Near(samples[0].weight,.3f,"weight override delivered");
    layer.weightOverride=-1; f.controller->layers[0].weightParameter="weight";
    a.SetFloat("weight",.7f); f.Tick(0); Near(samples[0].weight,.7f,"parameter weight");
    a.SetFloat("weight",NaN); f.Tick(0); Near(samples[0].weight,0,"invalid weight sanitized");
    auto t=Transition("Idle",AnimatorConditionMode::TRIGGERED,{}); t.duration=1; t.preserveNormalizedTime=true;
    auto bad=t; bad.toState="Missing";
    f.controller->layers[0].states[1].transitions={bad,t}; a.SetTrigger("p"); a.playing=false; f.Tick(.4f);
    Check(layer.currentState=="Run" && a.GetParameter("p")->triggerActive,"paused layer keeps trigger and state");
    Near(layer.time,.5f,"paused layer holds time");
    a.playing=true; f.Tick(0); Check(layer.currentState=="Idle","layer skips invalid target");
    Near(layer.time,.5f,"layer transition preserves normalized phase");
    f.Tick(.2f); Near(samples[0].transitionTargetWeight,.2f,"layer blend progresses");
    a.playing=false; f.Tick(.4f); Near(samples[0].transitionTargetWeight,.2f,"paused layer blend holds");
    a.playing=true; f.Tick(1); Check(layer.transitionSourceModelId==-1,"layer blend completes");
    auto exit=Transition("Run",AnimatorConditionMode::IF_TRUE,{}); exit.conditions.clear();
    exit.hasExitTime=true; exit.exitTimeNormalized=1;
    f.controller->layers[0].states[0].transitions={exit};
    a.Play("Idle","Upper",.95f,true); f.Tick(.2f);
    Check(layer.currentState=="Run","layer exit at loop boundary");
    // Imported base animation gets the same requested phase as property clips.
    f.owner.AddComponent<Model>()->modelId=AssetManager::LoadModel(f.modelPath);
    f.controller->states[0].modelPath=f.modelPath;
    f.controller->layers[0].blendMode = AnimatorLayerBlendMode::ADDITIVE;
    a.SetLayerWeight("Upper", 1);
    a.Play("Run","Upper",.5f,true);
    a.Play("Idle","",.75f,true); f.Tick(0); Near(a.time,1.5f,"model base seek");
    auto& modelAnimation=f.owner.GetComponent<ModelAnimation>();
    Near(modelAnimation.animationTime,1.5f,"model sample seek");
    ModelAnimation3DSystem poses; poses.scene=&f.app.scene; poses.Ready();
    poses.Update(f.app.scene.GetRegistry(),0);
    Check(modelAnimation.poseInitialized && !modelAnimation.pose.localNodeMatrices.empty(),"imported pose sampled");
    // The root moves in both clips. A new base crossfade
    // must start from the clean pose even if the controller drops its layers.
    Check(!modelAnimation.baseLocalNodeMatrices.empty(), "retained base pose");
    const float baseX = modelAnimation.baseLocalNodeMatrices[0][3].x;
    Near(baseX, 1.5f, "unlayered root");
    Check(modelAnimation.pose.localNodeMatrices[0][3].x > baseX, "visible additive root");
    // Test the base transition clock through the actual pose update system.
    f.controller->layers.clear(); f.controller->states[1].modelPath=f.modelPath;
    auto blend=Transition("Run",AnimatorConditionMode::TRIGGERED,{}); blend.duration=1;
    f.controller->states[0].transitions={blend}; a.SetTrigger("p"); f.Tick(0);
    Check(!modelAnimation.transitionLocalNodeMatrices.empty(), "base transition source");
    Near(modelAnimation.transitionLocalNodeMatrices[0][3].x, baseX, "exclude previous overlays");
    poses.Update(f.app.scene.GetRegistry(),.2f); Near(modelAnimation.transitionElapsed,.2f,"base model blend progresses");
    a.playing=false; f.Tick(.4f); poses.Update(f.app.scene.GetRegistry(),.4f);
    Near(modelAnimation.transitionElapsed,.2f,"base model blend paused");
    a.playing=true; f.Tick(.2f); poses.Update(f.app.scene.GetRegistry(),.2f);
    Near(modelAnimation.transitionElapsed,.4f,"base model blend resumes");
}
static void Feet()
{
    Fixture f;
    const auto path = (f.root/"biped.gltf").string();
    std::ofstream(path) << R"({"asset":{"version":"2.0"},"nodes":[
        {"name":"Pelvis","translation":[0,1,0],"children":[1,4]},
        {"translation":[-0.2,0,0],"children":[2]},
        {"translation":[0,-0.5,0.05],"children":[3]},
        {"name":"LeftEnd","translation":[0,-0.5,-0.05]},
        {"translation":[0.2,0,0],"children":[5]},
        {"translation":[0,-0.5,0.05],"children":[6]},
        {"name":"RightEnd","translation":[0,-0.5,-0.05]},
        {"name":"Left","translation":[-0.2,0,0]},
        {"name":"Right","translation":[0.2,0,0]}],
        "scenes":[{"nodes":[0,7,8]}],"scene":0})";
    ModelAsset model;
    Check(model.Load(path), "load biped");
    ModelAsset::Pose3D pose;
    model.ResetPose(pose);
    TerrainAsset slope;
    slope.size = Vector2(2);
    slope.cellSize = 1;
    slope.heights = {-.4f,0,.4f, -.4f,0,.4f, -.4f,0,.4f};
    FootPlacement rig;
    rig.pelvis = "Pelvis";
    rig.legs[0] = {"LeftEnd","Left"};
    rig.legs[1] = {"RightEnd","Right"};
    auto solve = [&]() { return rig.Apply(model, 1, pose, Matrix4(1), slope, Matrix4(1)); };
    rig.weight = 0;
    const auto original = pose.localNodeMatrices;
    Check(!solve() && pose.localNodeMatrices == original, "disabled placement preserves pose");
    rig.weight = 1;
    Check(solve(), "solve biped");
    auto point = [&](int i) { return Vector3(pose.globalNodeMatrices[i][3]); };
    Near(point(7).y, -.08f, "downhill foot");
    Near(point(8).y, .08f, "uphill foot");
    Near(glm::distance(point(7), point(3)), 0, "left ankle remains attached");
    Near(glm::distance(point(8), point(6)), 0, "right ankle remains attached");
    Near(glm::distance(point(4), point(5)), std::sqrt(.2525f), "thigh length");
    Near(glm::distance(point(5), point(6)), std::sqrt(.2525f), "shin length");
    Check(point(0).y < .94f, "pelvis dropped for downhill reach");
    Near(pose.globalNodeMatrices[8][1].x, -.4f/std::sqrt(1.16f), "sole follows slope normal");
    rig.model = -1;
    rig.legs[0].ankle = "Missing";
    const auto placed = pose.localNodeMatrices;
    Check(!solve() && pose.localNodeMatrices == placed, "missing marker preserves pose");
}

static void MachinesAndProgress()
{
    Fixture f;
    auto &states = f.controller->states;
    AnimatorState outer, inner;
    outer.name = "Movement"; outer.isMachine = true; outer.childEntry = "Ground";
    inner.name = "Ground"; inner.parentMachine = outer.name; inner.isMachine = true; inner.childEntry = "Idle";
    states[0].parentMachine = inner.name;
    AnimatorTransition exit; exit.toState = "Run"; exit.duration = .8f;
    exit.conditions = {{"Speed", AnimatorConditionMode::GREATER, AnimationValue::Float(2)}};
    outer.transitions.push_back(exit);
    states.push_back(outer); states.push_back(inner);
    f.controller->entryState = outer.name;
    const auto path = (f.root/"nested.animator").string();
    Check(f.controller->Save(path), "save nested");
    AnimatorControllerAsset loaded;
    Check(loaded.Load(path) && loaded.states[2].isMachine && loaded.states[3].parentMachine == "Movement" &&
        loaded.states[3].childEntry == "Idle", "round trip nested machines");
    auto &a = *f.animator;
    f.Tick(.5f);
    Check(a.currentState == "Idle", "enter recursively");
    Near(a.normalizedTime,.25f,"active state progress");
    a.SetFloat("Speed",3); f.Tick(0);
    Check(a.currentState == "Run" && a.transitionFrom == "Movement" && a.transitionTo == "Run" &&
        a.transitionIndex == 0, "inherited exit identifies graph edge");
    f.Tick(.2f); Near(a.transitionElapsed/a.transitionDuration,.25f,"transition progress");
    a.playing=false; f.Tick(1); Near(a.transitionElapsed,.2f,"paused transition progress");
    a.playing=true; f.Tick(1); Near(a.transitionElapsed,.8f,"progress capped");
    states[2].parentMachine = "Ground"; states[3].childEntry = "Movement";
    Check(!AnimatorMotion::Enter(*f.controller,&states[2]), "reject cyclic hierarchy");
    Check(RemoveAnimatorState(*f.controller,3) && states[0].parentMachine=="Movement","promote children on deletion");
}

static void BlendTree()
{
    Fixture f;
    auto &state=f.controller->states[0];
    state.modelPath=f.modelPath;
    state.blendParameter="Speed";
    state.motions={{1,1},{0,0},{1,0},{.5f,99}};
    const auto path=(f.root/"blend.animator").string();
    Check(f.controller->Save(path),"save tree");
    AnimatorControllerAsset loaded;
    Check(loaded.Load(path) && loaded.states[0].motions.size()==4 &&
          loaded.states[0].blendParameter=="Speed" && loaded.states[0].motions[0].animationIndex==1,"round trip tree");
    auto *base=AssetManager::GetModel(f.modelPath);
    Check(base!=nullptr,"load animation source");
    auto mix=AnimatorMotion::Evaluate(state,*base,{.25f,0});
    Check(mix[2].duplicate && !mix[3].valid,"duplicate and invalid thresholds");
    Near(mix[0].sample.weight,.25f,"interpolated weights");
    Near(AnimatorMotion::Evaluate(state,*base,{-2,0})[1].sample.weight,1,"clamp low");
    Near(AnimatorMotion::Evaluate(state,*base,{4,0})[0].sample.weight,1,"clamp high");
    f.owner.AddComponent<Model>()->modelId=AssetManager::LoadModel(f.modelPath);
    auto &animation=*f.owner.AddComponent<ModelAnimation>();
    f.animator->SetFloat("Speed",.25f);
    f.Tick(1);
    ModelAnimation3DSystem poses; poses.scene=&f.app.scene; poses.Ready();
    poses.Update(f.app.scene.GetRegistry(),0);
    Check(animation.poseInitialized && !animation.pose.localNodeMatrices.empty(),"sample blend tree");
    Near(animation.pose.localNodeMatrices[0][3].x,.75f,"blended x position");
    Near(animation.pose.localNodeMatrices[0][3].y,.5f,"blended y position");
    f.animator->SetFloat("Speed",1);
    f.Tick(0); poses.Update(f.app.scene.GetRegistry(),0);
    Near(animation.pose.localNodeMatrices[0][3].y,2,"update blend without time advancing");

    // Export a second file with a distinct animation and a third with the wrong root.
    std::ifstream in(f.modelPath);
    std::string json((std::istreambuf_iterator<char>(in)), {});
    const float externalKeys[] = {0,2, 0,0,0, 0,0,6, 0,0,0, 0,4,0};
    { std::ofstream out(f.root/"second.bin",std::ios::binary);
      out.write(reinterpret_cast<const char*>(externalKeys),sizeof(externalKeys)); }
    json.replace(json.find("motion.bin"),10,"second.bin");
    auto external=(f.root/"second.gltf").string(), bad=(f.root/"bad.gltf").string();
    std::ofstream(external)<<json;
    json.replace(json.find("Root"),4,"Unrelated");
    std::ofstream(bad)<<json;
    state.motions={{0,0},{1,0,external},{2,0,bad}};
    mix=AnimatorMotion::Evaluate(state,*base,{.5f,0});
    Check(!mix[2].compatible && !mix[2].valid,"reject mismatched skeleton");
    f.animator->SetFloat("Speed",.5f); f.Tick(0); poses.Update(f.app.scene.GetRegistry(),0);
    Near(animation.pose.localNodeMatrices[0][3].x,.5f,"primary model animation");
    Near(animation.pose.localNodeMatrices[0][3].z,1.5f,"external model animation");
    // The compatible root is index 1 in a file with an additional scene node.
    std::ifstream reorderedInput(external);
    std::string reordered((std::istreambuf_iterator<char>(reorderedInput)), {});
    reordered.insert(reordered.find(R"("nodes":[)")+9,R"({"name":"Other"},)");
    for (size_t pos = 0; (pos=reordered.find(R"("node":0)",pos))!=std::string::npos; ++pos)
        reordered[pos+7]='1';
    auto reorderedPath=(f.root/"reordered.gltf").string();
    std::ofstream(reorderedPath)<<reordered;
    state.motions={{0,0,reorderedPath}};
    f.Tick(0); poses.Update(f.app.scene.GetRegistry(),0);
    Near(animation.pose.localNodeMatrices[0][3].z,3,"remap external node by name");
    state.blendParameterY="Turn";
    state.motions={{0,0},{1,0,external},{0,1,"",1},{1,1,external,1}};
    Check(f.controller->Save(path) && loaded.Load(path),"save 2D motion set");
    Check(loaded.states[0].blendParameterY=="Turn" && loaded.states[0].motions[1].modelPath==external &&
        loaded.states[0].motions[3].thresholdY==1,"round trip axes and external clips");
    mix=AnimatorMotion::Evaluate(state,*base,{.5f,.5f});
    for (auto &r:mix) Near(r.sample.weight,.25f,"center weights");
    f.animator->SetFloat("Turn",.5f); f.Tick(0); poses.Update(f.app.scene.GetRegistry(),0);
    auto p=animation.pose.localNodeMatrices[0][3];
    Near(p.x,.25f,"2D x"); Near(p.y,1,"2D y"); Near(p.z,.75f,"2D z");
    f.animator->SetFloat("Turn",0); f.animator->SetFloat("Speed",1);
    f.Tick(0); poses.Update(f.app.scene.GetRegistry(),0);
    Near(animation.pose.localNodeMatrices[0][3].z,3,"external motion at full weight");
    f.animator->playing=false;
    state.motions={{0,0,bad}};
    f.Tick(0); poses.Update(f.app.scene.GetRegistry(),0);
    Near(animation.pose.localNodeMatrices[0][3].x,1,"invalid motions fall back to original clip");

}

static void Retargeting()
{
    Fixture f;
    // Two seconds of travel and a 90-degree arm swing on a Mixamo-style rig.
    const float data[] = {0, 2, 0, 0, 0, 2, 0, 0, 0, 0, 0, 1, 0, 0, .70710678f, .70710678f};
    {
        std::ofstream out(f.root / "rig.bin", std::ios::binary);
        out.write(reinterpret_cast<const char *>(data), sizeof(data));
    }
    auto write = [&](std::string name, std::string nodes, int arm) {
        auto path = (f.root / (name + ".gltf")).string();
        std::ofstream out(path);
        out << R"({"asset":{"version":"2.0"},"buffers":[{"uri":"rig.bin","byteLength":64}],
            "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":8},{"buffer":0,"byteOffset":8,"byteLength":24},{"buffer":0,"byteOffset":32,"byteLength":32}],
            "accessors":[{"bufferView":0,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[2]},
            {"bufferView":1,"componentType":5126,"count":2,"type":"VEC3"},{"bufferView":2,"componentType":5126,"count":2,"type":"VEC4"}],
            "nodes":)"
            << nodes << R"(,"scenes":[{"nodes":[0]}],"scene":0,
            "animations":[{"name":"Swing","samplers":[{"input":0,"output":1},{"input":0,"output":2}],
            "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}},{"sampler":1,"target":{"node":)"
            << arm << R"(,"path":"rotation"}}]}]})";
        return path;
    };
    auto src = write("source", R"([{"name":"mixamorig:Hips","children":[1]},
        {"name":"mixamorig:Spine","translation":[0,1,0],"children":[2,4]},
        {"name":"mixamorig:LeftArm","translation":[-1,0,0],"children":[3]},
        {"name":"mixamorig:LeftForeArm","translation":[-1,0,0]},
        {"name":"mixamorig:RightArm","translation":[1,0,0]}])",
                     2);
    // Reordered, double-size rig with an extra twist joint and a different arm rest rotation.
    auto dst = write("target", R"([{"name":"pelvis","children":[3]},
        {"name":"lowerarm_l","translation":[-1.5,0,0]},
        {"name":"upperarm_r","translation":[2,0,0]},
        {"name":"spine_01","translation":[0,2,0],"children":[2,5]},
        {"name":"twist_l","translation":[-0.5,0,0],"children":[1]},
        {"name":"upperarm_l","translation":[-2,0,0],"rotation":[0,0,0.70710678,0.70710678],"children":[4]}])",
                     5);
    auto *source = AssetManager::GetModel(src), *target = AssetManager::GetModel(dst);
    Check(source && target, "load retargeting fixtures");
    auto plan = AnimatorMotion::Match(*target, *source);
    Check(plan.compatible && plan.retarget && plan.mapped == 5 && plan.joints == 6,
          "map aliases and skip twist helper");
    Near(plan.motionScale, 2, "scale root movement by skeletal proportions");
    ModelAsset::Pose3D pose, rest;
    target->ResetPose(rest);
    Check(AnimatorMotion::SampleOnRig(*target, pose, *source, 0, 0, {}), "transfer rest pose");
    for (int i = 0; i < target->GetNodeCount(); ++i)
        for (int col = 0; col < 4; ++col)
            Near(glm::length(pose.globalNodeMatrices[i][col] - rest.globalNodeMatrices[i][col]), 0,
                 "preserve target rest pose");
    Check(AnimatorMotion::SampleOnRig(*target, pose, *source, 0, 1, {}), "sample retargeted clip");
    Near(pose.localNodeMatrices[0][3].x, 2, "scaled travel");
    Near(pose.localNodeMatrices[5][0].x, -.70710678f, "target rest plus arm swing");
    Near(pose.localNodeMatrices[5][0].y, .70710678f, "arm swing direction");
    Near(pose.localNodeMatrices[4][3].x, -.5f, "unmapped helper stays at rest");
    Near(pose.localNodeMatrices[1][3].x, -1.5f, "target forearm stays full length");
    Near(pose.localNodeMatrices[2][0].x, 1, "opposite arm unaffected");
    auto &state = f.controller->states[0];
    state.modelPath = dst;
    state.blendParameter = "Speed";
    state.motions = {{0, 0, src}};
    auto rows = AnimatorMotion::Evaluate(state, *target, {0, 0});
    Check(rows[0].valid && rows[0].rig.retarget, "editor recognizes retargeted motion");
    std::vector<AnimatorMotionSample> samples;
    AnimatorMotion::Samples(rows, .5f, samples);
    Check(AnimatorMotion::Sample(*target, pose, 0, 1, {}, samples), "blend tree retarget");
    Near(pose.localNodeMatrices[0][3].x, 2, "preview retargeted translation");
    auto id = AssetManager::LoadModel(dst);
    f.owner.AddComponent<Model>()->modelId = id;
    auto &animation = *f.owner.AddComponent<ModelAnimation>();
    ModelAnimation3DSystem poses;
    poses.scene = &f.app.scene;
    poses.Ready();
    f.Tick(1);
    poses.Update(f.app.scene.GetRegistry(), 0);
    Near(animation.pose.localNodeMatrices[5][0].x, -.70710678f, "runtime blend and preview agree");
    state.modelPath = src;
    state.blendParameter.clear();
    f.animator->Play("Idle", "", .5f, true);
    f.Tick(0);
    poses.Update(f.app.scene.GetRegistry(), 0);
    Check(animation.poseModelId == id && animation.pose.localNodeMatrices.size() == 6, "renderer owns target pose");
    Near(animation.pose.localNodeMatrices[0][3].x, 2, "single source retarget");
    Near(animation.pose.localNodeMatrices[5][0].x, -.70710678f, "single source target rotation");
    // Layer masks use target names, even when the clip comes from another skeleton.
    animation.animationTime = 0;
    ModelAnimation::LayerSample overlay;
    overlay.sourceModelId = AssetManager::LoadModel(src);
    overlay.animationTime = 1;
    overlay.maskRoots = {"upperarm_l"};
    animation.layers = {overlay};
    poses.Update(f.app.scene.GetRegistry(), 0);
    Near(animation.pose.localNodeMatrices[5][0].x, -.70710678f, "retarget before applying layer mask");
    Near(animation.pose.localNodeMatrices[0][3].x, 0, "masked layer keeps base travel");
    // Reloading either asset must invalidate the cached mapping.
    write("source", R"([{"name":"unrelated","children":[1]},{"name":"other"}])", 1);
    Check(AssetManager::ReloadModel(src) && !AnimatorMotion::Match(*target, *source).compatible,
          "reload invalidates rig match");
}

static void CreatureRigs()
{
    Fixture f;
    auto write = [&](bool target) {
        auto path = (f.root / (target ? "hound.gltf" : "cat.gltf")).string();
        std::ofstream out(path);
        out << R"({"asset":{"version":"2.0"},"scenes":[{"nodes":[0]}],"scene":0,
        "buffers":[{"uri":"motion.bin","byteLength":56}],
        "bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":8},{"buffer":0,"byteOffset":8,"byteLength":24}],
        "accessors":[{"bufferView":0,"componentType":5126,"count":2,"type":"SCALAR","min":[0],"max":[2]},
          {"bufferView":1,"componentType":5126,"count":2,"type":"VEC3"}],
        "animations":[{"name":"Travel","samplers":[{"input":0,"output":1}],
        "channels":[{"sampler":0,"target":{"node":0,"path":"translation"}}]}],
        "nodes":[{"name":")"
            << (target ? "Trunk" : "Body") << R"(","children":[1,4,7,10,13]})";
        for (int i = 0; i < 4; ++i)
        {
            int leg = target ? 3 - i : i;
            float size = target ? 1 : .5f;
            auto name = (target ? "joint" : "bone") + std::to_string(i);
            out << R"(,{"name":")" << name << R"(","translation":[)" << (leg % 2 ? size : -size) << "," << size << ","
                << (leg < 2 ? size : -size) << R"(],"children":[)" << i * 3 + 2 << "]}";
            out << R"(,{"name":")" << name << R"(_bend","translation":[0,)" << -.5f * size << "," << .3f * size
                << R"(],"children":[)" << i * 3 + 3 << "]}";
            out << R"(,{"name":")" << (target ? "Paw" : "Pad") << i << R"(","translation":[0,)" << -.5f * size << ","
                << -.3f * size << "]}";
        }
        out << R"(,{"name":")" << (target ? "Brush" : "Tail") << R"(","translation":[0,0,-1],"children":[14]},
          {"name":")"
            << (target ? "EndBrush" : "Tip") << R"(","translation":[0,0,-1]}]})";
        return path;
    };
    auto a = write(true), b = write(false);
    auto *target = AssetManager::GetModel(a), *source = AssetManager::GetModel(b);
    Check(target && source, "load creature rigs");
    auto &controller = *f.controller;
    auto match = AnimatorMotion::Match(*target, *source, &controller);
    auto map = AnimatorMotion::Mapping(*target, *source, &controller);
    Check(match.compatible && match.structural == 15 && map[1] == 10 && map[3] == 12 && map[13] == 13,
          "map four reordered limbs and tail without humanoid names");
    ModelAsset::Pose3D pose;
    Check(AnimatorMotion::SampleOnRig(*target, pose, *source, 0, .5f, {}, &controller), "sample quadruped");
    Near(pose.globalNodeMatrices[0][3].x, 1, "scale creature travel");
    controller.rigProfiles.push_back({a, b, {{"joint0", "bone0"}, {"Brush", ""}}});
    map = AnimatorMotion::Mapping(*target, *source, &controller);
    Check(map[1] == 1 && map[13] == -1 && map[14] == -1, "override branch and ignore tail");
    Check(AnimatorMotion::Match(*target, *source, &controller).compatible, "manual profile applied");
    controller.rigProfiles[0].overrides["joint1"] = "bone0";
    Check(AnimatorMotion::Match(*target, *source, &controller).conflict, "reject duplicate source overrides");
    controller.rigProfiles[0].overrides.erase("joint1");
    controller.contacts[a].feet["Paw0"] = false;
    controller.contacts[a].strength = .7f;
    auto path = (f.root / "creature.animator").string();
    AnimatorControllerAsset loaded;
    Check(controller.Save(path) && loaded.Load(path) && loaded.rigProfiles.size() == 1 &&
              loaded.rigProfiles[0].overrides == controller.rigProfiles[0].overrides &&
              loaded.contacts == controller.contacts,
          "persist joint overrides and feet");
    Check(AnimatorMotion::Mapping(*target, *source, &loaded)[1] == 1, "use reloaded mapping");
    Check(AnimatorMotion::Mapping(*target, *source, nullptr)[1] == 10, "do not leak overrides across controllers");

    AnimatorContacts history;
    AnimatorContactSettings settings;
    target->ResetPose(pose);
    auto planted = Vector3(pose.globalNodeMatrices[3][3]);
    AnimatorMotion::CorrectContacts(*target, pose, Matrix4(1), settings, history);
    Check(history.anchors.size() == 4, "detect four grounded paws");
    auto travel = glm::translate(Matrix4(1), Vector3(.08f, 0, 0));
    Check(AnimatorMotion::CorrectContacts(*target, pose, travel, settings, history),
          "counter sliding on moving entity");
    Near(glm::distance(Vector3(travel * pose.globalNodeMatrices[3][3]), planted), 0, "plant paw in world space");
    Near(glm::length(Vector3(pose.localNodeMatrices[2][3])), std::sqrt(.34f), "preserve leg length");
    target->ResetPose(pose);
    auto lift = pose.localNodeMatrices;
    lift[1][3].y += .2f;
    target->BlendPoseFromLocalMatrices(pose, lift, 0);
    AnimatorMotion::CorrectContacts(*target, pose, travel, settings, history);
    Check(!history.anchors[3].planted, "release on lift");
    Near(pose.globalNodeMatrices[3][3].y, .2f, "swing stays unmodified");
    target->ResetPose(pose);
    settings.feet["Paw0"] = false;
    AnimatorMotion::CorrectContacts(*target, pose, travel, settings, history);
    Check(!history.anchors.contains(3), "disable individual foot");
    settings.enabled = false;
    Check(!AnimatorMotion::CorrectContacts(*target, pose, travel, settings, history) && history.anchors.empty(),
          "turn correction off");
}

int main()
{
    try { PublicAPI(); Playback(); ConditionsAndTransitions(); Layers(); Feet(); MachinesAndProgress(); BlendTree(); Retargeting(); CreatureRigs(); }
    catch(const std::exception& e) { std::cerr<<e.what()<<'\n'; return 1; }
    std::cout<<"Animator API, playback, conditions, transitions and layer runtime passed\n";
}
