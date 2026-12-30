#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "core/log.h"
#include "render/gl.h"

#define GLF(type, name) type name = nullptr;
#include "render/glfuncs.inl"
#undef GLF

static void* getProc(const char* name) {
    static HMODULE gl = LoadLibraryA("opengl32.dll");
    void* p = (void*)wglGetProcAddress(name);
    if (p == nullptr || p == (void*)1 || p == (void*)2 || p == (void*)3 || p == (void*)-1) p = (void*)GetProcAddress(gl, name);
    return p;
}

bool loadGLFunctions() {
    bool ok = true;
#define GLF(type, name)                                   \
    name = (type)getProc(#name);                          \
    if (!name) { LOGE("Missing GL function %s", #name); ok = false; }
#include "render/glfuncs.inl"
#undef GLF
    return ok;
}
