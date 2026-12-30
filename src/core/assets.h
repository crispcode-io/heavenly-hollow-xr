// Reading files shipped with the game (assets/ on desktop, the APK's assets/ on Android). The platform layer installs
// the reader at startup; game code just asks for a path such as "creatures/pottle.nuv".
#pragma once
#include <cstdint>
#include <vector>

using AssetReader = bool (*)(const char* path, std::vector<uint8_t>& out);
void setAssetReader(AssetReader r);
bool loadAsset(const char* path, std::vector<uint8_t>& out);
