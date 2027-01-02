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
#include <random>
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

const char *const kOpcodeNamesBase[] = {
    "NOP",          "IADD",           "FADD",          "ISUB",          "FSUB",          "IMUL",
    "FMUL",         "IDIV",           "FDIV",          "IMOD",          "NOT",           "INEG",
    "FNEG",         "ASSIGN",         "CAST",          "CMP_EQ",        "CMP_LT",        "CMP_LE",
    "CMP_GT",       "CMP_GE",         "JMP",           "JMPT",          "JMPF",          "CALLMETHOD",
    "CALLPARENT",   "CALLSTATIC",     "RETURN",        "STRCAT",        "PROPGET",       "PROPSET",
    "ARRAY_CREATE", "ARRAY_LENGTH",   "ARRAY_GETELEMENT", "ARRAY_SETELEMENT", "ARRAY_FINDELEMENT",
    "ARRAY_RFINDELEMENT", "IS",       "STRUCT_CREATE", "STRUCT_GET",    "STRUCT_SET",    "ARRAY_FINDSTRUCT",
    "ARRAY_RFINDSTRUCT", "ARRAY_ADD", "ARRAY_INSERT",  "ARRAY_REMOVELAST", "ARRAY_REMOVE", "ARRAY_CLEAR",
};

std::string BuiltinParentClass(const std::string &lowerName)
{
    if (lowerName == "player" || lowerName == "playerref")
        return "actor";
    if (lowerName == "actor")
        return "objectreference";
    if (lowerName == "key")
        return "miscobject";
    if (lowerName == "objectreference" || lowerName == "quest" || lowerName == "scene" ||
        lowerName == "globalvariable" || lowerName == "spell" || lowerName == "perk" ||
        lowerName == "weapon" || lowerName == "armor" || lowerName == "potion" ||
        lowerName == "miscobject" || lowerName == "book" || lowerName == "location" ||
        lowerName == "cell" || lowerName == "worldspace" || lowerName == "faction" ||
        lowerName == "actorbase" || lowerName == "race" || lowerName == "activator" ||
        lowerName == "container" || lowerName == "door" || lowerName == "furniture" ||
        lowerName == "terminal")
        return "form";
    if (lowerName == "referencealias" || lowerName == "locationalias")
        return "alias";
    if (lowerName == "form" || lowerName == "alias" || lowerName == "activemagiceffect")
        return "scriptobject";
    return {};
}

bool IsPrimitiveType(const std::string &lowerType)
{
    return lowerType == "bool" || lowerType == "int" || lowerType == "float" || lowerType == "string" ||
           lowerType == "var";
}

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

struct ScriptObjectRef {
    std::shared_ptr<const PexScript> script;
    size_t objectIndex = 0;

    const PexObject *Object() const
    {
        return (script && objectIndex < script->objects.size()) ? &script->objects[objectIndex] : nullptr;
    }
};

struct InstanceState {
    std::string key;
    std::string className;
    std::string activeState;
    std::unordered_map<std::string, PexValue> variables;
    std::unordered_map<std::string, std::string> varTypes;
    std::unordered_map<std::string, bool> constVars;
    std::unordered_set<std::string> lockedGuards;
};

struct CallFrame {
    std::string instanceKey;
    std::shared_ptr<const PexScript> script;
    const PexObject *object = nullptr;
    const PexFunction *function = nullptr;
    std::string functionStateName;
    size_t pc = 0;
    std::unordered_map<std::string, PexValue> locals;
    std::map<std::string, std::string> varTypes;
    std::string pendingReturnDest;
    bool hasReturnDest = false;
    bool discardReturn = false;
    // Applied after this frame pops (used by GotoState to commit the new state between OnEndState and OnBeginState).
    bool hasPendingStateChange = false;
    std::string switchStateAfterPop;
    std::string switchStateInstance;
};

struct LatentTask {
    float remaining = 0.0f;
    std::vector<CallFrame> frames;
    uint64_t instructionsExecuted = 0;
};

struct TimerEntry {
    std::string instanceKey;
    std::string eventName;
    float interval = 0.0f;
    float remaining = 0.0f;
    bool repeating = false;
};

struct PexVm::Impl {
    std::string primaryInstanceKey;
    std::shared_ptr<const PexScript> primaryScript;
    std::unordered_map<std::string, ScriptObjectRef> objectCatalog;
    std::unordered_set<std::string> failedResolves;
    // std::map keeps InstanceState references valid across EnsureInstance insertions.
    std::map<std::string, InstanceState> instances;
    std::vector<LatentTask> latentTasks;
    std::vector<TimerEntry> timers;
};

const PexFunction *PexObject::FindFunction(const std::string &functionName, const std::string &stateName) const
{
    const std::string wanted = LowerAscii(functionName);
    const std::string wantedState = LowerAscii(stateName);
    auto search = [&](const PexState *state) -> const PexFunction * {
        if (state == nullptr)
            return nullptr;
        for (const PexFunction &function : state->functions) {
            if (LowerAscii(function.name) == wanted)
                return &function;
        }
        return nullptr;
    };

    const PexState *preferred = nullptr;
    const PexState *emptyState = nullptr;
    for (const PexState &state : states) {
        const std::string stateLower = LowerAscii(state.name);
        if (stateLower.empty() && emptyState == nullptr)
            emptyState = &state;
        if (wantedState.empty()) {
            if (stateLower.empty()) {
                preferred = &state;
                break;
            }
        } else if (stateLower == wantedState) {
            preferred = &state;
        }
    }
    if (preferred == nullptr && wantedState.empty())
        preferred = emptyState != nullptr ? emptyState : (states.empty() ? nullptr : &states[0]);

    if (const PexFunction *found = search(preferred))
        return found;
    // When looking inside a named state, Papyrus falls back only to the empty default state "".
    if (!wantedState.empty() && emptyState != nullptr && emptyState != preferred) {
        if (const PexFunction *found = search(emptyState))
            return found;
    }
    return nullptr;
}

const char *PexVm::OpcodeName(uint8_t opcode, uint8_t minorVersion)
{
    constexpr size_t kBaseCount = sizeof(kOpcodeNamesBase) / sizeof(kOpcodeNamesBase[0]);
    if (opcode < kBaseCount)
        return kOpcodeNamesBase[opcode];
    if (minorVersion >= 12) {
        switch (opcode) {
        case 0x2F: return "ARRAY_GETALLMATCHINGSTRUCTS";
        case 0x30: return "LOCKGUARDS";
        case 0x31: return "UNLOCKGUARDS";
        case 0x32: return "TRYLOCKGUARDS";
        default: return "UNKNOWN";
        }
    }
    switch (opcode) {
    case 0x2F: return "LOCKGUARDS";
    case 0x30: return "UNLOCKGUARDS";
    case 0x31: return "TRYLOCKGUARDS";
    default: return "UNKNOWN";
    }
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
            out << indent << "  " << i << ": " << OpcodeName(instruction.opcode, script.minorVersion);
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
        if (object.constFlag)
            out << " const";
        out << "\n";
        if (!object.autoStateName.empty())
            out << "  AutoState \"" << object.autoStateName << "\"\n";
        for (const PexStructInfo &st : object.structs) {
            out << "  Struct " << st.name << "\n";
            for (const PexStructMember &m : st.members) {
                out << "    Member " << m.name << ": " << m.typeName << " = " << FormatValue(m.initialValue);
                if (m.constFlag)
                    out << " const";
                out << "\n";
            }
        }
        for (const std::string &guard : object.guards)
            out << "  Guard " << guard << "\n";
        for (const PexVariable &variable : object.variables) {
            out << "  Variable " << variable.name << ": " << variable.typeName << " = "
                << FormatValue(variable.initialValue);
            if (variable.constFlag)
                out << " const";
            out << "\n";
        }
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
    mScript = script;
    mImpl->primaryScript = std::make_shared<PexScript>(std::move(script));
    mImpl->primaryInstanceKey = LowerAscii(mImpl->primaryScript->objects.front().name);
    mImpl->instances.clear();
    mImpl->latentTasks.clear();
    mImpl->timers.clear();
    for (size_t i = 0; i < mImpl->primaryScript->objects.size(); ++i) {
        const std::string key = LowerAscii(mImpl->primaryScript->objects[i].name);
        mImpl->objectCatalog[key] = ScriptObjectRef{mImpl->primaryScript, i};
        mImpl->failedResolves.erase(key);
    }
    EnsureInstance(mImpl->primaryInstanceKey, mImpl->primaryScript->objects.front().name);
    if (error != nullptr)
        error->clear();
    return true;
}

void PexVm::RegisterScript(PexScript script)
{
    if (script.objects.empty() || !mImpl)
        return;
    auto shared = std::make_shared<PexScript>(std::move(script));
    for (size_t i = 0; i < shared->objects.size(); ++i) {
        const std::string key = LowerAscii(shared->objects[i].name);
        mImpl->objectCatalog[key] = ScriptObjectRef{shared, i};
        mImpl->failedResolves.erase(key);
    }
}

