#include "mac_garden_session.h"
#include "mac_garden_hud.h"
#include "game/game.h"
#include "game/text.h"
#include "render/renderer.h"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>

namespace {
MacGardenSession& session(GLFWwindow* window) {
    return *static_cast<MacGardenSession*>(glfwGetWindowUserPointer(window));
}

std::string levelReward(int level, bool chinese) {
    std::string items;
    for (const auto& unlock : Progress::unlocksAt(level, true)) {
        const auto name = unlock.type == Unlock::Tool ? MacGardenHUD::toolLabel(unlock.id + 1, chinese)
                                                      : Game::unlockName(unlock);
        if (name.empty()) continue;
        if (!items.empty()) items += chinese ? "、" : ", ";
        items += name;
    }
    if (items.empty()) return trf("level.up", {std::to_string(level)});
    return trf("mac.level.reward", {std::to_string(level), items});
}

}  // namespace

MacGardenSession::MacGardenSession(GLFWwindow* window) : window_(window), panel_(window) {
    glfwSetWindowUserPointer(window_, this);
    glfwSetWindowSizeLimits(window_, 600, 420, GLFW_DONT_CARE, GLFW_DONT_CARE);
    glfwSetKeyCallback(window_, [](GLFWwindow* w, int k, int, int action, int mods) {
        session(w).key(k, action, mods);
    });
    glfwSetMouseButtonCallback(window_, [](GLFWwindow* w, int button, int action, int mods) {
        session(w).button(button, action, mods);
    });
    glfwSetCursorPosCallback(window_, [](GLFWwindow* w, double x, double y) {
        auto& s = session(w);
        s.pointerMode();
        MacGardenHUD::clickPosition(w, x, y);
        if (s.orbitButton_ >= 0) {
            s.yaw_ -= float(x - s.previousX_) * 0.006f;
            s.pitch_ = clampf(s.pitch_ - float(y - s.previousY_) * 0.005f, -1.40f, -0.35f);
        }
        s.previousX_ = x; s.previousY_ = y;
    });
    glfwSetScrollCallback(window_, [](GLFWwindow* w, double dx, double dy) {
        auto& s = session(w);
        s.pointerMode();
        if (s.journal_.isOpen() || MacGardenHUD::helpOpen() || MacGardenHUD::pointerOverUI()) return;
        if (std::abs(dx) > std::abs(dy)) s.yaw_ -= float(dx) * .036f;
        else s.wheel_ += float(dy);
    });
    glfwSetWindowFocusCallback(window_, [](GLFWwindow* w, int focused) {
        if (!focused) session(w).cancelGesture();
    });
    glfwGetCursorPos(window_, &previousX_, &previousY_);
    MacGardenHUD::attach(window_);
}

MacGardenSession::~MacGardenSession() {
    MacGardenHUD::detach();
    glfwSetKeyCallback(window_, nullptr);
    glfwSetMouseButtonCallback(window_, nullptr);
    glfwSetCursorPosCallback(window_, nullptr);
    glfwSetScrollCallback(window_, nullptr);
    glfwSetWindowFocusCallback(window_, nullptr);
    glfwSetWindowUserPointer(window_, nullptr);
}

void MacGardenSession::cancelGesture() {
    garden_.cancelStroke();
    pressed_ = primary_ = doublePress_ = bedRelease_ = false;
    orbitButton_ = -1;
    wheel_ = 0.f;
}

void MacGardenSession::key(int key, int action, int mods) {
    if (action != GLFW_PRESS) return;
    pointerMode();
    if (mods & GLFW_MOD_SUPER) {
        if (key == GLFW_KEY_Q || key == GLFW_KEY_W) wantsQuit = true;
        return;
    }
    if (key == GLFW_KEY_ESCAPE) escapeKey_ = true;
    else if (key == GLFW_KEY_B) shopKey_ = true;
    else if (key == GLFW_KEY_J) journalKey_ = true;
    else if (key == GLFW_KEY_H) helpKey_ = true;
    else if (key == GLFW_KEY_HOME || key == GLFW_KEY_F) resetView_ = true;
    else if (key == GLFW_KEY_LEFT_BRACKET) --packetStep_;
    else if (key == GLFW_KEY_RIGHT_BRACKET) ++packetStep_;
    else if (key >= GLFW_KEY_0 && key <= GLFW_KEY_8) toolKey_ = key - GLFW_KEY_0;
}

