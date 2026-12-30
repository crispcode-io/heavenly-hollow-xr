#include "mac_gamepad.h"
#include <algorithm>
#include <cmath>

namespace {
void stick(float x, float y, float& outX, float& outY) {
    constexpr float deadZone = 0.18f;
    const float length = std::hypot(x, y);
    if (length <= deadZone) return;
    const float reach = (std::min(length, 1.f) - deadZone) / (1.f - deadZone);
    const float speed = reach * (0.4f + 0.6f * reach);
    outX = x * speed / length;
    outY = y * speed / length;
}

float trigger(float axis) { return std::clamp((axis + .85f) / 1.85f, 0.f, 1.f); }
}

void MacGamepad::waitForRelease() { waitForRelease_ = true; }

vec2 steerGardenPointer(vec2 aim, vec3 viewRight, const GardenPadFrame& pad, float width, float depth, float dt) {
    if (width <= 0 || depth <= 0) return aim;
    const vec3 right = normalize({viewRight.x, 0, viewRight.z});
    const float distance = .52f * std::min(width, depth) * dt;
    // The ring can reach the tabletop beside the stones, where resident lanterns stand.
    constexpr float margin = .10f;
    return {clampf(aim.x + (right.x * pad.aimX - right.z * pad.aimY) * distance / width, -margin / width, 1.f + margin / width),
            clampf(aim.y + (right.z * pad.aimX + right.x * pad.aimY) * distance / depth, -margin / depth, 1.f + margin / depth)};
}

GardenPadFrame MacGamepad::sample(int device, const GLFWgamepadstate& state, bool focused) {
    GardenPadFrame frame;
    bool newSession = device_ != device || focused != focused_;
    device_ = device;
    focused_ = focused;
    if (newSession || device < 0 || !focused) {
        previous_ = state;
        waitForRelease_ = state.buttons[GLFW_GAMEPAD_BUTTON_A] || state.buttons[GLFW_GAMEPAD_BUTTON_X];
        return frame;
    }
    auto held = [&](int key) { return state.buttons[key] == GLFW_PRESS; };
    auto edge = [&](int key) { return held(key) && previous_.buttons[key] != GLFW_PRESS; };
    stick(state.axes[GLFW_GAMEPAD_AXIS_LEFT_X], state.axes[GLFW_GAMEPAD_AXIS_LEFT_Y], frame.aimX, frame.aimY);
    stick(state.axes[GLFW_GAMEPAD_AXIS_RIGHT_X], state.axes[GLFW_GAMEPAD_AXIS_RIGHT_Y], frame.orbitX, frame.orbitY);
    frame.zoom = trigger(state.axes[GLFW_GAMEPAD_AXIS_RIGHT_TRIGGER]) - trigger(state.axes[GLFW_GAMEPAD_AXIS_LEFT_TRIGGER]);
    const bool use = held(GLFW_GAMEPAD_BUTTON_A) || held(GLFW_GAMEPAD_BUTTON_X);
    if (!use) waitForRelease_ = false;
    frame.use = use && !waitForRelease_;
    frame.pressed = frame.use && !previous_.buttons[GLFW_GAMEPAD_BUTTON_A] && !previous_.buttons[GLFW_GAMEPAD_BUTTON_X];
    if (frame.pressed) alternate_ = held(GLFW_GAMEPAD_BUTTON_X);
    frame.alternate = frame.use && alternate_;
    frame.confirm = frame.pressed && !frame.alternate;
    frame.toolStep = int(edge(GLFW_GAMEPAD_BUTTON_RIGHT_BUMPER)) - int(edge(GLFW_GAMEPAD_BUTTON_LEFT_BUMPER));
    frame.packetStep = int(edge(GLFW_GAMEPAD_BUTTON_DPAD_RIGHT)) - int(edge(GLFW_GAMEPAD_BUTTON_DPAD_LEFT));
    frame.focusStep = int(edge(GLFW_GAMEPAD_BUTTON_DPAD_DOWN) || edge(GLFW_GAMEPAD_BUTTON_DPAD_RIGHT)) -
                      int(edge(GLFW_GAMEPAD_BUTTON_DPAD_UP) || edge(GLFW_GAMEPAD_BUTTON_DPAD_LEFT));
    frame.back = edge(GLFW_GAMEPAD_BUTTON_B);
    frame.shop = edge(GLFW_GAMEPAD_BUTTON_Y);
    frame.journal = edge(GLFW_GAMEPAD_BUTTON_START);
    frame.help = edge(GLFW_GAMEPAD_BUTTON_BACK);
    frame.resetView = edge(GLFW_GAMEPAD_BUTTON_RIGHT_THUMB);
    frame.active = frame.use || frame.aimX || frame.aimY || frame.orbitX || frame.orbitY || frame.zoom ||
                   frame.toolStep || frame.packetStep || frame.focusStep || frame.back || frame.journal || frame.shop || frame.help || frame.resetView;
    previous_ = state;
    return frame;
}
