#pragma once

#include "mac_garden_view.h"
#include <memory>
#include <string>
#include <vector>

class Game;
struct GLFWwindow;

std::string macGardenObjective(const Game& game);
std::string macGardenInstruction(const std::string& text);
std::string macGardenCaption(const std::string& key, const std::string& text);
std::string macControlPrompt(const std::string& text, bool usingPad);

enum class JournalPage { Closed, Title, Home, Gardens, Replace, Notes, Settings, Supplies, Shop, Lesson, FieldGuide, Creature, CreatureNotes };
enum JournalAction {
    JournalBack = 1, JournalResume, JournalGardens, JournalNotes, JournalSettings, JournalSave,
    JournalConfirmReplace, JournalSupplies, JournalLesson, JournalConfirmLesson, JournalFieldGuide,
    JournalGuideTrackpad, JournalGuideMouse, JournalGuidePad, JournalGuideTouch, JournalShop,
    JournalOpenSlot = 20, JournalReplaceSlot = 30, JournalSetting = 50, JournalSeed = 100, JournalProp = 130
};

struct JournalChoice {
    int action;
    std::string label;
    bool selected = false;
    bool enabled = true;
};
struct JournalRow {
    std::string label, detail;
    std::vector<JournalChoice> choices;
};
struct JournalView {
    std::string title, description, back, close;
    std::vector<JournalRow> rows;
};

class MacJournal {
public:
    void open(Game& game);
    void openTitle(Game& game);
    void openShop(Game& game);
    void openCreature(Game& game, const MacCreatureRequest& request);
    void back(Game& game);
    void close(Game& game);
    void activate(Game& game, int action);
    int takeSeedRequest();
    int takePropRequest();
    bool isOpen() const { return page_ != JournalPage::Closed; }
    JournalPage page() const { return page_; }
    JournalView view(const Game& game, bool usingPad = false) const;
private:
    JournalPage page_ = JournalPage::Closed;
    MacCreatureProfile profile_;
    bool fromTitle_ = false, directShop_ = false;
    int guideDevice_ = 0;
    int replaceSlot_ = 0, seedRequest_ = -1, propRequest_ = -1;
    std::string message_;
};

// AppKit sheet. Open/refresh only after a model action, on the main thread.
// Call nextAction after glfwPollEvents; a returned 0 means there is no pending click.
class MacJournalPanel {
public:
    explicit MacJournalPanel(GLFWwindow* window);
    ~MacJournalPanel();
    void sync(const MacJournal& journal, const Game& game, bool usingPad = false);
    int nextAction();
    void moveFocus(int direction);
    void chooseFocused();
    void scrollNotes(float amount);
    bool appActive() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
