#pragma once
#include "game/demo.h"
#include "mac_garden_view.h"
#include <string>
#include <deque>

// The pointer speaks the same tool, soil, inventory and creature language as the headset.
class MacGardenInput {
public:
    int selectedTool = 0; // 0 = hand, 1..8 = Tool::Kind + 1
    int selectedProp = -1;
    static constexpr int kPackets = kSeedKinds + int(GroundMaterial::Count);
    float cursorRadius = .0156f;
    GroundMaterial groundMaterial = GroundMaterial::Dirt;
    float toolScale = 1.f;
    int selectedSeed = int(SeedKind::Sunbell);
    bool overGarden = false;
    vec3 cursorWorld;
    std::string hint;
    std::string plantStatus;
    std::optional<PlantNeed> hoverNeed;
    // A headset visit: the empty hand's tap on plain soil chooses that patch to work (soilPicked, this frame) rather
    // than patting it; the Mac pats.
    bool handSelectsSoil = false;
    bool soilPicked = false;
    vec3 soilPickedAt{};

    static bool available(const Game& game, int tool);
    bool choose(Game& game, int tool);
    static std::string plantCare(int kind);
    static std::string propName(int kind);
    static int propPrice(int kind);
    static bool stocked(const Game& game, int kind);
    bool startPlacement(Game& game, int kind);
    static unsigned packetMask(const Game& game, int tool);
    int selectedPacket() const;
    bool choosePacket(Game& game, int packet);
    static std::string packetName(int packet);
    bool cyclePacket(Game& game, int step);
    bool chooseSeed(Game& game, int kind);
    MacCreatureRequest takeCreatureRequest();
    // Food for a hungry visitor, set down beside it on the player's side (the desktop's Shift-click, a visit's FEED).
    static bool canOffer(const Game& game, const Visitor& visitor);
    static void offer(Game& game, const Visitor& visitor);
    void beginLesson();
    void cancelStroke();
    void update(Game& game, FrameInput& in, const vec3& originWorld, const vec3& dirWorld, float cameraYaw, bool down,
                bool pressed, bool alternate, bool blocked, bool enlargeCard = false);

private:
    MacCreatureRequest creatureRequest_;
    std::vector<BorderLantern> lanterns_;
    HandDriver driver_;
    Beat lastBeat_ = Beat::Off;
    vec3 lastSoil_;
    vec3 tapSoil_;
    float tapLeft_ = 0;
    float digTime_ = 0;
    bool tapAlternate_ = false;
    bool pointerCaptured_ = false;

    struct SeedClick { vec3 at; bool loose; };
    std::deque<SeedClick> seedClicks_;
    vec3 pressSurface_; // original soil height at the current fingertip contact
    vec3 strokeFrom_, bedContact_;
    vec2 gripOffset_;
    float strokeYaw_ = 0, strokeTravel_ = 0;
    bool shaping_ = false;
    void shapeBed(Game& game, FrameInput& in, vec3 hit, float yaw, bool down, bool pressed);

    enum class Transfer { None, Reach, Grip, Lift, Release };
    Transfer transfer_ = Transfer::None;
    vec3 liftFrom_, liftTo_;
    float liftTime_ = 0;
    bool clearing_ = false;
    int pickedIndex_ = -1;
    bool gripNext_ = false;
    float introTime_ = -1;
    float shopErrorUntil_ = -1;
    Species pressSpecies_ = kNoSpecies;
    float petTime_ = 0;
    void transferStep(Game& game, FrameInput& in);
    void workTool(Game& game, FrameInput& in, vec3 at, float yaw, bool active, bool alternate);
};
