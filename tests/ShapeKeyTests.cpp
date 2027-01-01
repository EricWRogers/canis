// Shape keys: reading them, sampling and blending their weights, and the same picture from the GPU and CPU paths.
#include <Canis/Asset.hpp>
#include <Canis/AssetManager.hpp>
#include <Canis/Components.hpp>
#include <Canis/ECS/Systems/ModelAnimation3DSystem.hpp>
#include <Canis/OpenGL.hpp>
#include <Canis/RenderMetrics.hpp>
#include <Canis/Scene.hpp>
#include <Canis/Shader.hpp>
#include <Canis/Window.hpp>
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <glm/gtc/matrix_transform.hpp>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace Canis;
static void Check(bool ok, const char *message) { if (!ok) throw std::runtime_error(message); }
static void Near(float a, float b, const char *message, float by = 1e-4f)
{
    if (!(std::abs(a - b) <= by)) throw std::runtime_error(std::string(message) + ": " + std::to_string(a) + " not " + std::to_string(b));
}

constexpr int Side = 25, Points = Side * Side;

// A sheet on two bones. "lift" raises the middle and is written in full, "lean" only turns normals of one corner and
// is sparse, "rest" has no data at all, "wide" is sparse and moves the right edge.
struct Fixture
{
    std::string binary, views, accessors;
    int viewCount = 0, accessorCount = 0;

    int View(const void *data, size_t bytes)
    {
        while (binary.size() % 4) binary.push_back(0);
        views += (viewCount ? "," : "") + ("{\"buffer\":0,\"byteOffset\":" + std::to_string(binary.size()) +
                 ",\"byteLength\":" + std::to_string(bytes) + "}");
        binary.append(static_cast<const char *>(data), bytes);
        return viewCount++;
    }
    int Accessor(const std::string &text)
    {
        accessors += (accessorCount ? "," : "") + text;
        return accessorCount++;
    }
    int Floats(const std::vector<float> &values, const std::string &type, int components, const std::string &more = "")
    {
        return Accessor("{\"bufferView\":" + std::to_string(View(values.data(), values.size() * 4)) +
                        ",\"componentType\":5126,\"count\":" + std::to_string(values.size() / components) +
                        ",\"type\":\"" + type + "\"" + more + "}");
    }
    int Sparse(const std::vector<uint32_t> &ids, const std::vector<float> &values)
    {
        const int at = View(ids.data(), ids.size() * 4), with = View(values.data(), values.size() * 4);
        return Accessor("{\"componentType\":5126,\"count\":" + std::to_string(Points) + ",\"type\":\"VEC3\",\"sparse\":{\"count\":" +
                        std::to_string(ids.size()) + ",\"indices\":{\"bufferView\":" + std::to_string(at) +
                        ",\"componentType\":5125},\"values\":{\"bufferView\":" + std::to_string(with) + "}}}");
    }
};

static float Bump(int i)
{
    const float x = (i % Side) / float(Side - 1) * 2 - 1, y = (i / Side) / float(Side - 1) * 2 - 1;
    return std::max(0.f, 1 - 2 * (x * x + y * y));
}

