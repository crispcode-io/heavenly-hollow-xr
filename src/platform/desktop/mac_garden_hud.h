#pragma once
#include <string>

struct GLFWwindow;

namespace MacGardenHUD {
void attach(GLFWwindow* window);
void detach();
std::string toolLabel(int key, bool chinese);

// Tool numbers match the desktop shortcut keys. Set a bit for each tool the gardener has unlocked.
void update(int selectedTool, unsigned availableMask, const std::string& hint, bool journalOpen, bool chinese,
            const std::string& objective = {}, const std::string& reward = {}, bool usingPad = false, int packet = -1, unsigned packets = 0, int lanternPoints = -1);
int takePacket(); // -1 until a packet is chosen on the belt
int takeTool(); // -1 when no tool was clicked
bool takeJournal();
bool takeShop();
void toggleHelp();
bool dismissHelp(); // true when it closed the controls card
bool helpOpen();
bool pointerOverUI(); // screen-space mouse over a clickable HUD panel
// GLFW content coordinates are window points, with their origin at the top left.
bool pointerOverUIAt(GLFWwindow* window, double x, double y);
bool clickPosition(GLFWwindow* window, double& x, double& y, int* clickCount = nullptr);
} // namespace MacGardenHUD
