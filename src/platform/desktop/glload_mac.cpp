// macOS desktop preview: GLFW for the window, or a drawable-free CGL context for scripted captures.
#include <GLFW/glfw3.h>
#include <OpenGL/OpenGL.h>
#include <algorithm>
#include <dlfcn.h>
#include "core/log.h"
#include "render/gl.h"

#define GLF(type, name) type name = nullptr;
#include "render/glfuncs.inl"
#undef GLF

namespace {
CGLContextObj offscreenContext = nullptr;
void* openGLFramework = nullptr;

// macOS stops at GL 4.1, so glTexStorage2D (4.2) is missing. The renderer uses it for the shadow depth map, the sim
// textures and the RGBA32F skin palette; allocate each level with glTexImage2D instead, with a format and type that
// match the internal format, and cap the mip range as immutable storage would.
void GL_APIENTRY texStorage2DShim(GLenum target, GLsizei levels, GLenum internalformat, GLsizei w, GLsizei h) {
    GLenum format = GL_RGBA, type = GL_UNSIGNED_BYTE;   // GL_RGBA8, GL_SRGB8_ALPHA8
    switch (internalformat) {
        case GL_DEPTH_COMPONENT16: format = GL_DEPTH_COMPONENT; type = GL_UNSIGNED_SHORT; break;
        case GL_DEPTH_COMPONENT24: format = GL_DEPTH_COMPONENT; type = GL_UNSIGNED_INT; break;
        case GL_DEPTH_COMPONENT32F: format = GL_DEPTH_COMPONENT; type = GL_FLOAT; break;
        case GL_DEPTH24_STENCIL8: format = GL_DEPTH_STENCIL; type = GL_UNSIGNED_INT_24_8; break;
        case GL_R8: format = GL_RED; break;
        case GL_RG8: format = GL_RG; break;
        case GL_RGB8: case GL_SRGB8: format = GL_RGB; break;
        case GL_R16F: format = GL_RED; type = GL_HALF_FLOAT; break;
        case GL_RG16F: format = GL_RG; type = GL_HALF_FLOAT; break;
        case GL_RGBA16F: type = GL_HALF_FLOAT; break;
        case GL_R32F: format = GL_RED; type = GL_FLOAT; break;
        case GL_RG32F: format = GL_RG; type = GL_FLOAT; break;
        case GL_RGBA32F: type = GL_FLOAT; break;
        default: break;
    }
    for (GLsizei l = 0; l < levels; ++l) {
        glTexImage2D(target, l, GLint(internalformat), w, h, 0, format, type, nullptr);
        w = std::max(1, w / 2);
        h = std::max(1, h / 2);
    }
    glTexParameteri(target, GL_TEXTURE_MAX_LEVEL, levels - 1);
}
}  // namespace

void stopMacOffscreenGL() {
    if (offscreenContext) {
        if (CGLGetCurrentContext() == offscreenContext) CGLSetCurrentContext(nullptr);
        CGLReleaseContext(offscreenContext);
        offscreenContext = nullptr;
    }
    if (openGLFramework) {
        dlclose(openGLFramework);
        openGLFramework = nullptr;
    }
}

bool startMacOffscreenGL() {
    if (offscreenContext) return CGLGetCurrentContext() == offscreenContext;
    const CGLPixelFormatAttribute attributes[] = {
        kCGLPFAOpenGLProfile, static_cast<CGLPixelFormatAttribute>(kCGLOGLPVersion_GL4_Core),
        kCGLPFAAllowOfflineRenderers, static_cast<CGLPixelFormatAttribute>(0)
    };
    CGLPixelFormatObj format = nullptr;
    GLint count = 0;
    CGLError error = CGLChoosePixelFormat(attributes, &format, &count);
    if (error != kCGLNoError || !format) {
        LOGE("CGL could not choose an OpenGL 4.1 pixel format: %s", CGLErrorString(error));
        if (format) CGLReleasePixelFormat(format);
        return false;
    }
    error = CGLCreateContext(format, nullptr, &offscreenContext);
    CGLReleasePixelFormat(format);
    if (error != kCGLNoError || !offscreenContext) {
        LOGE("CGL could not create an offscreen context: %s", CGLErrorString(error));
        stopMacOffscreenGL();
        return false;
    }
    error = CGLSetCurrentContext(offscreenContext);
    if (error != kCGLNoError) {
        LOGE("CGL could not make the offscreen context current: %s", CGLErrorString(error));
        stopMacOffscreenGL();
        return false;
    }
    // Look up symbols on the framework handle. A process-wide lookup could return our own GL pointer variables.
    openGLFramework = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_LAZY | RTLD_LOCAL);
    if (!openGLFramework) {
        LOGE("Could not open OpenGL.framework: %s", dlerror());
        stopMacOffscreenGL();
        return false;
    }
    return true;
}

bool loadGLFunctions() {
    bool ok = true;
#define GLF(type, name) name = openGLFramework ? reinterpret_cast<type>(dlsym(openGLFramework, #name)) \
                                               : reinterpret_cast<type>(glfwGetProcAddress(#name));
#include "render/glfuncs.inl"
#undef GLF
    if (openGLFramework || !glTexStorage2D) {
        // The framework exports this symbol even when the context only implements core GL 4.1.
        glTexStorage2D = texStorage2DShim;
        LOGI("GL: allocating GL 4.1 texture storage with glTexImage2D");
    }
#define GLF(type, name) \
    if (!name) { LOGE("Missing GL function %s", #name); ok = false; }
#include "render/glfuncs.inl"
#undef GLF
    return ok;
}
