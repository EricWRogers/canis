#pragma once

#include <Canis/OpenGL.hpp>

namespace Canis
{
    inline GLint TextureSamplerBinding(GLuint unit)
    {
        GLint binding = 0;
#if defined(__EMSCRIPTEN__)
        // WebGL 2 exposes SAMPLER_BINDING through getParameter on the active unit.
        GLint active = 0;
        glGetIntegerv(GL_ACTIVE_TEXTURE, &active);
        glActiveTexture(GL_TEXTURE0 + unit);
        glGetIntegerv(GL_SAMPLER_BINDING, &binding);
        glActiveTexture(active);
#else
        glGetIntegeri_v(GL_SAMPLER_BINDING, unit, &binding);
#endif
        return binding;
    }
}
