// OpenCK v3.0: clean-room TES3 SCPT record parser and lightweight MWScript interpreter.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace openck {

struct MwScriptRecord {
    bool present = false;
    bool deleted = false;
    std::string id;
    uint32_t numShorts = 0;
    uint32_t numLongs = 0;
    uint32_t numFloats = 0;
    uint32_t scriptDataSize = 0;
    uint32_t stringTableSize = 0;
    std::vector<std::string> varNames;
    std::vector<uint8_t> compiled;
    std::string source;
};

bool ParseMwScriptRecord(const uint8_t *payload, size_t size, MwScriptRecord &out, std::string &error);

struct MwScriptHost {
    std::function<bool(const std::string &, int)> journal;
    std::function<bool(const std::string &)> addTopic;
    std::function<void(const std::string &)> messageBox;
    std::function<bool(const std::string &, int)> addItem;
    std::function<bool(const std::string &, int)> removeItem;
    std::function<int(const std::string &)> getJournalIndex;
    std::function<int(const std::string &)> getItemCount;
    std::function<int()> menuMode;
    std::function<bool(const std::string &, bool)> setRefEnabled;
    std::function<bool(const std::string &)> unlockRef;
    std::function<void()> goodbye;
};

struct MwScriptResult {
    bool ok = true;
    std::string error;
    int statements = 0;
    int unsupported = 0;
    std::vector<std::string> messages;
    std::map<std::string, double> locals;
};

class MwScript {
public:
    static MwScriptResult Execute(const std::string &source, MwScriptHost &host);
    static MwScriptResult ExecuteRecord(const MwScriptRecord &record, MwScriptHost &host);
};

} // namespace openck
