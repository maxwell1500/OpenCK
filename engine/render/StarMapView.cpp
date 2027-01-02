#include "render/StarMapView.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace openck {
namespace {

struct LabelBox {
    float x0, y0, x1, y1;
};

bool Overlaps(const LabelBox &a, const LabelBox &b)
{
    return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1;
}

ImU32 EnamColor(uint32_t packed, int alpha = 255)
{
    return IM_COL32(static_cast<int>(packed & 0xffu), static_cast<int>((packed >> 8) & 0xffu),
                    static_cast<int>((packed >> 16) & 0xffu), alpha);
}

ImVec4 EnamVector(uint32_t packed)
{
    return ImVec4(static_cast<float>(packed & 0xffu) / 255.0f,
                  static_cast<float>((packed >> 8) & 0xffu) / 255.0f,
                  static_cast<float>((packed >> 16) & 0xffu) / 255.0f, 1.0f);
}

int ColorChannel(float value)
{
    return static_cast<int>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
}

ImU32 SunColor(const std::array<float, 4> &color, int alpha = 255)
{
    return IM_COL32(ColorChannel(color[0]), ColorChannel(color[1]), ColorChannel(color[2]), alpha);
}

ImVec4 SunVector(const std::array<float, 4> &color)
{
    return ImVec4(color[0], color[1], color[2], 1.0f);
}

int PlanetIndent(const StarMapSystem &system, size_t index)
{
    int depth = 0;
    uint32_t parent = system.planets[index].parentOrder;
    while (parent != 0 && depth < 8) {
        const auto found = std::find_if(system.planets.begin(), system.planets.end(),
                                        [parent](const StarMapPlanet &planet) {
                                            return planet.orderIndex == parent;
                                        });
        if (found == system.planets.end())
            break;
        ++depth;
        parent = found->parentOrder;
    }
    return depth;
}

} // namespace

