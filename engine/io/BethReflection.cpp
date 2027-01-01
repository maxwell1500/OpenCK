#include "io/BethReflection.hpp"

#include <cstring>
#include <vector>

namespace openck {
namespace {

uint16_t LeU16(const uint8_t *p)
{
    return static_cast<uint16_t>(uint16_t(p[0]) | (uint16_t(p[1]) << 8));
}

uint32_t LeU32(const uint8_t *p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

uint64_t LeU64(const uint8_t *p)
{
    return uint64_t(LeU32(p)) | (uint64_t(LeU32(p + 4)) << 32);
}

float LeF32(const uint8_t *p)
{
    const uint32_t u = LeU32(p);
    float f = 0.0f;
    std::memcpy(&f, &u, sizeof(f));
    return f;
}

double LeF64(const uint8_t *p)
{
    const uint64_t u = LeU64(p);
    double d = 0.0;
    std::memcpy(&d, &u, sizeof(d));
    return d;
}

struct FieldDef {
    std::string name;
    uint32_t typeOff = 0;
    uint32_t flags = 0;
};

struct ClassDef {
    std::string name;
    std::vector<FieldDef> fields;
};

bool ReadString(const uint8_t *&cur, const uint8_t *end, std::string &out)
{
    if (cur + 2 > end)
        return false;
    const uint16_t len = LeU16(cur);
    cur += 2;
    if (cur + len > end)
        return false;
    size_t n = len;
    while (n > 0 && cur[n - 1] == 0)
        --n;
    out.assign(reinterpret_cast<const char *>(cur), n);
    cur += len;
    return true;
}

bool SkipSerializedPadding(const uint8_t *&cur, const uint8_t *end, const uint8_t *start, uint32_t flags)
{
    const size_t declared = static_cast<size_t>(flags >> 16);
    const size_t consumed = static_cast<size_t>(cur - start);
    if (declared <= consumed)
        return true;
    if (declared > static_cast<size_t>(end - start))
        return false;
    cur = start + declared;
    return true;
}

bool ReadValue(const uint8_t *&cur, const uint8_t *end, uint32_t typeOff, bool isDiff,
               const std::unordered_map<uint32_t, ClassDef> &classes, BethValue &out, int depth)
{
    if (depth > 20 || cur > end)
        return false;
    switch (typeOff) {
    case 0xffffff02u:
    case 0xffffff03u:
        out.kind = BethValue::Kind::String;
        return ReadString(cur, end, out.strVal);
    case 0xffffff10u: // bool
        if (cur + 1 > end) return false;
        out.kind = BethValue::Kind::Bool;
        out.boolVal = (*cur != 0);
        cur += 1;
        return true;
    case 0xffffff0fu: // int8
        if (cur + 1 > end) return false;
        out.kind = BethValue::Kind::Int;
        out.intVal = static_cast<int8_t>(*cur);
        cur += 1;
        return true;
    case 0xffffff14u: // uint8
        if (cur + 1 > end) return false;
        out.kind = BethValue::Kind::Uint;
        out.uintVal = *cur;
        cur += 1;
        return true;
    case 0xffffff05u: // int16
        if (cur + 2 > end) return false;
        out.kind = BethValue::Kind::Int;
        out.intVal = static_cast<int16_t>(LeU16(cur));
        cur += 2;
        return true;
    case 0xffffff09u: // uint16
        if (cur + 2 > end) return false;
        out.kind = BethValue::Kind::Uint;
        out.uintVal = LeU16(cur);
        cur += 2;
        return true;
    case 0xffffff06u: // int32
        if (cur + 4 > end) return false;
        out.kind = BethValue::Kind::Int;
        out.intVal = static_cast<int32_t>(LeU32(cur));
        cur += 4;
        return true;
    case 0xffffff0au: // uint32
    case 0xffffff0du: // FormID / BSComponentDB2 ID
    case 0xffffff15u: // enum / flags32
        if (cur + 4 > end) return false;
        out.kind = BethValue::Kind::Uint;
        out.uintVal = LeU32(cur);
        cur += 4;
        return true;
    case 0xffffff0eu: // 64-bit handle / GUID ref
        if (cur + 8 > end) return false;
        out.kind = BethValue::Kind::Uint;
        out.uintVal = LeU64(cur);
        cur += 8;
        return true;
    case 0xffffff11u: // float
        if (cur + 4 > end) return false;
        out.kind = BethValue::Kind::Float;
        out.floatVal = LeF32(cur);
        cur += 4;
        return true;
    case 0xffffff07u: // int64
        if (cur + 8 > end) return false;
        out.kind = BethValue::Kind::Int;
        out.intVal = static_cast<int64_t>(LeU64(cur));
        cur += 8;
        return true;
    case 0xffffff0bu: // uint64
        if (cur + 8 > end) return false;
        out.kind = BethValue::Kind::Uint;
        out.uintVal = LeU64(cur);
        cur += 8;
        return true;
    case 0xffffff12u: // double
        if (cur + 8 > end) return false;
        out.kind = BethValue::Kind::Double;
        out.doubleVal = LeF64(cur);
        cur += 8;
        return true;
    default:
        break;
    }
    const auto cit = classes.find(typeOff);
    if (cit == classes.end())
        return false;
    const ClassDef &cdef = cit->second;
    out.kind = BethValue::Kind::Object;
    if (isDiff) {
        while (cur + 2 <= end) {
            const uint16_t fidx = LeU16(cur);
            cur += 2;
            if (fidx == 0xFFFFu)
                return true;
            if (fidx >= cdef.fields.size())
                return false;
            const uint8_t *start = cur;
            const uint32_t fieldTypeOff = cdef.fields[fidx].typeOff;
            BethValue child;
            if (!ReadValue(cur, end, fieldTypeOff, true, classes, child, depth + 1))
                return false;
            if (classes.find(fieldTypeOff) == classes.end() &&
                !SkipSerializedPadding(cur, end, start, cdef.fields[fidx].flags))
                return false;
            out.fields.emplace(cdef.fields[fidx].name, std::move(child));
        }
        return false;
    }
    for (const FieldDef &fd : cdef.fields) {
        const uint8_t *start = cur;
        BethValue child;
        if (!ReadValue(cur, end, fd.typeOff, false, classes, child, depth + 1))
            return false;
        if (classes.find(fd.typeOff) == classes.end() && !SkipSerializedPadding(cur, end, start, fd.flags))
            return false;
        out.fields.emplace(fd.name, std::move(child));
    }
    return true;
}

} // namespace

bool ParseBethReflection(const uint8_t *data, size_t size, BethValue &outRoot, std::string *outRootClass)
{
    outRoot = BethValue{};
    if (outRootClass != nullptr)
        outRootClass->clear();
    if (data == nullptr || size < 24 || std::memcmp(data, "BETH", 4) != 0)
        return false;

    const uint8_t *strt = nullptr;
    size_t strtSize = 0;
    auto getStr = [&](uint32_t off) -> std::string {
        if (strt == nullptr || off >= strtSize)
            return {};
        size_t end = off;
        while (end < strtSize && strt[end] != 0)
            ++end;
        return std::string(reinterpret_cast<const char *>(strt + off), end - off);
    };

    std::unordered_map<uint32_t, ClassDef> classes;
    size_t pos = 16;
    while (pos + 8 <= size) {
        const uint8_t *hdr = data + pos;
        const uint32_t sz = LeU32(hdr + 4);
        if (pos + 8 + sz > size)
            break;
        const uint8_t *body = hdr + 8;
        if (std::memcmp(hdr, "STRT", 4) == 0 && strt == nullptr) {
            strt = body;
            strtSize = sz;
        } else if (std::memcmp(hdr, "CLAS", 4) == 0 && sz >= 12u) {
            const uint32_t cnameOff = LeU32(body);
            const uint16_t nfields = LeU16(body + 10);
            if (size_t(12u) + size_t(nfields) * 12u <= sz) {
                ClassDef cdef;
                cdef.name = getStr(cnameOff);
                cdef.fields.reserve(nfields);
                for (uint16_t fi = 0; fi < nfields; ++fi) {
                    const uint8_t *fp = body + 12u + size_t(fi) * 12u;
                    FieldDef fd;
                    fd.name = getStr(LeU32(fp));
                    fd.typeOff = LeU32(fp + 4);
                    fd.flags = LeU32(fp + 8);
                    cdef.fields.push_back(std::move(fd));
                }
                classes.emplace(cnameOff, std::move(cdef));
            }
        } else if ((std::memcmp(hdr, "OBJT", 4) == 0 || std::memcmp(hdr, "DIFF", 4) == 0) && sz >= 4u) {
            const bool isDiff = (std::memcmp(hdr, "DIFF", 4) == 0);
            const uint32_t rootClassOff = LeU32(body);
            const auto cit = classes.find(rootClassOff);
            if (cit == classes.end())
                return false;
            if (outRootClass != nullptr)
                *outRootClass = cit->second.name;
            const uint8_t *cur = body + 4;
            const uint8_t *end = body + sz;
            return ReadValue(cur, end, rootClassOff, isDiff, classes, outRoot, 0);
        }
        pos += 8 + sz;
    }
    return false;
}

} // namespace openck
