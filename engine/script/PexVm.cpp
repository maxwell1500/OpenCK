#include "script/PexVm.hpp"

#include "game/GameSession.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace openck {
namespace {

constexpr uint32_t kPexMagic = 0xFA57C0DEu;
constexpr uint8_t kPexMajor = 3;

std::string LowerAscii(const std::string &text)
{
    std::string out = text;
    for (char &ch : out)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

bool Fail(std::string &error, const std::string &message)
{
    error = message;
    return false;
}

const char *const kOpcodeNames[] = {
    "NOP",          "IADD",           "FADD",          "ISUB",          "FSUB",          "IMUL",
    "FMUL",         "IDIV",           "FDIV",          "IMOD",          "NOT",           "INEG",
    "FNEG",         "ASSIGN",         "CAST",          "CMP_EQ",        "CMP_LT",        "CMP_LE",
    "CMP_GT",       "CMP_GE",         "JMP",           "JMPT",          "JMPF",          "CALLMETHOD",
    "CALLPARENT",   "CALLSTATIC",     "RETURN",        "STRCAT",        "PROPGET",       "PROPSET",
    "ARRAY_CREATE", "ARRAY_LENGTH",   "ARRAY_GETELEMENT", "ARRAY_SETELEMENT", "ARRAY_FINDELEMENT",
    "ARRAY_RFINDELEMENT", "IS",       "STRUCT_CREATE", "STRUCT_GET",    "STRUCT_SET",    "ARRAY_FINDSTRUCT",
    "ARRAY_RFINDSTRUCT", "ARRAY_ADD", "ARRAY_INSERT",  "ARRAY_REMOVELAST", "ARRAY_REMOVE", "ARRAY_CLEAR",
    "ARRAY_GETALLMATCHINGSTRUCTS", "LOCKGUARDS", "UNLOCKGUARDS", "TRYLOCKGUARDS",
};

class ByteReader {
public:
    ByteReader(const uint8_t *data, size_t size, std::string &error, bool littleEndian = false)
        : mData(data), mSize(size), mError(error), mLittleEndian(littleEndian)
    {
    }

    size_t Pos() const { return mPos; }
    size_t Remaining() const { return mPos <= mSize ? mSize - mPos : 0; }
    bool Ok() const { return mOk; }

    bool U8(uint8_t &out)
    {
        if (!Require(1))
            return false;
        out = mData[mPos++];
        return true;
    }
    bool U16(uint16_t &out)
    {
        if (!Require(2))
            return false;
        if (mLittleEndian)
            out = static_cast<uint16_t>(mData[mPos] | (uint16_t(mData[mPos + 1]) << 8));
        else
            out = static_cast<uint16_t>((uint16_t(mData[mPos]) << 8) | mData[mPos + 1]);
        mPos += 2;
        return true;
    }
    bool U32(uint32_t &out)
    {
        if (!Require(4))
            return false;
        if (mLittleEndian)
            out = uint32_t(mData[mPos]) | (uint32_t(mData[mPos + 1]) << 8) | (uint32_t(mData[mPos + 2]) << 16) |
                  (uint32_t(mData[mPos + 3]) << 24);
        else
            out = (uint32_t(mData[mPos]) << 24) | (uint32_t(mData[mPos + 1]) << 16) |
                  (uint32_t(mData[mPos + 2]) << 8) | uint32_t(mData[mPos + 3]);
        mPos += 4;
        return true;
    }
    bool I32(int32_t &out)
    {
        uint32_t bits = 0;
        if (!U32(bits))
            return false;
        out = static_cast<int32_t>(bits);
        return true;
    }
    bool U64(uint64_t &out)
    {
        if (mLittleEndian) {
            uint32_t lo = 0, hi = 0;
            if (!U32(lo) || !U32(hi))
                return false;
            out = (uint64_t(hi) << 32) | uint64_t(lo);
            return true;
        }
        uint32_t hi = 0, lo = 0;
        if (!U32(hi) || !U32(lo))
            return false;
        out = (uint64_t(hi) << 32) | uint64_t(lo);
        return true;
    }
    bool F32(float &out)
    {
        uint32_t bits = 0;
        if (!U32(bits))
            return false;
        std::memcpy(&out, &bits, sizeof(out));
        return true;
    }
    bool String(std::string &out)
    {
        uint16_t len = 0;
        if (!U16(len))
            return false;
        if (!Require(len))
            return false;
        out.assign(reinterpret_cast<const char *>(mData + mPos), len);
        mPos += len;
        return true;
    }
    bool Value(const std::vector<std::string> &strings, PexValue &out)
    {
        out = PexValue{};
        uint8_t type = 0;
        if (!U8(type))
            return false;
        switch (type) {
        case 0:
            out.type = PexValue::Type::Null;
            return true;
        case 1:
        case 2: {
            uint16_t index = 0;
            if (!U16(index))
                return false;
            if (index >= strings.size()) {
                mOk = false;
                mError = "PEX string index out of range";
                return false;
            }
            out.type = type == 1 ? PexValue::Type::Ident : PexValue::Type::String;
            out.stringValue = strings[index];
            return true;
        }
        case 3:
            out.type = PexValue::Type::Int;
            return I32(out.intValue);
        case 4:
            out.type = PexValue::Type::Float;
            return F32(out.floatValue);
        case 5: {
            uint8_t flag = 0;
            if (!U8(flag))
                return false;
            out.type = PexValue::Type::Bool;
            out.boolValue = flag != 0;
            return true;
        }
        default:
            mOk = false;
            mError = "invalid PEX value type " + std::to_string(type);
            return false;
        }
    }
    bool Bytes(size_t count, const uint8_t *&out)
    {
        if (!Require(count))
            return false;
        out = mData + mPos;
        mPos += count;
        return true;
    }

private:
    bool Require(size_t count)
    {
        if (!mOk)
            return false;
        if (count > mSize - mPos) {
            mOk = false;
            mError = "truncated PEX file";
            return false;
        }
        return true;
    }

    const uint8_t *mData = nullptr;
    size_t mSize = 0;
    size_t mPos = 0;
    std::string &mError;
    bool mLittleEndian = false;
    bool mOk = true;
};

bool ReadStringIndex(ByteReader &reader, const std::vector<std::string> &strings, std::string &out, std::string &error,
                     const char *label)
{
    uint16_t index = 0;
    if (!reader.U16(index))
        return false;
    if (index >= strings.size())
        return Fail(error, std::string("PEX ") + label + " string index out of range");
    out = strings[index];
    return true;
}

struct OpcodeShape {
    int fixed = -1;
    bool varargs = false;
    int countIndex = -1;
};

OpcodeShape ShapeForOpcode(uint8_t opcode, bool starfield312 = false)
{
    switch (opcode) {
    case 0x00: return {0, false, -1};
    case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06:
    case 0x07: case 0x08: case 0x09: return {3, false, -1};
    case 0x0A: case 0x0B: case 0x0C: case 0x0D: case 0x0E: return {2, false, -1};
    case 0x0F: case 0x10: case 0x11: case 0x12: case 0x13: return {3, false, -1};
    case 0x14: return {1, false, -1};
    case 0x15: case 0x16: return {2, false, -1};
    case 0x17: return {4, true, 3};
    case 0x18: return {3, true, 2};
    case 0x19: return {4, true, 3};
    case 0x1A: return {1, false, -1};
    case 0x1B: case 0x1C: case 0x1D: return {3, false, -1};
    case 0x1E: case 0x1F: return {2, false, -1};
    case 0x20: case 0x21: return {3, false, -1};
    case 0x22: case 0x23: return {4, false, -1};
    case 0x24: return {3, false, -1}; // IS
    case 0x25: return {1, false, -1}; // STRUCT_CREATE
    case 0x26: case 0x27: return {3, false, -1}; // STRUCT_GET/SET
    case 0x28: case 0x29: return {5, false, -1}; // ARRAY_FINDSTRUCT/RFINDSTRUCT
    case 0x2A: case 0x2B: return {3, false, -1}; // ARRAY_ADD/INSERT
    case 0x2C: return {1, false, -1}; // ARRAY_REMOVELAST
    case 0x2D: return {3, false, -1}; // ARRAY_REMOVE
    case 0x2E: return {1, false, -1}; // ARRAY_CLEAR
    case 0x2F: return starfield312 ? OpcodeShape{6, false, -1} : OpcodeShape{1, true, 0};
    case 0x30: return {1, true, 0}; // LOCKGUARDS (3.12) / UNLOCKGUARDS (3.9)
    case 0x31: return starfield312 ? OpcodeShape{1, true, 0} : OpcodeShape{2, true, 1};
    case 0x32: return starfield312 ? OpcodeShape{2, true, 1} : OpcodeShape{-1, false, -1};
    default: return {-1, false, -1};
    }
}

bool ParseFunctionBody(ByteReader &reader, const std::vector<std::string> &strings, PexFunction &out,
                       PexScript &script, std::string &error)
{
    if (!ReadStringIndex(reader, strings, out.returnType, error, "return type"))
        return false;
    if (!ReadStringIndex(reader, strings, out.docString, error, "function doc"))
        return false;
    if (!reader.U32(out.userFlags) || !reader.U8(out.flags))
        return false;
    uint16_t numParams = 0;
    if (!reader.U16(numParams))
        return false;
    if (numParams > reader.Remaining() / 4u)
        return Fail(error, "truncated PEX function parameters");
    out.params.reserve(numParams);
    for (uint16_t i = 0; i < numParams; ++i) {
        std::string name, type;
        if (!ReadStringIndex(reader, strings, name, error, "parameter name") ||
            !ReadStringIndex(reader, strings, type, error, "parameter type"))
            return false;
        out.params.emplace_back(std::move(name), std::move(type));
    }
    uint16_t numLocals = 0;
    if (!reader.U16(numLocals))
        return false;
    if (numLocals > reader.Remaining() / 4u)
        return Fail(error, "truncated PEX function locals");
    out.locals.reserve(numLocals);
    for (uint16_t i = 0; i < numLocals; ++i) {
        std::string name, type;
        if (!ReadStringIndex(reader, strings, name, error, "local name") ||
            !ReadStringIndex(reader, strings, type, error, "local type"))
            return false;
        out.locals.emplace_back(std::move(name), std::move(type));
    }
    uint16_t numInstructions = 0;
    if (!reader.U16(numInstructions))
        return false;
    if (numInstructions > reader.Remaining())
        return Fail(error, "truncated PEX instruction stream");
    out.instructions.reserve(numInstructions);
    for (uint16_t i = 0; i < numInstructions; ++i) {
        uint8_t opcode = 0;
        if (!reader.U8(opcode))
            return false;
        const OpcodeShape shape = ShapeForOpcode(opcode, script.minorVersion >= 12);
        if (shape.fixed < 0)
            return Fail(error, "unsupported PEX opcode 0x" + std::to_string(opcode));
        PexInstruction instruction;
        instruction.opcode = opcode;
        instruction.args.resize(static_cast<size_t>(shape.fixed));
        for (int a = 0; a < shape.fixed; ++a) {
            if (!reader.Value(strings, instruction.args[static_cast<size_t>(a)]))
                return false;
        }
        if (shape.varargs) {
            const PexValue &countValue = instruction.args[static_cast<size_t>(shape.countIndex)];
            if (countValue.type != PexValue::Type::Int || countValue.intValue < 0 ||
                static_cast<uint64_t>(countValue.intValue) > reader.Remaining())
                return Fail(error, "invalid PEX vararg count");
            const int count = countValue.intValue;
            instruction.args.reserve(instruction.args.size() + static_cast<size_t>(count));
            for (int a = 0; a < count; ++a) {
                PexValue extra;
                if (!reader.Value(strings, extra))
                    return false;
                instruction.args.push_back(std::move(extra));
            }
        }
        out.instructions.push_back(std::move(instruction));
        ++script.instructionCount;
        ++script.opcodeCounts[opcode];
    }
    ++script.functionCount;
    return true;
}

bool ParseDebugInfo(ByteReader &reader, const std::vector<std::string> &strings, PexScript &out, std::string &error,
                    bool fo4)
{
    uint8_t hasDebug = 0;
    if (!reader.U8(hasDebug))
        return false;
    out.hasDebugInfo = hasDebug != 0;
    if (!out.hasDebugInfo)
        return true;
    if (!reader.U64(out.modificationTime))
        return false;
    uint16_t functionCount = 0;
    if (!reader.U16(functionCount))
        return false;
    if (functionCount > reader.Remaining() / 9u)
        return Fail(error, "truncated PEX debug function table");
    out.debugFunctions.reserve(functionCount);
    for (uint16_t i = 0; i < functionCount; ++i) {
        PexDebugFunction debug;
        if (!ReadStringIndex(reader, strings, debug.objectName, error, "debug object") ||
            !ReadStringIndex(reader, strings, debug.stateName, error, "debug state") ||
            !ReadStringIndex(reader, strings, debug.functionName, error, "debug function") || !reader.U8(debug.functionType))
            return false;
        uint16_t instructionCount = 0;
        if (!reader.U16(instructionCount))
            return false;
        if (instructionCount > reader.Remaining() / 2u)
            return Fail(error, "truncated PEX debug line table");
        debug.lineNumbers.resize(instructionCount);
        for (uint16_t l = 0; l < instructionCount; ++l) {
            if (!reader.U16(debug.lineNumbers[l]))
                return false;
        }
        out.debugFunctions.push_back(std::move(debug));
    }
    if (fo4) {
        // FO4 debug blocks carry property groups and struct orders before user flags.
        uint16_t groupCount = 0;
        if (!reader.U16(groupCount) || groupCount > reader.Remaining() / 12u)
            return Fail(error, "truncated PEX debug property groups");
        for (uint16_t g = 0; g < groupCount; ++g) {
            uint16_t ignored = 0;
            if (!reader.U16(ignored) || !reader.U16(ignored) || !reader.U16(ignored))
                return false;
            uint32_t flags = 0;
            uint16_t nameCount = 0;
            if (!reader.U32(flags) || !reader.U16(nameCount) || nameCount > reader.Remaining() / 2u)
                return Fail(error, "truncated PEX debug property group");
            for (uint16_t n = 0; n < nameCount; ++n) {
                if (!reader.U16(ignored))
                    return false;
            }
        }
        uint16_t orderCount = 0;
        if (!reader.U16(orderCount) || orderCount > reader.Remaining() / 6u)
            return Fail(error, "truncated PEX debug struct orders");
        for (uint16_t o = 0; o < orderCount; ++o) {
            uint16_t ignored = 0;
            uint16_t nameCount = 0;
            if (!reader.U16(ignored) || !reader.U16(ignored) || !reader.U16(nameCount) ||
                nameCount > reader.Remaining() / 2u)
                return Fail(error, "truncated PEX debug struct order");
            for (uint16_t n = 0; n < nameCount; ++n) {
                if (!reader.U16(ignored))
                    return false;
            }
        }
    }
    return true;
}

bool ParseObject(ByteReader &reader, const std::vector<std::string> &strings, PexObject &object, PexScript &script,
                 std::string &error, bool fo4, bool starfield)
{
    std::string name;
    if (!ReadStringIndex(reader, strings, name, error, "object name"))
        return false;
    object.name = name;
    uint32_t size = 0;
    if (!reader.U32(size))
        return false;
    if (size < 4)
        return Fail(error, "PEX object size is smaller than its size field");
    const size_t dataSize = static_cast<size_t>(size) - 4u;
    if (dataSize > reader.Remaining())
        return Fail(error, "PEX object data extends past EOF");
    const size_t end = reader.Pos() + dataSize;

    if (!ReadStringIndex(reader, strings, object.parentClassName, error, "parent class") ||
        !ReadStringIndex(reader, strings, object.docString, error, "object doc"))
        return false;
    if (fo4) {
        uint8_t constFlag = 0;
        if (!reader.U8(constFlag))
            return false;
        object.constFlag = constFlag != 0;
    }
    if (!reader.U32(object.userFlags) || !ReadStringIndex(reader, strings, object.autoStateName, error, "auto state"))
        return false;
    auto overrun = [&]() {
        if (reader.Pos() <= end)
            return false;
        error = "PEX object data exceeds its declared size";
        return true;
    };
    if (overrun())
        return false;

    if (fo4) {
        uint16_t numStructs = 0;
        if (!reader.U16(numStructs))
            return false;
        if (overrun())
            return false;
        if (numStructs > (end - reader.Pos()) / 6u)
            return Fail(error, "truncated PEX struct table");
        for (uint16_t i = 0; i < numStructs; ++i) {
            PexStructInfo info;
            if (!ReadStringIndex(reader, strings, info.name, error, "struct name"))
                return false;
            uint16_t numMembers = 0;
            if (!reader.U16(numMembers))
                return false;
            if (overrun())
                return false;
            if (numMembers > (end - reader.Pos()) / 15u)
                return Fail(error, "truncated PEX struct member table");
            for (uint16_t m = 0; m < numMembers; ++m) {
                PexStructMember member;
                uint8_t constFlag = 0;
                if (!ReadStringIndex(reader, strings, member.name, error, "struct member name") ||
                    !ReadStringIndex(reader, strings, member.typeName, error, "struct member type") ||
                    !reader.U32(member.userFlags) || !reader.Value(strings, member.initialValue) ||
                    !reader.U8(constFlag) ||
                    !ReadStringIndex(reader, strings, member.docString, error, "struct member doc"))
                    return false;
                member.constFlag = constFlag != 0;
                info.members.push_back(std::move(member));
            }
            object.structs.push_back(std::move(info));
        }
        if (overrun())
            return false;
    }

    uint16_t numVariables = 0;
    if (!reader.U16(numVariables))
        return false;
    if (overrun())
        return false;
    if (numVariables > (end - reader.Pos()) / 9u)
        return Fail(error, "truncated PEX variable table");
    for (uint16_t i = 0; i < numVariables; ++i) {
        PexVariable variable;
        if (!ReadStringIndex(reader, strings, variable.name, error, "variable name") ||
            !ReadStringIndex(reader, strings, variable.typeName, error, "variable type") ||
            !reader.U32(variable.userFlags) || !reader.Value(strings, variable.initialValue))
            return false;
        if (fo4) {
            uint8_t constFlag = 0;
            if (!reader.U8(constFlag))
                return false;
            variable.constFlag = constFlag != 0;
        }
        object.variables.push_back(std::move(variable));
    }
    if (overrun())
        return false;

    if (starfield) {
        // Starfield (PEX 3.12) stores guard declarations between variables and properties.
        uint16_t numGuards = 0;
        if (!reader.U16(numGuards))
            return false;
        if (overrun())
            return false;
        if (numGuards > (end - reader.Pos()) / 2u)
            return Fail(error, "truncated PEX guard table");
        object.guards.reserve(numGuards);
        for (uint16_t g = 0; g < numGuards; ++g) {
            std::string guardName;
            if (!ReadStringIndex(reader, strings, guardName, error, "guard name"))
                return false;
            object.guards.push_back(std::move(guardName));
        }
        if (overrun())
            return false;
    }

    uint16_t numProperties = 0;
    if (!reader.U16(numProperties))
        return false;
    if (overrun())
        return false;
    if (numProperties > (end - reader.Pos()) / 11u)
        return Fail(error, "truncated PEX property table");
    for (uint16_t i = 0; i < numProperties; ++i) {
        PexProperty prop;
        if (!ReadStringIndex(reader, strings, prop.name, error, "property name") ||
            !ReadStringIndex(reader, strings, prop.typeName, error, "property type") ||
            !ReadStringIndex(reader, strings, prop.docString, error, "property doc") || !reader.U32(prop.userFlags) ||
            !reader.U8(prop.flags))
            return false;
        if (prop.flags & 0x04u) {
            if (!ReadStringIndex(reader, strings, prop.autoVarName, error, "property auto variable"))
                return false;
        }
        if ((prop.flags & 0x05u) == 0x01u) {
            prop.hasGetter = true;
            if (!ParseFunctionBody(reader, strings, prop.getter, script, error))
                return false;
        }
        if ((prop.flags & 0x06u) == 0x02u) {
            prop.hasSetter = true;
            if (!ParseFunctionBody(reader, strings, prop.setter, script, error))
                return false;
        }
        object.properties.push_back(std::move(prop));
    }
    if (overrun())
        return false;

    uint16_t numStates = 0;
    if (!reader.U16(numStates))
        return false;
    if (overrun())
        return false;
    if (numStates > (end - reader.Pos()) / 4u)
        return Fail(error, "truncated PEX state table");
    for (uint16_t s = 0; s < numStates; ++s) {
        PexState state;
        if (!ReadStringIndex(reader, strings, state.name, error, "state name"))
            return false;
        uint16_t numFunctions = 0;
        if (!reader.U16(numFunctions))
            return false;
        if (overrun())
            return false;
        if (numFunctions > (end - reader.Pos()) / 10u)
            return Fail(error, "truncated PEX state function table");
        for (uint16_t f = 0; f < numFunctions; ++f) {
            PexFunction function;
            if (!ReadStringIndex(reader, strings, function.name, error, "function name"))
                return false;
            if (!ParseFunctionBody(reader, strings, function, script, error))
                return false;
            state.functions.push_back(std::move(function));
        }
        object.states.push_back(std::move(state));
    }
    if (overrun())
        return false;

    if (reader.Pos() != end)
        return Fail(error, "PEX object size mismatch");
    return true;
}

PexValue MakeInt(int32_t value)
{
    PexValue out;
    out.type = PexValue::Type::Int;
    out.intValue = value;
    return out;
}
PexValue MakeFloat(float value)
{
    PexValue out;
    out.type = PexValue::Type::Float;
    out.floatValue = value;
    return out;
}
PexValue MakeBool(bool value)
{
    PexValue out;
    out.type = PexValue::Type::Bool;
    out.boolValue = value;
    return out;
}
PexValue MakeString(const std::string &value, PexValue::Type type = PexValue::Type::String)
{
    PexValue out;
    out.type = type;
    out.stringValue = value;
    return out;
}
PexValue MakeObject(const std::string &name)
{
    PexValue out;
    out.type = PexValue::Type::Object;
    out.stringValue = name;
    return out;
}

bool IsNumericType(PexValue::Type type)
{
    return type == PexValue::Type::Int || type == PexValue::Type::Float || type == PexValue::Type::Bool;
}

double NumericValue(const PexValue &value)
{
    switch (value.type) {
    case PexValue::Type::Int: return static_cast<double>(value.intValue);
    case PexValue::Type::Float: return static_cast<double>(value.floatValue);
    case PexValue::Type::Bool: return value.boolValue ? 1.0 : 0.0;
    default: return 0.0;
    }
}

bool Truthy(const PexValue &value)
{
    switch (value.type) {
    case PexValue::Type::Null: return false;
    case PexValue::Type::Bool: return value.boolValue;
    case PexValue::Type::Int: return value.intValue != 0;
    case PexValue::Type::Float: return value.floatValue != 0.0f;
    case PexValue::Type::String:
    case PexValue::Type::Ident:
    case PexValue::Type::Object: return !value.stringValue.empty();
    case PexValue::Type::Array: return value.arrayValue != nullptr;
    case PexValue::Type::Struct: return value.structValue != nullptr;
    }
    return false;
}

int32_t ToInt(const PexValue &value)
{
    switch (value.type) {
    case PexValue::Type::Int: return value.intValue;
    case PexValue::Type::Float: return static_cast<int32_t>(value.floatValue);
    case PexValue::Type::Bool: return value.boolValue ? 1 : 0;
    case PexValue::Type::String:
    case PexValue::Type::Ident: return static_cast<int32_t>(std::strtol(value.stringValue.c_str(), nullptr, 10));
    default: return 0;
    }
}

float ToFloat(const PexValue &value)
{
    switch (value.type) {
    case PexValue::Type::Float: return value.floatValue;
    case PexValue::Type::Int: return static_cast<float>(value.intValue);
    case PexValue::Type::Bool: return value.boolValue ? 1.0f : 0.0f;
    case PexValue::Type::String:
    case PexValue::Type::Ident: return static_cast<float>(std::strtod(value.stringValue.c_str(), nullptr));
    default: return 0.0f;
    }
}

std::string ToString(const PexValue &value)
{
    switch (value.type) {
    case PexValue::Type::String:
    case PexValue::Type::Ident:
    case PexValue::Type::Object: return value.stringValue;
    case PexValue::Type::Int: return std::to_string(value.intValue);
    case PexValue::Type::Float: {
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer), "%.6g", static_cast<double>(value.floatValue));
        return buffer;
    }
    case PexValue::Type::Bool: return value.boolValue ? "True" : "False";
    case PexValue::Type::Array: return "[array]";
    case PexValue::Type::Struct: return value.structTypeName.empty() ? "[struct]" : ("[struct " + value.structTypeName + "]");
    case PexValue::Type::Null: return "";
    }
    return "";
}

