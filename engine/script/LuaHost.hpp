// OpenCK v3.0: sandboxed real Lua 5.4 scripting host with instruction watchdog.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace openck {

class GameSession;

class LuaHost {
public:
    LuaHost();
    ~LuaHost();
    LuaHost(const LuaHost &) = delete;
    LuaHost &operator=(const LuaHost &) = delete;

    bool Initialize(GameSession *session = nullptr, std::string *error = nullptr);
    void Shutdown();
    bool IsInitialized() const;

    bool Execute(const std::string &script, std::string *error = nullptr);
    bool ExecuteFile(const std::string &path, std::string *error = nullptr);

    void SetInstructionLimit(uint64_t limit);
    uint64_t InstructionLimit() const;
    uint64_t InstructionCount() const;

    const std::vector<std::string> &Logs() const;
    const std::vector<std::string> &Messages() const;

    static const char *LuaVersion();

    struct Impl;

private:
    std::unique_ptr<Impl> mImpl;
};

} // namespace openck