static void WriteFixture(const std::filesystem::path &path, bool keys)
{
    Fixture f;
    std::vector<float> positions, normals, joints, weights, lift, liftNormals, uvs;
    std::vector<uint32_t> indices, corner, edge;
    std::vector<float> lean, wide;
    for (int i = 0; i < Points; ++i)
    {
        const float x = (i % Side) / float(Side - 1), y = (i / Side) / float(Side - 1);
        positions.insert(positions.end(), {x - .5f, y - .5f, 0});
        normals.insert(normals.end(), {0, 0, 1});
        uvs.insert(uvs.end(), {x, y});
        joints.insert(joints.end(), {0, 1, 0, 0});
        weights.insert(weights.end(), {1 - y, y, 0, 0});
        const float b = Bump(i);
        lift.insert(lift.end(), {0, .1f * b, .3f * b});
        liftNormals.insert(liftNormals.end(), {b > 0 ? .8f * (x - .5f) : 0, b > 0 ? .8f * (y - .5f) : 0, 0});
        if (i % Side < 6 && i / Side < 6) { corner.push_back(i); lean.insert(lean.end(), {.7f, 0, -.2f}); }
        if (i % Side == Side - 1) { edge.push_back(i); wide.insert(wide.end(), {.25f, 0, 0}); }
        if (i % Side < Side - 1 && i / Side < Side - 1)
            for (int k : {0, 1, Side, 1, Side + 1, Side}) indices.push_back(i + k);
    }
    const int position = f.Floats(positions, "VEC3", 3, ",\"min\":[-0.5,-0.5,0],\"max\":[0.5,0.5,0]");
    const int normal = f.Floats(normals, "VEC3", 3), uv = f.Floats(uvs, "VEC2", 2);
    const int joint = f.Floats(joints, "VEC4", 4), weight = f.Floats(weights, "VEC4", 4);
    const int index = f.Accessor("{\"bufferView\":" + std::to_string(f.View(indices.data(), indices.size() * 4)) +
                                 ",\"componentType\":5125,\"count\":" + std::to_string(indices.size()) + ",\"type\":\"SCALAR\"}");
    // Seen from further away: two triangles, then one in a corner, then nothing.
    const auto list = [&](const std::vector<uint32_t> &v) {
        return std::to_string(f.Accessor("{\"bufferView\":" + std::to_string(f.View(v.data(), v.size() * 4)) +
                                         ",\"componentType\":5125,\"count\":" + std::to_string(v.size()) + ",\"type\":\"SCALAR\"}"));
    };
    const std::string details = ",\"extras\":{\"canisDetails\":[{\"error\":0.01,\"indices\":" +
        list({0, Side - 1, Points - Side, Side - 1, Points - 1, Points - Side}) + "},{\"error\":0.05,\"indices\":" + list({0, 1, Side}) +
        "},{\"error\":0.2}]}";
    std::string targets, weightText, names;
    if (keys)
    {
        const auto s = [](int i) { return std::to_string(i); };
        const int zero = f.Accessor("{\"componentType\":5126,\"count\":" + s(Points) + ",\"type\":\"VEC3\"}");
        targets = ",\"targets\":[{\"POSITION\":" + s(f.Floats(lift, "VEC3", 3)) + ",\"NORMAL\":" + s(f.Floats(liftNormals, "VEC3", 3)) +
                  "},{\"POSITION\":" + s(zero) + ",\"NORMAL\":" + s(f.Sparse(corner, lean)) + "},{\"POSITION\":" + s(zero) +
                  ",\"NORMAL\":" + s(zero) + "},{\"POSITION\":" + s(f.Sparse(edge, wide)) + "}]";
        weightText = ",\"weights\":[0,0,0,0.25]";
        names = ",\"extras\":{\"targetNames\":[\"lift\",\"lean\",\"rest\",\"wide\"]}";
    }
    const int times = f.Floats({0, 1, 2}, "SCALAR", 1, ",\"min\":[0],\"max\":[2]");
    const int linear = f.Floats({0, 0, 0, 0, 1, .5f, 1, 0, 0, 1, 0, 1}, "SCALAR", 1);
    // In-tangents, values, out-tangents of every key.
    const int cubic = f.Floats({0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0,
                                0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0}, "SCALAR", 1);
    const int bend = f.Floats({0, 0, 0, 1, 0, 0, std::sin(.3f), std::cos(.3f), 0, 0, 0, 1}, "VEC4", 4);
    const std::string t = std::to_string(times);
    std::string animations;
    auto clip = [&](const std::string &name, const std::string &sampler, int node, const std::string &pathName) {
        animations += (animations.empty() ? "" : ",") + ("{\"name\":\"" + name + "\",\"samplers\":[{\"input\":" + t + "," + sampler +
                      "}],\"channels\":[{\"sampler\":0,\"target\":{\"node\":" + std::to_string(node) + ",\"path\":\"" + pathName + "\"}}]}");
    };
    if (keys)
    {
        clip("linear", "\"output\":" + std::to_string(linear), 2, "weights");
        clip("step", "\"interpolation\":\"STEP\",\"output\":" + std::to_string(linear), 2, "weights");
        clip("cubic", "\"interpolation\":\"CUBICSPLINE\",\"output\":" + std::to_string(cubic), 2, "weights");
    }
    clip("bend", "\"output\":" + std::to_string(bend), 1, "rotation");
    const std::string mesh = "{\"primitives\":[{\"attributes\":{\"POSITION\":" + std::to_string(position) + ",\"NORMAL\":" + std::to_string(normal) +
        ",\"TEXCOORD_0\":" + std::to_string(uv);
    const std::string rest = "},\"indices\":" + std::to_string(index) + targets + (keys ? details : "") + "}]" + weightText + names + "}";
    std::ofstream file(path);
    file << "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[0,2,3]}],"
         << "\"nodes\":[{\"name\":\"Root\",\"children\":[1]},{\"name\":\"Tip\"},{\"name\":\"Sheet\",\"mesh\":0,\"skin\":0},"
         << "{\"name\":\"Stiff\",\"mesh\":1,\"translation\":[0.9,0,0],\"scale\":[0.5,0.5,0.5]}],"
         << "\"skins\":[{\"joints\":[0,1]}],\"meshes\":["
         << mesh << ",\"JOINTS_0\":" << joint << ",\"WEIGHTS_0\":" << weight << rest << "," << mesh << rest << "],"
         << "\"buffers\":[{\"uri\":\"" << path.stem().string() << ".bin\",\"byteLength\":" << f.binary.size() << "}],\"bufferViews\":[" << f.views << "],\"accessors\":["
         << f.accessors << "],\"animations\":[" << animations << "]}";
    std::ofstream bin(path.parent_path() / (path.stem().string() + ".bin"), std::ios::binary);
    bin.write(f.binary.data(), std::streamsize(f.binary.size()));
}