PexValue ConvertValue(const PexValue &value, const std::string &typeName)
{
    const std::string type = LowerAscii(typeName);
    if (type == "bool") return MakeBool(Truthy(value));
    if (type == "int") return MakeInt(ToInt(value));
    if (type == "float") return MakeFloat(ToFloat(value));
    if (type == "string") return MakeString(ToString(value));
    return value;
}

bool ValuesEqual(const PexValue &a, const PexValue &b)
{
    if (IsNumericType(a.type) && IsNumericType(b.type))
        return NumericValue(a) == NumericValue(b);
    if ((a.type == PexValue::Type::String || a.type == PexValue::Type::Ident || a.type == PexValue::Type::Object) &&
        (b.type == PexValue::Type::String || b.type == PexValue::Type::Ident || b.type == PexValue::Type::Object))
        return a.stringValue == b.stringValue;
    if (a.type == PexValue::Type::Null && b.type == PexValue::Type::Null)
        return true;
    if (a.type == PexValue::Type::Struct && b.type == PexValue::Type::Struct)
        return a.structValue == b.structValue;
    return false;
}

std::string FormatValue(const PexValue &value)
{
    switch (value.type) {
    case PexValue::Type::Null: return "null";
    case PexValue::Type::Int: return std::to_string(value.intValue);
    case PexValue::Type::Float: {
        char buffer[64];
        std::snprintf(buffer, sizeof(buffer), "%.7g", static_cast<double>(value.floatValue));
        return buffer;
    }
    case PexValue::Type::Bool: return value.boolValue ? "true" : "false";
    case PexValue::Type::Ident: return value.stringValue;
    case PexValue::Type::String: return "\"" + value.stringValue + "\"";
    case PexValue::Type::Object: return "object(" + value.stringValue + ")";
    case PexValue::Type::Array: return "[array]";
    case PexValue::Type::Struct: return value.structTypeName.empty() ? "struct" : ("struct(" + value.structTypeName + ")");
    }
    return "null";
}