void MacGardenSession::button(int button, int action, int mods) {
    pointerMode();
    if (action == GLFW_RELEASE) {
        if (button == orbitButton_) orbitButton_ = -1;
        if (button == GLFW_MOUSE_BUTTON_LEFT && primary_) {
            primary_ = false;
            bedRelease_ = garden_.selectedTool == Tool::Rake + 1 || garden_.selectedTool == Tool::Hoe + 1;
            if (bedRelease_ && !MacGardenHUD::clickPosition(window_, releaseX_, releaseY_))
                glfwGetCursorPos(window_, &releaseX_, &releaseY_);
        }
        return;
    }
    if (action != GLFW_PRESS || journal_.isOpen()) return;
    int clickCount = 1;
    if (!MacGardenHUD::clickPosition(window_, previousX_, previousY_, &clickCount))
        glfwGetCursorPos(window_, &previousX_, &previousY_);
    if (MacGardenHUD::pointerOverUIAt(window_, previousX_, previousY_)) return;
    if (MacGardenHUD::dismissHelp()) { cancelGesture(); return; }
    if (button == GLFW_MOUSE_BUTTON_RIGHT || (button == GLFW_MOUSE_BUTTON_LEFT && (mods & GLFW_MOD_ALT))) {
        cancelGesture();
        orbitButton_ = button;
        return;
    }
    if (button == GLFW_MOUSE_BUTTON_LEFT && orbitButton_ < 0) {
        bedRelease_ = false;
        primary_ = pressed_ = true;
        doublePress_ = clickCount == 2;
        pressShift_ = (mods & GLFW_MOD_SHIFT) != 0;
        pressX_ = previousX_; pressY_ = previousY_;
    }
}

void MacGardenSession::pointerMode() {
    if (!padMode_) return;
    padMode_ = false;
    pad_.waitForRelease();
}

void MacGardenSession::pollPad(Game& game) {
    double now = glfwGetTime();
    float dt = float(std::clamp(now - lastPadPoll_, 0., .08));
    lastPadPoll_ = now;
    GLFWgamepadstate state{};
    if (padId_ >= 0 && !glfwGetGamepadState(padId_, &state)) padId_ = -1;
    if (padId_ < 0 && now >= nextPadScan_) {
        nextPadScan_ = now + .5;
        for (int id = GLFW_JOYSTICK_1; id <= GLFW_JOYSTICK_LAST; ++id) {
            if (glfwGetGamepadState(id, &state)) { padId_ = id; break; }
        }
    }
    padFrame_ = pad_.sample(padId_, state, padId_ >= 0 && panel_.appActive());
    if (padId_ < 0) pointerMode();
    if (!padFrame_.active) return;
    if (!padMode_) {
        cancelGesture();
        if (garden_.overGarden) {
            vec3 at = game.worldToSim(garden_.cursorWorld);
            padAim_ = {at.x / game.sim.width(), at.z / game.sim.depth()};
        }
        padMode_ = true;
    }
    if (journal_.isOpen()) {
        if (padFrame_.focusStep) panel_.moveFocus(padFrame_.focusStep);
        if (padFrame_.confirm) panel_.chooseFocused();
        panel_.scrollNotes(padFrame_.orbitY * dt * 380.f);
    } else if (MacGardenHUD::helpOpen()) {
        if (padFrame_.confirm) helpKey_ = true;
    } else {
        packetStep_ += padFrame_.packetStep;
        if (padFrame_.toolStep) {
            int tool = garden_.selectedTool;
            do { tool = (tool + padFrame_.toolStep + 9) % 9; }
            while (!MacGardenInput::available(game, tool) && tool != garden_.selectedTool);
            toolKey_ = tool;
        }
        resetView_ |= padFrame_.resetView;
        wheel_ += padFrame_.zoom * dt * 9.f;
    }
    journalKey_ |= padFrame_.journal;
    shopKey_ |= padFrame_.shop;
    helpKey_ |= padFrame_.help;
    escapeKey_ |= padFrame_.back;
}

