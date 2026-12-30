// OpenCK v3.0: zero-Qt parser for Bethesda BETH self-describing reflection blobs
// (Starfield REFL / RDIF subrecords in WTHS, IMGS, VOLI, etc.).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace openck {

struct BethValue {
    enum class Kind : uint8_t {
        Null = 0,
        Bool,
        Int,
        Uint,
        Float,
        Double,
        String,
        Object,
        Array,
    };

    Kind kind = Kind::Null;
    bool boolVal = false;
    int64_t intVal = 0;
    uint64_t uintVal = 0;
    float floatVal = 0.0f;
    double doubleVal = 0.0;
    std::string strVal;
    std::unordered_map<std::string, BethValue> fields;
    std::vector<BethValue> arrayVal;

    const BethValue *Find(const char *name) const
    {
        if (kind != Kind::Object || name == nullptr)
            return nullptr;
        const auto it = fields.find(name);
        return (it != fields.end()) ? &it->second : nullptr;
    }

    bool GetFloat(float &out) const
    {
        if (kind == Kind::Float) {
            out = floatVal;
            return true;
        }
        if (kind == Kind::Double) {
            out = static_cast<float>(doubleVal);
            return true;
        }
        return false;
    }

    bool GetUint32(uint32_t &out) const
    {
        if (kind == Kind::Uint) {
            out = static_cast<uint32_t>(uintVal);
            return true;
        }
        if (kind == Kind::Int) {
            out = static_cast<uint32_t>(intVal);
            return true;
        }
        return false;
    }

    bool GetBool(bool &out) const
    {
        if (kind == Kind::Bool) {
            out = boolVal;
            return true;
        }
        return false;
    }

    bool GetString(std::string &out) const
    {
        if (kind == Kind::String) {
            out = strVal;
            return true;
        }
        return false;
    }
};

// Parses the primary OBJT or DIFF payload from a BETH reflection blob (REFL or RDIF).
// Unknown trailing list/user-data references are safely skipped so partial diffs decode cleanly.
bool ParseBethReflection(const uint8_t *data, size_t size, BethValue &outRoot, std::string *outRootClass = nullptr);

} // namespace openck