static void Weights(ModelAsset &model)
{
    Check(model.GetShapeKeyCount() == 8, "Two meshes with four keys each");
    Check(model.FindShapeKey("wide") == 3 && model.FindShapeKey("none") == -1, "Names of the keys");
    ModelAsset::Pose3D pose;
    model.ResetPose(pose);
    Near(pose.shapeWeights[3], .25f, "Weights of the mesh are the rest pose");
    model.UpdateAnimation(pose, 0, .5f);
    Near(pose.shapeWeights[0], .5f, "Linear weights");
    Near(pose.shapeWeights[1], .25f, "Linear weights of the second key");
    Near(pose.shapeWeights[7], .25f, "Another mesh keeps its rest weights");
    model.UpdateAnimation(pose, 1, 1.9f);
    Near(pose.shapeWeights[0], 1, "Step holds the earlier key");
    model.UpdateAnimation(pose, 1, 2.f);
    Near(pose.shapeWeights[1], 1, "The end of the clip is its last key");
    // Hermite from 0 with out-tangent 1 to 1 with in-tangent 0, halfway.
    model.UpdateAnimation(pose, 2, .5f);
    Near(pose.shapeWeights[0], .625f, "Cubic weights");
    model.UpdateAnimation(pose, 3, 1);
    Near(pose.shapeWeights[0], 0, "A clip without weights returns to rest");

    // Blending and layers.
    ModelAsset::Pose3D other;
    model.UpdateAnimation(pose, 0, 1);
    model.UpdateAnimation(other, 0, 0);
    const auto matrices = other.localNodeMatrices;
    model.BlendPoseFromLocalMatrices(pose, matrices, .25f, &other.shapeWeights);
    Near(pose.shapeWeights[0], .25f, "Crossfade of weights");
    model.BlendPoseFromLocalMatrices(pose, matrices, 0);
    Near(pose.shapeWeights[0], .25f, "A skeleton pose without weights keeps the face");
    model.UpdateAnimation(other, 0, 1);
    model.BlendPoseLayer(pose, matrices, 1, {"Tip"}, {}, {}, false, &other.shapeWeights);
    Near(pose.shapeWeights[0], .25f, "A masked layer leaves the shape alone");
    model.BlendPoseLayer(pose, matrices, .5f, {}, {}, {}, false, &other.shapeWeights);
    Near(pose.shapeWeights[0], .625f, "A layer blends towards its weights");
    model.BlendPoseLayer(pose, matrices, .5f, {"Sheet"}, {}, {}, true, &other.shapeWeights);
    Near(pose.shapeWeights[0], 1.125f, "An additive layer adds the change from rest");
    Check(model.SetShapeKey(pose, "lift", .3f) && !model.SetShapeKey(pose, "none", 1), "Setting by name");
    Near(pose.shapeWeights[4], .3f, "Every mesh with that key follows");
    Check(!model.SetShapeKey(pose, "lift", NAN), "A weight must be a number");
    Near(pose.shapeWeights[0], .3f, "A bad weight changes nothing");
}

