#pragma once

#include "io/EsmReader.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace openck {

struct StarMapPlanet {
    uint32_t formId = 0;
    uint32_t parentOrder = 0; // 0 = orbits the star, else parent body's order index
    uint32_t orderIndex = 0;  // body order inside the system
    std::string editorId;
    std::string name;
    std::string type;
    float temperature = 0.0f;
    float surfaceGravityG = 1.0f;
    bool hasSurfaceGravity = false;
    uint32_t landingWorldspaceFormId = 0;
    std::vector<uint32_t> landingWorldspaceFormIds;
};

struct StarMapSystem {
    uint32_t formId = 0;
    uint32_t systemId = 0; // STDT DNAM
    std::string editorId;
    std::string name;
    std::string catalogueId;
    std::string spectralClass;
    std::array<float, 3> parsecPosition{};
    bool hasPosition = false;
    uint32_t color = 0; // STDT ENAM, bytes R,G,B,A in little-endian order
    std::array<float, 4> sunColor{1.0f, 1.0f, 1.0f, 1.0f};
    bool hasSunColor = false; // resolved through the SUNP RFDP parent chain
    std::vector<StarMapPlanet> planets;
};

struct StarMapView {
    float left = 0.0f;
    float top = 0.0f;
    float width = 1.0f;
    float height = 1.0f;
    float centerX = 0.0f;
    float centerY = 0.0f;
    float pixelsPerParsec = 1.0f;
};

class StarMap {
public:
    static StarMap Build(const EsmPlugin &esm);

    std::vector<StarMapSystem> systems;
    int selected = -1;

    bool HasView() const { return hasView_; }
    const StarMapView &View() const { return view_; }

    // Updates the pixel viewport and returns true when its size changed.
    bool SetViewport(float left, float top, float width, float height);
    // Fits every positioned system into the viewport without distorting the map.
    void Frame(float paddingPixels = 24.0f);

    bool Project(size_t systemIndex, float &screenX, float &screenY) const;
    int Pick(float screenX, float screenY, float radiusPixels = 12.0f) const;
    int FindSystem(const std::string &editorId) const;

    void Pan(float deltaXPixels, float deltaYPixels);
    void ZoomAt(float screenX, float screenY, float factor);

private:
    StarMapView view_;
    bool hasView_ = false;
};

} // namespace openck
