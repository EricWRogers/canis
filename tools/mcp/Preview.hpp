#pragma once
#include <Canis/Math.hpp>
#include <algorithm>
#include <stdexcept>
#include <vector>

namespace Canis::Mcp {
// Detached draft geometry. The worker renders it without touching the live GL
// context.
struct Preview {
  struct Triangle {
    Vector3 a, b, c, color;
  };
  std::vector<Triangle> triangles;
  Vector3 low{1.e9f}, high{-1.e9f};
  static constexpr int width = 960, height = 600;
  void add(Vector3 a, Vector3 b, Vector3 c, Vector3 color) {
    if (triangles.size() >= 300000)
      throw std::runtime_error("preview_geometry_limit");
    low = glm::min(low, glm::min(a, glm::min(b, c)));
    high = glm::max(high, glm::max(a, glm::max(b, c)));
    triangles.push_back({a, b, c, color});
  }
  std::vector<unsigned char> render(bool overhead) const {
    Vector3 center = .5f * (low + high);
    float size = std::max(1.f, glm::length(high - low));
    Matrix4 camera;
    if (overhead) {
      float half =
          std::max({1.f, (high.x - low.x) * .36f, (high.z - low.z) * .58f});
      camera =
          glm::ortho(-half * 1.6f, half * 1.6f, -half, half, .01f, size * 4) *
          glm::lookAt(center + Vector3(0, size * 2, 0), center,
                      Vector3(0, 0, -1));
    } else {
      auto eye = Vector3(center.x + size * .36f, low.y + 1.65f,
                         center.z + size * .82f);
      camera = glm::perspective(glm::radians(49.f), 1.6f, .01f, size * 6) *
               glm::lookAt(eye, center, Vector3(0, 1, 0));
    }
    std::vector<unsigned char> rgba(width * height * 4);
    std::vector<float> depth(width * height, 1);
    for (int i = 0; i < width * height; i++) {
      rgba[i * 4] = 26;
      rgba[i * 4 + 1] = 34;
      rgba[i * 4 + 2] = 46;
      rgba[i * 4 + 3] = 255;
    }
    auto screen = [&](Vector3 v) {
      auto p = camera * Vector4(v, 1);
      return (Vector3(p) / p.w + Vector3(1)) *
             Vector3(width / 2, height / 2, .5f);
    };
    for (auto &t : triangles) {
      Vector3 a = screen(t.a), b = screen(t.b), c = screen(t.c);
      Vector3 lo = glm::min(a, glm::min(b, c)),
              hi = glm::max(a, glm::max(b, c));
      Vector3 u = b - a, v = c - a;
      float det = u.x * v.y - u.y * v.x;
      if (std::abs(det) < .00001f)
        continue;
      auto normal = glm::normalize(glm::cross(t.b - t.a, t.c - t.a));
      auto shade =
          .50f + .5f * std::abs(glm::dot(
                           normal, glm::normalize(Vector3(.4f, 1, .35f))));
      auto color = glm::clamp(t.color * shade, Vector3(0), Vector3(255));
      for (int y = std::max(0, int(lo.y)); y <= std::min(height - 1, int(hi.y));
           ++y)
        for (int x = std::max(0, int(lo.x));
             x <= std::min(width - 1, int(hi.x)); ++x) {
          float dx = x + .5f - a.x, dy = y + .5f - a.y;
          float s = (dx * v.y - dy * v.x) / det,
                r = (u.x * dy - u.y * dx) / det;
          if (s < 0 || r < 0 || s + r > 1)
            continue;
          float z = a.z + s * u.z + r * v.z;
          int i = y * width + x;
          if (z < 0 || z >= depth[i])
            continue;
          depth[i] = z;
          for (int k = 0; k < 3; k++)
            rgba[4 * i + k] = static_cast<unsigned char>(color[k]);
        }
    }
    return rgba;
  }
};
} // namespace Canis::Mcp