static void Storage(const ModelAsset &model)
{
    const auto &shapes = *model.BindPrimitives()[0].shapes;
    Check(shapes.keys.size() == 4, "Every key has its place");
    Check(shapes.keys[1].vertices.size() == 36 && shapes.keys[1].positions.empty(), "A normal key stores no positions");
    Check(shapes.keys[2].vertices.empty(), "An empty key stores nothing");
    Check(shapes.keys[3].vertices.size() == Side, "Only moving points are stored");
    Check(shapes.keys[0].vertices.size() < Points, "Still points of a full key are dropped");
    Near(shapes.keys[3].reach, .25f, "Reach");

    ModelAsset::Pose3D pose;
    model.ResetPose(pose);
    model.SetShapeKey(pose, "wide", 0);
    Check(!model.PoseShapes(pose, 0) && !model.PoseShapes(pose, 1), "Nothing is added up at rest");
    model.SetShapeKey(pose, "rest", 1);
    Check(!model.PoseShapes(pose, 0) || model.PoseShapes(pose, 0)->reach == 0, "An empty key moves nothing");
    model.UpdateAnimation(pose, 0, 1);
    const auto first = model.PoseShapes(pose, 0), stiff = model.PoseShapes(pose, 1);
    Check(first && stiff, "Active keys have offsets");
    model.UpdateAnimation(pose, 0, 1);
    Check(model.PoseShapes(pose, 0) == first, "Held weights were added up again");
    auto copy = pose;
    model.UpdateAnimation(copy, 0, .5f);
    Check(model.PoseShapes(copy, 0) != first && model.PoseShapes(pose, 0) == first, "A copied pose changed the original");
    Check(model.PoseShapes(copy, 1) == stiff, "A mesh whose weights did not change was added up again");
    const auto &middle = first->offsets[Points / 2 - first->first];
    Near(middle.position[2], .3f, "Offset of the middle");
}