bool PexVm::EnsureInstance(const std::string &instanceKey, const std::string &className)
{
    if (!mImpl)
        return false;
    const std::string instLower = LowerAscii(instanceKey.empty() ? mImpl->primaryInstanceKey : instanceKey);
    if (instLower.empty())
        return false;
    const auto existingIt = mImpl->instances.find(instLower);
    const std::string resolvedClass = className.empty()
                                          ? (existingIt != mImpl->instances.end() && !existingIt->second.className.empty()
                                                 ? existingIt->second.className
                                                 : (!mScript.objects.empty() ? mScript.objects.front().name : instLower))
                                          : className;
    if (existingIt != mImpl->instances.end() && LowerAscii(existingIt->second.className) == LowerAscii(resolvedClass))
        return true;

    InstanceState &inst = mImpl->instances[instLower];
    inst.key = instLower;
    inst.className = resolvedClass;

    // Resolve inheritance chain root-first so base variables initialize before derived overrides.
    std::vector<ScriptObjectRef> chain;
    std::unordered_set<std::string> visited;
    std::string cur = LowerAscii(resolvedClass);
    while (!cur.empty() && visited.insert(cur).second && chain.size() < 32) {
        auto catIt = mImpl->objectCatalog.find(cur);
        if (catIt == mImpl->objectCatalog.end() && mHost.resolveScript && mImpl->failedResolves.count(cur) == 0) {
            PexScript resolved;
            if (mHost.resolveScript(cur, resolved) && !resolved.objects.empty()) {
                RegisterScript(std::move(resolved));
                catIt = mImpl->objectCatalog.find(cur);
            } else {
                mImpl->failedResolves.insert(cur);
            }
        }
        if (catIt == mImpl->objectCatalog.end())
            break;
        const PexObject *obj = catIt->second.Object();
        if (obj == nullptr)
            break;
        chain.push_back(catIt->second);
        cur = LowerAscii(obj->parentClassName);
    }

    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        const PexObject *obj = it->Object();
        if (!obj->autoStateName.empty())
            inst.activeState = obj->autoStateName;
        for (const PexVariable &variable : obj->variables) {
            const std::string key = LowerAscii(variable.name);
            if (inst.variables.find(key) == inst.variables.end())
                inst.variables[key] = variable.initialValue;
            inst.varTypes[key] = variable.typeName;
            inst.constVars[key] = variable.constFlag || obj->constFlag;
        }
        for (const PexProperty &prop : obj->properties) {
            if (!prop.autoVarName.empty()) {
                const std::string key = LowerAscii(prop.autoVarName);
                inst.varTypes[key] = prop.typeName;
                if (obj->constFlag)
                    inst.constVars[key] = true;
            }
        }
    }
    return true;
}

void PexVm::Clear()
{
    mScript = PexScript{};
    mImpl->primaryInstanceKey.clear();
    mImpl->primaryScript.reset();
    mImpl->objectCatalog.clear();
    mImpl->failedResolves.clear();
    mImpl->instances.clear();
    mImpl->latentTasks.clear();
    mImpl->timers.clear();
}

void PexVm::ClearState()
{
    const std::string primary = mImpl->primaryInstanceKey;
    mImpl->instances.clear();
    mImpl->latentTasks.clear();
    mImpl->timers.clear();
    if (!mScript.objects.empty())
        EnsureInstance(primary, mScript.objects.front().name);
}

void PexVm::SetHost(PexHost host)
{
    mHost = std::move(host);
    if (mImpl)
        mImpl->failedResolves.clear();
}

void PexVm::SetInstructionLimit(uint64_t limit) { mInstructionLimit = limit; }

void PexVm::SetVariable(const std::string &name, const PexValue &value)
{
    SetInstanceVariable(mImpl ? mImpl->primaryInstanceKey : std::string(), name, value);
}

PexValue PexVm::GetVariable(const std::string &name) const
{
    return GetInstanceVariable(mImpl ? mImpl->primaryInstanceKey : std::string(), name);
}

void PexVm::SetInstanceVariable(const std::string &instanceKey, const std::string &name, const PexValue &value)
{
    if (!mImpl || name.empty())
        return;
    const std::string instLower = LowerAscii(instanceKey.empty() ? mImpl->primaryInstanceKey : instanceKey);
    EnsureInstance(instLower);
    mImpl->instances[instLower].variables[LowerAscii(name)] = value;
}

PexValue PexVm::GetInstanceVariable(const std::string &instanceKey, const std::string &name) const
{
    if (!mImpl || name.empty())
        return PexValue{};
    const std::string instLower = LowerAscii(instanceKey.empty() ? mImpl->primaryInstanceKey : instanceKey);
    const auto instIt = mImpl->instances.find(instLower);
    if (instIt == mImpl->instances.end())
        return PexValue{};
    const auto it = instIt->second.variables.find(LowerAscii(name));
    return it == instIt->second.variables.end() ? PexValue{} : it->second;
}

std::string PexVm::ActiveState(const std::string &instanceKey) const
{
    if (!mImpl)
        return {};
    const std::string instLower = LowerAscii(instanceKey.empty() ? mImpl->primaryInstanceKey : instanceKey);
    const auto it = mImpl->instances.find(instLower);
    return it == mImpl->instances.end() ? std::string() : it->second.activeState;
}

void PexVm::SetActiveState(const std::string &stateName, const std::string &instanceKey)
{
    if (!mImpl)
        return;
    const std::string instLower = LowerAscii(instanceKey.empty() ? mImpl->primaryInstanceKey : instanceKey);
    EnsureInstance(instLower);
    auto it = mImpl->instances.find(instLower);
    if (it != mImpl->instances.end())
        it->second.activeState = stateName;
}

bool PexVm::IsGuardLocked(const std::string &guardName, const std::string &instanceKey) const
{
    if (!mImpl || guardName.empty())
        return false;
    const std::string instLower = LowerAscii(instanceKey.empty() ? mImpl->primaryInstanceKey : instanceKey);
    const auto it = mImpl->instances.find(instLower);
    if (it == mImpl->instances.end())
        return false;
    return it->second.lockedGuards.count(LowerAscii(guardName)) != 0u;
}

size_t PexVm::PendingLatentCount() const
{
    return mImpl ? mImpl->latentTasks.size() : 0u;
}

size_t PexVm::ActiveTimerCount() const
{
    return mImpl ? mImpl->timers.size() : 0u;
}

namespace {

constexpr size_t kMaxCallDepth = 64;

CallFrame MakeCallFrame(const std::string &instanceKey, const ScriptObjectRef &objRef, const PexFunction *fn,
                        const std::string &fnStateName, const std::vector<PexValue> &args)
{
    CallFrame frame;
    frame.instanceKey = instanceKey;
    frame.script = objRef.script;
    frame.object = objRef.Object();
    frame.function = fn;
    frame.functionStateName = fnStateName;
    if (fn != nullptr) {
        for (const auto &param : fn->params) {
            const std::string key = LowerAscii(param.first);
            frame.locals[key] = PexValue{};
            frame.varTypes[key] = param.second;
        }
        for (const auto &local : fn->locals) {
            const std::string key = LowerAscii(local.first);
            frame.locals[key] = PexValue{};
            frame.varTypes[key] = local.second;
        }
        for (size_t i = 0; i < fn->params.size() && i < args.size(); ++i)
            frame.locals[LowerAscii(fn->params[i].first)] = args[i];
    }
    return frame;
}

} // namespace

struct PexExecutionContext {
    PexVm *vm = nullptr;
    PexVm::Impl *impl = nullptr;
    const PexVm::DebugCallback *debugCb = nullptr;
    bool *stepping = nullptr;

    ScriptObjectRef FindObjectRef(const std::string &className) const
    {
        const std::string key = LowerAscii(className);
        if (key.empty())
            return {};
        auto it = impl->objectCatalog.find(key);
        if (it != impl->objectCatalog.end())
            return it->second;
        const PexHost &host = vm->Host();
        if (host.resolveScript && impl->failedResolves.count(key) == 0u) {
            PexScript resolved;
            if (host.resolveScript(key, resolved) && !resolved.objects.empty()) {
                vm->RegisterScript(std::move(resolved));
                it = impl->objectCatalog.find(key);
                if (it != impl->objectCatalog.end())
                    return it->second;
            } else {
                impl->failedResolves.insert(key);
            }
        }
        return {};
    }

    std::vector<ScriptObjectRef> CollectChain(const std::string &startClass) const
    {
        std::vector<ScriptObjectRef> chain;
        std::unordered_set<std::string> visited;
        std::string cur = LowerAscii(startClass);
        while (!cur.empty() && visited.insert(cur).second && chain.size() < 32) {
            ScriptObjectRef ref = FindObjectRef(cur);
            const PexObject *obj = ref.Object();
            if (obj == nullptr)
                break;
            chain.push_back(ref);
            cur = LowerAscii(obj->parentClassName);
        }
        return chain;
    }