std::string TrimObjectName(const std::string &raw)
{
    std::string name = raw;
    if (name.size() > 2 && name[0] == ':' && name[1] == ':')
        name.erase(0, 2);
    if (name.size() > 4 && name.compare(name.size() - 4, 4, "_var") == 0)
        name.erase(name.size() - 4);
    return name;
}

} // namespace

struct PexVm::Impl {
    std::unordered_map<std::string, PexValue> scriptVariables;
    std::map<std::string, std::string> scriptVarTypes;
};

const PexFunction *PexObject::FindFunction(const std::string &functionName, const std::string &stateName) const
{
    const std::string wanted = LowerAscii(functionName);
    const std::string wantedState = LowerAscii(stateName);
    const PexState *preferred = nullptr;
    for (const PexState &state : states) {
        if (wantedState.empty()) {
            if (state.name.empty()) {
                preferred = &state;
                break;
            }
        } else if (LowerAscii(state.name) == wantedState) {
            preferred = &state;
            break;
        }
    }
    if (preferred == nullptr && wantedState.empty() && !states.empty())
        preferred = &states[0];
    auto search = [&](const PexState *state) -> const PexFunction * {
        if (state == nullptr)
            return nullptr;
        for (const PexFunction &function : state->functions) {
            if (LowerAscii(function.name) == wanted)
                return &function;
        }
        return nullptr;
    };
    if (const PexFunction *found = search(preferred))
        return found;
    for (const PexState &state : states) {
        if (&state == preferred)
            continue;
        for (const PexFunction &function : state.functions) {
            if (LowerAscii(function.name) == wanted)
                return &function;
        }
    }
    return nullptr;
}