static void Bounds(const ModelAsset &model)
{
    Vector3 low, high, exactLow, exactHigh, clipLow, clipHigh;
    Check(model.GetAnimationBounds(clipLow, clipHigh), "Bounds of all clips");
    for (int clip = 0; clip < model.GetAnimationCount(); ++clip)
        for (int tick = 0; tick <= 40; ++tick)
        {
            ModelAsset::Pose3D pose;
            model.UpdateAnimation(pose, clip, tick / 20.f);
            // One node each: the skinned sheet by its bones, the stiff one exactly.
            for (int node : {2, 3})
            {
                Check(model.GetPoseVisibilityBounds(pose, low, high, node) && model.GetPoseBounds(pose, exactLow, exactHigh, node), "Bounds of a pose");
                Check(glm::all(glm::lessThanEqual(low, exactLow + 1e-4f)) && glm::all(glm::greaterThanEqual(high, exactHigh - 1e-4f)),
                      "A shape key left its visibility bounds");
                Check(glm::all(glm::lessThanEqual(clipLow, exactLow)) && glm::all(glm::greaterThanEqual(clipHigh, exactHigh)),
                      "A shape key left the bounds of its clips");
            }
        }
    ModelAsset::Pose3D pose;
    model.ResetPose(pose);
    model.SetShapeKey(pose, "lift", 1);
    Check(model.GetPoseBounds(pose, exactLow, exactHigh, 2), "Bounds with a raised sheet");
    Near(exactHigh.z, .31f, "The raised sheet is in its bounds", .002f);
    std::vector<ModelAsset::PrimitiveBuild3D> parts;
    Check(model.ExportInspectionPrimitives(parts, &pose) && parts.size() == 2, "Picking geometry");
    Near(parts[0].vertices[Points / 2].position.z, .3f, "Picking sees the skinned shape");
    Near(parts[1].vertices[Points / 2].position.z, .15f, "Picking sees the stiff shape under its node");
    Near(glm::length(parts[1].vertices[Points / 2 + 5].normal), 1, "Normals stay unit length");
}

