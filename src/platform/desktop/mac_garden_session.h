#pragma once

#include "mac_garden_input.h"
#include "mac_gamepad.h"
#include "mac_journal.h"
#include "core/math.h"

struct GLFWwindow;
class Renderer;
struct FrameInput;

// The interactive Mac window owns its selection, camera, and journal. Scripted runs use their original driver.
class MacGardenSession {
public:
    explicit MacGardenSession(GLFWwindow* window);
    ~MacGardenSession();

    // Poll after GLFW dispatch and after the simulation worker is idle. Returns true while the journal pauses play.
    bool handleInterface(Game& game);
    void camera(const Game& game, float dt, vec3& target, float& yaw, float& pitch, float& distance);
    void interact(Game& game, FrameInput& input, Renderer& renderer, float cameraYaw);
    bool wantsQuit = false;

private:
    GLFWwindow* window_;
    MacGardenInput garden_;
    MacJournal journal_;
    MacJournalPanel panel_;
    float yaw_ = -0.24f, pitch_ = -0.86f, zoom_ = 1.f;
    vec2 pan_;
    bool doublePress_ = false, bedRelease_ = false;
    double releaseX_ = 0., releaseY_ = 0.;
    double previousX_ = 0., previousY_ = 0., pressX_ = 0., pressY_ = 0.;
    bool primary_ = false, pressed_ = false, pressShift_ = false;
    int orbitButton_ = -1, toolKey_ = -1, packetStep_ = 0;
    bool journalKey_ = false, shopKey_ = false, helpKey_ = false, escapeKey_ = false, resetView_ = false;
    bool suppressPointer_ = false;
    float wheel_ = 0.f;
    int rewardLevel_ = 0;
    bool rewardChinese_ = false;
    std::string reward_;
    MacGamepad pad_;
    GardenPadFrame padFrame_;
    int padId_ = -1;
    double nextPadScan_ = 0, lastPadPoll_ = 0;
    vec2 padAim_{.5f, .5f};   // position in the garden as a fraction of its width and depth
    bool padMode_ = false, opening_ = true;

    void cancelGesture();
    void key(int key, int action, int mods);
    void button(int button, int action, int mods);
    void publish(const Game& game);
    void pollPad(Game& game);
    void pointerMode();
};