const char *PexVm::OpcodeName(uint8_t opcode)
{
    if (opcode < sizeof(kOpcodeNames) / sizeof(kOpcodeNames[0]))
        return kOpcodeNames[opcode];
    return "UNKNOWN";
}

bool PexVm::Parse(const uint8_t *data, size_t size, PexScript &out, std::string &error)
{
    out = PexScript{};
    error.clear();
    if (data == nullptr || size < 20)
        return Fail(error, "truncated PEX header");
    const uint32_t magicLe =
        uint32_t(data[0]) | (uint32_t(data[1]) << 8) | (uint32_t(data[2]) << 16) | (uint32_t(data[3]) << 24);
    const uint32_t magicBe = (uint32_t(data[0]) << 24) | (uint32_t(data[1]) << 16) | (uint32_t(data[2]) << 8) |
                             uint32_t(data[3]);
    bool littleEndian = false;
    if (magicLe == kPexMagic && magicBe != kPexMagic)
        littleEndian = true;
    else if (magicBe != kPexMagic)
        return Fail(error, "invalid PEX magic");
    ByteReader reader(data, size, error, littleEndian);
    if (!reader.U32(out.magic) || out.magic != kPexMagic)
        return Fail(error, "invalid PEX magic");
    if (!reader.U8(out.majorVersion) || !reader.U8(out.minorVersion))
        return Fail(error, "truncated PEX version");
    if (out.majorVersion != kPexMajor ||
        (out.minorVersion != 1 && out.minorVersion != 2 && out.minorVersion != 9 && out.minorVersion != 12))
        return Fail(error, "unsupported PEX version " + std::to_string(out.majorVersion) + "." +
                              std::to_string(out.minorVersion));
    if ((out.minorVersion == 9 || out.minorVersion == 12) && !littleEndian)
        return Fail(error, "PEX 3." + std::to_string(out.minorVersion) + " must be little-endian");
    const bool fo4 = littleEndian;
    const bool starfield = littleEndian && out.minorVersion >= 12;
    if (!reader.U16(out.gameId) || !reader.U64(out.compilationTime))
        return Fail(error, "truncated PEX header fields");
    if (!reader.String(out.sourceFileName) || !reader.String(out.userName) || !reader.String(out.machineName))
        return Fail(error, "truncated PEX header strings");
    uint16_t stringCount = 0;
    if (!reader.U16(stringCount) || stringCount > reader.Remaining() / 2u)
        return Fail(error, "truncated PEX string table");
    out.strings.reserve(stringCount);
    for (uint16_t i = 0; i < stringCount; ++i) {
        std::string text;
        if (!reader.String(text))
            return false;
        out.strings.push_back(std::move(text));
    }
    if (!ParseDebugInfo(reader, out.strings, out, error, fo4))
        return false;
    uint16_t userFlagCount = 0;
    if (!reader.U16(userFlagCount) || userFlagCount > reader.Remaining() / 3u)
        return Fail(error, "truncated PEX user flag table");
    out.userFlags.reserve(userFlagCount);
    for (uint16_t i = 0; i < userFlagCount; ++i) {
        PexUserFlag flag;
        if (!ReadStringIndex(reader, out.strings, flag.name, error, "user flag") || !reader.U8(flag.flagIndex))
            return false;
        out.userFlags.push_back(std::move(flag));
    }
    uint16_t objectCount = 0;
    if (!reader.U16(objectCount) || objectCount > reader.Remaining() / 7u)
        return Fail(error, "truncated PEX object table");
    out.objects.reserve(objectCount);
    for (uint16_t i = 0; i < objectCount; ++i) {
        PexObject object;
        if (!ParseObject(reader, out.strings, object, out, error, fo4, starfield))
            return false;
        out.objects.push_back(std::move(object));
    }
    if (reader.Pos() != size)
        return Fail(error, "trailing bytes after PEX objects");
    // Attach debug line numbers to the matching functions.
    for (const PexDebugFunction &debug : out.debugFunctions) {
        for (PexObject &object : out.objects) {
            if (LowerAscii(object.name) != LowerAscii(debug.objectName))
                continue;
            for (PexState &state : object.states) {
                if (LowerAscii(state.name) != LowerAscii(debug.stateName))
                    continue;
                for (PexFunction &function : state.functions) {
                    if (LowerAscii(function.name) == LowerAscii(debug.functionName) &&
                        debug.lineNumbers.size() == function.instructions.size()) {
                        function.lineNumbers.assign(debug.lineNumbers.begin(), debug.lineNumbers.end());
                        for (size_t k = 0; k < function.instructions.size(); ++k)
                            function.instructions[k].sourceLine = debug.lineNumbers[k];
                    }
                }
            }
        }
    }
    return true;
}

