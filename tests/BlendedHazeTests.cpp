// Things that write no depth in front of a sky on one side and a far sea on the other. The distance fog pass
// must not cut them along that line: each has the haze of its own distance, on both sides.
#include <Canis/Asset.hpp>
#include <Canis/Canis.hpp>
#include <Canis/External/tinygltf/json.hpp>
#include <Canis/OpenGL.hpp>
#include <Canis/PostProcessPipeline.hpp>
#include <Canis/Shader.hpp>
#include <Canis/VfxGraph.hpp>
#include <Canis/Window.hpp>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <vector>

using namespace Canis;
static void check(bool ok, const std::string &message) { if (!ok) throw std::runtime_error(message); }

int main(int, char **arguments)
{
    try
    {
        SetEditorRuntimeEnabled(false);
        constexpr int w = 192, h = 96;
        Window window("Blended haze tests", w, h, true);
        const auto shaders = std::filesystem::path(arguments[1]) / "assets/shaders";
        const auto fixture = std::filesystem::temp_directory_path() / "canis-blended-haze-test.postprocess";
        const std::string haze = "- shader: {path: " + (shaders / "postprocess_distance_fog").string() + "}\n  settings:\n    fogClearDistance: 100\n"
            "    fogDensity: 0.001\n    fogHeight: 5000\n    fogHeightFalloff: 0.001\n    fogMaxOpacity: 0.95\n    fogColor: [0.6, 0.7, 0.8]\n    distanceBlurStrength: 0\n";
        const std::string bloom = "- shader: {path: " + (shaders / "postprocess_bloom").string() + "}\n";
        const auto load = [&](const std::string &passes) {
            std::ofstream(fixture) << "passes:\n" << passes;
            auto asset = std::make_unique<PostProcessAsset>();
            check(asset->Load(fixture.string()), "The passes failed to load");
            return asset;
        };
        const auto hazed = load(haze), late = load(bloom + haze), none = load(bloom);

        RenderTarget scene;
        EnsureRenderTarget(scene, w, h);
        const Matrix4 projection = glm::perspective(glm::radians(50.f), float(w) / h, 1.f, 9000.f);
        const Matrix4 view = glm::lookAt(Vector3(0, 50, 0), Vector3(0, 50, -1), Vector3(0, 1, 0));
        const Vector3 fog(.6f, .7f, .8f), eye(0, 50, 0);
        using Draw = std::function<void(const DistanceHaze &)>;
        // Sky on the left and sea 5000 metres away on the right, or the other way round. Both have the colour of
        // the haze, so the line between them cannot be seen, and nothing else may show it either.
        const auto render = [&](const PostProcessAsset &post, bool swapped, bool after, const Draw &draw) {
            glBindFramebuffer(GL_FRAMEBUFFER, scene.framebuffer);
            glViewport(0, 0, w, h);
            glDepthMask(GL_TRUE);
            glEnable(GL_SCISSOR_TEST);
            const Vector4 far = projection * Vector4(0, 0, -5000, 1);
            for (int side = 0; side < 2; ++side)
            {
                glScissor(side * w / 2, 0, w / 2, h);
                glClearColor(fog.r, fog.g, fog.b, 1);
                glClearDepth((side == 1) != swapped ? far.z / far.w * .5 + .5 : 1.);
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            }
            glDisable(GL_SCISSOR_TEST);
            glClearDepth(1);
            PostProcessEnvironment environment;
            DistanceHaze own;
            if (after) environment.firstPass = ApplyPostProcessBeforeBlending(post, projection, view, environment, w, h, own);
            glEnable(GL_DEPTH_TEST), glDepthMask(GL_FALSE), glEnable(GL_BLEND), glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            draw(own);
            const auto result = ApplyPostProcessChain(&post, scene.framebuffer, scene.colorTexture, scene.depthTexture, w, h, projection, nullptr, view, environment);
            std::vector<float> out(w * h * 4);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, result.framebuffer);
            glReadPixels(0, 0, w, h, GL_RGBA, GL_FLOAT, out.data());
            check(glGetError() == GL_NO_ERROR, "OpenGL error");
            return out;
        };
        const auto apart = [&](const std::vector<float> &a, const std::vector<float> &b) {
            float most = 0;
            for (size_t i = 0; i < a.size(); ++i)
                if (i % 4 < 3) most = std::max(most, std::abs(a[i] - b[i]));
            return most;
        };
        const auto compare = [&](const std::string &name, const Draw &draw) {
            const auto a = render(*hazed, false, true, draw), b = render(*hazed, true, true, draw);
            std::vector<float> plain(a.size());
            for (size_t i = 0; i < plain.size(); ++i) plain[i] = i % 4 == 3 ? 1 : fog[int(i % 4)];
            const float line = apart(a, b), seen = apart(a, plain);
            const float old = apart(render(*hazed, false, false, draw), render(*hazed, true, false, draw));
            std::cout << name << ": sky against sea " << line << ", with the haze last " << old << ", seen " << seen << '\n';
            check(seen > .1f, name + " cannot be seen");
            check(line < .004f, name + " is not the same before the sky and the sea");
            check(old > .1f, name + " does not test the haze of what lies behind");
        };

        // One pane 500 metres away, with a shader of a game.
        Shader pane;
        pane.CompileSource("[OPENGL VERSION]\nuniform mat4 P;uniform mat4 V;\nvoid main(){vec2 c=vec2(gl_VertexID&1,gl_VertexID>>1)*2.-1.;gl_Position=P*V*vec4(c*120.+vec2(0,50),-500,1);}\n",
                           "[OPENGL VERSION]\nout vec4 result; // out vec4 other;\nvoid main() { result = vec4(.9, .2, .1, .75); }\n", "pane");
        pane.Link();
        GLuint empty = 0;
        glGenVertexArrays(1, &empty);
        const Draw drawPane = [&](const DistanceHaze &own) {
            Shader *shader = own ? pane.HazedVariant() : &pane;
            check(shader, "The shader has no hazed variant");
            shader->Use();
            shader->SetMat4("P", projection), shader->SetMat4("V", view);
            if (own) shader->SetDistanceHaze(own, projection, view, Vector4(0, 0, w, h));
            glBindVertexArray(empty);
            glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
            glBindVertexArray(0);
            shader->UnUse();
        };
        compare("Pane", drawPane);
        const auto shown = render(*hazed, false, true, drawPane);
        const float hidden = 1 - std::exp(-.001f * 400);
        for (int x : {w / 2 - 6, w / 2 + 5})
            for (int c = 0; c < 3; ++c)
            {
                const float own = glm::mix(Vector3(.9f, .2f, .1f), fog, hidden)[c];
                check(std::abs(shown[size_t((h / 2 * w + x) * 4 + c)] - glm::mix(fog[c], own, .75f)) < .01f, "The pane has not the haze of its distance, once");
            }

        // Without the pass, and with bloom before it, everything stays in the order it had.
        DistanceHaze own;
        glBindFramebuffer(GL_FRAMEBUFFER, scene.framebuffer);
        check(!ApplyPostProcessBeforeBlending(*none, projection, view, {}, w, h, own) && !own, "Passes ran early without a haze");
        check(!ApplyPostProcessBeforeBlending(*late, projection, view, {}, w, h, own) && !own, "Bloom would miss blended things");

        // Smoke, from its program and from its emitters.
        std::ifstream file(arguments[2]);
        auto graph = nlohmann::json::parse(file);
        for (const bool program : {true, false})
        {
            if (!program) graph.erase("program");
            VfxSystem smoke;
            smoke.Load(graph.dump());
            const Matrix4 model = glm::scale(glm::translate(Matrix4(1), Vector3(0, 40, -600)), Vector3(program ? 90 : 60));
            smoke.SetTransform(model);
            for (int i = 0; i < 30; ++i) smoke.Advance(1 / 60.f);
            compare(program ? "Smoke" : "Old smoke", [&](const DistanceHaze &own) {
                VfxLighting light;
                light.fog = own;
                smoke.Draw(projection, view, model, light);
            });
        }
        std::filesystem::remove(fixture);
        glDeleteVertexArrays(1, &empty);
        DestroyRenderTarget(scene);
        std::cout << "Blended haze passed\n";
    }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
