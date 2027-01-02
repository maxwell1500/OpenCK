#pragma once

#include "game/StarMap.hpp"

#include <imgui.h>

namespace openck {

// Draws the interactive STDT/PNDT/SUNP star map. The map keeps its selection,
// viewport and zoom between frames so the same object can back both the in-game
// M menu and the --star-map screenshot mode.
void DrawStarMapWindow(StarMap &map, bool *open, ImGuiWindowFlags windowFlags = 0);

} // namespace openck
