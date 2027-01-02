#pragma once

#include "game/StarMap.hpp"

#include <imgui.h>

namespace openck {

struct StarMapJumpContext {
    int currentSystemIndex = -1;
    int selectedPlanetIndex = 0;
    float maxRangeLy = 0.0f;
    float fuelRemaining = 0.0f;
    int gravPowerPips = 0;
    bool jumpSpooling = false;
    bool canJump = false;
    float distanceLy = 0.0f;
    float fuelCost = 0.0f;
    float spoolSeconds = 0.0f;
    std::string statusMessage;
    bool requestJump = false;
    bool canLandPlanet = false;
    float selectedPlanetGravityG = 1.0f;
    bool requestLand = false;
};

// Draws the interactive STDT/PNDT/SUNP star map. The map keeps its selection,
// viewport and zoom between frames so the same object can back both the in-game
// M menu and the --star-map screenshot mode.
void DrawStarMapWindow(StarMap &map, bool *open, ImGuiWindowFlags windowFlags = 0,
                       StarMapJumpContext *jumpCtx = nullptr);

} // namespace openck
