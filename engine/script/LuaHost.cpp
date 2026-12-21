#include "script/LuaHost.hpp"

#include "game/GameSession.hpp"

extern "C" {
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
}

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace openck {

constexpr int kHookInterval = 1000;
constexpr uint64_t kDefaultInstructionLimit = 1000000;
constexpr size_t kMaxScriptBytes = 4u * 1024u * 1024u;
const char kHostRegistryKey = 0;

struct LuaHost::Impl {
    lua_State *state = nullptr;
    GameSession *session = nullptr;
    std::vector<std::string> logs;
    std::vector<std::string> messages;
    uint64_t instructionLimit = kDefaultInstructionLimit;
    uint64_t instructionCount = 0;
};

namespace {

bool Fail(std::string *error, const std::string &message)
{
    if (error != nullptr)
        *error = message;
    return false;
}

LuaHost::Impl *GetImpl(lua_State *L)
{
    lua_rawgetp(L, LUA_REGISTRYINDEX, &kHostRegistryKey);
    LuaHost::Impl *impl = static_cast<LuaHost::Impl *>(lua_touserdata(L, -1));
    lua_pop(L, 1);
    return impl;
}

void InstructionHook(lua_State *L, lua_Debug *debug)
{
    (void)debug;
    LuaHost::Impl *impl = GetImpl(L);
    if (impl == nullptr)
        return;
    impl->instructionCount += static_cast<uint64_t>(kHookInterval);
    if (impl->instructionCount >= impl->instructionLimit)
        luaL_error(L, "Lua instruction limit exceeded");
}

int HostLog(lua_State *L)
{
    LuaHost::Impl *impl = GetImpl(L);
    const char *message = luaL_checkstring(L, 1);
    if (impl != nullptr && message != nullptr)
        impl->logs.emplace_back(message);
    return 0;
}

int HostShowMessage(lua_State *L)
{
    LuaHost::Impl *impl = GetImpl(L);
    const char *message = luaL_checkstring(L, 1);
    if (impl != nullptr && message != nullptr) {
        impl->messages.emplace_back(message);
        if (impl->session != nullptr)
            impl->session->ShowMessage(message);
    }
    return 0;
}

int HostSetQuestStage(lua_State *L)
{
    LuaHost::Impl *impl = GetImpl(L);
    const char *id = luaL_checkstring(L, 1);
    const lua_Integer stage = luaL_checkinteger(L, 2);
    if (impl == nullptr || impl->session == nullptr || id == nullptr) {
        lua_pushboolean(L, 0);
        return 1;
    }
    impl->session->SetQuestStage(id, static_cast<int>(stage));
    lua_pushboolean(L, 1);
    return 1;
}

int HostGetQuestStage(lua_State *L)
{
    LuaHost::Impl *impl = GetImpl(L);
    const char *id = luaL_checkstring(L, 1);
    const int stage = (impl != nullptr && impl->session != nullptr && id != nullptr)
                          ? impl->session->GetQuestStage(id)
                          : 0;
    lua_pushinteger(L, static_cast<lua_Integer>(stage));
    return 1;
}

int HostAddItem(lua_State *L)
{
    LuaHost::Impl *impl = GetImpl(L);
    const char *id = luaL_checkstring(L, 1);
    const lua_Integer count = luaL_optinteger(L, 2, 1);
    const bool ok = impl != nullptr && impl->session != nullptr && id != nullptr && count > 0 &&
                    count <= 1000000 && impl->session->AddItem(id, static_cast<int>(count));
    lua_pushboolean(L, ok ? 1 : 0);
    return 1;
}

int HostModHealth(lua_State *L)
{
    LuaHost::Impl *impl = GetImpl(L);
    const lua_Number delta = luaL_checknumber(L, 1);
    if (impl == nullptr || impl->session == nullptr || !std::isfinite(static_cast<double>(delta))) {
        lua_pushnumber(L, 0.0);
        return 1;
    }
    impl->session->ModifyHealth(static_cast<float>(delta));
    lua_pushnumber(L, static_cast<lua_Number>(impl->session->Stats().health));
    return 1;
}

void RegisterHostFunctions(lua_State *L, LuaHost::Impl *impl)
{
    lua_pushlightuserdata(L, impl);
    lua_rawsetp(L, LUA_REGISTRYINDEX, &kHostRegistryKey);

    struct Entry {
        const char *name;
        lua_CFunction function;
    };
    const Entry entries[] = {
        {"log", HostLog},
        {"show_message", HostShowMessage},
        {"set_quest_stage", HostSetQuestStage},
        {"get_quest_stage", HostGetQuestStage},
        {"add_item", HostAddItem},
        {"mod_health", HostModHealth},
    };
    for (const Entry &entry : entries) {
        lua_pushlightuserdata(L, impl);
        lua_pushcclosure(L, entry.function, 1);
        lua_setglobal(L, entry.name);
    }
}

} // namespace

LuaHost::LuaHost() : mImpl(std::make_unique<Impl>()) {}
LuaHost::~LuaHost() { Shutdown(); }

bool LuaHost::Initialize(GameSession *session, std::string *error)
{
    if (error != nullptr)
        error->clear();
    Shutdown();
    mImpl = std::make_unique<Impl>();
    mImpl->session = session;
    mImpl->state = luaL_newstate();
    if (mImpl->state == nullptr) {
        mImpl.reset();
        return Fail(error, "failed to create Lua 5.4 state");
    }
    lua_State *L = mImpl->state;

    // Sandbox: base/string/table/math/utf8 only; no file, OS, package or debug libraries.
    luaL_requiref(L, "_G", luaopen_base, 1);
    lua_pop(L, 1);
    luaL_requiref(L, LUA_STRLIBNAME, luaopen_string, 1);
    lua_pop(L, 1);
    luaL_requiref(L, LUA_TABLIBNAME, luaopen_table, 1);
    lua_pop(L, 1);
    luaL_requiref(L, LUA_MATHLIBNAME, luaopen_math, 1);
    lua_pop(L, 1);
    luaL_requiref(L, LUA_UTF8LIBNAME, luaopen_utf8, 1);
    lua_pop(L, 1);
    const char *blockedGlobals[] = {"dofile", "loadfile", "load", "print", "require",
                                    "package", "io", "os", "debug", "coroutine"};
    for (const char *name : blockedGlobals) {
        lua_pushnil(L);
        lua_setglobal(L, name);
    }
    RegisterHostFunctions(L, mImpl.get());
    lua_sethook(L, InstructionHook, LUA_MASKCOUNT, kHookInterval);
    return true;
}

void LuaHost::Shutdown()
{
    if (mImpl && mImpl->state != nullptr) {
        lua_close(mImpl->state);
        mImpl->state = nullptr;
    }
    mImpl.reset();
}

bool LuaHost::IsInitialized() const { return mImpl && mImpl->state != nullptr; }

bool LuaHost::Execute(const std::string &script, std::string *error)
{
    if (error != nullptr)
        error->clear();
    if (!IsInitialized())
        return Fail(error, "LuaHost is not initialized");
    Impl *impl = mImpl.get();
    lua_State *L = impl->state;
    impl->instructionCount = 0;
    const int loadStatus = luaL_loadbufferx(L, script.data(), script.size(), "=(script)", "t");
    if (loadStatus != LUA_OK) {
        const char *message = lua_tostring(L, -1);
        const std::string err = message != nullptr ? message : "Lua compile error";
        lua_pop(L, 1);
        return Fail(error, err);
    }
    const int callStatus = lua_pcall(L, 0, 0, 0);
    if (callStatus != LUA_OK) {
        const char *message = lua_tostring(L, -1);
        const std::string err = message != nullptr ? message : "Lua runtime error";
        lua_pop(L, 1);
        return Fail(error, err);
    }
    return true;
}

bool LuaHost::ExecuteFile(const std::string &path, std::string *error)
{
    if (error != nullptr)
        error->clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open Lua script '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff size = file.tellg();
    if (size < 0 || static_cast<uint64_t>(size) > kMaxScriptBytes)
        return Fail(error, "Lua script '" + path + "' is too large");
    file.seekg(0, std::ios::beg);
    const std::string script((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return Execute(script, error);
}

void LuaHost::SetInstructionLimit(uint64_t limit)
{
    if (!mImpl)
        return;
    mImpl->instructionLimit = std::max<uint64_t>(1, limit);
}

uint64_t LuaHost::InstructionLimit() const { return mImpl ? mImpl->instructionLimit : 0; }
uint64_t LuaHost::InstructionCount() const { return mImpl ? mImpl->instructionCount : 0; }

const std::vector<std::string> &LuaHost::Logs() const
{
    static const std::vector<std::string> kEmpty;
    return mImpl ? mImpl->logs : kEmpty;
}

const std::vector<std::string> &LuaHost::Messages() const
{
    static const std::vector<std::string> kEmpty;
    return mImpl ? mImpl->messages : kEmpty;
}

const char *LuaHost::LuaVersion() { return LUA_RELEASE; }

} // namespace openck