bool MacGardenSession::handleInterface(Game& game) {
    suppressPointer_ = false;
    if (opening_ && game.phase == Phase::Playing) {
        opening_ = false;
        journal_.openTitle(game);
        panel_.sync(journal_, game, padMode_);
        cancelGesture();
        pad_.waitForRelease();
    }
    const auto creature = garden_.takeCreatureRequest();
    if (creature.page != MacCreaturePage::None) {
        journal_.openCreature(game, creature);
        suppressPointer_ = true;
    }
    const bool wasPad = padMode_;
    pollPad(game);
    bool journalButton = MacGardenHUD::takeJournal();
    if (journalButton || journalKey_) {
        if (journal_.isOpen()) journal_.close(game);
        else { MacGardenHUD::dismissHelp(); journal_.open(game); }
        suppressPointer_ = true;
    }
    const bool shop = MacGardenHUD::takeShop() || shopKey_;
    if (shop && game.layout == Layout::Garden && game.phase == Phase::Playing) {
        if (journal_.page() == JournalPage::Shop) journal_.close(game);
        else if (!journal_.isOpen()) {
            MacGardenHUD::dismissHelp();
            garden_.choose(game, 0);
            journal_.openShop(game);
        }
        suppressPointer_ = true;
    }
    if (escapeKey_) {
        if (journal_.isOpen()) journal_.back(game);
        else if (!MacGardenHUD::dismissHelp()) garden_.choose(game, 0);
        suppressPointer_ = true;
    }
    if (helpKey_ && !journal_.isOpen()) {
        MacGardenHUD::toggleHelp();
        suppressPointer_ = true;
    }
    bool refreshJournal = shop || creature.page != MacCreaturePage::None || journalButton || journalKey_ || escapeKey_ || (journal_.isOpen() && wasPad != padMode_);
    journalKey_ = shopKey_ = helpKey_ = escapeKey_ = false;
    if (int action = panel_.nextAction(); action && journal_.isOpen()) {
        int previousSlot = game.slot;
        journal_.activate(game, action);
        if (game.slot != previousSlot || action == JournalConfirmReplace) {
            garden_ = MacGardenInput{};
            padAim_ = {.5f, .5f};
            resetView_ = true;
        }
        refreshJournal = suppressPointer_ = true;
    }
    if (refreshJournal) panel_.sync(journal_, game, padMode_);
    int tool = MacGardenHUD::takeTool();
    if (tool == -1) tool = toolKey_;
    toolKey_ = -1;
    if (tool >= 0 && !journal_.isOpen() && !MacGardenHUD::helpOpen()) {
        garden_.choose(game, tool);
        suppressPointer_ = true;
    }
    const int packet = MacGardenHUD::takePacket();
    if (!journal_.isOpen() && !MacGardenHUD::helpOpen() && MacGardenInput::packetMask(game, garden_.selectedTool)) {
        if (packet >= 0) suppressPointer_ |= garden_.choosePacket(game, packet);
        while (packetStep_) {
            const int step = packetStep_ > 0 ? 1 : -1;
            suppressPointer_ |= garden_.cyclePacket(game, step);
            packetStep_ -= step;
        }
    }
    packetStep_ = 0;
    if (int seed = journal_.takeSeedRequest(); seed >= 0) garden_.chooseSeed(game, seed);
    if (int prop = journal_.takePropRequest(); prop >= 0) garden_.startPlacement(game, prop);
    if (suppressPointer_) pad_.waitForRelease();
    if (suppressPointer_ || journal_.isOpen()) cancelGesture();
    if (journal_.isOpen()) publish(game);
    return journal_.isOpen();
}

void MacGardenSession::camera(const Game& game, float dt, vec3& target, float& yaw, float& pitch, float& distance) {
    if (resetView_) { yaw_ = -0.24f; pitch_ = -0.86f; zoom_ = 1.f; pan_ = {}; resetView_ = false; }
    if (!MacGardenHUD::helpOpen()) {
        if (padMode_) {
            yaw_ += dt * 1.8f * padFrame_.orbitX;
            pitch_ += dt * 1.1f * padFrame_.orbitY;
        }
        yaw_ += dt * 1.45f * (glfwGetKey(window_, GLFW_KEY_RIGHT) - glfwGetKey(window_, GLFW_KEY_LEFT));
        pitch_ += dt * (glfwGetKey(window_, GLFW_KEY_DOWN) - glfwGetKey(window_, GLFW_KEY_UP));
        pitch_ = clampf(pitch_, -1.40f, -0.35f);
        if (glfwGetWindowAttrib(window_, GLFW_FOCUSED) &&
            !glfwGetKey(window_, GLFW_KEY_LEFT_SUPER) && !glfwGetKey(window_, GLFW_KEY_RIGHT_SUPER)) {
            const vec2 keys{float(glfwGetKey(window_, GLFW_KEY_D) - glfwGetKey(window_, GLFW_KEY_A)),
                            float(glfwGetKey(window_, GLFW_KEY_W) - glfwGetKey(window_, GLFW_KEY_S))};
            pan_ = macPanGarden(game, pan_, yaw_, keys, dt * zoom_ * game.sim.width() * .72f);
        }
        zoom_ = clampf(zoom_ * std::pow(0.92f, wheel_), 0.43f, 2.15f);
    }
    wheel_ = 0.f;
    int w = 1, h = 1;
    glfwGetWindowSize(window_, &w, &h);
    // Fit the garden on compact displays as well as a wide monitor. Camera rotation never rotates the garden itself.
    float aspect = float(std::max(1, w)) / std::max(1, h);
    distance = zoom_ * std::max(game.kW / (0.82f * aspect), game.kD * 1.55f);
    target = game.boxPose.transform({pan_.x, 0, pan_.y}) + vec3(0, .025f, .025f);
    yaw = yaw_; pitch = pitch_;
}

