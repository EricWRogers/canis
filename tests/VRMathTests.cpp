#include <Canis/VR/VRMath.hpp>
#include <Canis/VR/Interaction.hpp>
#include <Canis/VR/Foveation.hpp>
#include <Canis/DirectionalShadowFit.hpp>
#include <cstdlib>
#include <iostream>
using namespace Canis;
using namespace Canis::VR;
void Require(bool value, const char* message) { if (!value) { std::cerr << message << '\n'; std::exit(1); } }
bool Near(float a, float b) { return std::abs(a-b) < 0.0001f; }
int main()
{
    auto projection = Projection(-0.7f, 0.9f, -0.6f, 0.8f, 0.05f, 100.0f);
    auto ndc = [&](Vector3 p) { auto clip = projection * Vector4(p, 1); return Vector3(clip) / clip.w; };
    Require(Near(ndc({0, 0, -0.05f}).z, -1), "Near plane must map to OpenGL -1");
    Require(Near(ndc({0, 0, -100}).z, 1), "Far plane must map to OpenGL +1");
    Require(Near(ndc({std::tan(-0.7f)*2, 0, -2}).x, -1), "Asymmetric left edge");
    Require(Near(ndc({std::tan(0.9f)*2, 0, -2}).x, 1), "Asymmetric right edge");
    bool rejected = false;
    try { Projection(-1, 1, -1, 1, 0, 10); } catch (const std::invalid_argument&) { rejected = true; }
    Require(rejected, "Invalid clip planes rejected");
    Pose p{{0.032f, 1.65f, -1}, {1,0,0,0}, true};
    auto origin = glm::translate(Matrix4(1), Vector3(4,0,2)) * glm::rotate(Matrix4(1), PI/2, Vector3(0,1,0));
    auto world = TransformPose(origin, p);
    Require(Near(world.position.x, 3) && Near(world.position.z, 1.968f), "World origin rotates and translates tracking space");
    Require(Near(world.position.y, 1.65f), "Origin preserves floor height");
    auto view = glm::inverse(origin * PoseMatrix(p));
    auto eye = view * Vector4(world.position, 1);
    Require(glm::length(Vector3(eye)) < 0.0001f, "View transforms world eye to zero");
    p.valid = false; Require(!TransformPose(origin, p).valid, "Invalid poses stay invalid");
    SnapTurn turn;
    Require(Near(turn.Update(1, true), -PI/6), "Initial snap");
    Require(turn.Update(1, true) == 0 && turn.Update(0.5f, true) == 0, "No repeated snap while held");
    turn.Update(0, true); Require(turn.Update(-1, true) > 0, "Neutral rearms");
    turn.Update(0, false); Require(turn.Update(1, true) == 0, "Focus regain requires neutral");
    GrabOwnership grabs;
    Require(grabs.Update(0, 1, true, 42), "Left hand acquires object");
    Require(!grabs.Update(1, 1, true, 42), "Right hand cannot steal held object");
    grabs.Update(0, 0.5f, true, {}); Require(grabs.Held(0) == 42, "Grip hysteresis retains object");
    grabs.Update(0, 1, false, {}); Require(!grabs.Held(0), "Tracking loss releases object");
    Require(!grabs.Update(0, 1, true, 42), "Tracking recovery requires neutral");
    grabs.Update(0, 0, true, {}); Require(grabs.Update(0, 1, true, 42), "Neutral rearms grip");
    grabs.Update(0, 0, true, {}); Require(!grabs.IsHeld(42), "Release clears ownership");
    Pose aim{{0,1,0}, glm::angleAxis(-PI/4, Vector3(1,0,0)), true};
    auto target = FloorTeleport(aim, {0,1.65f,0}, {-2,-2}, {2,2});
    Require(target && Near(target->y, 0) && Near(target->z, -1), "Teleport hits floor");
    Require(!FloorTeleport(aim, {0,1.65f,0}, {-0.2f,-0.2f}, {0.2f,0.2f}), "Teleport rejects outside standing area");
    aim.orientation = Quaternion(1,0,0,0);
    Require(!FloorTeleport(aim, {0,1.65f,0}, {-2,-2}, {2,2}), "Horizontal aim cannot teleport");
    Matrix4 views[] = {glm::translate(Matrix4(1), Vector3(.032f,0,0)),
                       glm::translate(Matrix4(1), Vector3(-.032f,0,0))};
    Matrix4 projections[] = {Projection(-1,.7f,-.7f,.7f,.1f,100), Projection(-.7f,1,-.7f,.7f,.1f,100)};
    for (int eye = 0; eye < 2; ++eye)
    {
        auto fit = FitDirectionalShadow(glm::inverse(projections[eye]),glm::inverse(views[eye]),{},
            glm::normalize(Vector3(1,-1,1)),20,4,2,50,2048,views,projections);
        for (float angle : {-1.f, 1.f})
        {
            const auto clip = fit.matrix * Vector4(20*std::tan(angle),0,-20,1);
            Require(std::abs(clip.x) <= 1 && std::abs(clip.y) <= 1, "Both eyes inside shadow fit");
        }
    }
    // People close to the camera get a shadow map of their own.
    {
        const Vector3 eye(0, 1.6f, 0), ahead(0, 0, -1);
        const Vector2 slope(.25f, .25f);
        const auto person = [&](ShadowCloseUp &close, float x, float z) { close.Add({x-.3f,0,z-.2f}, {x+.3f,1.7f,z+.2f}, eye, ahead, slope); };
        ShadowCloseUp face;
        person(face, 0, -1.5f);
        Require(face.weight == 1 && face.radius < .7f && std::abs(face.center.y - 1.4f) < .25f, "A portrait gets the head and not the feet");
        const auto fit = PlaceDirectionalShadow(face.center, glm::normalize(Vector3(-1,-.5f,-.4f)), face.Extent(), 0, 30, 2048);
        Require(fit.scale.x < .0009f, "A portrait has shadow texels below a millimetre");
        for (const Vector3 at : {Vector3(0,1.6f,-1.3f), Vector3(.25f,1.35f,-1.5f)})
        {
            const auto clip = fit.matrix * Vector4(at, 1);
            Require(glm::all(glm::lessThan(glm::abs(Vector3(clip)), Vector3(1))), "The face lies inside its shadow map");
        }
        ShadowCloseUp pair = face;
        person(pair, .8f, -1.6f);
        Require(pair.radius > face.radius && pair.radius <= ShadowCloseUp::Largest, "Two people share one map");
        ShadowCloseUp apart = face;
        person(apart, 0, -(ShadowCloseUp::Near + ShadowCloseUp::Far) / 2);
        Require(apart.radius == face.radius && apart.center == face.center, "Somebody far behind does not coarsen the portrait");
        ShadowCloseUp leaving;
        person(leaving, 0, -(ShadowCloseUp::Near + ShadowCloseUp::Far) / 2);
        Require(leaving.weight > 0 && leaving.weight < 1, "The close-up fades before it ends");
        ShadowCloseUp nobody;
        person(nobody, 0, -ShadowCloseUp::Far - 1);
        person(nobody, 0, 2);
        Require(nobody.weight == 0, "Nobody close means no extra map");
    }
    auto rates = ShadingRateMap(1600, 1600, 16, 16, {0.5f,0.5f});
    Require(rates.size() == 10000 && rates[50*100+50] == 0 && rates[0] == 2, "Foveation preserves center and reduces peripheral shading");
    auto odd = ShadingRateMap(17, 33, 16, 16, {0.5f,0.5f});
    Require(odd.size() == 6, "Foveation rounds partial tiles up");
    auto shifted = ShadingRateMap(1600, 1600, 16, 16, {0.1f,0.5f});
    Require(shifted[50*100+10] == 0 && shifted[50*100+90] == 2, "Foveation follows requested center");
    Pose gaze{{0,0,0}, {1,0,0,0}, true}, eyePose = gaze;
    Vector2 center;
    Require(GazeCenter(gaze, eyePose, Projection(-PI/4,PI/4,-PI/4,PI/4,0.05f,100), center), "Valid gaze projected");
    Require(Near(center.x, 0.5f) && Near(center.y, 0.5f), "Forward gaze is centered");
    gaze.valid = false;
    Require(!GazeCenter(gaze, eyePose, projection, center), "Invalid gaze uses unfoveated fallback");
    return 0;
}
