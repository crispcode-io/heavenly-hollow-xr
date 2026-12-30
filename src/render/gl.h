// GL entry points. Android links GLES 3.2 directly. The desktop preview includes the same GLES
// header without prototypes and loads matching function pointers from the desktop GL driver.
#pragma once
#if defined(__ANDROID__)
#include <GLES3/gl32.h>
#else
#define GL_GLES_PROTOTYPES 0
#include <GLES3/gl32.h>
#define GLF(type, name) extern type name;
#include "render/glfuncs.inl"
#undef GLF
bool loadGLFunctions();  // desktop only
#endif