bool PexVm::ParseFile(const std::string &path, PexScript &out, std::string &error)
{
    out = PexScript{};
    error.clear();
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        return Fail(error, "cannot open PEX file '" + path + "'");
    file.seekg(0, std::ios::end);
    const std::streamoff length = file.tellg();
    if (length <= 0 || length > 16ll * 1024ll * 1024ll)
        return Fail(error, "PEX file has an invalid size");
    file.seekg(0, std::ios::beg);
    std::vector<uint8_t> bytes(static_cast<size_t>(length));
    if (!file.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
        return Fail(error, "failed to read PEX file '" + path + "'");
    return Parse(bytes.data(), bytes.size(), out, error);
}

std::string PexVm::DisassembleScript(const PexScript &script)
{
    std::ostringstream out;
    out << "; PEX " << int(script.majorVersion) << "." << int(script.minorVersion) << " gameId=" << script.gameId
        << " source=\"" << script.sourceFileName << "\" user=\"" << script.userName << "\" machine=\""
        << script.machineName << "\" strings=" << script.strings.size()
        << " debug=" << (script.hasDebugInfo ? "yes" : "no") << " objects=" << script.objects.size() << "\n";
    auto disassembleFunction = [&](const PexFunction &function, const char *indent) {
        out << indent << "Function " << function.name << "(";
        for (size_t i = 0; i < function.params.size(); ++i) {
            if (i != 0)
                out << ", ";
            out << function.params[i].second << " " << function.params[i].first;
        }
        out << ") -> " << function.returnType << " flags=0x" << std::hex << int(function.flags) << std::dec << "\n";
        for (const auto &local : function.locals)
            out << indent << "  .local " << local.second << " " << local.first << "\n";
        for (size_t i = 0; i < function.instructions.size(); ++i) {
            const PexInstruction &instruction = function.instructions[i];
            out << indent << "  " << i << ": " << OpcodeName(instruction.opcode);
            for (const PexValue &arg : instruction.args)
                out << " " << FormatValue(arg);
            if (instruction.sourceLine != 0)
                out << " ; line " << instruction.sourceLine;
            out << "\n";
        }
    };
    for (const PexObject &object : script.objects) {
        out << "Object " << object.name;
        if (!object.parentClassName.empty())
            out << " extends " << object.parentClassName;
        out << "\n";
        for (const PexVariable &variable : object.variables)
            out << "  Variable " << variable.name << ": " << variable.typeName << " = "
                << FormatValue(variable.initialValue) << "\n";
        for (const PexProperty &property : object.properties) {
            out << "  Property " << property.name << ": " << property.typeName << " flags=0x" << std::hex
                << int(property.flags) << std::dec;
            if (!property.autoVarName.empty())
                out << " auto=" << property.autoVarName;
            out << "\n";
            if (property.hasGetter)
                disassembleFunction(property.getter, "    ");
            if (property.hasSetter)
                disassembleFunction(property.setter, "    ");
        }
        for (const PexState &state : object.states) {
            out << "  State \"" << state.name << "\"\n";
            for (const PexFunction &function : state.functions)
                disassembleFunction(function, "    ");
        }
    }
    return out.str();
}

PexVm::PexVm() : mImpl(std::make_unique<Impl>()) {}

PexVm::~PexVm() = default;

bool PexVm::Load(const uint8_t *data, size_t size, std::string *error)
{
    PexScript script;
    std::string parseError;
    if (!Parse(data, size, script, parseError)) {
        if (error != nullptr)
            *error = parseError;
        return false;
    }
    return LoadScript(std::move(script), error);
}

bool PexVm::LoadFile(const std::string &path, std::string *error)
{
    PexScript script;
    std::string parseError;
    if (!ParseFile(path, script, parseError)) {
        if (error != nullptr)
            *error = parseError;
        return false;
    }
    return LoadScript(std::move(script), error);
}

bool PexVm::LoadScript(PexScript script, std::string *error)
{
    if (script.objects.empty()) {
        if (error != nullptr)
            *error = "PEX script has no objects";
        return false;
    }
    mScript = std::move(script);
    mImpl->scriptVariables.clear();
    mImpl->scriptVarTypes.clear();
    for (const PexVariable &variable : mScript.objects.front().variables) {
        const std::string key = LowerAscii(variable.name);
        mImpl->scriptVariables[key] = variable.initialValue;
        mImpl->scriptVarTypes[key] = variable.typeName;
    }
    for (const PexProperty &prop : mScript.objects.front().properties) {
        if (!prop.autoVarName.empty())
            mImpl->scriptVarTypes[LowerAscii(prop.autoVarName)] = prop.typeName;
    }
    if (error != nullptr)
        error->clear();
    return true;
}

void PexVm::Clear()
{
    mScript = PexScript{};
    mImpl->scriptVariables.clear();
    mImpl->scriptVarTypes.clear();
}

void PexVm::ClearState()
{
    mImpl->scriptVariables.clear();
    if (!mScript.objects.empty()) {
        for (const PexVariable &variable : mScript.objects.front().variables)
            mImpl->scriptVariables[LowerAscii(variable.name)] = variable.initialValue;
    }
}

void PexVm::SetHost(PexHost host) { mHost = std::move(host); }

void PexVm::SetInstructionLimit(uint64_t limit) { mInstructionLimit = limit; }

void PexVm::SetVariable(const std::string &name, const PexValue &value)
{
    if (mImpl)
        mImpl->scriptVariables[LowerAscii(name)] = value;
}

PexValue PexVm::GetVariable(const std::string &name) const
{
    if (!mImpl)
        return PexValue{};
    const auto it = mImpl->scriptVariables.find(LowerAscii(name));
    return it == mImpl->scriptVariables.end() ? PexValue{} : it->second;
}

PexExecutionResult PexVm::Execute(const std::string &functionName, const std::string &stateName,
                                  const std::vector<PexValue> &args)
{
    PexExecutionResult result;
    result.instructionLimit = mInstructionLimit;
    result.error.clear();
    if (mScript.objects.empty()) {
        result.error = "PEX script is not loaded";
        return result;
    }
    const PexObject &object = mScript.objects.front();
    const PexFunction *function = object.FindFunction(functionName, stateName);
    if (function == nullptr) {
        result.error = "PEX function '" + functionName + "' not found";
        return result;
    }

    std::unordered_map<std::string, PexValue> vars = mImpl->scriptVariables;
    std::map<std::string, std::string> varTypes = mImpl->scriptVarTypes;
    for (const auto &param : function->params) {
        const std::string key = LowerAscii(param.first);
        vars[key] = PexValue{};
        varTypes[key] = param.second;
    }
    for (const auto &local : function->locals) {
        const std::string key = LowerAscii(local.first);
        vars[key] = PexValue{};
        varTypes[key] = local.second;
    }
    for (size_t i = 0; i < function->params.size() && i < args.size(); ++i)
        vars[LowerAscii(function->params[i].first)] = args[i];

    auto readVar = [&](const std::string &name) -> PexValue {
        const auto it = vars.find(LowerAscii(name));
        return it == vars.end() ? PexValue{} : it->second;
    };
    auto writeVar = [&](const std::string &name, const PexValue &value) {
        if (!name.empty())
            vars[LowerAscii(name)] = value;
    };
    auto eval = [&](const PexValue &operand) -> PexValue {
        if (operand.type == PexValue::Type::Ident)
            return readVar(operand.stringValue);
        return operand;
    };
    auto rawIdent = [](const PexValue &operand) -> std::string {
        if (operand.type == PexValue::Type::Ident || operand.type == PexValue::Type::String)
            return operand.stringValue;
        return {};
    };
    auto objectName = [&](const PexValue &raw, const PexValue &evaluated) -> std::string {
        if ((evaluated.type == PexValue::Type::Object || evaluated.type == PexValue::Type::String ||
             evaluated.type == PexValue::Type::Ident) &&
            !evaluated.stringValue.empty())
            return evaluated.stringValue;
        if (raw.type == PexValue::Type::Ident || raw.type == PexValue::Type::String)
            return TrimObjectName(raw.stringValue);
        return {};
    };
    auto assign = [&](const PexValue &dest, const PexValue &value) {
        if (dest.type == PexValue::Type::Ident || dest.type == PexValue::Type::String)
            writeVar(dest.stringValue, value);
    };
    auto propertyFor = [&](const std::string &name) -> const PexProperty * {
        const std::string wanted = LowerAscii(name);
        for (const PexProperty &prop : object.properties) {
            if (LowerAscii(prop.name) == wanted)
                return &prop;
        }
        return nullptr;
    };
    auto arrayOf = [&](const PexValue &operand, bool create) -> std::shared_ptr<std::vector<PexValue>> {
        if (operand.type == PexValue::Type::Ident) {
            const std::string key = LowerAscii(operand.stringValue);
            auto it = vars.find(key);
            if (it == vars.end() || it->second.type != PexValue::Type::Array || !it->second.arrayValue) {
                if (!create)
                    return nullptr;
                PexValue array;
                array.type = PexValue::Type::Array;
                array.arrayValue = std::make_shared<std::vector<PexValue>>();
                vars[key] = array;
                return vars[key].arrayValue;
            }
            return it->second.arrayValue;
        }
        return nullptr;
    };
    auto dispatch = [&](const std::string &scriptName, const std::string &methodName, const PexValue &selfRaw,
                        const PexValue &selfEval, const std::vector<PexValue> &argsEval,
                        const std::vector<PexValue> &argsRaw, PexValue &out) {
        out = PexValue{};
        const std::string method = LowerAscii(methodName);
        const std::string script = LowerAscii(scriptName);
        auto argString = [&](size_t index) -> std::string {
            if (index >= argsEval.size())
                return {};
            if (argsEval[index].type == PexValue::Type::String || argsEval[index].type == PexValue::Type::Ident ||
                argsEval[index].type == PexValue::Type::Object)
                return argsEval[index].stringValue;
            if (argsEval[index].type == PexValue::Type::Null && index < argsRaw.size() &&
                (argsRaw[index].type == PexValue::Type::Ident || argsRaw[index].type == PexValue::Type::String))
                return argsRaw[index].stringValue;
            return ToString(argsEval[index]);
        };
        auto argNumber = [&](size_t index) -> float {
            if (index >= argsEval.size())
                return 0.0f;
            return ToFloat(argsEval[index]);
        };
        auto argInt = [&](size_t index, int fallback) -> int {
            if (index >= argsEval.size() || argsEval[index].type == PexValue::Type::Null)
                return fallback;
            return ToInt(argsEval[index]);
        };
        auto argObject = [&](size_t index) -> std::string {
            if (index >= argsEval.size())
                return {};
            return objectName(index < argsRaw.size() ? argsRaw[index] : PexValue{}, argsEval[index]);
        };

        if (method == "getplayer" && (script == "game" || script.empty())) {
            out = MakeObject("Player");
            return;
        }
        if (method == "setstage") {
            if (mHost.setStage)
                mHost.setStage(objectName(selfRaw, selfEval), argInt(0, 0));
            return;
        }
        if (method == "getstage") {
            const int stage = mHost.getStage ? mHost.getStage(objectName(selfRaw, selfEval)) : 0;
            out = MakeInt(stage);
            return;
        }
        if (method == "getstagedone") {
            const bool done = mHost.getStageDone ? mHost.getStageDone(objectName(selfRaw, selfEval), argInt(0, 0)) : false;
            out = MakeBool(done);
            return;
        }
        if (method == "additem") {
            const bool ok = mHost.addItem ? mHost.addItem(argObject(0), argInt(1, 1)) : false;
            out = MakeBool(ok);
            return;
        }
        if (method == "removeitem") {
            const bool ok = mHost.removeItem ? mHost.removeItem(argObject(0), argInt(1, 1)) : false;
            out = MakeBool(ok);
            return;
        }
        if (method == "getitemcount") {
            const int count = mHost.getItemCount ? mHost.getItemCount(argObject(0)) : 0;
            out = MakeInt(count);
            return;
        }
        if (method == "showmessage" || method == "notification" || method == "messagebox") {
            const std::string text = argString(0);
            result.logs.push_back(text);
            if (mHost.showMessage)
                mHost.showMessage(text);
            return;
        }
        if (method == "trace") {
            const std::string text = argString(0);
            result.logs.push_back("trace: " + text);
            if (mHost.trace)
                mHost.trace(text);
            return;
        }
        if (method == "modactorvalue") {
            const std::string actorValue = argString(0);
            if (mHost.modActorValue)
                mHost.modActorValue(actorValue, argNumber(1));
            return;
        }
        if (method == "getactorvalue") {
            out = MakeFloat(mHost.getActorValue ? mHost.getActorValue(argString(0)) : 0.0f);
            return;
        }
        if (mHost.callNative) {
            out = mHost.callNative(scriptName, methodName, selfEval, argsEval);
            return;
        }
        ++result.unknownNativeCalls;
        result.logs.push_back("unknown native: " + scriptName + "." + methodName);
    };

    const std::vector<PexInstruction> &instructions = function->instructions;
    std::unordered_set<std::string> lockedGuards;
    size_t pc = 0;
    bool finished = false;
    while (pc < instructions.size()) {
        if (mInstructionLimit > 0 && result.instructionsExecuted >= mInstructionLimit) {
            result.watchdogTripped = true;
            result.error = "Papyrus instruction limit exceeded";
            break;
        }
        const PexInstruction &instruction = instructions[pc];
        if (mDebugCallback) {
            const uint32_t srcLine = instruction.sourceLine != 0
                                         ? instruction.sourceLine
                                         : (pc < function->lineNumbers.size() ? function->lineNumbers[pc] : 0u);
            const bool bpHit = srcLine != 0 && (HasBreakpoint(object.name, srcLine) ||
                                                HasBreakpoint(mScript.sourceFileName, srcLine));
            if (mStepping || bpHit) {
                PexDebugFrame frame;
                frame.objectName = object.name;
                frame.stateName = stateName;
                frame.functionName = function->name;
                frame.sourceLine = srcLine;
                frame.pc = pc;
                for (const auto &kv : vars)
                    frame.locals[kv.first] = ToString(kv.second);
                const PexDebugAction action = mDebugCallback(frame);
                if (action == PexDebugAction::Stop) {
                    result.stoppedByDebugger = true;
                    result.error = "Stopped by debugger";
                    mStepping = false;
                    break;
                } else if (action == PexDebugAction::Step || action == PexDebugAction::StepOver) {
                    mStepping = true;
                } else {
                    mStepping = false;
                }
            }
        }
        ++result.instructionsExecuted;
        const uint8_t op = instruction.opcode;
        const std::vector<PexValue> &a = instruction.args;
        size_t nextPc = pc + 1;
        auto fail = [&](const std::string &message) {
            result.error = message;
            pc = instructions.size();
        };
        auto jumpTo = [&](int32_t offset) -> bool {
            const int64_t target = static_cast<int64_t>(pc) + static_cast<int64_t>(offset);
            if (target < 0) {
                fail("PEX jump target is negative");
                return false;
            }
            if (static_cast<uint64_t>(target) >= instructions.size()) {
                nextPc = instructions.size();
                return true;
            }
            nextPc = static_cast<size_t>(target);
            return true;
        };

        switch (op) {
        case 0x00: break; // NOP
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x04:
        case 0x05:
        case 0x06:
        case 0x07:
        case 0x08:
        case 0x09: {
            const PexValue lhs = eval(a[1]);
            const PexValue rhs = eval(a[2]);
            if (op == 0x01 || op == 0x03 || op == 0x05 || op == 0x07 || op == 0x09) {
                const int64_t x = ToInt(lhs);
                const int64_t y = ToInt(rhs);
                int32_t value = 0;
                if (op == 0x01) value = static_cast<int32_t>(static_cast<uint32_t>(x) + static_cast<uint32_t>(y));
                else if (op == 0x03) value = static_cast<int32_t>(static_cast<uint32_t>(x) - static_cast<uint32_t>(y));
                else if (op == 0x05) value = static_cast<int32_t>(static_cast<uint32_t>(x) * static_cast<uint32_t>(y));
                else if (y == 0) {
                    fail("integer division by zero");
                    break;
                } else if (op == 0x07) {
                    value = (x == std::numeric_limits<int32_t>::min() && y == -1)
                                ? std::numeric_limits<int32_t>::min()
                                : static_cast<int32_t>(x / y);
                } else {
                    value = (x == std::numeric_limits<int32_t>::min() && y == -1) ? 0 : static_cast<int32_t>(x % y);
                }
                assign(a[0], MakeInt(value));
            } else {
                const float x = ToFloat(lhs);
                const float y = ToFloat(rhs);
                float value = 0.0f;
                if (op == 0x02) value = x + y;
                else if (op == 0x04) value = x - y;
                else if (op == 0x06) value = x * y;
                else value = x / y;
                assign(a[0], MakeFloat(value));
            }
            break;
        }
        case 0x0A: assign(a[0], MakeBool(!Truthy(eval(a[1])))); break;
        case 0x0B: assign(a[0], MakeInt(-ToInt(eval(a[1])))); break;
        case 0x0C: assign(a[0], MakeFloat(-ToFloat(eval(a[1])))); break;
        case 0x0D: assign(a[0], eval(a[1])); break;
        case 0x0E: {
            const std::string destName = rawIdent(a[0]);
            const auto typeIt = varTypes.find(LowerAscii(destName));
            const std::string typeName = typeIt == varTypes.end() ? std::string() : typeIt->second;
            assign(a[0], ConvertValue(eval(a[1]), typeName));
            break;
        }
        case 0x0F:
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13: {
            const PexValue lhs = eval(a[1]);
            const PexValue rhs = eval(a[2]);
            int cmp = 0;
            if (IsNumericType(lhs.type) && IsNumericType(rhs.type)) {
                const double x = NumericValue(lhs);
                const double y = NumericValue(rhs);
                cmp = x < y ? -1 : (x > y ? 1 : 0);
            } else if (lhs.type == PexValue::Type::Null && rhs.type == PexValue::Type::Null) {
                cmp = 0;
            } else {
                const std::string x = ToString(lhs);
                const std::string y = ToString(rhs);
                cmp = x < y ? -1 : (x > y ? 1 : 0);
            }
            bool value = false;
            if (op == 0x0F) value = cmp == 0;
            else if (op == 0x10) value = cmp < 0;
            else if (op == 0x11) value = cmp <= 0;
            else if (op == 0x12) value = cmp > 0;
            else value = cmp >= 0;
            assign(a[0], MakeBool(value));
            break;
        }
        case 0x14: {
            const int32_t offset = ToInt(eval(a[0]));
            jumpTo(offset);
            break;
        }
        case 0x15:
        case 0x16: {
            const bool cond = Truthy(eval(a[0]));
            if ((op == 0x15 && cond) || (op == 0x16 && !cond)) {
                const int32_t offset = ToInt(eval(a[1]));
                jumpTo(offset);
            }
            break;
        }
        case 0x17: { // CALLMETHOD [method, self, dest, argCount, args...]
            const std::string methodName = rawIdent(a[0]);
            const PexValue selfEval = eval(a[1]);
            const int count = std::max(0, a[3].intValue);
            const size_t available = a.size() > 4 ? a.size() - 4 : 0;
            const int argCount = std::min(count, static_cast<int>(available));
            std::vector<PexValue> argsEval(static_cast<size_t>(argCount));
            std::vector<PexValue> argsRaw;
            argsRaw.reserve(static_cast<size_t>(argCount));
            for (int i = 0; i < argCount; ++i) {
                argsRaw.push_back(a[4 + static_cast<size_t>(i)]);
                argsEval[static_cast<size_t>(i)] = eval(a[4 + static_cast<size_t>(i)]);
            }
            PexValue ret;
            dispatch({}, methodName, a[1], selfEval, argsEval, argsRaw, ret);
            assign(a[2], ret);
            break;
        }
        case 0x18: { // CALLPARENT [method, dest, argCount, args...]
            const std::string methodName = rawIdent(a[0]);
            const int count = std::max(0, a[2].intValue);
            const size_t available = a.size() > 3 ? a.size() - 3 : 0;
            const int argCount = std::min(count, static_cast<int>(available));
            std::vector<PexValue> argsEval(static_cast<size_t>(argCount));
            std::vector<PexValue> argsRaw;
            argsRaw.reserve(static_cast<size_t>(argCount));
            for (int i = 0; i < argCount; ++i) {
                argsRaw.push_back(a[3 + static_cast<size_t>(i)]);
                argsEval[static_cast<size_t>(i)] = eval(a[3 + static_cast<size_t>(i)]);
            }
            PexValue ret;
            PexValue self;
            dispatch({}, methodName, PexValue{}, self, argsEval, argsRaw, ret);
            assign(a[1], ret);
            break;
        }
        case 0x19: { // CALLSTATIC [script, method, dest, argCount, args...]
            const std::string scriptName = rawIdent(a[0]);
            const std::string methodName = rawIdent(a[1]);
            const int count = std::max(0, a[3].intValue);
            const size_t available = a.size() > 4 ? a.size() - 4 : 0;
            const int argCount = std::min(count, static_cast<int>(available));
            std::vector<PexValue> argsEval(static_cast<size_t>(argCount));
            std::vector<PexValue> argsRaw;
            argsRaw.reserve(static_cast<size_t>(argCount));
            for (int i = 0; i < argCount; ++i) {
                argsRaw.push_back(a[4 + static_cast<size_t>(i)]);
                argsEval[static_cast<size_t>(i)] = eval(a[4 + static_cast<size_t>(i)]);
            }
            PexValue ret;
            dispatch(scriptName, methodName, PexValue{}, PexValue{}, argsEval, argsRaw, ret);
            assign(a[2], ret);
            break;
        }
        case 0x1A: // RETURN
            result.returnValue = eval(a[0]);
            finished = true;
            pc = instructions.size();
            continue;
        case 0x1B:
            assign(a[0], MakeString(ToString(eval(a[1])) + ToString(eval(a[2]))));
            break;
        case 0x1C: { // PROPGET [propName, receiver, dest]
            const std::string propName = rawIdent(a[0]);
            const PexProperty *prop = propertyFor(propName);
            PexValue value;
            if (prop != nullptr && !prop->autoVarName.empty())
                value = readVar(prop->autoVarName);
            else if (!propName.empty())
                value = readVar("::" + propName + "_var");
            if (value.type == PexValue::Type::Null && prop == nullptr)
                value = readVar(propName);
            assign(a[2], value);
            break;
        }
        case 0x1D: { // PROPSET [propName, receiver, value]
            const std::string propName = rawIdent(a[0]);
            const PexProperty *prop = propertyFor(propName);
            const PexValue value = eval(a[2]);
            if (prop != nullptr && !prop->autoVarName.empty())
                writeVar(prop->autoVarName, value);
            else if (!propName.empty())
                writeVar("::" + propName + "_var", value);
            break;
        }
        case 0x1E: { // ARRAY_CREATE [dest, size]
            int size = std::max(0, ToInt(eval(a[1])));
            if (size > 1000000)
                size = 1000000;
            PexValue array;
            array.type = PexValue::Type::Array;
            array.arrayValue = std::make_shared<std::vector<PexValue>>(static_cast<size_t>(size));
            assign(a[0], array);
            break;
        }
        case 0x1F: { // ARRAY_LENGTH [dest, array]
            const PexValue array = eval(a[1]);
            const int32_t len = (array.type == PexValue::Type::Array && array.arrayValue)
                                    ? static_cast<int32_t>(array.arrayValue->size())
                                    : 0;
            assign(a[0], MakeInt(len));
            break;
        }
        case 0x20: { // ARRAY_GETELEMENT [dest, array, index]
            const PexValue array = eval(a[1]);
            const int index = ToInt(eval(a[2]));
            PexValue value;
            if (array.type == PexValue::Type::Array && array.arrayValue && index >= 0 &&
                static_cast<size_t>(index) < array.arrayValue->size())
                value = (*array.arrayValue)[static_cast<size_t>(index)];
            assign(a[0], value);
            break;
        }
        case 0x21: { // ARRAY_SETELEMENT [array, index, value]
            auto array = arrayOf(a[0], true);
            const int index = ToInt(eval(a[1]));
            if (array && index >= 0 && static_cast<size_t>(index) < array->size())
                (*array)[static_cast<size_t>(index)] = eval(a[2]);
            break;
        }
        case 0x22:
        case 0x23: { // ARRAY_[R]FINDELEMENT [array, dest, value, startIdx]
            const PexValue array = eval(a[0]);
            const PexValue needle = eval(a[2]);
            int start = ToInt(eval(a[3]));
            int found = -1;
            if (array.type == PexValue::Type::Array && array.arrayValue) {
                const int size = static_cast<int>(array.arrayValue->size());
                if (op == 0x22) {
                    if (start < 0)
                        start = 0;
                    for (int i = start; i < size; ++i) {
                        if (ValuesEqual((*array.arrayValue)[static_cast<size_t>(i)], needle)) {
                            found = i;
                            break;
                        }
                    }
                } else {
                    if (start < 0 || start >= size)
                        start = size - 1;
                    for (int i = start; i >= 0; --i) {
                        if (ValuesEqual((*array.arrayValue)[static_cast<size_t>(i)], needle)) {
                            found = i;
                            break;
                        }
                    }
                }
            }
            assign(a[1], MakeInt(found));
            break;
        }
        case 0x2A: { // ARRAY_ADD [array, value, count]
            auto array = arrayOf(a[0], true);
            if (array) {
                const PexValue value = eval(a[1]);
                int count = a.size() > 2 ? ToInt(eval(a[2])) : 1;
                if (count < 0)
                    count = 0;
                if (count > 100000)
                    count = 100000;
                for (int i = 0; i < count; ++i)
                    array->push_back(value);
            }
            break;
        }
        case 0x2B: { // ARRAY_INSERT [array, value, index]
            auto array = arrayOf(a[0], true);
            if (array) {
                int index = ToInt(eval(a[2]));
                if (index < 0)
                    index = 0;
                if (static_cast<size_t>(index) > array->size())
                    index = static_cast<int>(array->size());
                array->insert(array->begin() + index, eval(a[1]));
            }
            break;
        }
        case 0x2C: { // ARRAY_REMOVELAST [array]
            auto array = arrayOf(a[0], true);
            if (array && !array->empty())
                array->pop_back();
            break;
        }
        case 0x2D: { // ARRAY_REMOVE [array, index, count]
            auto array = arrayOf(a[0], true);
            if (array) {
                const int index = ToInt(eval(a[1]));
                int count = ToInt(eval(a[2]));
                if (index >= 0 && static_cast<size_t>(index) < array->size() && count > 0) {
                    const size_t start = static_cast<size_t>(index);
                    const size_t maxCount = array->size() - start;
                    if (static_cast<size_t>(count) > maxCount)
                        count = static_cast<int>(maxCount);
                    array->erase(array->begin() + static_cast<std::ptrdiff_t>(start),
                                 array->begin() + static_cast<std::ptrdiff_t>(start + static_cast<size_t>(count)));
                }
            }
            break;
        }
        case 0x2E: { // ARRAY_CLEAR [array]
            auto array = arrayOf(a[0], true);
            if (array)
                array->clear();
            break;
        }
        case 0x24: { // IS [dest, value, typeName]
            const PexValue val = eval(a[1]);
            const std::string targetType = LowerAscii(rawIdent(a[2]));
            bool match = false;
            if (targetType == "int")
                match = (val.type == PexValue::Type::Int);
            else if (targetType == "float")
                match = (val.type == PexValue::Type::Float);
            else if (targetType == "bool")
                match = (val.type == PexValue::Type::Bool);
            else if (targetType == "string")
                match = (val.type == PexValue::Type::String || val.type == PexValue::Type::Ident);
            else if (targetType == "none" || targetType == "null")
                match = (val.type == PexValue::Type::Null);
            else if (val.type == PexValue::Type::Struct)
                match = (LowerAscii(val.structTypeName) == targetType);
            else if (val.type == PexValue::Type::Object) {
                const std::string objLower = LowerAscii(val.stringValue);
                match = (objLower == targetType) ||
                        (LowerAscii(object.name) == objLower && LowerAscii(object.parentClassName) == targetType);
                if (!match && LowerAscii(object.name) == targetType)
                    match = true;
            }
            assign(a[0], MakeBool(match));
            break;
        }
        case 0x25: { // STRUCT_CREATE [dest]
            PexValue st;
            st.type = PexValue::Type::Struct;
            st.structValue = std::make_shared<std::map<std::string, PexValue>>();
            const std::string destName = rawIdent(a[0]);
            if (const auto typeIt = varTypes.find(LowerAscii(destName)); typeIt != varTypes.end()) {
                st.structTypeName = typeIt->second;
                const std::string wanted = LowerAscii(typeIt->second);
                for (const PexStructInfo &info : object.structs) {
                    if (LowerAscii(info.name) == wanted) {
                        for (const PexStructMember &member : info.members)
                            (*st.structValue)[LowerAscii(member.name)] = member.initialValue;
                        break;
                    }
                }
            }
            assign(a[0], st);
            break;
        }
        case 0x26: { // STRUCT_GET [dest, struct, memberName]
            const PexValue st = eval(a[1]);
            const std::string memberKey = LowerAscii(rawIdent(a[2]));
            PexValue value;
            if (st.type == PexValue::Type::Struct && st.structValue) {
                const auto it = st.structValue->find(memberKey);
                if (it != st.structValue->end())
                    value = it->second;
            }
            assign(a[0], value);
            break;
        }
        case 0x27: { // STRUCT_SET [struct, memberName, value]
            const std::string memberKey = LowerAscii(rawIdent(a[1]));
            const PexValue value = eval(a[2]);
            if (a[0].type == PexValue::Type::Ident) {
                const std::string key = LowerAscii(a[0].stringValue);
                auto it = vars.find(key);
                if (it == vars.end() || it->second.type != PexValue::Type::Struct || !it->second.structValue) {
                    PexValue st;
                    st.type = PexValue::Type::Struct;
                    st.structValue = std::make_shared<std::map<std::string, PexValue>>();
                    vars[key] = st;
                    it = vars.find(key);
                }
                (*it->second.structValue)[memberKey] = value;
            }
            break;
        }
        case 0x28:
        case 0x29: { // ARRAY_[R]FINDSRUCT [array, dest, fieldName, value, startIdx]
            const PexValue array = eval(a[0]);
            const std::string fieldKey = LowerAscii(rawIdent(a[2]));
            const PexValue needle = eval(a[3]);
            int start = ToInt(eval(a[4]));
            int found = -1;
            if (array.type == PexValue::Type::Array && array.arrayValue) {
                const int size = static_cast<int>(array.arrayValue->size());
                auto matchAt = [&](int idx) -> bool {
                    const PexValue &elem = (*array.arrayValue)[static_cast<size_t>(idx)];
                    if (elem.type != PexValue::Type::Struct || !elem.structValue)
                        return false;
                    const auto it = elem.structValue->find(fieldKey);
                    return it != elem.structValue->end() && ValuesEqual(it->second, needle);
                };
                if (op == 0x28) {
                    if (start < 0)
                        start = 0;
                    for (int i = start; i < size; ++i) {
                        if (matchAt(i)) {
                            found = i;
                            break;
                        }
                    }
                } else {
                    if (start < 0 || start >= size)
                        start = size - 1;
                    for (int i = start; i >= 0; --i) {
                        if (matchAt(i)) {
                            found = i;
                            break;
                        }
                    }
                }
            }
            assign(a[1], MakeInt(found));
            break;
        }
        case 0x2F: { // ARRAY_GETALLMATCHINGSTRUCTS (3.12) or LOCKGUARDS (3.9)
            if (mScript.minorVersion >= 12 && a.size() >= 6) {
                const PexValue srcArray = eval(a[1]);
                const std::string fieldKey = LowerAscii(rawIdent(a[2]));
                const PexValue needle = eval(a[3]);
                int start = std::max(0, ToInt(eval(a[4])));
                int maxCount = ToInt(eval(a[5]));
                PexValue outArr;
                outArr.type = PexValue::Type::Array;
                outArr.arrayValue = std::make_shared<std::vector<PexValue>>();
                if (srcArray.type == PexValue::Type::Array && srcArray.arrayValue) {
                    const int size = static_cast<int>(srcArray.arrayValue->size());
                    for (int i = start; i < size; ++i) {
                        const PexValue &elem = (*srcArray.arrayValue)[static_cast<size_t>(i)];
                        if (elem.type != PexValue::Type::Struct || !elem.structValue)
                            continue;
                        const auto it = elem.structValue->find(fieldKey);
                        if (it != elem.structValue->end() && ValuesEqual(it->second, needle)) {
                            outArr.arrayValue->push_back(elem);
                            if (maxCount >= 0 && static_cast<int>(outArr.arrayValue->size()) >= maxCount)
                                break;
                        }
                    }
                }
                assign(a[0], outArr);
                break;
            }
            const int count = std::max(0, a[0].intValue);
            const size_t available = a.size() > 1 ? a.size() - 1 : 0;
            const int n = std::min(count, static_cast<int>(available));
            for (int i = 0; i < n; ++i) {
                const std::string name = LowerAscii(rawIdent(a[1 + static_cast<size_t>(i)]));
                if (!name.empty())
                    lockedGuards.insert(name);
            }
            break;
        }
        case 0x30: { // LOCKGUARDS (3.12) or UNLOCKGUARDS (3.9)
            const int count = std::max(0, a[0].intValue);
            const size_t available = a.size() > 1 ? a.size() - 1 : 0;
            const int n = std::min(count, static_cast<int>(available));
            if (mScript.minorVersion >= 12) {
                for (int i = 0; i < n; ++i) {
                    const std::string name = LowerAscii(rawIdent(a[1 + static_cast<size_t>(i)]));
                    if (!name.empty())
                        lockedGuards.insert(name);
                }
            } else {
                for (int i = 0; i < n; ++i) {
                    const std::string name = LowerAscii(rawIdent(a[1 + static_cast<size_t>(i)]));
                    lockedGuards.erase(name);
                }
            }
            break;
        }
        case 0x31: { // UNLOCKGUARDS (3.12) or TRYLOCKGUARDS (3.9)
            if (mScript.minorVersion >= 12) {
                const int count = std::max(0, a[0].intValue);
                const size_t available = a.size() > 1 ? a.size() - 1 : 0;
                const int n = std::min(count, static_cast<int>(available));
                for (int i = 0; i < n; ++i) {
                    const std::string name = LowerAscii(rawIdent(a[1 + static_cast<size_t>(i)]));
                    lockedGuards.erase(name);
                }
                break;
            }
            const int count = std::max(0, a[1].intValue);
            const size_t available = a.size() > 2 ? a.size() - 2 : 0;
            const int n = std::min(count, static_cast<int>(available));
            bool canLock = true;
            for (int i = 0; i < n; ++i) {
                const std::string name = LowerAscii(rawIdent(a[2 + static_cast<size_t>(i)]));
                if (!name.empty() && lockedGuards.count(name) != 0u) {
                    canLock = false;
                    break;
                }
            }
            if (canLock) {
                for (int i = 0; i < n; ++i) {
                    const std::string name = LowerAscii(rawIdent(a[2 + static_cast<size_t>(i)]));
                    if (!name.empty())
                        lockedGuards.insert(name);
                }
            }
            assign(a[0], MakeBool(canLock));
            break;
        }
        case 0x32: { // TRYLOCKGUARDS (3.12)
            const int count = std::max(0, a[1].intValue);
            const size_t available = a.size() > 2 ? a.size() - 2 : 0;
            const int n = std::min(count, static_cast<int>(available));
            bool canLock = true;
            for (int i = 0; i < n; ++i) {
                const std::string name = LowerAscii(rawIdent(a[2 + static_cast<size_t>(i)]));
                if (!name.empty() && lockedGuards.count(name) != 0u) {
                    canLock = false;
                    break;
                }
            }
            if (canLock) {
                for (int i = 0; i < n; ++i) {
                    const std::string name = LowerAscii(rawIdent(a[2 + static_cast<size_t>(i)]));
                    if (!name.empty())
                        lockedGuards.insert(name);
                }
            }
            assign(a[0], MakeBool(canLock));
            break;
        }
        default:
            ++result.unsupportedOpcodes;
            result.error = "unsupported PEX opcode 0x" + std::to_string(op) + " (" + OpcodeName(op) + ")";
            pc = instructions.size();
            finished = false;
            continue;
        }
        if (!result.error.empty()) {
            pc = instructions.size();
            continue;
        }
        pc = nextPc;
        if (pc >= instructions.size() && !finished && result.error.empty()) {
            // Falling off the end returns null, like an implicit RETURN None.
            result.returnValue = PexValue{};
            finished = true;
        }
    }

    // Persist script-declared object variables (auto properties/backing vars) across runs.
    for (const auto &entry : mImpl->scriptVariables) {
        auto it = vars.find(entry.first);
        if (it != vars.end())
            mImpl->scriptVariables[entry.first] = it->second;
    }

    result.ok = result.error.empty();
    return result;
}

void PexVm::SetDebugCallback(DebugCallback callback)
{
    mDebugCallback = std::move(callback);
}

void PexVm::AddBreakpoint(const std::string &scriptName, uint32_t line)
{
    if (line == 0)
        return;
    const std::string key = LowerAscii(scriptName);
    std::vector<uint32_t> &lines = mBreakpoints[key];
    if (std::find(lines.begin(), lines.end(), line) == lines.end())
        lines.push_back(line);
}

void PexVm::RemoveBreakpoint(const std::string &scriptName, uint32_t line)
{
    const std::string key = LowerAscii(scriptName);
    auto it = mBreakpoints.find(key);
    if (it == mBreakpoints.end())
        return;
    it->second.erase(std::remove(it->second.begin(), it->second.end(), line), it->second.end());
    if (it->second.empty())
        mBreakpoints.erase(it);
}

void PexVm::ClearBreakpoints()
{
    mBreakpoints.clear();
    mStepping = false;
}

bool PexVm::HasBreakpoint(const std::string &scriptName, uint32_t line) const
{
    if (scriptName.empty() || line == 0)
        return false;
    const auto it = mBreakpoints.find(LowerAscii(scriptName));
    if (it == mBreakpoints.end())
        return false;
    return std::find(it->second.begin(), it->second.end(), line) != it->second.end();
}

void PexVm::RequestStep()
{
    mStepping = true;
}

PexHost MakeGameSessionPexHost(GameSession &session)
{
    PexHost host;
    host.showMessage = [&session](const std::string &message) { session.ShowMessage(message); };
    host.trace = [](const std::string &) {};
    host.setStage = [&session](const std::string &id, int stage) { session.SetQuestStage(id, stage); };
    host.getStage = [&session](const std::string &id) { return session.GetQuestStage(id); };
    host.getStageDone = [&session](const std::string &id, int stage) {
        if (stage <= 0)
            return false;
        return session.GetQuestStage(id) >= stage;
    };
    host.addItem = [&session](const std::string &id, int count) { return session.AddItem(id, count); };
    host.removeItem = [&session](const std::string &id, int count) { return session.RemoveItem(id, count); };
    host.getItemCount = [&session](const std::string &id) { return session.ItemCount(id); };
    host.modActorValue = [&session](const std::string &actorValue, float delta) {
        const std::string lower = LowerAscii(actorValue);
        PlayerStats &stats = session.Stats();
        if (lower == "health") {
            session.ModifyHealth(delta);
        } else if (lower == "magicka") {
            stats.magicka = std::clamp(stats.magicka + delta, 0.0f, stats.maxMagicka);
        } else if (lower == "stamina" || lower == "fatigue") {
            stats.stamina = std::clamp(stats.stamina + delta, 0.0f, stats.maxStamina);
        }
    };
    host.getActorValue = [&session](const std::string &actorValue) -> float {
        const std::string lower = LowerAscii(actorValue);
        const PlayerStats &stats = session.Stats();
        if (lower == "health")
            return stats.health;
        if (lower == "magicka")
            return stats.magicka;
        if (lower == "stamina" || lower == "fatigue")
            return stats.stamina;
        return 0.0f;
    };
    return host;
}

} // namespace openck