static void Pictures(ModelAsset &model, ModelAsset &plain)
{
    const std::string body = "layout(location=0)in vec3 p;layout(location=1)in vec3 normal;uniform mat4 M;uniform mat4 VP;out vec3 N;";
    const std::string fragment = "[OPENGL VERSION]\nin vec3 N;out vec4 color;void main(){color=vec4(normalize(N)*.5+.5,1);}";
    Shader cpu, gpu;
    cpu.CompileSource("[OPENGL VERSION]\n" + body + "void main(){N=mat3(M)*normal;gl_Position=VP*M*vec4(p,1);}", fragment, "shape CPU");
    gpu.CompileSource("[OPENGL VERSION]\n[CANIS SKINNING]\n" + body +
        "void main(){vec3 v=p,n=normal;CanisSkin(v,n);N=mat3(M)*n;gl_Position=VP*M*vec4(v,1);}", fragment, "shape GPU");
    cpu.Link();
    gpu.Link();
    const auto view = glm::perspective(.7f, 4.f / 3, .1f, 10.f) * glm::lookAt(Vector3(.9f, -.7f, 2.2f), Vector3(.35f, .05f, 0), Vector3(0, 1, 0));
    auto draw = [&](Shader &shader, ModelAsset &asset, const ModelAsset::Pose3D &pose) {
        shader.Use();
        RenderMetrics::BeginFrame();
        glViewport(0, 0, 320, 240);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDisable(GL_CULL_FACE);
        glDisable(GL_BLEND);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        shader.SetMat4("VP", view);
        asset.Draw(shader, Matrix4(1), &pose);
        std::vector<unsigned char> pixels(320 * 240 * 4);
        glReadPixels(0, 0, 320, 240, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        RenderMetrics::EndSubmit();
        RenderMetrics::EndPresent();
        return pixels;
    };
    auto different = [](const auto &a, const auto &b) {
        size_t count = 0;
        for (size_t i = 0; i < a.size(); i += 4)
        {
            bool off = false;
            for (int c = 0; c < 3; ++c) off |= std::abs(int(a[i + c]) - int(b[i + c])) > 2;
            count += off;
        }
        return count;
    };
    ModelAsset::Pose3D rest, still;
    model.ResetPose(rest);
    model.SetShapeKey(rest, "wide", 0);
    plain.ResetPose(still);
    const auto flat = draw(gpu, plain, still);
    const auto plainUpload = RenderMetrics::Latest().skinUploadBytes;
    Check(draw(gpu, model, rest) == flat && RenderMetrics::Latest().skinUploadBytes == plainUpload,
          "Keys at zero changed the picture or sent more than a model without keys");
    for (int tick = 0; tick <= 8; ++tick)
    {
        ModelAsset::Pose3D pose;
        model.UpdateAnimation(pose, 0, tick / 4.f);
        // Bend and shape together.
        ModelAsset::Pose3D bent;
        model.UpdateAnimation(bent, 3, tick / 4.f);
        model.BlendPoseFromLocalMatrices(pose, bent.localNodeMatrices, 0);
        model.SetShapeKey(pose, "lean", .5f);
        const auto reference = draw(cpu, model, pose);
        Check(different(draw(gpu, model, pose), reference) <= 12, "The GPU and CPU draw another shape");
        Check(different(reference, flat) > 300, "The shape does not show");
        draw(gpu, model, pose);
        Check(RenderMetrics::Latest().skinUploadBytes == 0, "A held shape was sent again");
    }
    Check(glGetError() == GL_NO_ERROR, "Shape keys caused an OpenGL error");
}

static void Details(ModelAsset &model, ModelAsset &plain)
{
    const auto &part = model.BindPrimitives()[0];
    Check(model.HasDetails() && part.details.size() == 3 && !plain.HasDetails(), "Lists for a distance");
    Check(part.indices.size() == (Side - 1) * (Side - 1) * 6 && part.detailIndices.size() == 9, "They stay apart from the full list");
    Check(part.details[1].first == part.indices.size() + 6 && part.details[1].vertices == Side + 1, "Their place in the buffer");
    ModelAsset::Pose3D pose;
    model.UpdateAnimation(pose, 0, 1);
    Check(!ModelAsset::PoseDetail(&pose, part) && !ModelAsset::PoseDetail(nullptr, part), "A new pose has full detail");
    const auto full = model.PoseShapes(pose, 0);
    model.UseDetail(pose, .02f);
    Check(ModelAsset::PoseDetail(&pose, part) == &part.details[0], "The coarsest list within the error");
    Check(ModelAsset::PoseDetail(&pose, part, 3) == &part.details[1], "A shadow may use a coarser one");
    model.UseDetail(pose, .021f);
    Near(pose.detailError, .02f, "A small step away changes nothing");
    model.UseDetail(pose, .019f);
    Near(pose.detailError, .019f, "A step closer counts at once");
    Check(model.PoseShapes(pose, 0) == full, "Held keys were added up again for another distance");
    // The middle is .3 high, so .001 of the weight moves it by a third of a millimetre. .1 is a change to see.
    model.SetShapeKey(pose, "lift", .999f);
    Check(model.PoseShapes(pose, 0) == full, "A change far below a pixel was sent");
    model.SetShapeKey(pose, "lift", .9f);
    const auto moved = model.PoseShapes(pose, 0);
    Check(moved != full, "A change that shows was dropped");
    model.UseDetail(pose, .06f);
    model.SetShapeKey(pose, "lift", .3f);
    const auto few = model.PoseShapes(pose, 0);
    Check(!few || few->first + few->offsets.size() <= Side + 1, "Points of no triangle were added up");
    std::vector<ModelAsset::PrimitiveBuild3D> parts;
    ModelAsset::Pose3D near;
    model.UpdateAnimation(near, 0, 1);
    model.SetShapeKey(near, "lift", .3f);
    Check(model.ExportInspectionPrimitives(parts, &pose), "Picking geometry");
    std::vector<ModelAsset::PrimitiveBuild3D> exact;
    Check(model.ExportInspectionPrimitives(exact, &near), "Picking geometry");
    Near(parts[0].vertices[Points / 2].position.z, exact[0].vertices[Points / 2].position.z, "Picking does not go by the view");
    model.UseDetail(pose, 0);
    const auto back = model.PoseShapes(pose, 0), reference = model.PoseShapes(near, 0);
    Check(back->offsets.size() == reference->offsets.size() &&
          !std::memcmp(back->offsets.data(), reference->offsets.data(), back->offsets.size() * sizeof(back->offsets[0])),
          "Up close the shape is exact again");

    // What is drawn. The sheet at rest is flat, so two triangles look the same.
    glUseProgram(0); // the last shader is gone by now, and linking puts back whatever was in use
    Shader shader;
    shader.CompileSource("[OPENGL VERSION]\n[CANIS SKINNING]\nlayout(location=0)in vec3 p;layout(location=1)in vec3 normal;uniform mat4 M;"
                         "void main(){vec3 v=p,n=normal;CanisSkin(v,n);gl_Position=vec4((M*vec4(v,1)).xy*1.5,0,1);}",
                         "[OPENGL VERSION]\nout vec4 color;void main(){color=vec4(1);}", "detail");
    shader.Link();
    auto lit = [&](float error) {
        ModelAsset::Pose3D rest;
        model.ResetPose(rest);
        model.SetShapeKey(rest, "wide", 0);
        model.UseDetail(rest, error);
        shader.Use();
        glViewport(0, 0, 320, 240);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        model.Draw(shader, Matrix4(1), &rest, -1, Color(1), nullptr, 2);
        std::vector<unsigned char> pixels(320 * 240 * 4);
        glReadPixels(0, 0, 320, 240, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
        size_t count = 0;
        for (size_t i = 0; i < pixels.size(); i += 4) count += pixels[i] > 0;
        return count;
    };
    const auto all = lit(0);
    Check(all > 10000 && lit(.01f) == all, "Two triangles do not cover the sheet");
    Check(lit(.05f) > 0 && lit(.05f) < all / 100, "The corner alone");
    Check(lit(.3f) == 0, "Too small to see, and still drawn");
    Check(glGetError() == GL_NO_ERROR, "Details caused an OpenGL error");
}

static void Component(const std::filesystem::path &path)
{
    Scene scene;
    const int id = AssetManager::LoadModel(path.string());
    auto entity = scene.CreateEntity("Sheet");
    entity.AddComponent<Transform>();
    entity.AddComponent<Model>()->modelId = id;
    auto &animation = *entity.AddComponent<ModelAnimation>();
    animation.playAnimation = false;
    ModelAnimation3DSystem system;
    system.Update(scene.GetRegistry(), 1.f / 60);
    Near(animation.pose.shapeWeights[0], 0, "Clip at rest");
    animation.SetShapeKey("lift", .7f);
    system.Update(scene.GetRegistry(), 1.f / 60);
    Near(animation.pose.shapeWeights[0], .7f, "The game sets a key while the clip stands still");
    const auto revision = animation.pose.skinRevision;
    animation.SetShapeKey("lift", .7f);
    system.Update(scene.GetRegistry(), 1.f / 60);
    Check(animation.pose.skinRevision == revision, "The same weight again cost work");
    animation.animationTime = 1;
    system.Update(scene.GetRegistry(), 1.f / 60);
    Near(animation.pose.shapeWeights[0], .7f, "The game's weight wins over the clip");
    Near(animation.pose.shapeWeights[1], .5f, "Other keys follow the clip");
    animation.externalLocalNodeMatrices = animation.pose.localNodeMatrices;
    animation.SetShapeKey("lift", .2f);
    system.Update(scene.GetRegistry(), 1.f / 60);
    Near(animation.pose.shapeWeights[0], .2f, "Shape keys work on a ragdoll");
    animation.externalLocalNodeMatrices.clear();
    animation.ClearShapeKeys();
    system.Update(scene.GetRegistry(), 1.f / 60);
    Near(animation.pose.shapeWeights[0], 1, "Back to the clip");
}

// A lock of hair keeps its strand role and the way across it in the alpha of its vertices, and people are lit as skin by default.
static void People(const std::filesystem::path &root)
{
    Fixture f;
    const int position = f.Floats({0, 0, 0, .01f, 0, 0, 0, 1, 0, .01f, 1, 0}, "VEC3", 3, ",\"min\":[0,0,0],\"max\":[0.01,1,0]");
    const int normal = f.Floats({0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1}, "VEC3", 3);
    const int groom = f.Floats({0, 0, 4, 1, 0, 4, 0, 1, 1, 1, 1, 1}, "VEC3", 3);
    const std::vector<uint32_t> indices{0, 1, 2, 1, 3, 2};
    const int index = f.Accessor("{\"bufferView\":" + std::to_string(f.View(indices.data(), indices.size() * 4)) +
                                 ",\"componentType\":5125,\"count\":6,\"type\":\"SCALAR\"}");
    const auto part = [&](int material) {
        return "{\"attributes\":{\"POSITION\":" + std::to_string(position) + ",\"NORMAL\":" + std::to_string(normal) +
               ",\"_CANIS_GROOM\":" + std::to_string(groom) + "},\"indices\":" + std::to_string(index) +
               ",\"material\":" + std::to_string(material) + "}";
    };
    std::ofstream(root / "hair.bin", std::ios::binary) << f.binary;
    std::ofstream(root / "hair.gltf") << "{\"asset\":{\"version\":\"2.0\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"mesh\":0}],"
        "\"materials\":[{\"name\":\"human_hair\"},{\"name\":\"wood\"}],\"meshes\":[{\"primitives\":[" << part(0) << "," << part(1) <<
        "]}],\"buffers\":[{\"uri\":\"hair.bin\",\"byteLength\":" << f.binary.size() << "}],\"bufferViews\":[" << f.views <<
        "],\"accessors\":[" << f.accessors << "]}";
    ModelAsset model;
    Check(model.Load((root / "hair.gltf").string()), "Loading hair");
    const auto &parts = model.BindPrimitives();
    Check(parts.size() == 2 && parts[0].groom && !parts[1].groom, "Only hair is a groom");
    const float expected[] = {4, 4.5f, 1, 1};
    for (int i = 0; i < 4; ++i)
    {
        Near(parts[0].bindVertices[i].color.a, expected[i], "The role of a strand");
        Near(parts[0].skinnedVertices[i].color.a, expected[i], "The role of a strand, in the buffer that is drawn");
        Near(parts[1].bindVertices[i].color.a, 1, "The alpha of anything else");
    }
    model.Free();
    std::filesystem::remove(root / "hair.gltf");
    std::filesystem::remove(root / "hair.bin");

    Material material;
    Check(Material::SkinOf(nullptr).x > .7f && Material::SkinOf(&material) == Material::SkinOf(nullptr), "People are lit as skin by default");
    material.skin = Vector4(0);
    Check(Material::SkinOf(&material).x == 0, "Skin can be switched off");
    material.skin = Vector4(-1, 0, 0, 0);
    material.materialId = 3;
    Check(Material::SkinOf(&material).x == 0, "A replaced surface is not skin");
}

int main(int, char **)
try
{
    Window window("Shape key tests", 320, 240, true);
    Check(SDL_GL_GetCurrentContext(), "OpenGL context");
    const auto root = std::filesystem::temp_directory_path() / ("canis-shape-keys-" + std::to_string(SDL_GetTicksNS()));
    std::filesystem::create_directories(root);
    WriteFixture(root / "shapes.gltf", true);
    WriteFixture(root / "plain.gltf", false);
    ModelAsset model, plain;
    Check(model.Load((root / "shapes.gltf").string()) && plain.Load((root / "plain.gltf").string()), "Loading");
    Check(!plain.GetShapeKeyCount() && !plain.BindPrimitives()[0].shapes, "A model without keys stores something for them");
    Weights(model);
    Storage(model);
    Bounds(model);
    Pictures(model, plain);
    Details(model, plain);
    Component(root / "shapes.gltf");
    People(root);
    model.Free();
    plain.Free();
    for (const char *name : {"shapes.gltf", "shapes.bin", "plain.gltf", "plain.bin"}) std::filesystem::remove(root / name);
    std::filesystem::remove(root);
    std::cout << "Shape keys passed: storage, curves, blending, bounds, picking, GPU and CPU pictures, distance detail, hair and skin\n";
    return 0;
}
catch (const std::exception &e)
{
    std::cerr << e.what() << '\n';
    return 1;
}
