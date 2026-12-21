// OpenCK v3.0: zero-Qt game.json manifest reader (flat manifest used by exported games).
#pragma once

#include <string>

namespace openck {

struct GameManifest {
    std::string manifestPath;
    std::string title;
    std::string genre;
    std::string plugin;    // plugin field from game.json
    std::string dataDir;   // dataDir field from game.json
    std::string startCell; // startCell field from game.json
    int windowWidth = 1280;
    int windowHeight = 720;
    std::string dataDirPath; // resolved absolute/normalized Data directory
    std::string pluginPath;  // resolved .esm path
};

bool LoadGameManifest(const std::string &gameJsonPath, GameManifest &out, std::string &error);

} // namespace openck