    bool FindMethodInChain(const std::string &startClass, const std::string &fnName, const std::string &wantedState,
                           ScriptObjectRef &outRef, const PexFunction *&outFn, std::string &outMatchedState,
                           bool excludeNative) const
    {
        const std::vector<ScriptObjectRef> chain = CollectChain(startClass);
        const std::string fnLower = LowerAscii(fnName);
        const std::string stLower = LowerAscii(wantedState);
        auto scanPass = [&](const std::string &stateKey, bool exactOnly) -> bool {
            for (const ScriptObjectRef &ref : chain) {
                const PexObject *obj = ref.Object();
                if (obj == nullptr)
                    continue;
                for (const PexState &state : obj->states) {
                    const std::string sLower = LowerAscii(state.name);
                    if (exactOnly ? (sLower != stateKey) : !sLower.empty())
                        continue;
                    for (const PexFunction &fn : state.functions) {
                        if (LowerAscii(fn.name) != fnLower)
                            continue;
                        if (excludeNative && (fn.flags & 0x02u) != 0u)
                            return false; // Explicitly declared native in bytecode.
                        outRef = ref;
                        outFn = &fn;
                        outMatchedState = state.name;
                        return true;
                    }
                }
            }
            return false;
        };
        if (!stLower.empty() && scanPass(stLower, true))
            return true;
        if (scanPass(std::string(), false))
            return true;
        if (stLower.empty()) {
            // Synthetic fixture fallback when an object placed functions inside a non-empty default state only.
            for (const ScriptObjectRef &ref : chain) {
                const PexObject *obj = ref.Object();
                if (obj != nullptr && obj->states.size() == 1 && !obj->states[0].name.empty()) {
                    const PexFunction *fn = obj->FindFunction(fnName, obj->states[0].name);
                    if (fn != nullptr && (!excludeNative || (fn->flags & 0x02u) == 0u)) {
                        outRef = ref;
                        outFn = fn;
                        outMatchedState = obj->states[0].name;
                        return true;
                    }
                }
            }
        }
        return false;
    }

    const PexProperty *FindPropertyInChain(const std::string &startClass, const std::string &propName,
                                           ScriptObjectRef &outRef) const
    {
        const std::string wanted = LowerAscii(propName);
        for (const ScriptObjectRef &ref : CollectChain(startClass)) {
            const PexObject *obj = ref.Object();
            if (obj == nullptr)
                continue;
            for (const PexProperty &prop : obj->properties) {
                if (LowerAscii(prop.name) == wanted) {
                    outRef = ref;
                    return &prop;
                }
            }
        }
        return nullptr;
    }

    const PexFunction *FindStaticInScript(const std::string &scriptName, const std::string &fnName,
                                            ScriptObjectRef &outRef) const
    {
        ScriptObjectRef ref = FindObjectRef(scriptName);
        const PexObject *obj = ref.Object();
        if (obj == nullptr)
            return nullptr;
        const std::string wanted = LowerAscii(fnName);
        for (const PexState &state : obj->states) {
            if (!state.name.empty())
                continue;
            for (const PexFunction &fn : state.functions) {
                if (LowerAscii(fn.name) == wanted) {
                    if ((fn.flags & 0x02u) != 0u)
                        return nullptr;
                    outRef = ref;
                    return &fn;
                }
            }
        }
        return nullptr;
    }

    bool HasConstObjectInChain(const std::string &className) const
    {
        for (const ScriptObjectRef &ref : CollectChain(className)) {
            const PexObject *obj = ref.Object();
            if (obj != nullptr && obj->constFlag)
                return true;
        }
        return false;
    }

    bool ValidateGuard(const PexScript *script, const PexObject *obj, const std::string &guardLower) const
    {
        if (script == nullptr || script->minorVersion < 12)
            return true;
        std::unordered_set<std::string> declared;
        bool unresolvedParent = false;
        std::unordered_set<std::string> visited;
        const PexObject *cur = obj;
        while (cur != nullptr) {
            for (const std::string &g : cur->guards)
                declared.insert(LowerAscii(g));
            if (cur->parentClassName.empty())
                break;
            const std::string pLower = LowerAscii(cur->parentClassName);
            if (!visited.insert(pLower).second)
                break;
            ScriptObjectRef pRef = FindObjectRef(pLower);
            if (pRef.Object() == nullptr) {
                unresolvedParent = true;
                break;
            }
            cur = pRef.Object();
        }
        if (!declared.empty())
            return declared.count(guardLower) != 0u;
        return unresolvedParent;
    }

    std::string ResolveClassForValue(const PexValue &val) const
    {
        if (val.type != PexValue::Type::Object)
            return {};
        const std::string lower = LowerAscii(val.stringValue);
        if (lower.empty())
            return {};
        if (const auto it = impl->instances.find(lower); it != impl->instances.end() && !it->second.className.empty())
            return LowerAscii(it->second.className);
        if (FindObjectRef(lower).Object() != nullptr || !BuiltinParentClass(lower).empty())
            return lower;
        return {};
    }

    bool IsDerivedFrom(const std::string &childLower, const std::string &targetLower) const
    {
        std::unordered_set<std::string> visited;
        std::string cur = LowerAscii(childLower);
        const std::string target = LowerAscii(targetLower);
        while (!cur.empty() && visited.insert(cur).second && visited.size() < 32) {
            if (cur == target)
                return true;
            ScriptObjectRef ref = FindObjectRef(cur);
            if (const PexObject *obj = ref.Object()) {
                if (!obj->parentClassName.empty()) {
                    cur = LowerAscii(obj->parentClassName);
                    continue;
                }
            }
            const std::string builtin = BuiltinParentClass(cur);
            if (!builtin.empty()) {
                cur = builtin;
                continue;
            }
            break;
        }
        return false;
    }

    bool WriteVarOnInstance(InstanceState &targetInst, CallFrame *localFrame, const std::string &name,
                            const PexValue &value, std::string &errorOut) const
    {
        if (name.empty())
            return true;
        const std::string key = LowerAscii(name);
        if (localFrame != nullptr && localFrame->locals.count(key) != 0u) {
            localFrame->locals[key] = value;
            return true;
        }
        if (targetInst.variables.count(key) != 0u) {
            if (targetInst.constVars[key] || HasConstObjectInChain(targetInst.className)) {
                errorOut = "cannot modify const variable '" + name + "'";
                return false;
            }
            targetInst.variables[key] = value;
            return true;
        }
        if (localFrame != nullptr) {
            localFrame->locals[key] = value;
            return true;
        }
        if (targetInst.constVars[key] || HasConstObjectInChain(targetInst.className)) {
            errorOut = "cannot modify const variable '" + name + "'";
            return false;
        }
        targetInst.variables[key] = value;
        return true;
    }

    PexExecutionResult RunTask(LatentTask &task) const;
};

PexExecutionResult PexVm::Execute(const std::string &functionName, const std::string &stateName,
                                  const std::vector<PexValue> &args)
{
    return ExecuteOnInstance(mImpl ? mImpl->primaryInstanceKey : std::string(), functionName, stateName, args);
}

PexExecutionResult PexVm::ExecuteOnInstance(const std::string &instanceKey, const std::string &functionName,
                                            const std::string &stateName, const std::vector<PexValue> &args)
{
    PexExecutionResult result;
    result.instructionLimit = mInstructionLimit;
    result.error.clear();
    if (mScript.objects.empty() || !mImpl) {
        result.error = "PEX script is not loaded";
        return result;
    }

    PexExecutionContext ctx{this, mImpl.get(), &mDebugCallback, &mStepping};
    const std::string rootInstKey = LowerAscii(instanceKey.empty() ? mImpl->primaryInstanceKey : instanceKey);
    EnsureInstance(rootInstKey);
    InstanceState &rootInst = mImpl->instances[rootInstKey];
    const std::string effectiveState = stateName.empty() ? rootInst.activeState : stateName;

    ScriptObjectRef entryRef;
    const PexFunction *entryFn = nullptr;
    std::string matchedState;
    if (!ctx.FindMethodInChain(rootInst.className, functionName, effectiveState, entryRef, entryFn, matchedState,
                               false) ||
        entryFn == nullptr) {
        result.error = "PEX function '" + functionName + "' not found";
        return result;
    }

    LatentTask activeTask;
    activeTask.frames.push_back(MakeCallFrame(rootInstKey, entryRef, entryFn, matchedState, args));
    return ctx.RunTask(activeTask);
}