void MacGardenSession::publish(const Game& game) {
    unsigned mask = 0;
    for (int key = 0; key <= 8; ++key) if (MacGardenInput::available(game, key)) mask |= (1u << key);
    const bool chinese = !languageIsEnglish();
    const int level = game.levelsOn && game.phase == Phase::Playing && game.progress.levelUpT >= 0 ? game.progress.level : 0;
    if (level != rewardLevel_ || chinese != rewardChinese_) {
        reward_ = level ? levelReward(level, chinese) : std::string{};
        rewardLevel_ = level;
        rewardChinese_ = chinese;
    }
    std::string reward = reward_;
    if (game.lastLanternReward && game.time - game.lanternRewardAt < 4.f) {
        if (!reward.empty()) reward += "\n";
        reward += "+" + std::to_string(game.lastLanternReward) + (chinese ? " 金币" : " coins");
    }
    MacGardenHUD::update(garden_.selectedTool, mask, macControlPrompt(garden_.plantStatus.empty() ? garden_.hint : garden_.plantStatus + "\n" + garden_.hint, padMode_), journal_.isOpen(), chinese,
                         macControlPrompt(macGardenObjective(game), padMode_), reward, padMode_,
                         garden_.selectedPacket(), MacGardenInput::packetMask(game, garden_.selectedTool),
                         game.phase == Phase::Playing && game.layout == Layout::Garden ? game.lanternPoints : -1);
}

void MacGardenSession::interact(Game& game, FrameInput& input, Renderer& renderer, float cameraYaw) {
    int w = 1, h = 1; double x = previousX_, y = previousY_;
    glfwGetWindowSize(window_, &w, &h);
    if (pressed_) { x = pressX_; y = pressY_; }
    else if (bedRelease_) { x = releaseX_; y = releaseY_; }
    bool outside = w <= 0 || h <= 0 || x < 0 || x >= w || y < 0 || y >= h;
    const float tanY = std::tan(0.5f);
    float ndcX = float(2. * x / std::max(w, 1) - 1.);
    float ndcY = float(1. - 2. * y / std::max(h, 1));
    vec3 dir = normalize(input.head.q.rotate({ndcX * tanY * w / std::max(h, 1), ndcY * tanY, -1.f}));
    bool overUI = pressed_ || bedRelease_ ? MacGardenHUD::pointerOverUIAt(window_, x, y) : MacGardenHUD::pointerOverUI();
    bool blocked = suppressPointer_ || orbitButton_ >= 0 || MacGardenHUD::helpOpen();
    bool shift = pressed_ ? pressShift_ : glfwGetKey(window_, GLFW_KEY_LEFT_SHIFT) || glfwGetKey(window_, GLFW_KEY_RIGHT_SHIFT);
    // Mouse-down and mouse-up may be delivered in one poll. Give the tool both
    // endpoints, so a fast drag is never mistaken for a stationary click.
    bool down = primary_ || (pressed_ && bedRelease_), pressed = pressed_;
    vec3 padCursor;
    if (padMode_) {
        const vec3 right = game.worldToSimRot(input.head.q).rotate({1, 0, 0});
        padAim_ = steerGardenPointer(padAim_, right, padFrame_, game.sim.width(), game.sim.depth(), input.dt);
        const float gx = padAim_.x * game.sim.width(), gz = padAim_.y * game.sim.depth();
        const bool onSoil = gx >= 0 && gz >= 0 && gx < game.sim.width() && gz < game.sim.depth();
        padCursor = game.simToWorld({gx, onSoil ? game.sim.surfaceAt(gx, gz) : -Game::kFloorT, gz});
        dir = normalize(padCursor - input.head.p);
        down = padFrame_.use;
        pressed = padFrame_.pressed;
        shift = padFrame_.alternate;
    } else {
        blocked |= outside || overUI;
    }
    garden_.toolScale = lerpf(.48f, .83f, smoothstep(.43f, 1.f, zoom_));
    garden_.update(game, input, input.head.p, dir, cameraYaw, down, pressed, shift, blocked, padMode_ ? pressed && !shift : doublePress_);
    const vec3* cursor = garden_.overGarden ? &garden_.cursorWorld : padMode_ ? &padCursor : nullptr;
    std::optional<Prop> preview;
    if (!blocked && garden_.overGarden && garden_.selectedProp >= 0) {
        const vec3 at = game.worldToSim(garden_.cursorWorld);
        preview = game.world.previewProp(game.sim, Prop::Kind(garden_.selectedProp), at.x, at.z);
    }
    renderer.setPropPreview(preview);
    renderer.setPointerToolScale(garden_.toolScale, input.scoop);
    renderer.setGroundCursor(blocked ? nullptr : cursor, padMode_, garden_.cursorRadius, garden_.hoverNeed);
    if (!pressed_) bedRelease_ = false;
    pressed_ = doublePress_ = false;
    publish(game);
}