void DrawStarMapWindow(StarMap &map, bool *open, ImGuiWindowFlags windowFlags, StarMapJumpContext *jumpCtx)
{
    if ((windowFlags & ImGuiWindowFlags_NoResize) == 0)
        ImGui::SetNextWindowSize(ImVec2(1100.0f, 720.0f), ImGuiCond_FirstUseEver);
    if (ImGui::Begin("Star Map", open, ImGuiWindowFlags_NoCollapse | windowFlags)) {
        ImGui::Text("%zu star systems - click a system to inspect its planets", map.systems.size());
        const int prevSelected = map.selected;
        if (map.selected >= static_cast<int>(map.systems.size()))
            map.selected = -1;

        const ImVec2 available = ImGui::GetContentRegionAvail();
        const float detailsWidth = std::max(240.0f, available.x * 0.28f);
        ImGui::BeginChild("##star_map_canvas", ImVec2(available.x - detailsWidth - 8.0f, 0.0f),
                          ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        const ImVec2 canvasMin = ImGui::GetCursorScreenPos();
        ImVec2 canvasSize = ImGui::GetContentRegionAvail();
        canvasSize.x = std::max(32.0f, canvasSize.x);
        canvasSize.y = std::max(32.0f, canvasSize.y);
        const ImVec2 canvasMax(canvasMin.x + canvasSize.x, canvasMin.y + canvasSize.y);

        const bool resized = map.SetViewport(canvasMin.x, canvasMin.y, canvasSize.x, canvasSize.y);
        if (!map.HasView() || resized)
            map.Frame(28.0f);

        const ImGuiIO &io = ImGui::GetIO();
        const bool hovered = ImGui::IsMouseHoveringRect(canvasMin, canvasMax);
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            const int clicked = map.Pick(io.MousePos.x, io.MousePos.y, 14.0f);
            if (clicked >= 0) {
                map.selected = clicked;
                if (jumpCtx != nullptr && clicked != prevSelected)
                    jumpCtx->selectedPlanetIndex = 0;
            }
        }
        if (hovered && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            map.Pan(io.MouseDelta.x, io.MouseDelta.y);
        if (hovered && io.MouseWheel != 0.0f)
            map.ZoomAt(io.MousePos.x, io.MousePos.y, std::pow(1.2f, io.MouseWheel));
        const int hoveredSystem = hovered ? map.Pick(io.MousePos.x, io.MousePos.y, 14.0f) : -1;

        std::vector<ImVec2> positions(map.systems.size(), ImVec2(-1.0f, -1.0f));
        std::vector<bool> visible(map.systems.size(), false);
        ImDrawList *drawList = ImGui::GetWindowDrawList();
        drawList->PushClipRect(canvasMin, canvasMax, true);
        for (size_t i = 0; i < map.systems.size(); ++i) {
            float x = 0.0f, y = 0.0f;
            if (!map.Project(i, x, y))
                continue;
            positions[i] = ImVec2(x, y);
            visible[i] = true;
            const StarMapSystem &system = map.systems[i];
            if (system.hasSunColor)
                drawList->AddCircle(positions[i], 9.0f, SunColor(system.sunColor, 150), 0, 1.0f);
            drawList->AddCircleFilled(positions[i], i == static_cast<size_t>(map.selected) ? 7.0f : 5.0f,
                                      EnamColor(system.color));
            if (jumpCtx != nullptr && i == static_cast<size_t>(jumpCtx->currentSystemIndex))
                drawList->AddCircle(positions[i], 14.0f, IM_COL32(80, 220, 255, 255), 0, 2.0f);
            if (i == static_cast<size_t>(map.selected))
                drawList->AddCircle(positions[i], 12.0f, IM_COL32(255, 210, 90, 255), 0, 2.0f);
        }

        std::vector<LabelBox> placedLabels;
        for (size_t i = 0; i < map.systems.size(); ++i) {
            if (!visible[i])
                continue;
            const bool emphasize = i == static_cast<size_t>(map.selected) ||
                                   i == static_cast<size_t>(hoveredSystem);
            const std::string label = map.systems[i].name;
            const ImVec2 textSize = ImGui::CalcTextSize(label.c_str());
            const ImVec2 textPos(positions[i].x + 10.0f, positions[i].y - textSize.y * 0.5f);
            const LabelBox box{textPos.x - 1.0f, textPos.y - 1.0f, textPos.x + textSize.x + 1.0f,
                               textPos.y + textSize.y + 1.0f};
            if (!emphasize) {
                bool blocked = false;
                for (const LabelBox &placed : placedLabels) {
                    if (Overlaps(box, placed)) {
                        blocked = true;
                        break;
                    }
                }
                if (blocked)
                    continue;
            }
            const ImU32 color = i == static_cast<size_t>(map.selected)   ? IM_COL32(255, 210, 90, 255)
                                : i == static_cast<size_t>(hoveredSystem) ? IM_COL32(120, 220, 255, 255)
                                                                          : IM_COL32(220, 225, 235, 255);
            drawList->AddText(textPos, color, label.c_str());
            placedLabels.push_back(box);
        }
        drawList->PopClipRect();
        ImGui::EndChild();

        ImGui::SameLine();
        ImGui::BeginChild("##star_map_details", ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders);
        if (map.selected < 0) {
            ImGui::TextDisabled("Select a star system.");
        } else {
            const StarMapSystem &system = map.systems[static_cast<size_t>(map.selected)];
            ImGui::TextColored(ImVec4(1.0f, 0.82f, 0.35f, 1.0f), "%s", system.name.c_str());
            ImGui::Text("DNAM: %u", system.systemId);
            if (!system.catalogueId.empty())
                ImGui::Text("Catalogue: %s", system.catalogueId.c_str());
            if (!system.spectralClass.empty())
                ImGui::Text("Class: %s", system.spectralClass.c_str());
            if (system.hasPosition)
                ImGui::Text("Position: %.2f, %.2f, %.2f pc", system.parsecPosition[0],
                            system.parsecPosition[1], system.parsecPosition[2]);
            ImGui::Text("Map colour");
            ImGui::SameLine();
            ImGui::ColorButton("##star_map_enam", EnamVector(system.color),
                               ImGuiColorEditFlags_NoTooltip, ImVec2(32.0f, 18.0f));
            ImGui::Text("Sun colour (SUNP)");
            ImGui::SameLine();
            ImGui::ColorButton("##star_map_sun", SunVector(system.sunColor),
                               ImGuiColorEditFlags_NoTooltip, ImVec2(32.0f, 18.0f));
            if (jumpCtx != nullptr) {
                ImGui::Separator();
                ImGui::Text("Distance: %.2f ly  (Max: %.1f ly)", jumpCtx->distanceLy, jumpCtx->maxRangeLy);
                ImGui::Text("Fuel cost: %.1f / %.1f He-3  |  GRV: %d", jumpCtx->fuelCost, jumpCtx->fuelRemaining,
                            jumpCtx->gravPowerPips);
                ImGui::BeginDisabled(!jumpCtx->canJump || jumpCtx->jumpSpooling);
                if (ImGui::Button(jumpCtx->jumpSpooling ? "Spooling Grav Drive..." : "Grav Jump (J)",
                                  ImVec2(-1.0f, 28.0f))) {
                    jumpCtx->requestJump = true;
                }
                ImGui::EndDisabled();
                if (jumpCtx->currentSystemIndex == map.selected) {
                    ImGui::Text("Surface Gravity: %.2f g (%.2f m/s2)", jumpCtx->selectedPlanetGravityG,
                                -9.81f * jumpCtx->selectedPlanetGravityG);
                    ImGui::BeginDisabled(!jumpCtx->canLandPlanet);
                    if (ImGui::Button("Land on Planet (L)", ImVec2(-1.0f, 26.0f)))
                        jumpCtx->requestLand = true;
                    ImGui::EndDisabled();
                }
                if (!jumpCtx->statusMessage.empty())
                    ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.30f, 1.0f), "%s",
                                       jumpCtx->statusMessage.c_str());
            }
            ImGui::Separator();
            ImGui::Text("Planets (%zu)", system.planets.size());
            ImGui::BeginChild("##star_map_planets", ImVec2(0.0f, 0.0f), ImGuiChildFlags_None);
            for (size_t i = 0; i < system.planets.size(); ++i) {
                const StarMapPlanet &planet = system.planets[i];
                const int indent = PlanetIndent(system, i);
                if (indent > 0)
                    ImGui::Indent(indent * 12.0f);
                const bool isTargetPlanet = jumpCtx != nullptr && static_cast<int>(i) == jumpCtx->selectedPlanetIndex;
                if (jumpCtx != nullptr) {
                    if (ImGui::Selectable(planet.name.c_str(), isTargetPlanet, ImGuiSelectableFlags_None))
                        jumpCtx->selectedPlanetIndex = static_cast<int>(i);
                } else {
                    ImGui::Text("%s", planet.name.c_str());
                }
                if (!planet.type.empty()) {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(%s)", planet.type.c_str());
                }
                if (indent > 0)
                    ImGui::Unindent(indent * 12.0f);
            }
            ImGui::EndChild();
        }
        ImGui::EndChild();
    }
    ImGui::End();
}

} // namespace openck