PexExecutionResult PexExecutionContext::RunTask(LatentTask &task) const
{
    PexExecutionResult outRes;
    outRes.instructionLimit = vm->InstructionLimit();
    outRes.instructionsExecuted = task.instructionsExecuted;
    const PexHost &mHost = vm->Host();

    while (!task.frames.empty()) {
        CallFrame &frame = task.frames.back();
        const std::vector<PexInstruction> &instructions = frame.function->instructions;
        if (frame.pc >= instructions.size()) {
            const PexValue retVal;
            const bool doSwitch = frame.hasPendingStateChange;
            const std::string newSt = frame.switchStateAfterPop;
            const std::string swInst = frame.switchStateInstance;
            task.frames.pop_back();
            if (doSwitch) {
                vm->EnsureInstance(swInst);
                impl->instances[swInst].activeState = newSt;
            }
            if (task.frames.empty()) {
                outRes.returnValue = retVal;
                break;
            }
            CallFrame &caller = task.frames.back();
            if (caller.hasReturnDest && !caller.discardReturn && !caller.pendingReturnDest.empty()) {
                InstanceState &cInst = impl->instances[caller.instanceKey];
                WriteVarOnInstance(cInst, &caller, caller.pendingReturnDest, retVal, outRes.error);
            }
            caller.hasReturnDest = false;
            caller.discardReturn = false;
            caller.pendingReturnDest.clear();
            continue;
        }

        if (outRes.instructionLimit > 0 && outRes.instructionsExecuted >= outRes.instructionLimit) {
            outRes.watchdogTripped = true;
            outRes.error = "Papyrus instruction limit exceeded";
            break;
        }

        vm->EnsureInstance(frame.instanceKey);
        InstanceState &inst = impl->instances[frame.instanceKey];
        const PexInstruction &instruction = instructions[frame.pc];

        if (*debugCb) {
            const uint32_t srcLine =
                instruction.sourceLine != 0
                    ? instruction.sourceLine
                    : (frame.pc < frame.function->lineNumbers.size() ? frame.function->lineNumbers[frame.pc] : 0u);
            const bool bpHit = srcLine != 0 && (vm->HasBreakpoint(frame.object->name, srcLine) ||
                                                vm->HasBreakpoint(frame.script->sourceFileName, srcLine));
            if (*stepping || bpHit) {
                PexDebugFrame dbg;
                dbg.objectName = frame.object->name;
                dbg.stateName = frame.functionStateName;
                dbg.functionName = frame.function->name;
                dbg.sourceLine = srcLine;
                dbg.pc = frame.pc;
                for (const auto &kv : inst.variables)
                    dbg.locals[kv.first] = ToString(kv.second);
                for (const auto &kv : frame.locals)
                    dbg.locals[kv.first] = ToString(kv.second);
                const PexDebugAction action = (*debugCb)(dbg);
                if (action == PexDebugAction::Stop) {
                    outRes.stoppedByDebugger = true;
                    outRes.error = "Stopped by debugger";
                    *stepping = false;
                    break;
                } else if (action == PexDebugAction::Step || action == PexDebugAction::StepOver) {
                    *stepping = true;
                } else {
                    *stepping = false;
                }
            }
        }

        ++outRes.instructionsExecuted;
        const uint8_t op = instruction.opcode;
        const std::vector<PexValue> &a = instruction.args;
        const size_t curPc = frame.pc;
        size_t nextPc = curPc + 1;

        auto readVar = [&](const std::string &name) -> PexValue {
            const std::string key = LowerAscii(name);
            if (const auto lit = frame.locals.find(key); lit != frame.locals.end())
                return lit->second;
            if (const auto iit = inst.variables.find(key); iit != inst.variables.end())
                return iit->second;
            if (key == "self")
                return MakeObject(frame.instanceKey);
            return PexValue{};
        };
        auto writeVar = [&](const std::string &name, const PexValue &value) -> bool {
            return WriteVarOnInstance(inst, &frame, name, value, outRes.error);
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
        auto resolveReceiverInstance = [&](const PexValue &raw, const PexValue &evaluated) -> std::string {
            if (evaluated.type == PexValue::Type::Null)
                return frame.instanceKey;
            const std::string lowerRaw = raw.type == PexValue::Type::Ident ? LowerAscii(raw.stringValue) : std::string();
            if (lowerRaw == "self")
                return frame.instanceKey;
            const std::string name = objectName(raw, evaluated);
            const std::string lower = LowerAscii(name);
            if (lower.empty() || lower == "self")
                return frame.instanceKey;
            if (impl->instances.find(lower) != impl->instances.end())
                return lower;
            if (FindObjectRef(lower).Object() != nullptr) {
                vm->EnsureInstance(lower, lower);
                return lower;
            }
            return {};
        };
        auto assign = [&](const PexValue &dest, const PexValue &value) -> bool {
            if (dest.type == PexValue::Type::Ident || dest.type == PexValue::Type::String)
                return writeVar(dest.stringValue, value);
            return true;
        };
        auto arrayOf = [&](const PexValue &operand, bool create) -> std::shared_ptr<std::vector<PexValue>> {
            if (operand.type == PexValue::Type::Ident) {
                const std::string key = LowerAscii(operand.stringValue);
                if (auto lit = frame.locals.find(key); lit != frame.locals.end()) {
                    if (lit->second.type == PexValue::Type::Array && lit->second.arrayValue)
                        return lit->second.arrayValue;
                    if (!create)
                        return nullptr;
                    PexValue array;
                    array.type = PexValue::Type::Array;
                    array.arrayValue = std::make_shared<std::vector<PexValue>>();
                    lit->second = array;
                    return lit->second.arrayValue;
                }
                if (auto iit = inst.variables.find(key); iit != inst.variables.end()) {
                    if (iit->second.type == PexValue::Type::Array && iit->second.arrayValue)
                        return iit->second.arrayValue;
                    if (!create)
                        return nullptr;
                    PexValue array;
                    array.type = PexValue::Type::Array;
                    array.arrayValue = std::make_shared<std::vector<PexValue>>();
                    if (!writeVar(operand.stringValue, array))
                        return nullptr;
                    return inst.variables[key].arrayValue;
                }
                if (!create)
                    return nullptr;
                PexValue array;
                array.type = PexValue::Type::Array;
                array.arrayValue = std::make_shared<std::vector<PexValue>>();
                frame.locals[key] = array;
                return frame.locals[key].arrayValue;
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
                if (argsEval[index].type == PexValue::Type::String ||
                    argsEval[index].type == PexValue::Type::Ident ||
                    argsEval[index].type == PexValue::Type::Object)
                    return argsEval[index].stringValue;
                if (argsEval[index].type == PexValue::Type::Null && index < argsRaw.size() &&
                    (argsRaw[index].type == PexValue::Type::Ident || argsRaw[index].type == PexValue::Type::String))
                    return argsRaw[index].stringValue;
                return ToString(argsEval[index]);
            };
            auto argNumber = [&](size_t index) -> float {
                return index < argsEval.size() ? ToFloat(argsEval[index]) : 0.0f;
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
            if (script == "math") {
                constexpr double kPi = 3.14159265358979323846;
                constexpr double kDegToRad = kPi / 180.0;
                constexpr double kRadToDeg = 180.0 / kPi;
                if (method == "abs") {
                    if (!argsEval.empty() && argsEval[0].type == PexValue::Type::Int)
                        out = MakeInt(std::abs(argsEval[0].intValue));
                    else
                        out = MakeFloat(std::fabs(argNumber(0)));
                    return;
                }
                if (method == "sin") { out = MakeFloat(static_cast<float>(std::sin(argNumber(0) * kDegToRad))); return; }
                if (method == "cos") { out = MakeFloat(static_cast<float>(std::cos(argNumber(0) * kDegToRad))); return; }
                if (method == "tan") { out = MakeFloat(static_cast<float>(std::tan(argNumber(0) * kDegToRad))); return; }
                if (method == "asin") {
                    const double v = std::clamp(static_cast<double>(argNumber(0)), -1.0, 1.0);
                    out = MakeFloat(static_cast<float>(std::asin(v) * kRadToDeg));
                    return;
                }
                if (method == "acos") {
                    const double v = std::clamp(static_cast<double>(argNumber(0)), -1.0, 1.0);
                    out = MakeFloat(static_cast<float>(std::acos(v) * kRadToDeg));
                    return;
                }
                if (method == "atan") { out = MakeFloat(static_cast<float>(std::atan(argNumber(0)) * kRadToDeg)); return; }
                if (method == "ceiling") { out = MakeInt(static_cast<int32_t>(std::ceil(argNumber(0)))); return; }
                if (method == "floor") { out = MakeInt(static_cast<int32_t>(std::floor(argNumber(0)))); return; }
                if (method == "sqrt") {
                    const float x = argNumber(0);
                    out = MakeFloat(x >= 0.0f ? std::sqrt(x) : 0.0f);
                    return;
                }
                if (method == "log") {
                    const float x = argNumber(0);
                    out = MakeFloat(x > 0.0f ? std::log(x) : 0.0f);
                    return;
                }
                if (method == "pow") { out = MakeFloat(std::pow(argNumber(0), argNumber(1))); return; }
                if (method == "max" || method == "min") {
                    const bool bothInt = argsEval.size() >= 2 && argsEval[0].type == PexValue::Type::Int &&
                                         argsEval[1].type == PexValue::Type::Int;
                    if (bothInt) {
                        const int32_t a0 = argsEval[0].intValue;
                        const int32_t a1 = argsEval[1].intValue;
                        out = MakeInt(method == "max" ? std::max(a0, a1) : std::min(a0, a1));
                    } else {
                        const float a0 = argNumber(0);
                        const float a1 = argNumber(1);
                        out = MakeFloat(method == "max" ? std::max(a0, a1) : std::min(a0, a1));
                    }
                    return;
                }
                if (method == "degreestoradians") { out = MakeFloat(static_cast<float>(argNumber(0) * kDegToRad)); return; }
                if (method == "radianstodegrees") { out = MakeFloat(static_cast<float>(argNumber(0) * kRadToDeg)); return; }
            }
            if (script == "stringutil") {
                const std::string s = argString(0);
                if (method == "getlength") { out = MakeInt(static_cast<int32_t>(s.size())); return; }
                if (method == "getnthchar") {
                    const int idx = argInt(1, 0);
                    out = MakeString((idx >= 0 && static_cast<size_t>(idx) < s.size()) ? s.substr(idx, 1) : std::string());
                    return;
                }
                if (method == "find") {
                    const std::string needle = argString(1);
                    const size_t start = static_cast<size_t>(std::max(0, argInt(2, 0)));
                    if (start > s.size() || needle.empty()) {
                        out = MakeInt(-1);
                        return;
                    }
                    const size_t pos = s.find(needle, start);
                    out = MakeInt(pos == std::string::npos ? -1 : static_cast<int32_t>(pos));
                    return;
                }
                if (method == "substring") {
                    const int start = argInt(1, 0);
                    const int len = argInt(2, 0);
                    if (start < 0 || static_cast<size_t>(start) >= s.size()) {
                        out = MakeString("");
                    } else if (len <= 0) {
                        out = MakeString(s.substr(static_cast<size_t>(start)));
                    } else {
                        out = MakeString(s.substr(static_cast<size_t>(start), static_cast<size_t>(len)));
                    }
                    return;
                }
                if (method == "isletter" || method == "isdigit" || method == "ispunctuation" || method == "iswhitespace") {
                    const unsigned char ch = s.empty() ? 0 : static_cast<unsigned char>(s[0]);
                    bool r = false;
                    if (method == "isletter") r = std::isalpha(ch) != 0;
                    else if (method == "isdigit") r = std::isdigit(ch) != 0;
                    else if (method == "ispunctuation") r = std::ispunct(ch) != 0;
                    else r = std::isspace(ch) != 0;
                    out = MakeBool(r);
                    return;
                }
                if (method == "asord") {
                    out = MakeInt(s.empty() ? 0 : static_cast<int32_t>(static_cast<unsigned char>(s[0])));
                    return;
                }
                if (method == "aschar") {
                    const int code = argInt(0, 0);
                    out = MakeString(code > 0 && code <= 255 ? std::string(1, static_cast<char>(code)) : std::string());
                    return;
                }
                if (method == "split") {
                    const std::string delim = argString(1).empty() ? std::string(",") : argString(1);
                    PexValue arr;
                    arr.type = PexValue::Type::Array;
                    arr.arrayValue = std::make_shared<std::vector<PexValue>>();
                    size_t pos = 0;
                    while (pos <= s.size()) {
                        const size_t hit = s.find(delim, pos);
                        if (hit == std::string::npos) {
                            arr.arrayValue->push_back(MakeString(s.substr(pos)));
                            break;
                        }
                        arr.arrayValue->push_back(MakeString(s.substr(pos, hit - pos)));
                        pos = hit + delim.size();
                    }
                    out = std::move(arr);
                    return;
                }
            }
            if (script == "utility") {
                static std::mt19937 rng(0x5EED1234u);
                if (method == "randomint") {
                    int lo = argInt(0, 0);
                    int hi = argInt(1, 100);
                    if (lo > hi) std::swap(lo, hi);
                    std::uniform_int_distribution<int> dist(lo, hi);
                    out = MakeInt(dist(rng));
                    return;
                }
                if (method == "randomfloat") {
                    float lo = argNumber(0);
                    float hi = argsEval.size() > 1 ? argNumber(1) : 1.0f;
                    if (lo > hi) std::swap(lo, hi);
                    std::uniform_real_distribution<float> dist(lo, hi);
                    out = MakeFloat(dist(rng));
                    return;
                }
                if (method == "createintarray" || method == "createfloatarray" || method == "createboolarray" ||
                    method == "createstringarray") {
                    const int count = std::clamp(argInt(0, 0), 0, 1000000);
                    PexValue fill;
                    if (method == "createintarray") fill = MakeInt(argInt(1, 0));
                    else if (method == "createfloatarray") fill = MakeFloat(argNumber(1));
                    else if (method == "createboolarray") fill = MakeBool(argsEval.size() > 1 && Truthy(argsEval[1]));
                    else fill = MakeString(argString(1));
                    PexValue arr;
                    arr.type = PexValue::Type::Array;
                    arr.arrayValue = std::make_shared<std::vector<PexValue>>(static_cast<size_t>(count), fill);
                    out = std::move(arr);
                    return;
                }
            }
            if (method == "showmessage" || method == "notification" || method == "messagebox") {
                const std::string text = argString(0);
                outRes.logs.push_back(text);
                if (mHost.showMessage)
                    mHost.showMessage(text);
                return;
            }
            if (method == "trace" || method == "traceuser" || method == "tracestack") {
                const std::string text = (method == "traceuser" && argsEval.size() >= 2) ? argString(1) : argString(0);
                outRes.logs.push_back("trace: " + text);
                if (mHost.trace)
                    mHost.trace(text);
                return;
            }
            if (script == "debug" && (method == "openuserlog" || method == "closeuserlog" ||
                                      method == "startstackprofiling" || method == "stopstackprofiling")) {
                out = MakeBool(true);
                return;
            }
            if (mHost.callNative) {
                const PexValue resolvedSelf =
                    (selfEval.type == PexValue::Type::Null) ? MakeObject(objectName(selfRaw, selfEval)) : selfEval;
                std::vector<PexValue> callArgs = argsEval;
                for (size_t i = 0; i < callArgs.size() && i < argsRaw.size(); ++i) {
                    if (callArgs[i].type == PexValue::Type::Null && argsRaw[i].type == PexValue::Type::Ident &&
                        !argsRaw[i].stringValue.empty()) {
                        const std::string trimmed = TrimObjectName(argsRaw[i].stringValue);
                        if (trimmed != argsRaw[i].stringValue && !trimmed.empty())
                            callArgs[i] = MakeObject(trimmed);
                    }
                }
                out = mHost.callNative(scriptName, methodName, resolvedSelf, callArgs);
                return;
            }
            if (method == "setstage") {
                if (mHost.setStage)
                    mHost.setStage(objectName(selfRaw, selfEval), argInt(0, 0));
                return;
            }
            if (method == "getstage") {
                out = MakeInt(mHost.getStage ? mHost.getStage(objectName(selfRaw, selfEval)) : 0);
                return;
            }
            if (method == "getstagedone") {
                out = MakeBool(mHost.getStageDone ? mHost.getStageDone(objectName(selfRaw, selfEval), argInt(0, 0))
                                                  : false);
                return;
            }
            if (method == "additem") {
                out = MakeBool(mHost.addItem ? mHost.addItem(argObject(0), argInt(1, 1)) : false);
                return;
            }
            if (method == "removeitem") {
                out = MakeBool(mHost.removeItem ? mHost.removeItem(argObject(0), argInt(1, 1)) : false);
                return;
            }
            if (method == "getitemcount") {
                out = MakeInt(mHost.getItemCount ? mHost.getItemCount(argObject(0)) : 0);
                return;
            }
            if (method == "modactorvalue") {
                if (mHost.modActorValue)
                    mHost.modActorValue(argString(0), argNumber(1));
                return;
            }
            if (method == "getactorvalue") {
                out = MakeFloat(mHost.getActorValue ? mHost.getActorValue(argString(0)) : 0.0f);
                return;
            }
            ++outRes.unknownNativeCalls;
            outRes.logs.push_back("unknown native: " + scriptName + "." + methodName);
        };
        auto jumpTo = [&](int32_t offset) {
            const int64_t target = static_cast<int64_t>(curPc) + static_cast<int64_t>(offset);
            if (target < 0) {
                outRes.error = "PEX jump target is negative";
                return;
            }
            nextPc = static_cast<uint64_t>(target) >= instructions.size() ? instructions.size()
                                                                          : static_cast<size_t>(target);
        };
        auto pushSubFrame = [&](const std::string &targetInstKey, const ScriptObjectRef &targetRef,
                                const PexFunction *targetFn, const std::string &targetState,
                                const std::vector<PexValue> &callArgs, const std::string &retDest, bool discardRet) {
            if (task.frames.size() >= kMaxCallDepth) {
                outRes.error = "Papyrus call stack overflow";
                return false;
            }
            vm->EnsureInstance(targetInstKey, targetRef.Object()->name);
            frame.pc = nextPc;
            frame.pendingReturnDest = retDest;
            frame.hasReturnDest = !discardRet && !retDest.empty();
            frame.discardReturn = discardRet;
            task.frames.push_back(MakeCallFrame(targetInstKey, targetRef, targetFn, targetState, callArgs));
            return true;
        };

        bool pushedOrSuspended = false;
        switch (op) {
            case 0x00: break;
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
                    if (op == 0x01)
                        value = static_cast<int32_t>(static_cast<uint32_t>(x) + static_cast<uint32_t>(y));
                    else if (op == 0x03)
                        value = static_cast<int32_t>(static_cast<uint32_t>(x) - static_cast<uint32_t>(y));
                    else if (op == 0x05)
                        value = static_cast<int32_t>(static_cast<uint32_t>(x) * static_cast<uint32_t>(y));
                    else if (y == 0) {
                        outRes.error = "integer division by zero";
                        break;
                    } else if (op == 0x07) {
                        value = (x == std::numeric_limits<int32_t>::min() && y == -1)
                                    ? std::numeric_limits<int32_t>::min()
                                    : static_cast<int32_t>(x / y);
                    } else {
                        value = (x == std::numeric_limits<int32_t>::min() && y == -1) ? 0
                                                                                       : static_cast<int32_t>(x % y);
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
            case 0x0E: { // CAST [dest, src]
                const std::string destName = rawIdent(a[0]);
                const std::string destKey = LowerAscii(destName);
                std::string typeName;
                if (const auto it = frame.varTypes.find(destKey); it != frame.varTypes.end())
                    typeName = it->second;
                else if (const auto it2 = inst.varTypes.find(destKey); it2 != inst.varTypes.end())
                    typeName = it2->second;
                const std::string targetLower = LowerAscii(typeName);
                const PexValue srcVal = eval(a[1]);
                if (targetLower.empty() || targetLower == "var") {
                    assign(a[0], srcVal);
                } else if (IsPrimitiveType(targetLower)) {
                    assign(a[0], ConvertValue(srcVal, typeName));
                } else if (srcVal.type == PexValue::Type::Null) {
                    assign(a[0], PexValue{});
                } else if (srcVal.type == PexValue::Type::Struct) {
                    assign(a[0], LowerAscii(srcVal.structTypeName) == targetLower ? srcVal : PexValue{});
                } else if (srcVal.type == PexValue::Type::Object) {
                    const std::string dynClass = ResolveClassForValue(srcVal);
                    if (!dynClass.empty())
                        assign(a[0], IsDerivedFrom(dynClass, targetLower) ? srcVal : PexValue{});
                    else
                        assign(a[0], srcVal);
                } else {
                    assign(a[0], PexValue{});
                }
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
            case 0x14: jumpTo(ToInt(eval(a[0]))); break;
            case 0x15:
            case 0x16: {
                const bool cond = Truthy(eval(a[0]));
                if ((op == 0x15 && cond) || (op == 0x16 && !cond))
                    jumpTo(ToInt(eval(a[1])));
                break;
            }
            case 0x17: { // CALLMETHOD [method, self, dest, argCount, args...]
                const std::string methodName = rawIdent(a[0]);
                const std::string methodLower = LowerAscii(methodName);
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

                const std::string targetKey = resolveReceiverInstance(a[1], selfEval);
                if (!targetKey.empty()) {
                    InstanceState &targetInst = impl->instances[targetKey];
                    ScriptObjectRef targetRef;
                    const PexFunction *targetFn = nullptr;
                    std::string targetState;
                    if (FindMethodInChain(targetInst.className, methodName, targetInst.activeState, targetRef,
                                          targetFn, targetState, true) &&
                        targetFn != nullptr) {
                        if (!pushSubFrame(targetKey, targetRef, targetFn, targetState, argsEval, rawIdent(a[2]),
                                          false))
                            break;
                        pushedOrSuspended = true;
                        break;
                    }
                    if (methodLower == "getstate") {
                        assign(a[2], MakeString(targetInst.activeState));
                        break;
                    }
                    if (methodLower == "gotostate") {
                        const std::string oldState = targetInst.activeState;
                        const std::string newState = argsEval.empty() ? std::string() : ToString(argsEval[0]);
                        ScriptObjectRef endRef, beginRef;
                        const PexFunction *endFn = nullptr;
                        const PexFunction *beginFn = nullptr;
                        std::string endMatched, beginMatched;
                        const bool hasEnd =
                            !oldState.empty() &&
                            FindMethodInChain(targetInst.className, "OnEndState", oldState, endRef, endFn, endMatched,
                                              true) &&
                            endFn != nullptr && LowerAscii(endMatched) == LowerAscii(oldState);
                        const bool hasBegin =
                            !newState.empty() &&
                            FindMethodInChain(targetInst.className, "OnBeginState", newState, beginRef, beginFn,
                                              beginMatched, true) &&
                            beginFn != nullptr && LowerAscii(beginMatched) == LowerAscii(newState);

                        assign(a[2], PexValue{});
                        if (hasEnd || hasBegin) {
                            if (task.frames.size() + (hasEnd && hasBegin ? 2u : 1u) > kMaxCallDepth) {
                                outRes.error = "Papyrus call stack overflow";
                                break;
                            }
                            frame.pc = nextPc;
                            frame.hasReturnDest = false;
                            frame.discardReturn = true;
                            if (!hasEnd)
                                targetInst.activeState = newState;
                            if (hasBegin) {
                                std::vector<PexValue> bArgs;
                                if (!beginFn->params.empty())
                                    bArgs.push_back(MakeString(oldState));
                                task.frames.push_back(
                                    MakeCallFrame(targetKey, beginRef, beginFn, beginMatched, bArgs));
                                task.frames.back().discardReturn = true;
                            }
                            if (hasEnd) {
                                std::vector<PexValue> eArgs;
                                if (!endFn->params.empty())
                                    eArgs.push_back(MakeString(newState));
                                CallFrame endFrame = MakeCallFrame(targetKey, endRef, endFn, endMatched, eArgs);
                                endFrame.discardReturn = true;
                                endFrame.hasPendingStateChange = true;
                                endFrame.switchStateAfterPop = newState;
                                endFrame.switchStateInstance = targetKey;
                                task.frames.push_back(std::move(endFrame));
                            }
                            pushedOrSuspended = true;
                            break;
                        }
                        targetInst.activeState = newState;
                        break;
                    }
                    if (methodLower == "registerforsingleupdate" || methodLower == "registerforupdate" ||
                        methodLower == "registerforsingleupdategametime" || methodLower == "registerforupdategametime") {
                        const float interval = std::max(0.0f, argsEval.empty() ? 0.0f : ToFloat(argsEval[0]));
                        const bool repeat =
                            (methodLower == "registerforupdate" || methodLower == "registerforupdategametime");
                        impl->timers.erase(
                            std::remove_if(impl->timers.begin(), impl->timers.end(), [&](const TimerEntry &t) {
                                return t.instanceKey == targetKey && t.eventName == "OnUpdate";
                            }),
                            impl->timers.end());
                        impl->timers.push_back(TimerEntry{targetKey, "OnUpdate", interval, interval, repeat});
                        assign(a[2], PexValue{});
                        break;
                    }
                    if (methodLower == "unregisterforupdate" || methodLower == "unregisterforupdategametime" ||
                        methodLower == "cancelupdate") {
                        impl->timers.erase(
                            std::remove_if(impl->timers.begin(), impl->timers.end(), [&](const TimerEntry &t) {
                                return t.instanceKey == targetKey && t.eventName == "OnUpdate";
                            }),
                            impl->timers.end());
                        assign(a[2], PexValue{});
                        break;
                    }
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
                if (frame.object != nullptr && !frame.object->parentClassName.empty()) {
                    ScriptObjectRef parentRef;
                    const PexFunction *parentFn = nullptr;
                    std::string parentState;
                    if (FindMethodInChain(frame.object->parentClassName, methodName, inst.activeState, parentRef,
                                          parentFn, parentState, true) &&
                        parentFn != nullptr) {
                        if (!pushSubFrame(frame.instanceKey, parentRef, parentFn, parentState, argsEval, rawIdent(a[1]),
                                          false))
                            break;
                        pushedOrSuspended = true;
                        break;
                    }
                }
                PexValue ret;
                dispatch(frame.object ? frame.object->parentClassName : std::string(), methodName, PexValue{},
                         PexValue{}, argsEval, argsRaw, ret);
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

                ScriptObjectRef staticRef;
                if (const PexFunction *staticFn = FindStaticInScript(scriptName, methodName, staticRef)) {
                    const std::string staticInstKey = "__static__" + LowerAscii(scriptName);
                    if (!pushSubFrame(staticInstKey, staticRef, staticFn, std::string(), argsEval, rawIdent(a[2]),
                                      false))
                        break;
                    pushedOrSuspended = true;
                    break;
                }

                const std::string sLower = LowerAscii(scriptName);
                const std::string mLower = LowerAscii(methodName);
                if (sLower == "utility" && (mLower == "wait" || mLower == "waitmenumode")) {
                    const float secs = argsEval.empty() ? 0.0f : ToFloat(argsEval[0]);
                    assign(a[2], PexValue{});
                    if (secs > 0.0f) {
                        frame.pc = nextPc;
                        LatentTask suspended;
                        suspended.remaining = secs;
                        suspended.frames = std::move(task.frames);
                        suspended.instructionsExecuted = outRes.instructionsExecuted;
                        impl->latentTasks.push_back(std::move(suspended));
                        outRes.latentSuspended = true;
                        outRes.ok = true;
                        return outRes;
                    }
                    break;
                }

                PexValue ret;
                dispatch(scriptName, methodName, PexValue{}, PexValue{}, argsEval, argsRaw, ret);
                assign(a[2], ret);
                break;
            }
            case 0x1A: { // RETURN
                const PexValue retVal = eval(a[0]);
                const bool doSwitch = frame.hasPendingStateChange;
                const std::string newSt = frame.switchStateAfterPop;
                const std::string swInst = frame.switchStateInstance;
                task.frames.pop_back();
                if (doSwitch) {
                    vm->EnsureInstance(swInst);
                    impl->instances[swInst].activeState = newSt;
                }
                if (task.frames.empty()) {
                    outRes.returnValue = retVal;
                    outRes.ok = outRes.error.empty();
                    return outRes;
                }
                CallFrame &caller = task.frames.back();
                if (caller.hasReturnDest && !caller.discardReturn && !caller.pendingReturnDest.empty()) {
                    InstanceState &cInst = impl->instances[caller.instanceKey];
                    WriteVarOnInstance(cInst, &caller, caller.pendingReturnDest, retVal, outRes.error);
                }
                caller.hasReturnDest = false;
                caller.discardReturn = false;
                caller.pendingReturnDest.clear();
                pushedOrSuspended = true;
                break;
            }
            case 0x1B: assign(a[0], MakeString(ToString(eval(a[1])) + ToString(eval(a[2])))); break;
            case 0x1C: { // PROPGET [propName, receiver, dest]
                const std::string propName = rawIdent(a[0]);
                const std::string recvKey = resolveReceiverInstance(a[1], eval(a[1]));
                if (recvKey.empty()) {
                    assign(a[2], PexValue{});
                    break;
                }
                InstanceState &recvInst = impl->instances[recvKey];
                ScriptObjectRef propRef;
                const PexProperty *prop = FindPropertyInChain(recvInst.className, propName, propRef);
                if (prop != nullptr && prop->hasGetter) {
                    if (!pushSubFrame(recvKey, propRef, &prop->getter, std::string(), {}, rawIdent(a[2]), false))
                        break;
                    pushedOrSuspended = true;
                    break;
                }
                auto readFromInst = [&](const std::string &varName) -> PexValue {
                    const auto it = recvInst.variables.find(LowerAscii(varName));
                    return it == recvInst.variables.end() ? PexValue{} : it->second;
                };
                PexValue value;
                if (prop != nullptr && !prop->autoVarName.empty())
                    value = readFromInst(prop->autoVarName);
                else if (!propName.empty())
                    value = readFromInst("::" + propName + "_var");
                if (value.type == PexValue::Type::Null && prop == nullptr)
                    value = readFromInst(propName);
                assign(a[2], value);
                break;
            }
            case 0x1D: { // PROPSET [propName, receiver, value]
                const std::string propName = rawIdent(a[0]);
                const PexValue value = eval(a[2]);
                const std::string recvKey = resolveReceiverInstance(a[1], eval(a[1]));
                if (recvKey.empty())
                    break;
                InstanceState &recvInst = impl->instances[recvKey];
                ScriptObjectRef propRef;
                const PexProperty *prop = FindPropertyInChain(recvInst.className, propName, propRef);
                if (prop != nullptr && prop->hasSetter) {
                    if (!pushSubFrame(recvKey, propRef, &prop->setter, std::string(), {value}, std::string(), true))
                        break;
                    pushedOrSuspended = true;
                    break;
                }
                if (prop != nullptr && !prop->autoVarName.empty())
                    WriteVarOnInstance(recvInst, nullptr, prop->autoVarName, value, outRes.error);
                else if (prop == nullptr)
                    WriteVarOnInstance(recvInst, nullptr, "::" + propName + "_var", value, outRes.error);
                else
                    outRes.error = "cannot write read-only property '" + propName + "'";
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
            case 0x23: { // ARRAY_[R]FINDELEMENT
                const PexValue array = eval(a[0]);
                const PexValue needle = eval(a[2]);
                int start = ToInt(eval(a[3]));
                int found = -1;
                if (array.type == PexValue::Type::Array && array.arrayValue) {
                    const int size = static_cast<int>(array.arrayValue->size());
                    if (op == 0x22) {
                        if (start < 0) start = 0;
                        for (int i = start; i < size; ++i) {
                            if (ValuesEqual((*array.arrayValue)[static_cast<size_t>(i)], needle)) {
                                found = i;
                                break;
                            }
                        }
                    } else {
                        if (start < 0 || start >= size) start = size - 1;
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
            case 0x2A: { // ARRAY_ADD
                auto array = arrayOf(a[0], true);
                if (array) {
                    const PexValue value = eval(a[1]);
                    int count = a.size() > 2 ? ToInt(eval(a[2])) : 1;
                    count = std::clamp(count, 0, 100000);
                    for (int i = 0; i < count; ++i)
                        array->push_back(value);
                }
                break;
            }
            case 0x2B: { // ARRAY_INSERT
                auto array = arrayOf(a[0], true);
                if (array) {
                    int index = std::clamp(ToInt(eval(a[2])), 0, static_cast<int>(array->size()));
                    array->insert(array->begin() + index, eval(a[1]));
                }
                break;
            }
            case 0x2C: { // ARRAY_REMOVELAST
                auto array = arrayOf(a[0], true);
                if (array && !array->empty())
                    array->pop_back();
                break;
            }
            case 0x2D: { // ARRAY_REMOVE
                auto array = arrayOf(a[0], true);
                if (array) {
                    const int index = ToInt(eval(a[1]));
                    int count = ToInt(eval(a[2]));
                    if (index >= 0 && static_cast<size_t>(index) < array->size() && count > 0) {
                        const size_t start = static_cast<size_t>(index);
                        const size_t clamped = std::min(static_cast<size_t>(count), array->size() - start);
                        array->erase(array->begin() + static_cast<std::ptrdiff_t>(start),
                                     array->begin() + static_cast<std::ptrdiff_t>(start + clamped));
                    }
                }
                break;
            }
            case 0x2E: { // ARRAY_CLEAR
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
                    const std::string dynClass = ResolveClassForValue(val);
                    if (!dynClass.empty())
                        match = IsDerivedFrom(dynClass, targetType);
                    else {
                        const std::string objLower = LowerAscii(val.stringValue);
                        match = (objLower == targetType) ||
                                IsDerivedFrom(LowerAscii(frame.object->name), targetType);
                    }
                }
                assign(a[0], MakeBool(match));
                break;
            }
            case 0x25: { // STRUCT_CREATE [dest]
                PexValue st;
                st.type = PexValue::Type::Struct;
                st.structValue = std::make_shared<std::map<std::string, PexValue>>();
                const std::string destKey = LowerAscii(rawIdent(a[0]));
                std::string structType;
                if (const auto it = frame.varTypes.find(destKey); it != frame.varTypes.end())
                    structType = it->second;
                else if (const auto it2 = inst.varTypes.find(destKey); it2 != inst.varTypes.end())
                    structType = it2->second;
                if (!structType.empty()) {
                    st.structTypeName = structType;
                    const std::string wanted = LowerAscii(structType);
                    for (const ScriptObjectRef &ref : CollectChain(inst.className)) {
                        const PexObject *obj = ref.Object();
                        if (obj == nullptr)
                            continue;
                        bool foundStruct = false;
                        for (const PexStructInfo &info : obj->structs) {
                            if (LowerAscii(info.name) == wanted) {
                                for (const PexStructMember &member : info.members)
                                    (*st.structValue)[LowerAscii(member.name)] = member.initialValue;
                                foundStruct = true;
                                break;
                            }
                        }
                        if (foundStruct)
                            break;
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
                    PexValue st = readVar(a[0].stringValue);
                    if (st.type != PexValue::Type::Struct || !st.structValue) {
                        st.type = PexValue::Type::Struct;
                        st.structValue = std::make_shared<std::map<std::string, PexValue>>();
                        if (!writeVar(a[0].stringValue, st))
                            break;
                    }
                    bool memberConst = false;
                    if (!st.structTypeName.empty()) {
                        const std::string wanted = LowerAscii(st.structTypeName);
                        for (const ScriptObjectRef &ref : CollectChain(inst.className)) {
                            const PexObject *obj = ref.Object();
                            if (obj == nullptr)
                                continue;
                            for (const PexStructInfo &info : obj->structs) {
                                if (LowerAscii(info.name) == wanted) {
                                    for (const PexStructMember &m : info.members) {
                                        if (LowerAscii(m.name) == memberKey && m.constFlag) {
                                            memberConst = true;
                                            break;
                                        }
                                    }
                                    break;
                                }
                            }
                            if (memberConst)
                                break;
                        }
                    }
                    if (memberConst) {
                        outRes.error = "cannot modify const struct member '" + memberKey + "'";
                        break;
                    }
                    (*st.structValue)[memberKey] = value;
                }
                break;
            }
            case 0x28:
            case 0x29: { // ARRAY_[R]FINDSTRUCT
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
                        if (start < 0) start = 0;
                        for (int i = start; i < size; ++i) {
                            if (matchAt(i)) {
                                found = i;
                                break;
                            }
                        }
                    } else {
                        if (start < 0 || start >= size) start = size - 1;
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
                if (frame.script->minorVersion >= 12 && a.size() >= 6) {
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
                        inst.lockedGuards.insert(name);
                }
                break;
            }
            case 0x30: { // LOCKGUARDS (3.12) or UNLOCKGUARDS (3.9)
                const int count = std::max(0, a[0].intValue);
                const size_t available = a.size() > 1 ? a.size() - 1 : 0;
                const int n = std::min(count, static_cast<int>(available));
                if (frame.script->minorVersion >= 12) {
                    for (int i = 0; i < n; ++i) {
                        const std::string name = LowerAscii(rawIdent(a[1 + static_cast<size_t>(i)]));
                        if (!name.empty()) {
                            if (!ValidateGuard(frame.script.get(), frame.object, name)) {
                                outRes.error = "undeclared PEX guard '" + name + "'";
                                break;
                            }
                            inst.lockedGuards.insert(name);
                        }
                    }
                } else {
                    for (int i = 0; i < n; ++i) {
                        const std::string name = LowerAscii(rawIdent(a[1 + static_cast<size_t>(i)]));
                        inst.lockedGuards.erase(name);
                    }
                }
                break;
            }
            case 0x31: { // UNLOCKGUARDS (3.12) or TRYLOCKGUARDS (3.9)
                if (frame.script->minorVersion >= 12) {
                    const int count = std::max(0, a[0].intValue);
                    const size_t available = a.size() > 1 ? a.size() - 1 : 0;
                    const int n = std::min(count, static_cast<int>(available));
                    for (int i = 0; i < n; ++i) {
                        const std::string name = LowerAscii(rawIdent(a[1 + static_cast<size_t>(i)]));
                        inst.lockedGuards.erase(name);
                    }
                    break;
                }
                const int count = std::max(0, a[1].intValue);
                const size_t available = a.size() > 2 ? a.size() - 2 : 0;
                const int n = std::min(count, static_cast<int>(available));
                bool canLock = true;
                for (int i = 0; i < n; ++i) {
                    const std::string name = LowerAscii(rawIdent(a[2 + static_cast<size_t>(i)]));
                    if (!name.empty() && inst.lockedGuards.count(name) != 0u) {
                        canLock = false;
                        break;
                    }
                }
                if (canLock) {
                    for (int i = 0; i < n; ++i) {
                        const std::string name = LowerAscii(rawIdent(a[2 + static_cast<size_t>(i)]));
                        if (!name.empty())
                            inst.lockedGuards.insert(name);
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
                    if (!name.empty()) {
                        if (!ValidateGuard(frame.script.get(), frame.object, name)) {
                            outRes.error = "undeclared PEX guard '" + name + "'";
                            break;
                        }
                        if (inst.lockedGuards.count(name) != 0u) {
                            canLock = false;
                            break;
                        }
                    }
                }
                if (!outRes.error.empty())
                    break;
                if (canLock) {
                    for (int i = 0; i < n; ++i) {
                        const std::string name = LowerAscii(rawIdent(a[2 + static_cast<size_t>(i)]));
                        if (!name.empty())
                            inst.lockedGuards.insert(name);
                    }
                }
                assign(a[0], MakeBool(canLock));
                break;
            }
            default:
                ++outRes.unsupportedOpcodes;
                outRes.error = "unsupported PEX opcode 0x" + std::to_string(op) + " (" +
                               PexVm::OpcodeName(op, frame.script->minorVersion) + ")";
                break;
            }

            if (!outRes.error.empty())
                break;
            if (!pushedOrSuspended)
                task.frames.back().pc = nextPc;
        }

    outRes.ok = outRes.error.empty();
    return outRes;
}

size_t PexVm::Tick(float deltaSeconds)
{
    if (!mImpl || mScript.objects.empty())
        return 0;
    if (!std::isfinite(deltaSeconds) || deltaSeconds < 0.0f)
        deltaSeconds = 0.0f;

    size_t resumedCount = 0;
    std::vector<LatentTask> readyTasks;
    for (auto it = mImpl->latentTasks.begin(); it != mImpl->latentTasks.end();) {
        it->remaining -= deltaSeconds;
        if (it->remaining <= 0.0f) {
            readyTasks.push_back(std::move(*it));
            it = mImpl->latentTasks.erase(it);
        } else {
            ++it;
        }
    }

    PexExecutionContext ctx{this, mImpl.get(), &mDebugCallback, &mStepping};
    for (LatentTask &task : readyTasks) {
        if (!task.frames.empty()) {
            ctx.RunTask(task);
            ++resumedCount;
        }
    }

    struct FiredTimer {
        std::string instanceKey;
        std::string eventName;
    };
    std::vector<FiredTimer> fired;
    for (auto it = mImpl->timers.begin(); it != mImpl->timers.end();) {
        it->remaining -= deltaSeconds;
        if (it->remaining <= 0.0f) {
            fired.push_back(FiredTimer{it->instanceKey, it->eventName});
            if (it->repeating) {
                it->remaining = std::max(0.001f, it->interval);
                ++it;
            } else {
                it = mImpl->timers.erase(it);
            }
        } else {
            ++it;
        }
    }
    for (const FiredTimer &entry : fired) {
        DispatchEvent(entry.eventName, {}, entry.instanceKey);
        ++resumedCount;
    }
    return resumedCount;
}

PexExecutionResult PexVm::DispatchEvent(const std::string &eventName, const std::vector<PexValue> &args,
                                        const std::string &instanceKey)
{
    PexExecutionResult result;
    result.instructionLimit = mInstructionLimit;
    if (mScript.objects.empty() || !mImpl) {
        result.ok = true;
        return result;
    }
    const std::string rootInstKey = LowerAscii(instanceKey.empty() ? mImpl->primaryInstanceKey : instanceKey);
    EnsureInstance(rootInstKey);
    const InstanceState &rootInst = mImpl->instances[rootInstKey];
    PexExecutionContext ctx{this, mImpl.get(), &mDebugCallback, &mStepping};
    ScriptObjectRef entryRef;
    const PexFunction *entryFn = nullptr;
    std::string matchedState;
    if (!ctx.FindMethodInChain(rootInst.className, eventName, rootInst.activeState, entryRef, entryFn, matchedState,
                               true) ||
        entryFn == nullptr) {
        result.ok = true;
        return result;
    }
    LatentTask task;
    task.frames.push_back(MakeCallFrame(rootInstKey, entryRef, entryFn, matchedState, args));
    return ctx.RunTask(task);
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

PexVm::StateSnapshot PexVm::SnapshotState() const
{
    StateSnapshot out;
    if (!mImpl)
        return out;
    out.primaryInstanceKey = mImpl->primaryInstanceKey;
    out.instances.reserve(mImpl->instances.size());
    for (const auto &entry : mImpl->instances) {
        InstanceStateSnapshot snap;
        snap.key = entry.second.key.empty() ? entry.first : entry.second.key;
        snap.className = entry.second.className;
        snap.activeState = entry.second.activeState;
        for (const auto &v : entry.second.variables) {
            if (v.second.type == PexValue::Type::Int || v.second.type == PexValue::Type::Float ||
                v.second.type == PexValue::Type::Bool || v.second.type == PexValue::Type::String ||
                v.second.type == PexValue::Type::Ident || v.second.type == PexValue::Type::Object ||
                v.second.type == PexValue::Type::Null) {
                snap.variables[v.first] = v.second;
            }
        }
        for (const auto &vt : entry.second.varTypes)
            snap.varTypes[vt.first] = vt.second;
        snap.lockedGuards.assign(entry.second.lockedGuards.begin(), entry.second.lockedGuards.end());
        std::sort(snap.lockedGuards.begin(), snap.lockedGuards.end());
        out.instances.push_back(std::move(snap));
    }
    out.timers.reserve(mImpl->timers.size());
    for (const TimerEntry &t : mImpl->timers)
        out.timers.push_back({t.instanceKey, t.eventName, t.interval, t.remaining, t.repeating});
    return out;
}

void PexVm::RestoreState(const StateSnapshot &snapshot)
{
    if (!mImpl)
        return;
    mImpl->instances.clear();
    mImpl->latentTasks.clear();
    mImpl->timers.clear();
    mImpl->primaryInstanceKey = LowerAscii(snapshot.primaryInstanceKey);
    for (const InstanceStateSnapshot &snap : snapshot.instances) {
        const std::string key = LowerAscii(snap.key);
        if (key.empty())
            continue;
        InstanceState st;
        st.key = key;
        st.className = snap.className;
        st.activeState = snap.activeState;
        for (const auto &v : snap.variables)
            st.variables[v.first] = v.second;
        for (const auto &vt : snap.varTypes)
            st.varTypes[vt.first] = vt.second;
        for (const std::string &g : snap.lockedGuards)
            st.lockedGuards.insert(g);
        mImpl->instances[key] = std::move(st);
    }
    for (const TimerSnapshot &t : snapshot.timers)
        mImpl->timers.push_back({t.instanceKey, t.eventName, t.interval, t.remaining, t.repeating});
}

} // namespace openck
