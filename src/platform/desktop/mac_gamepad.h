#pragma once

#include <GLFW/glfw3.h>
#include "core/math.h"

struct GardenPadFrame {
    float aimX = 0, aimY = 0, orbitX = 0, orbitY = 0, zoom = 0;
    int toolStep = 0, focusStep = 0, packetStep = 0;
    bool use = false, pressed = false, alternate = false, back = false;
    bool journal = false, shop = false, help = false, resetView = false, confirm = false, active = false;
};

vec2 steerGardenPointer(vec2 aim, vec3 viewRight, const GardenPadFrame& pad, float width, float depth, float dt);

// Interpret a mapped pad snapshot. Edges belong to one device and one focused session.
class MacGamepad {
public:
    GardenPadFrame sample(int device, const GLFWgamepadstate& state, bool focused);
    void waitForRelease();
private:
    GLFWgamepadstate previous_{};
    int device_ = -1;
    bool focused_ = false, waitForRelease_ = true, alternate_ = false;
};
