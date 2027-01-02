#include "game/StarMap.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <unordered_set>

namespace openck {

StarMap StarMap::Build(const EsmPlugin &esm)
{
    StarMap map;
    std::unordered_map<uint32_t, size_t> systemById;
    for (const EsmObject &obj : esm.objects) {
        if (obj.type != "STDT" || !obj.star.present)
            continue;
        // _Test* records and positionless placeholders are not playable map systems.
        if (obj.editorId.empty() || obj.editorId.front() == '_' || !obj.star.hasParsecLocation)
            continue;
        StarMapSystem system;
        system.formId = obj.formId;
        system.systemId = obj.star.systemId;
        system.editorId = obj.editorId;
        system.name = !obj.star.displayName.empty() ? obj.star.displayName
                      : !obj.fullName.empty()       ? obj.fullName
                                                    : obj.editorId;
        system.catalogueId = obj.star.catalogueId;
        system.spectralClass = obj.star.spectralClass;
        system.parsecPosition = obj.star.parsecPosition;
        system.hasPosition = true;
        system.color = obj.star.color;

        uint32_t preset = obj.star.sunPreset;
        std::unordered_set<uint32_t> visited;
        while (preset != 0 && visited.insert(preset).second) {
            const EsmObject *sun = esm.FindObject(preset);
            if (sun == nullptr || sun->type != "SUNP" || !sun->sunPreset.present)
                break;
            if (sun->sunPreset.hasSunColor) {
                system.sunColor = sun->sunPreset.sunColor;
                system.hasSunColor = true;
                break;
            }
            preset = sun->sunPreset.parentFormId;
        }

        systemById[system.systemId] = map.systems.size();
        map.systems.push_back(std::move(system));
    }

    for (const EsmObject &obj : esm.objects) {
        if (obj.type != "PNDT" || !obj.planet.present || !obj.planet.hasSystemLink)
            continue;
        // Underscore PNDT records are quest, arrival, ship and station helpers,
        // not planets shown in a system's map list.
        if (obj.editorId.empty() || obj.editorId.front() == '_')
            continue;
        const auto found = systemById.find(obj.planet.systemId);
        if (found == systemById.end())
            continue;
        StarMapPlanet planet;
        planet.formId = obj.formId;
        planet.parentOrder = obj.planet.parentOrder;
        planet.orderIndex = obj.planet.orderIndex;
        planet.editorId = obj.editorId;
        planet.name = !obj.fullName.empty()       ? obj.fullName
                      : !obj.planet.starSystem.empty() ? obj.planet.starSystem
                                                       : obj.editorId;
        planet.type = obj.planet.planetType;
        planet.temperature = obj.planet.temperature;
        planet.surfaceGravityG = obj.planet.surfaceGravityG;
        planet.hasSurfaceGravity = obj.planet.hasSurfaceGravity;
        for (const EsmPlanetLandingSite &site : obj.planet.landingSites) {
            if (site.worldspaceFormId != 0u)
                planet.landingWorldspaceFormIds.push_back(site.worldspaceFormId);
        }
        if (!planet.landingWorldspaceFormIds.empty())
            planet.landingWorldspaceFormId = planet.landingWorldspaceFormIds.front();
        map.systems[found->second].planets.push_back(std::move(planet));
    }

    for (StarMapSystem &system : map.systems) {
        std::stable_sort(system.planets.begin(), system.planets.end(),
                         [](const StarMapPlanet &a, const StarMapPlanet &b) {
                             if (a.orderIndex != b.orderIndex)
                                 return a.orderIndex < b.orderIndex;
                             return a.editorId < b.editorId;
                         });
    }
    return map;
}

bool StarMap::SetViewport(float left, float top, float width, float height)
{
    const float newWidth = std::max(1.0f, width);
    const float newHeight = std::max(1.0f, height);
    const bool resized = newWidth != view_.width || newHeight != view_.height;
    view_.left = left;
    view_.top = top;
    view_.width = newWidth;
    view_.height = newHeight;
    return resized;
}

void StarMap::Frame(float paddingPixels)
{
    float minX = 0.0f, maxX = 0.0f, minY = 0.0f, maxY = 0.0f;
    bool first = true;
    for (const StarMapSystem &system : systems) {
        if (!system.hasPosition)
            continue;
        if (first) {
            minX = maxX = system.parsecPosition[0];
            minY = maxY = system.parsecPosition[1];
            first = false;
        } else {
            minX = std::min(minX, system.parsecPosition[0]);
            maxX = std::max(maxX, system.parsecPosition[0]);
            minY = std::min(minY, system.parsecPosition[1]);
            maxY = std::max(maxY, system.parsecPosition[1]);
        }
    }
    const float pad = std::max(0.0f, paddingPixels);
    const float availableWidth = std::max(1.0f, view_.width - 2.0f * pad);
    const float availableHeight = std::max(1.0f, view_.height - 2.0f * pad);
    const float spanX = first ? 1.0f : std::max(0.0001f, maxX - minX);
    const float spanY = first ? 1.0f : std::max(0.0001f, maxY - minY);
    float scale = std::min(availableWidth / spanX, availableHeight / spanY);
    if (!std::isfinite(scale) || scale <= 0.0f)
        scale = 1.0f;
    view_.centerX = first ? 0.0f : (minX + maxX) * 0.5f;
    view_.centerY = first ? 0.0f : (minY + maxY) * 0.5f;
    view_.pixelsPerParsec = scale;
    hasView_ = true;
}

bool StarMap::Project(size_t systemIndex, float &screenX, float &screenY) const
{
    if (!hasView_ || systemIndex >= systems.size() || !systems[systemIndex].hasPosition)
        return false;
    const StarMapSystem &system = systems[systemIndex];
    screenX = view_.left + view_.width * 0.5f +
              (system.parsecPosition[0] - view_.centerX) * view_.pixelsPerParsec;
    screenY = view_.top + view_.height * 0.5f -
              (system.parsecPosition[1] - view_.centerY) * view_.pixelsPerParsec;
    return true;
}

int StarMap::Pick(float screenX, float screenY, float radiusPixels) const
{
    if (!hasView_ || radiusPixels <= 0.0f)
        return -1;
    const float radiusSquared = radiusPixels * radiusPixels;
    float bestDistance = radiusSquared;
    int best = -1;
    for (size_t i = 0; i < systems.size(); ++i) {
        float x = 0.0f, y = 0.0f;
        if (!Project(i, x, y))
            continue;
        const float dx = x - screenX;
        const float dy = y - screenY;
        const float distance = dx * dx + dy * dy;
        if (distance <= bestDistance) {
            bestDistance = distance;
            best = static_cast<int>(i);
        }
    }
    return best;
}

int StarMap::FindSystem(const std::string &editorId) const
{
    for (size_t i = 0; i < systems.size(); ++i) {
        if (systems[i].editorId == editorId)
            return static_cast<int>(i);
    }
    return -1;
}

void StarMap::Pan(float deltaXPixels, float deltaYPixels)
{
    if (!hasView_ || view_.pixelsPerParsec <= 0.0f)
        return;
    view_.centerX -= deltaXPixels / view_.pixelsPerParsec;
    view_.centerY += deltaYPixels / view_.pixelsPerParsec;
}

void StarMap::ZoomAt(float screenX, float screenY, float factor)
{
    if (!hasView_ || factor <= 0.0f || view_.pixelsPerParsec <= 0.0f)
        return;
    const float centerScreenX = view_.left + view_.width * 0.5f;
    const float centerScreenY = view_.top + view_.height * 0.5f;
    const float worldX = view_.centerX + (screenX - centerScreenX) / view_.pixelsPerParsec;
    const float worldY = view_.centerY - (screenY - centerScreenY) / view_.pixelsPerParsec;
    const float newScale = std::clamp(view_.pixelsPerParsec * factor, 0.0001f, 1000000.0f);
    view_.pixelsPerParsec = newScale;
    view_.centerX = worldX - (screenX - centerScreenX) / newScale;
    view_.centerY = worldY + (screenY - centerScreenY) / newScale;
}

} // namespace openck
