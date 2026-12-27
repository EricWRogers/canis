#include "../src/ShaderGraphLinks.hpp"
#include "../src/ShaderGraphTiming.hpp"
#include <Canis/ShaderGraph.hpp>
#include "../src/ShaderGraphEditing.hpp"
#include "../src/ShaderGraphPreparation.hpp"
#include <future>
#include <Canis/AssetManager.hpp>
#include <Canis/Yaml.hpp>
#include <SDL3/SDL.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs=std::filesystem;
using namespace Canis;
void Check(bool value,const char* message) { if(!value)throw std::runtime_error(message); }
int main() {
    SDL_Init(0);
    auto folder=fs::temp_directory_path()/("canis-graph-test-"+std::to_string(SDL_GetTicksNS()));
    fs::create_directories(folder);
    try {
        auto path=(folder/"toon.shadergraph").string();
        ShaderGraphDocument graph;
        auto bands=CreateShaderGraphProperty(ShaderGraphPropertyType::FLOAT,1,"Bands");bands.floatValue=4;
        graph.properties.push_back(bands);
        auto property=CreateShaderGraphNode("Property",1,{0,0});property.propertyId=1;
        auto lighting=CreateShaderGraphNode("ToonLighting",2,{300,0});lighting.inputB={1,"value"};
        auto preview=CreateShaderGraphNode("Preview",3,{600,0});preview.inputA={2,"value"};
        graph.nodes={property,lighting,preview};graph.outputColor={2,"value"};graph.nextNodeId=4;graph.nextPropertyId=2;
        Check(SaveShaderGraphDocument(path,graph),"save failed");
        ShaderGraphDocument loaded;Check(LoadShaderGraphDocument(path,loaded),"load failed");
        Check(loaded.nodes[1].inputB.nodeId==1,"connection did not round trip");
        Check(loaded.nextNodeId==4 && loaded.nextPropertyId==2,"loading advanced serialized IDs");
        {
            auto ramp = CreateShaderGraphNode("ColorRamp", 1, {});
            Check(GetShaderGraphNodeInputPins(ramp).size() == 3 &&
                  std::string(GetShaderGraphNodeOutputPins(ramp).front().name) == "color", "ramp pins");
            ramp.vec3Value = {.1f, .35f, .9f};
            ramp.colorValue = {.5f, .625f, 1.25f, 1.f};
            ramp.inputT = {2, "value"};
            ShaderGraphDocument study;
            study.nodes = {ramp, CreateShaderGraphNode("Float", 2, {})};
            study.outputColor = {1, "color"};
            auto file = (folder / "ramp.shadergraph").string();
            Check(SaveShaderGraphDocument(file, study) && LoadShaderGraphDocument(file, study), "ramp storage");
            std::string vert, frag;
            BuildShaderGraphSources(study, vert, frag);
            Check(frag.find("smoothstep(0.1000, 0.3500") != std::string::npos &&
                  frag.find("smoothstep(0.3500, 0.9000") != std::string::npos &&
                  frag.find("0.6250, 1.2500") != std::string::npos, "smooth HDR stop round trip");
            study.nodes[0].floatValue = 0;
            BuildShaderGraphSources(study, vert, frag);
            Check(frag.find(" / 0.2500") != std::string::npos, "linear ramp width");
            study.nodes[0].vec3Value.y = .1f;
            bool invalid = false;
            try { BuildShaderGraphSources(study, vert, frag); }
            catch (const std::exception &) { invalid = true; }
            Check(invalid, "coincident ramp stops");
        }
        {
            auto paint = MakeDefaultShaderGraphDocument();
            paint.nodes[0] = CreateShaderGraphNode("PaintedBase",1,{});
            std::string vs, fs;
            BuildShaderGraphSources(paint, vs, fs);
            Check(fs.find("texture(base, fragmentUV)") != std::string::npos &&
                  fs.find("uniform bool sgBindPaint") != std::string::npos, "painted material input");
            paint.vertexPosition = paint.outputColor;
            bool invalid = false;
            try { BuildShaderGraphSources(paint, vs, fs); }
            catch (const std::exception &) { invalid = true; }
            Check(invalid, "fragment-only Painted Base was applied to geometry");
        }
        {
            ShaderGraphDocument stack;
            stack.nodes = {CreateShaderGraphNode("Float", 1, {20, 0}),
                           CreateShaderGraphNode("Add", 2, {20, 120}),
                           CreateShaderGraphNode("Float", 3, {20, 210}),
                           CreateShaderGraphNode("Float", 4, {260, 120})};
            GraphEditing::History before;
            before.remember(stack);
            stack.nodes[0].previewExpanded = true;
            auto measure = [](const auto &node) { return Vector2(180, node.previewExpanded ? 240 : 60); };
            GraphEditing::makePreviewRoom(stack, {1}, measure);
            Check(stack.nodes[0].position.y == 0 && stack.nodes[1].position.y == 264 &&
                  stack.nodes[2].position.y == 348 && stack.nodes[3].position.y == 120,
                  "preview moved its anchor, covered a lower node or displaced another column");
            Check(before.restore(stack,false) && !stack.nodes[0].previewExpanded &&
                  stack.nodes[2].position.y == 210, "preview and spacing should undo together");
            stack.nodes[0].previewExpanded = true;
            Check(GraphEditing::arrange(stack, [&](const auto &node) { return measure(node).y; }) &&
                  stack.nodes[1].position.y - stack.nodes[0].position.y == 304, "layout ignored preview height");

            auto draft=loaded;
            GraphEditing::History history;
            history.remember(draft);
            auto nodes=GraphEditing::copy(draft,{1,2});
            auto ids=GraphEditing::paste(draft,nodes,{32,48});
            Check(ids==GraphEditing::Selection{4,5} && draft.nodes.back().inputB.nodeId==4,
                  "duplicated links did not follow copied nodes");
            Check(draft.nodes[3].propertyId==1 && draft.outputColor.nodeId==2,"copy changed existing graph bindings");
            Check(history.restore(draft,false) && draft.nodes.size()==3,"undo failed");
            Check(history.restore(draft,true) && draft.nodes.size()==5,"redo failed");
            Check(GraphEditing::arrange(draft) && draft.nodes[1].position.x>draft.nodes[0].position.x,"layout order");
            history.remember(draft);
            Check(history.redo.empty(),"branch must clear redo");
            auto cycle=CreateShaderGraphNode("Add",6,{81,93});
            cycle.inputA={6,"value"};draft.nodes.push_back(cycle);
            Check(!GraphEditing::arrange(draft) && draft.nodes.back().position.x==81,"cycle changed layout");
            auto emptyPath=(folder/"empty.shadergraph").string();
            ShaderGraphDocument empty;
            Check(SaveShaderGraphDocument(emptyPath,empty)&&LoadShaderGraphDocument(emptyPath,empty)&&empty.nodes.empty(),
                  "an empty graph gained default nodes on reload");
            std::ofstream(emptyPath)<<"invalid: true\n";
            Check(!LoadShaderGraphDocument(emptyPath,empty),"missing node list was accepted");
        }
        std::string vertex,fragment,error;
        BuildShaderGraphSources(loaded,vertex,fragment);
        Check(fragment.find("sgToonLighting(normalize(fragmentNormal), sgp_Bands_1)")!=std::string::npos,"lighting graph not compiled");
        Check(fragment.find("directionalShadowMap")!=std::string::npos,"shadow support missing");
        Check(GenerateShaderGraphAssets(path,loaded,&error),error.c_str());
        auto meta=YAML::LoadFile(path+".meta");auto uuid=meta["UUID"].as<uint64_t>();
        Check(meta["ShaderGraph"]["fragmentSource"].as<std::string>()==fragment,"metadata GLSL differs");
        Check(!fs::exists(GetShaderGraphGeneratedVertexPath(path)) && !fs::exists(GetShaderGraphGeneratedFragmentPath(path)),"loose shaders exported");
        auto material=YAML::LoadFile(GetShaderGraphGeneratedMaterialPath(path));
        Check(material["shader"]["path"].as<std::string>()==path,"material does not reference graph");
        material.remove("uniforms");
        auto defaults=ResolveShaderGraphMaterial(material);
        Check(defaults["uniforms"]["sgp_Bands_1"]["value"].as<float>()==4,"graph default missing");
        material["uniforms"]["sgp_Bands_1"]["type"]="float";
        material["uniforms"]["sgp_Bands_1"]["value"]=7;
        Check(ResolveShaderGraphMaterial(material)["uniforms"]["sgp_Bands_1"]["value"].as<float>()==7,"material override overwritten");
        {
            auto edited = loaded;
            auto &parameter = edited.properties.front();
            parameter.category = "Surface";
            parameter.tooltip = "Lighting bands";
            parameter.ranged = true;
            parameter.minimum = 2;
            parameter.maximum = 8;
            parameter.exposed = false;
            auto &n = edited.nodes.front();
            n.previewExpanded = true;
            n.group = "Shading";
            n.groupColor = Vector3(.2f,.3f,.4f);
            Check(SaveShaderGraphDocument(path,edited) && LoadShaderGraphDocument(path,edited),"metadata round trip");
            const auto &p = edited.properties.front();
            Check(p.category == "Surface" && p.tooltip == "Lighting bands" && p.ranged && p.minimum == 2 &&
                  p.maximum == 8 && !p.exposed, "parameter settings missing");
            Check(edited.nodes.front().previewExpanded && edited.nodes.front().group == "Shading" &&
                  edited.nodes.front().groupColor.y == .3f, "preview or group settings lost");
            Check(ResolveShaderGraphMaterial(material)["uniforms"]["sgp_Bands_1"]["value"].as<float>() == 4,
                  "internal property accepted override");
            auto route = CreateShaderGraphNode("Reroute",edited.nextNodeId++,{150,20});
            route.inputA = edited.nodes[1].inputB;
            edited.nodes[1].inputB = {route.id,"value"};
            edited.nodes.push_back(route);
            auto output = std::async(std::launch::async, PrepareGraphSources, path, edited).get();
            Check(output.vertex == vertex && output.fragment == fragment,"reroute changed generated source");
            auto branch = GraphEditing::previewBranch(edited);
            Check(branch.nodes.size() == 3 && branch.properties.size() == 1,"preview included disconnected nodes");
            auto part = GraphEditing::extract(edited,{1,4});
            auto inserted = GraphEditing::insert(edited,part,{400,500});
            Check(inserted.size()==2 && edited.nodes.back().inputA.nodeId == 5 &&
                  edited.nodes[4].propertyId == 2 && edited.properties.back().category == "Surface",
                  "subgraph IDs, wires or defaults collided");
            Check(!GraphEditing::extract(edited,{2}).nodes.front().inputB.IsValid(),"external wire retained");
            Check(SaveShaderGraphDocument(path,loaded),"restore fixture");
        }
        AssetManager::GetMetaFile(path)->Save();
        Check(YAML::LoadFile(path+".meta")["ShaderGraph"]["fragmentSource"].as<std::string>()==fragment,"metadata refresh removed GLSL");
        auto soft=loaded;
        auto softness=CreateShaderGraphNode("Float",4,{0,300});softness.floatValue=1;
        soft.nodes.push_back(softness);soft.nextNodeId=5;
        Check(GetShaderGraphNodeInputPins(soft.nodes[1]).size()==3,"point softness pin missing");
        Check(SetShaderGraphNodeInputLink(soft.nodes[1],"pointSoftness",{4,"value"}),"softness link rejected");
        Check(GetShaderGraphNodeInputLink(soft.nodes[1],"pointSoftness").nodeId==4,"softness link unreadable");
        Check(SaveShaderGraphDocument(path,soft),"soft lighting save failed");
        Check(LoadShaderGraphDocument(path,soft),"soft lighting load failed");
        Check(soft.nodes[1].inputT.nodeId==4,"softness did not round trip");
        std::string softVertex,softFragment;
        BuildShaderGraphSources(soft,softVertex,softFragment);
        Check(softFragment.find("sgp_Bands_1, 1.0000)")!=std::string::npos,"soft lighting input not compiled");
        Check(softFragment.find("clamp(pointSoftness,0.0,1.0)")!=std::string::npos,"softness not clamped");
        Check(fragment.find("return sgToonLighting(normal,bands,0.0);")!=std::string::npos,"legacy lighting changed");
        loaded.nodes[1].floatValue=6;loaded.nodes[1].inputB={};
        Check(GenerateShaderGraphAssets(path,loaded,&error),error.c_str());
        Check(YAML::LoadFile(path+".meta")["UUID"].as<uint64_t>()==uuid,"graph identity changed");
        loaded.vertexPosition={2,"value"};
        Check(!GenerateShaderGraphAssets(path,loaded,&error) && error.find("fragment stage")!=std::string::npos,"invalid stage not rejected");
        loaded.vertexPosition={};
        loaded.nodes[1].type="Fresnel";BuildShaderGraphSources(loaded,vertex,fragment);
        Check(fragment.find("normalize(cameraPosition - fragmentWorldPos)")!=std::string::npos,"Fresnel missing");
        loaded.nodes[1].type="Posterize";BuildShaderGraphSources(loaded,vertex,fragment);
        Check(fragment.find("floor((0.5)")!=std::string::npos,"posterization missing");

        ShaderGraphDocument gloss;
        auto power = CreateShaderGraphNode("Float", 1, {0, 0});
        power.floatValue = 28.0f;
        auto specular = CreateShaderGraphNode("SpecularLighting", 2, {300, 0});
        Check(SetShaderGraphNodeInputLink(specular, "b", {1, "value"}), "Specular power link rejected");
        gloss.nodes = {power, specular};
        gloss.nextNodeId = 3;
        gloss.outputColor = {2, "color"};
        Check(SaveShaderGraphDocument(path, gloss) && LoadShaderGraphDocument(path, gloss),
            "Specular graph round trip failed");
        Check(GetShaderGraphNodeOutputPins(gloss.nodes[1])[0].type == ShaderGraphValueType::VEC4,
            "Specular output must carry zero alpha for additive blending");
        BuildShaderGraphSources(gloss, vertex, fragment);
        Check(fragment.find("vec4(sgSpecularLighting(normalize(fragmentNormal), 28.0000), 0.0)") != std::string::npos,
            "Specular highlight power or alpha was lost in compilation");
        {
            auto mixed = gloss;
            mixed.nodes.push_back(CreateShaderGraphNode("ToonLighting", 3, {300, 200}));
            auto sum = CreateShaderGraphNode("Add", 4, {600, 100});
            sum.inputA = {2, "color"};
            sum.inputB = {3, "value"};
            mixed.nodes.push_back(sum);
            mixed.outputColor = {4, "value"};
            BuildShaderGraphSources(mixed, vertex, fragment);
            Check(fragment.find("sgMeshShadow = sgSampleShadow(") != std::string::npos,
                  "Diffuse and specular mesh lighting duplicated shadow filtering");
            mixed.nodes[2].inputA = {1, "value"};
            BuildShaderGraphSources(mixed, vertex, fragment);
            Check(fragment.find("sgMeshShadow") == std::string::npos &&
                  fragment.find("return sgSampleShadow(n, l)") != std::string::npos,
                  "A custom normal incorrectly reused the mesh shadow bias");
        }
        gloss.vertexPosition = {2, "color"};
        Check(!GenerateShaderGraphAssets(path, gloss, &error) && error.find("fragment stage") != std::string::npos,
            "Specular lighting was allowed in the vertex stage");

        auto reflection = CreateShaderGraphNode("ProbeReflection", 2, {300, 0});
        Check(GetShaderGraphNodeInputPins(reflection).size() == 3, "Probe controls are missing");
        Check(SetShaderGraphNodeInputLink(reflection, "t", {1, "value"}), "Probe reflectance link rejected");
        power.floatValue = 0.22f;
        gloss.nodes = {power, reflection};
        gloss.vertexPosition = {};
        Check(SaveShaderGraphDocument(path, gloss) && LoadShaderGraphDocument(path, gloss),
            "Probe reflection graph round trip failed");
        BuildShaderGraphSources(gloss, vertex, fragment);
        Check(fragment.find("[CANIS PROBE LIGHTING]") != std::string::npos &&
              fragment.find("vec3(clamp(0.2200, 0.0, 1.0)), 0.0), 0.0)") != std::string::npos,
            "Probe reflection was not compiled as an additive color using the linked reflectance");
        gloss.vertexNormal = {2, "color"};
        Check(!GenerateShaderGraphAssets(path, gloss, &error) && error.find("fragment stage") != std::string::npos,
            "Probe reflection was allowed in the vertex stage");

        ShaderGraphDocument portal;
        auto local=CreateShaderGraphNode("LocalPosition",1,{0,0});
        auto length=CreateShaderGraphNode("Length",2,{200,0});length.inputA={1,"position"};
        auto screen=CreateShaderGraphNode("ScreenUV",3,{0,200});
        auto scene=CreateShaderGraphNode("SceneColor",4,{200,200});scene.inputUV={3,"uv"};
        auto depth=CreateShaderGraphNode("SceneDepthDifference",5,{0,400});
        auto divide=CreateShaderGraphNode("Divide",6,{200,400});divide.inputA={5,"value"};divide.inputB={2,"value"};
        auto saturate=CreateShaderGraphNode("Saturate",7,{400,400});saturate.inputA={6,"value"};
        auto inverse=CreateShaderGraphNode("OneMinus",8,{600,400});inverse.inputA={7,"value"};
        auto step=CreateShaderGraphNode("Step",9,{800,400});step.inputA={2,"value"};step.inputB={8,"value"};
        portal.nodes={local,length,screen,scene,depth,divide,saturate,inverse,step};
        portal.nextNodeId=10;portal.outputColor={4,"color"};portal.outputAlpha={9,"value"};
        Check(SaveShaderGraphDocument(path,portal),"portal graph save failed");
        Check(LoadShaderGraphDocument(path,portal),"portal graph load failed");
        BuildShaderGraphSources(portal,vertex,fragment);
        Check(vertex.find("fragmentLocalPos = sgPosition")!=std::string::npos,"local position varying missing");
        Check(fragment.find("sgSceneColor(sgScreenUV())")!=std::string::npos,"scene color link missing");
        Check(fragment.find("if (!softDepthAvailable) return 10000.0")!=std::string::npos,"safe depth fallback missing");
        Check(fragment.find("step(length(fragmentLocalPos)")!=std::string::npos,"reveal mask missing");
        Check(GenerateShaderGraphAssets(path,portal,&error),error.c_str());
        portal.vertexPosition={4,"color"};
        Check(!GenerateShaderGraphAssets(path,portal,&error) && error.find("fragment stage")!=std::string::npos,"scene sample allowed in vertex stage");
        ShaderGraphDocument bird;
        auto bp=CreateShaderGraphNode("LocalPosition",1,{0,0});
        auto axis=CreateShaderGraphNode("Vector3",2,{0,200});axis.vec3Value={1,0,0};
        auto dot=CreateShaderGraphNode("Dot",3,{200,0});dot.inputA={1,"position"};dot.inputB={2,"value"};
        auto lift=CreateShaderGraphNode("Vector3",4,{200,200});lift.vec3Value={0,1,0};
        auto multiply=CreateShaderGraphNode("Multiply",5,{400,0});multiply.inputA={3,"value"};multiply.inputB={4,"value"};
        auto add=CreateShaderGraphNode("Add",6,{600,0});add.inputA={1,"position"};add.inputB={5,"value"};
        auto world=CreateShaderGraphNode("ObjectToWorldPosition",7,{800,0});world.inputA={6,"value"};
        bird.nodes={bp,axis,dot,lift,multiply,add,world};bird.nextNodeId=8;bird.vertexPosition={7,"value"};
        Check(GetShaderGraphNodeOutputPins(dot)[0].type==ShaderGraphValueType::FLOAT,"Dot output must be scalar");
        Check(GetShaderGraphNodeInputPins(world)[0].type==ShaderGraphValueType::VEC3,"Local-to-world input must be a position");
        Check(SaveShaderGraphDocument(path,bird)&&LoadShaderGraphDocument(path,bird),"Bird coordinate graph round trip failed");
        BuildShaderGraphSources(bird,vertex,fragment);
        Check(vertex.find("dot(sgPosition, vec3(1.0000, 0.0000, 0.0000))")!=std::string::npos,"Wing span extraction missing");
        Check(vertex.find("(sgModel * vec4((sgPosition +")!=std::string::npos,"Local wing deformation did not use per-instance model matrix");
        Check(GenerateShaderGraphAssets(path,bird,&error),error.c_str());
        bird.vertexPosition={};bird.outputColor={7,"value"};
        Check(!GenerateShaderGraphAssets(path,bird,&error)&&error.find("vertex stage")!=std::string::npos,"Object-to-world vertex input allowed in fragment stage");
        {
            const auto cwd = fs::current_path();
            fs::current_path(folder);
            const std::string part = "assets/Unit.shadergraph";
            const std::string nested = "assets/Nested.shadergraph";
            ShaderGraphDocument source;
            source.properties = {CreateShaderGraphProperty(ShaderGraphPropertyType::FLOAT,7,"Gain"),
                                 CreateShaderGraphProperty(ShaderGraphPropertyType::FLOAT,8,"Offset")};
            source.properties[0].floatValue = .125f;
            auto input = CreateShaderGraphNode("Property",1,{0,0});
            input.propertyId = 7;
            source.nodes={input}; source.nextNodeId=2; source.outputColor={1,"value"};
            Check(SaveShaderGraphDocument(part,source),"save subgraph");
            auto call = CreateShaderGraphNode("Subgraph",1,{1,2});
            call.subgraphPath=part;
            call.subgraphInputs=GraphLinks::inputs(source);
            ShaderGraphDocument parent;
            parent.nodes={call}; parent.outputColor={1,"value"};parent.nextNodeId=2;
            Check(SaveShaderGraphDocument(nested,parent)&&LoadShaderGraphDocument(nested,parent),"link round trip");
            Check(parent.nodes.front().subgraphPath==part && parent.nodes.front().subgraphInputs[0]==7,"lost source or binding");
            BuildShaderGraphSources(parent,vertex,fragment);
            Check(fragment.find("0.1250")!=std::string::npos,"unwired input lost default");
            source.properties[0].floatValue = .375f;
            std::swap(source.properties[0],source.properties[1]);
            Check(SaveShaderGraphDocument(part,source),"edit source");
            BuildShaderGraphSources(parent,vertex,fragment);
            Check(fragment.find("0.3750")!=std::string::npos,"parent retained stale default");
            auto overrideNode=CreateShaderGraphNode("Float",2,{0,0}); overrideNode.floatValue=.875f;
            parent.nodes.push_back(overrideNode);parent.nextNodeId=3;
            parent.nodes[0].inputA={2,"value"};
            auto rebound = parent.nodes.front();
            GraphLinks::refreshInputs(rebound,source);
            Check(!rebound.inputA.IsValid() && rebound.inputB.nodeId==2,"pin refresh swapped parameter values");
            auto second=call; second.id=3;
            auto sum=CreateShaderGraphNode("Add",4,{0,0});sum.inputA={1,"value"};sum.inputB={3,"value"};
            parent.nodes.push_back(second);parent.nodes.push_back(sum);parent.nextNodeId=5;parent.outputColor={4,"value"};
            BuildShaderGraphSources(parent,vertex,fragment);
            Check(fragment.find("0.8750")!=std::string::npos && fragment.find("0.3750")!=std::string::npos,
                  "multiple calls collided or reorder changed pin binding");
            Check(SaveShaderGraphDocument(nested,parent),"save nested");
            ShaderGraphDocument outer;
            call.subgraphPath=nested;call.subgraphInputs={-1,-1,-1,-1};
            outer.nodes={call};outer.nextNodeId=2;outer.outputColor={1,"value"};
            ShaderGraphDocument flat;
            GraphLinks::Dependencies deps;
            GraphLinks::resolve(outer,flat,&deps);
            Check(deps.size()==2 && flat.nodes.size()==7,"nested dependency expansion");
            outer.properties = source.properties; // Keep input 7 valid so resolution reaches the cycle.
            Check(SaveShaderGraphDocument(part,outer),"create dependency cycle");
            Check(!GenerateShaderGraphAssets(nested,parent,&error) && error.find("Circular")!=std::string::npos,
                  "circular dependency accepted");
            fs::remove(part);
            Check(!GenerateShaderGraphAssets(nested,parent,&error) && error.find(part)!=std::string::npos,
                  "missing source ignored");
            parent.nodes[0].subgraphPath="assets/../outside.shadergraph";
            Check(!GenerateShaderGraphAssets(nested,parent,&error) && error.find("assets/")!=std::string::npos,
                  "out-of-project link accepted");
            fs::current_path(cwd);
        }
        {
            GraphTiming::Samples samples;
            samples.add(10);samples.add(30);
            Check(samples.median()==20,"even GPU median");
            for(int i=1;i<=15;++i) samples.add(i);
            Check(samples.count==15 && samples.median()==8,"rolling GPU median");
            samples.add(10000);
            Check(samples.median()==9,"outlier skewed preview timings");
        }
        fs::remove_all(folder);SDL_Quit();
        std::cout<<"Shader graph links, metadata, material overrides, nodes and stage validation passed\n";
        return 0;
    } catch(const std::exception& error) { std::cerr<<error.what()<<"\n";SDL_Quit();return 1; }
}
