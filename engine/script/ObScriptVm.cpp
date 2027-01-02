// OpenCK Phase 6c: Zero-Qt TES4/FO3/FNV ObScript SCDA bytecode + SCTX source VM.
#include "script/ObScriptVm.hpp"

#include "script/MwScript.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace openck {
namespace {

std::string LowerAscii(std::string s)
{
    for (char &ch : s)
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return s;
}

std::string Trim(std::string s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.pop_back();
    return s;
}

uint16_t ReadLe16(const uint8_t *p)
{
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t ReadLe32(const uint8_t *p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

int32_t ReadLeI32(const uint8_t *p) { return static_cast<int32_t>(ReadLe32(p)); }

double ReadLeF64(const uint8_t *p)
{
    double v = 0.0;
    std::memcpy(&v, p, sizeof(double));
    return v;
}

std::string FormatHexFormId(uint32_t fid)
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "0x%08x", fid);
    return buf;
}

struct DecodedStmt {
    uint16_t opcode = 0;
    uint16_t refQualIdx = 0; // nonzero when preceded by 0x001C
    size_t payOffset = 0;
    size_t payLen = 0;
    size_t matchJump = 0; // for If/ElseIf/Else -> target statement index
    size_t endIfJump = 0; // for Begin -> matching End; If/Else/ElseIf -> EndIf
};

bool DecodeStatements(const std::vector<uint8_t> &scda, std::vector<DecodedStmt> &out, ObScriptDecodeSummary *summary,
                      std::string *error)
{
    out.clear();
    size_t off = 0;
    uint16_t pendingRef = 0;
    while (off + 2 <= scda.size()) {
        const uint16_t op = ReadLe16(scda.data() + off);
        off += 2;
        if (summary != nullptr)
            summary->opcodesSeen.insert(op);
        if (op == 0x001C) {
            if (off + 2 > scda.size()) {
                if (error != nullptr)
                    *error = "truncated 0x001C RefQual operand";
                return false;
            }
            pendingRef = ReadLe16(scda.data() + off);
            off += 2;
            continue;
        }
        if (off + 2 > scda.size()) {
            if (error != nullptr)
                *error = "truncated SCDA statement length";
            return false;
        }
        const uint16_t len = ReadLe16(scda.data() + off);
        off += 2;
        if (off + len > scda.size()) {
            if (error != nullptr)
                *error = "SCDA statement payload extends past EOF";
            return false;
        }
        DecodedStmt st;
        st.opcode = op;
        st.refQualIdx = pendingRef;
        st.payOffset = off;
        st.payLen = len;
        pendingRef = 0;
        out.push_back(st);
        off += len;
        if (summary != nullptr)
            ++summary->statementsDecoded;
    }
    if (off != scda.size() || pendingRef != 0) {
        if (error != nullptr)
            *error = "trailing bytes in SCDA stream";
        return false;
    }

    // Link Begin..End and If..ElseIf..Else..EndIf jump targets cleanly.
    std::vector<size_t> beginStack;
    struct IfChain {
        std::vector<size_t> branchStmts; // indices of If and ElseIf/Else statements
    };
    std::vector<IfChain> ifStack;
    for (size_t i = 0; i < out.size(); ++i) {
        const uint16_t op = out[i].opcode;
        if (op == 0x0010) {
            beginStack.push_back(i);
        } else if (op == 0x0011) {
            if (!beginStack.empty()) {
                out[beginStack.back()].endIfJump = i;
                beginStack.pop_back();
            }
        } else if (op == 0x0016) {
            ifStack.push_back(IfChain{{i}});
        } else if (op == 0x0017 || op == 0x0018) {
            if (!ifStack.empty()) {
                const size_t prev = ifStack.back().branchStmts.back();
                out[prev].matchJump = i;
                ifStack.back().branchStmts.push_back(i);
            }
        } else if (op == 0x0019) {
            if (!ifStack.empty()) {
                const size_t prev = ifStack.back().branchStmts.back();
                out[prev].matchJump = i;
                for (size_t b : ifStack.back().branchStmts)
                    out[b].endIfJump = i;
                ifStack.pop_back();
            }
        }
    }
    return true;
}

struct ObArg {
    bool isNumber = false;
    double number = 0.0;
    uint32_t rawId = 0;
    std::string text;
};

struct RuntimeContext {
    ObScriptInstance &inst;
    const ObScriptHost &host;
    const std::string &selfRef;
    const std::string &actionRef;
    ObScriptExecResult &res;

    std::string ResolveRefIndex(uint16_t refIdx1Based) const
    {
        if (refIdx1Based == 0 || refIdx1Based > inst.data.refs.size())
            return {};
        const EsmObScriptRef &ref = inst.data.refs[refIdx1Based - 1u];
        if (ref.isLocalVar) {
            if (const auto hit = inst.refHandlesByIndex.find(ref.value); hit != inst.refHandlesByIndex.end())
                return hit->second;
            const auto vit = inst.varsByIndex.find(ref.value);
            if (vit != inst.varsByIndex.end() && vit->second != 0.0) {
                const uint32_t fid = static_cast<uint32_t>(std::llround(vit->second));
                return host.resolveFormId ? host.resolveFormId(fid) : FormatHexFormId(fid);
            }
            return {};
        }
        if (ref.value == 0x14u)
            return "Player";
        if (host.resolveFormId) {
            const std::string resolved = host.resolveFormId(ref.value);
            if (!resolved.empty())
                return resolved;
        }
        return FormatHexFormId(ref.value);
    }

    std::string ResolveTarget(uint16_t refQualIdx) const
    {
        if (refQualIdx != 0)
            return ResolveRefIndex(refQualIdx);
        return selfRef;
    }

    std::vector<ObArg> DecodeArgs(const uint8_t *pay, size_t len, uint16_t opcode) const
    {
        std::vector<ObArg> args;
        if (pay == nullptr || len < 2)
            return args;
        const uint16_t count = ReadLe16(pay);
        size_t p = 2;
        // Inline literal string format used by MessageBox (0x1000) and TES4 Message (0x1059).
        if ((opcode == 0x1000 || opcode == 0x1059) && p + 2 <= len) {
            const uint8_t first = pay[p];
            if (first != 'r' && first != 'n' && first != 'z' && first != 's' && first != 'f' && first != 'G') {
                const uint16_t slen = ReadLe16(pay + p);
                if (p + 2 + slen <= len) {
                    ObArg a;
                    a.text.assign(reinterpret_cast<const char *>(pay + p + 2), slen);
                    while (!a.text.empty() && a.text.back() == '\0')
                        a.text.pop_back();
                    args.push_back(std::move(a));
                    return args;
                }
            }
        }
        for (uint16_t i = 0; i < count && p < len; ++i) {
            const uint8_t tag = pay[p];
            if (tag == 'r' && p + 3 <= len) {
                const uint16_t refIdx = ReadLe16(pay + p + 1);
                p += 3;
                ObArg a;
                a.rawId = refIdx;
                a.text = ResolveRefIndex(refIdx);
                if (refIdx > 0 && refIdx <= inst.data.refs.size() && !inst.data.refs[refIdx - 1u].isLocalVar)
                    a.rawId = inst.data.refs[refIdx - 1u].value;
                args.push_back(std::move(a));
            } else if (tag == 'G' && p + 3 <= len) {
                const uint16_t refIdx = ReadLe16(pay + p + 1);
                p += 3;
                ObArg a;
                a.text = ResolveRefIndex(refIdx);
                if (host.getGlobal && !a.text.empty()) {
                    a.isNumber = true;
                    a.number = host.getGlobal(a.text);
                }
                args.push_back(std::move(a));
            } else if (tag == 'n' && p + 5 <= len) {
                ObArg a;
                a.isNumber = true;
                a.number = static_cast<double>(ReadLeI32(pay + p + 1));
                p += 5;
                args.push_back(std::move(a));
            } else if (tag == 'z' && p + 9 <= len) {
                ObArg a;
                a.isNumber = true;
                a.number = ReadLeF64(pay + p + 1);
                p += 9;
                args.push_back(std::move(a));
            } else if ((tag == 's' || tag == 'f') && p + 3 <= len) {
                const uint16_t vIdx = ReadLe16(pay + p + 1);
                p += 3;
                ObArg a;
                a.isNumber = true;
                const auto it = inst.varsByIndex.find(vIdx);
                a.number = it != inst.varsByIndex.end() ? it->second : 0.0;
                if (const auto hit = inst.refHandlesByIndex.find(vIdx); hit != inst.refHandlesByIndex.end())
                    a.text = hit->second;
                args.push_back(std::move(a));
            } else if (p + 2 <= len) {
                // 2-byte enum/AV/axis code (e.g. Aggression=0x0021, Health=0x0010, Forward=0x0003).
                const uint16_t code = ReadLe16(pay + p);
                p += 2;
                ObArg a;
                a.isNumber = true;
                a.number = static_cast<double>(code);
                a.rawId = code;
                a.text = ObScriptVm::ActorValueName(code);
                args.push_back(std::move(a));
            } else {
                break;
            }
        }
        return args;
    }

    double CallOpcode(uint16_t op, uint16_t refQualIdx, const uint8_t *pay, size_t len, bool isExpression)
    {
        const std::string target = ResolveTarget(refQualIdx);
        const std::vector<ObArg> args = DecodeArgs(pay, len, op);
        auto argS = [&](size_t i) -> std::string {
            if (i >= args.size())
                return {};
            if (!args[i].text.empty())
                return args[i].text;
            if (args[i].isNumber)
                return std::to_string(static_cast<long long>(std::llround(args[i].number)));
            return {};
        };
        auto argD = [&](size_t i, double fb = 0.0) -> double {
            return (i < args.size() && args[i].isNumber) ? args[i].number : fb;
        };
        auto argI = [&](size_t i, int fb = 0) -> int {
            return (i < args.size() && args[i].isNumber) ? static_cast<int>(std::llround(args[i].number)) : fb;
        };
        auto argAv = [&](size_t i) -> std::string {
            if (i >= args.size())
                return {};
            const char *mapped = ObScriptVm::ActorValueName(static_cast<uint16_t>(args[i].rawId));
            return (mapped != nullptr && mapped[0] != '\0') ? std::string(mapped) : args[i].text;
        };

        switch (op) {
        case 0x1000: // MessageBox
        case 0x1059: { // Message / ShowMessage
            const std::string txt = argS(0);
            if (!txt.empty()) {
                res.logs.push_back(txt);
                if (host.showMessage)
                    host.showMessage(txt);
            }
            return 1.0;
        }
        case 0x1001: return host.getDistance ? static_cast<double>(host.getDistance(target, argS(0))) : 0.0;
        case 0x1002: return host.addItem ? (host.addItem(target, argS(0), argI(1, 1)) ? 1.0 : 0.0) : 0.0;
        case 0x1005: return host.isLocked ? (host.isLocked(target) ? 1.0 : 0.0) : 0.0;
        case 0x100C: return host.getSecondsPassed ? static_cast<double>(host.getSecondsPassed()) : (1.0 / 60.0);
        case 0x100D:
            if (host.activate)
                host.activate(target, argS(0));
            return 1.0;
        case 0x100E: return host.getAv ? static_cast<double>(host.getAv(target, argAv(0))) : 0.0;
        case 0x100F:
            if (host.setAv)
                host.setAv(target, argAv(0), static_cast<float>(argD(1)));
            return 1.0;
        case 0x1010:
            if (host.modAv)
                host.modAv(target, argAv(0), static_cast<float>(argD(1)));
            return 1.0;
        case 0x1016:
            if (host.startCombat)
                host.startCombat(target, argS(0));
            return 1.0;
        case 0x1017:
            if (host.stopCombat)
                host.stopCombat(target);
            return 1.0;
        case 0x101C: return host.addSpell ? (host.addSpell(target, argS(0)) ? 1.0 : 0.0) : 0.0;
        case 0x101D: return host.removeSpell ? (host.removeSpell(target, argS(0)) ? 1.0 : 0.0) : 0.0;
        case 0x1021:
            if (host.setDisabled)
                host.setDisabled(target, false);
            return 1.0;
        case 0x1022:
            if (host.setDisabled)
                host.setDisabled(target, true);
            return 1.0;
        case 0x1023: return host.isDisabled ? (host.isDisabled(target) ? 1.0 : 0.0) : 0.0;
        case 0x1024: return host.menuMode ? (host.menuMode() ? 1.0 : 0.0) : 0.0;
        case 0x1025:
            if (host.placeAtMe)
                host.placeAtMe(target, argS(0), argI(1, 1));
            return 1.0;
        case 0x1026:
        case 0x10B2:
            if (host.playSound)
                host.playSound(argS(0));
            return 1.0;
        case 0x102E: return host.isDead ? (host.isDead(target) ? 1.0 : 0.0) : 0.0;
        case 0x102F: return host.getItemCount ? static_cast<double>(host.getItemCount(target, argS(0))) : 0.0;
        case 0x1036:
            if (host.startQuest)
                host.startQuest(argS(0));
            return 1.0;
        case 0x1037:
            if (host.stopQuest)
                host.stopQuest(argS(0));
            return 1.0;
        case 0x1038: return host.isQuestRunning ? (host.isQuestRunning(argS(0)) ? 1.0 : 0.0) : 0.0;
        case 0x1039:
            if (host.setStage)
                host.setStage(argS(0), argI(1, 0));
            return 1.0;
        case 0x103A: return host.getStage ? static_cast<double>(host.getStage(argS(0))) : 0.0;
        case 0x103B: return host.getStageDone ? (host.getStageDone(argS(0), argI(1, 0)) ? 1.0 : 0.0) : 0.0;
        case 0x1043: return host.getInCell ? (host.getInCell(target, argS(0)) ? 1.0 : 0.0) : 0.0;
        case 0x1047: return host.isInFaction ? (host.isInFaction(target, argS(0)) ? 1.0 : 0.0) : 0.0;
        case 0x104D: return host.getRandomPercent ? static_cast<double>(host.getRandomPercent()) : 50.0;
        case 0x1052: return host.removeItem ? (host.removeItem(target, argS(0), argI(1, 1)) ? 1.0 : 0.0) : 0.0;
        case 0x1058:
            if (host.addTopic)
                host.addTopic(argS(0));
            return 1.0;
        case 0x1069: { // IsActionRef
            const std::string want = LowerAscii(argS(0));
            return (!want.empty() && !actionRef.empty() && LowerAscii(actionRef) == want) ? 1.0 : 0.0;
        }
        case 0x1071:
            if (host.completeQuest)
                host.completeQuest(argS(0));
            return 1.0;
        case 0x1072:
            if (host.setLocked)
                host.setLocked(target, argI(0, 1) != 0);
            return 1.0;
        case 0x1073:
            if (host.setLocked)
                host.setLocked(target, false);
            return 1.0;
        case 0x1089:
            if (host.addToFaction)
                host.addToFaction(target, argS(0), argI(1, 0));
            return 1.0;
        case 0x108B:
            if (host.kill)
                host.kill(target);
            return 1.0;
        case 0x108C:
            if (host.resurrect)
                host.resurrect(target);
            return 1.0;
        case 0x109D: return host.isOpen ? (host.isOpen(target) ? 1.0 : 3.0) : 3.0;
        case 0x109E:
            if (host.moveTo)
                host.moveTo(target, argS(0));
            return 1.0;
        case 0x10CE: return 0.0; // GetSelf returns target ref handle handled in EvalRpn
        case 0x10DD:
            if (host.setOpen)
                host.setOpen(target, argI(0, 1) != 0);
            return 1.0;
        case 0x10EE: return host.equipItem ? (host.equipItem(target, argS(0)) ? 1.0 : 0.0) : 0.0;
        case 0x10EF: return host.unequipItem ? (host.unequipItem(target, argS(0)) ? 1.0 : 0.0) : 0.0;
        case 0x1115: return host.getBaseAv ? static_cast<double>(host.getBaseAv(target, argAv(0))) : 0.0;
        case 0x1121: return host.isInCombat ? (host.isInCombat(target) ? 1.0 : 0.0) : 0.0;
        case 0x113C:
            if (host.setScale)
                host.setScale(target, static_cast<float>(argD(0, 1.0)));
            return 1.0;
        case 0x1177:
            if (host.rewardXp)
                host.rewardXp(argI(0, 0));
            return 1.0;
        case 0x117F:
            if (host.addToFaction)
                host.addToFaction(target, argS(0), 0);
            return 1.0;
        case 0x1180:
            if (host.removeFromFaction)
                host.removeFromFaction(target, argS(0));
            return 1.0;
        case 0x1181:
            if (host.damageAv)
                host.damageAv(target, argAv(0), static_cast<float>(argD(1)));
            return 1.0;
        case 0x1182:
            if (host.restoreAv)
                host.restoreAv(target, argAv(0), static_cast<float>(argD(1)));
            return 1.0;
        case 0x11A2:
            if (host.setObjectiveCompleted)
                host.setObjectiveCompleted(argS(0), argI(1, 0), argI(2, 1) != 0);
            return 1.0;
        case 0x11A3:
            if (host.setObjectiveDisplayed)
                host.setObjectiveDisplayed(argS(0), argI(1, 0), argI(2, 1) != 0);
            return 1.0;
        case 0x11A4: return host.getObjectiveCompleted ? (host.getObjectiveCompleted(argS(0), argI(1, 0)) ? 1.0 : 0.0) : 0.0;
        case 0x11A5: return host.getObjectiveDisplayed ? (host.getObjectiveDisplayed(argS(0), argI(1, 0)) ? 1.0 : 0.0) : 0.0;
        case 0x1222: return host.isQuestCompleted ? (host.isQuestCompleted(argS(0)) ? 1.0 : 0.0) : 0.0;
        default:
            if (!isExpression && host.executeCommand) {
                std::vector<std::string> strArgs;
                strArgs.reserve(args.size());
                for (size_t i = 0; i < args.size(); ++i)
                    strArgs.push_back(argS(i));
                char opHex[16];
                std::snprintf(opHex, sizeof(opHex), "0x%04x", op);
                if (host.executeCommand(target, opHex, strArgs))
                    return 1.0;
            }
            ++res.unknownOpcodes;
            return 0.0;
        }
    }

    double EvalRpn(const uint8_t *expr, size_t len, std::string *outRefHandle = nullptr)
    {
        if (expr == nullptr || len == 0)
            return 0.0;
        struct StackVal {
            double num = 0.0;
            std::string refStr;
        };
        std::vector<StackVal> stack;
        auto pop = [&]() -> StackVal {
            if (stack.empty())
                return {};
            StackVal v = std::move(stack.back());
            stack.pop_back();
            return v;
        };

        size_t p = 0;
        uint16_t inlineRefQual = 0;
        while (p < len) {
            if (expr[p] == ' ') {
                ++p;
                continue;
            }
            const uint8_t b = expr[p];
            if (b == 'G' && p + 3 <= len) {
                const uint16_t refIdx = ReadLe16(expr + p + 1);
                p += 3;
                const std::string gName = ResolveRefIndex(refIdx);
                const double v = (host.getGlobal && !gName.empty()) ? host.getGlobal(gName) : 0.0;
                stack.push_back(StackVal{v, {}});
                inlineRefQual = 0;
                continue;
            }
            if (b == 'r' && p + 3 <= len) {
                const uint16_t refIdx = ReadLe16(expr + p + 1);
                p += 3;
                if (p < len && expr[p] == 'X') {
                    inlineRefQual = refIdx;
                    continue;
                }
                if (p + 3 <= len && (expr[p] == 's' || expr[p] == 'f')) {
                    const uint16_t vIdx = ReadLe16(expr + p + 1);
                    p += 3;
                    const std::string target = ResolveRefIndex(refIdx);
                    const double v = (host.getRefVar && !target.empty()) ? host.getRefVar(target, vIdx) : 0.0;
                    stack.push_back(StackVal{v, {}});
                    inlineRefQual = 0;
                    continue;
                }
                stack.push_back(StackVal{static_cast<double>(refIdx), ResolveRefIndex(refIdx)});
                inlineRefQual = 0;
                continue;
            }
            if ((b == 's' || b == 'f') && p + 3 <= len) {
                const uint16_t vIdx = ReadLe16(expr + p + 1);
                p += 3;
                const auto it = inst.varsByIndex.find(vIdx);
                const double num = it != inst.varsByIndex.end() ? it->second : 0.0;
                const auto hit = inst.refHandlesByIndex.find(vIdx);
                stack.push_back(StackVal{num, hit != inst.refHandlesByIndex.end() ? hit->second : std::string()});
                inlineRefQual = 0;
                continue;
            }
            if (b == 'X' && p + 5 <= len) {
                const uint16_t fop = ReadLe16(expr + p + 1);
                const uint16_t plen = ReadLe16(expr + p + 3);
                p += 5;
                const size_t avail = std::min<size_t>(plen, len - p);
                if (fop == 0x10CE) {
                    const std::string t = ResolveTarget(inlineRefQual);
                    stack.push_back(StackVal{t.empty() ? 0.0 : 1.0, t});
                } else {
                    const double val = CallOpcode(fop, inlineRefQual, expr + p, avail, true);
                    stack.push_back(StackVal{val, {}});
                }
                p += avail;
                inlineRefQual = 0;
                continue;
            }
            // ASCII literal numbers and operators separated by whitespace (or glued right before end/space).
            if (b == '~') {
                ++p;
                StackVal a = pop();
                stack.push_back(StackVal{-a.num, {}});
                continue;
            }
            if (std::isdigit(b) || (b == '-' && p + 1 < len && (std::isdigit(expr[p + 1]) || expr[p + 1] == '.')) ||
                (b == '.' && p + 1 < len && std::isdigit(expr[p + 1]))) {
                size_t start = p++;
                while (p < len && (std::isdigit(expr[p]) || expr[p] == '.'))
                    ++p;
                const std::string tok(reinterpret_cast<const char *>(expr + start), p - start);
                stack.push_back(StackVal{std::strtod(tok.c_str(), nullptr), {}});
                inlineRefQual = 0;
                continue;
            }
            auto matchOp = [&](const char *opStr) -> bool {
                const size_t n = std::strlen(opStr);
                if (p + n <= len && std::memcmp(expr + p, opStr, n) == 0) {
                    p += n;
                    return true;
                }
                return false;
            };
            if (matchOp("==")) {
                auto r = pop(), l = pop();
                const bool eq = (!l.refStr.empty() && !r.refStr.empty()) ? (LowerAscii(l.refStr) == LowerAscii(r.refStr))
                                                                         : (l.num == r.num);
                stack.push_back(StackVal{eq ? 1.0 : 0.0, {}});
            } else if (matchOp("!=")) {
                auto r = pop(), l = pop();
                const bool ne = (!l.refStr.empty() && !r.refStr.empty()) ? (LowerAscii(l.refStr) != LowerAscii(r.refStr))
                                                                         : (l.num != r.num);
                stack.push_back(StackVal{ne ? 1.0 : 0.0, {}});
            } else if (matchOp("<=")) {
                auto r = pop(), l = pop();
                stack.push_back(StackVal{l.num <= r.num ? 1.0 : 0.0, {}});
            } else if (matchOp(">=")) {
                auto r = pop(), l = pop();
                stack.push_back(StackVal{l.num >= r.num ? 1.0 : 0.0, {}});
            } else if (matchOp("&&")) {
                auto r = pop(), l = pop();
                stack.push_back(StackVal{(l.num != 0.0 && r.num != 0.0) ? 1.0 : 0.0, {}});
            } else if (matchOp("||")) {
                auto r = pop(), l = pop();
                stack.push_back(StackVal{(l.num != 0.0 || r.num != 0.0) ? 1.0 : 0.0, {}});
            } else if (matchOp("<")) {
                auto r = pop(), l = pop();
                stack.push_back(StackVal{l.num < r.num ? 1.0 : 0.0, {}});
            } else if (matchOp(">")) {
                auto r = pop(), l = pop();
                stack.push_back(StackVal{l.num > r.num ? 1.0 : 0.0, {}});
            } else if (matchOp("+")) {
                auto r = pop(), l = pop();
                stack.push_back(StackVal{l.num + r.num, {}});
            } else if (matchOp("-")) {
                auto r = pop(), l = pop();
                stack.push_back(StackVal{l.num - r.num, {}});
            } else if (matchOp("*")) {
                auto r = pop(), l = pop();
                stack.push_back(StackVal{l.num * r.num, {}});
            } else if (matchOp("/")) {
                auto r = pop(), l = pop();
                stack.push_back(StackVal{std::fabs(r.num) > 1e-12 ? (l.num / r.num) : 0.0, {}});
            } else if (matchOp("!")) {
                auto l = pop();
                stack.push_back(StackVal{l.num == 0.0 ? 1.0 : 0.0, {}});
            } else {
                ++p;
            }
        }
        if (stack.empty())
            return 0.0;
        if (outRefHandle != nullptr)
            *outRefHandle = stack.back().refStr;
        return stack.back().num;
    }
};

ObScriptExecResult ExecuteSourceFallback(ObScriptInstance &inst, const ObScriptHost &host,
                                         const std::string &selfRef, const std::string &blockFilter)
{
    ObScriptExecResult result;
    if (inst.data.source.empty()) {
        result.ok = true;
        return result;
    }
    // Extract active lines matching blockFilter (or all non-Begin/End lines for result scripts).
    std::istringstream ss(inst.data.source);
    std::ostringstream filtered;
    std::string line;
    bool inBlock = blockFilter.empty();
    bool sawBegin = false;
    const std::string wantedBlock = LowerAscii(blockFilter);
    while (std::getline(ss, line)) {
        const size_t semi = line.find(';');
        if (semi != std::string::npos)
            line.erase(semi);
        std::string t = Trim(line);
        if (t.empty())
            continue;
        std::string low = LowerAscii(t);
        if (low.rfind("scn ", 0) == 0 || low.rfind("scriptname ", 0) == 0)
            continue;
        if (low.rfind("begin ", 0) == 0 || low == "begin") {
            sawBegin = true;
            std::string bName = Trim(low.substr(5));
            const size_t sp = bName.find_first_of(" \t");
            if (sp != std::string::npos)
                bName.erase(sp);
            inBlock = blockFilter.empty() || bName == wantedBlock;
            continue;
        }
        if (low == "end") {
            inBlock = blockFilter.empty();
            continue;
        }
        if (inBlock)
            filtered << t << "\n";
    }
    const std::string body = filtered.str();
    if (body.empty()) {
        result.ok = true;
        return result;
    }
    MwScriptHost mwHost;
    mwHost.getGlobalInt = [&](const std::string &g) -> int {
        return host.getGlobal ? static_cast<int>(std::llround(host.getGlobal(g))) : 0;
    };
    mwHost.getGlobal = [&](const std::string &g, double &out) {
        if (!host.getGlobal)
            return false;
        out = host.getGlobal(g);
        return true;
    };
    mwHost.setGlobal = [&](const std::string &g, double v) {
        if (!host.setGlobal)
            return false;
        host.setGlobal(g, v);
        return true;
    };
    mwHost.journal = [&](const std::string &q, int st) {
        if (host.setStage)
            host.setStage(q, st);
        return true;
    };
    mwHost.getJournalIndex = [&](const std::string &q) { return host.getStage ? host.getStage(q) : 0; };
    mwHost.addItem = [&](const std::string &item, int cnt) {
        return host.addItem ? host.addItem(selfRef, item, cnt) : true;
    };
    mwHost.removeItem = [&](const std::string &item, int cnt) {
        return host.removeItem ? host.removeItem(selfRef, item, cnt) : true;
    };
    mwHost.getItemCount = [&](const std::string &item) {
        return host.getItemCount ? host.getItemCount(selfRef, item) : 0;
    };
    mwHost.messageBox = [&](const std::string &msg) {
        result.logs.push_back(msg);
        if (host.showMessage)
            host.showMessage(msg);
    };
    mwHost.addTopic = [&](const std::string &t) {
        if (host.addTopic)
            host.addTopic(t);
        return true;
    };
    mwHost.setRefEnabled = [&](const std::string &r, bool en) {
        if (host.setDisabled)
            host.setDisabled(r.empty() ? selfRef : r, !en);
        return true;
    };
    mwHost.unlockRef = [&](const std::string &r) {
        if (host.setLocked)
            host.setLocked(r.empty() ? selfRef : r, false);
        return true;
    };
    mwHost.getSecondsPassed = host.getSecondsPassed;
    mwHost.getRandom100 = host.getRandomPercent;
    mwHost.menuMode = [&]() { return (host.menuMode && host.menuMode()) ? 1 : 0; };
    mwHost.executeCommand = [&](const std::string &target, const std::string &cmd,
                                const std::vector<std::string> &args) {
        const std::string tgt = target.empty() ? selfRef : target;
        const std::string lc = LowerAscii(cmd);
        if (lc == "setstage" && args.size() >= 2 && host.setStage) {
            host.setStage(args[0], std::atoi(args[1].c_str()));
            return true;
        }
        if ((lc == "message" || lc == "showmessage" || lc == "messagebox") && !args.empty()) {
            result.logs.push_back(args[0]);
            if (host.showMessage)
                host.showMessage(args[0]);
            return true;
        }
        if (lc == "additem" && args.size() >= 1 && host.addItem) {
            return host.addItem(tgt, args[0], args.size() >= 2 ? std::atoi(args[1].c_str()) : 1);
        }
        if (lc == "removeitem" && args.size() >= 1 && host.removeItem) {
            return host.removeItem(tgt, args[0], args.size() >= 2 ? std::atoi(args[1].c_str()) : 1);
        }
        if ((lc == "enable" || lc == "disable") && host.setDisabled) {
            host.setDisabled(tgt, lc == "disable");
            return true;
        }
        if (lc == "rewardxp" && !args.empty() && host.rewardXp) {
            host.rewardXp(std::atoi(args[0].c_str()));
            return true;
        }
        return host.executeCommand ? host.executeCommand(tgt, cmd, args) : true;
    };
    (void)sawBegin;
    const MwScriptResult mw = MwScript::Execute(body, mwHost);
    for (const auto &kv : mw.locals)
        inst.SetVar(kv.first, kv.second);
    result.ok = mw.ok;
    result.error = mw.error;
    result.statementsExecuted = static_cast<uint64_t>(std::max(0, mw.statements));
    return result;
}

} // namespace

void ObScriptInstance::InitFromData(const std::string &id, const std::string &owner, const EsmObScriptData &script)
{
    scriptId = id;
    ownerRef = owner;
    data = script;
    varsByIndex.clear();
    varNameToIndex.clear();
    refHandlesByIndex.clear();
    for (const EsmObScriptVar &v : data.vars) {
        varsByIndex[v.index] = 0.0;
        if (!v.name.empty())
            varNameToIndex[LowerAscii(v.name)] = v.index;
    }
}

double ObScriptInstance::GetVar(const std::string &name) const
{
    const auto nit = varNameToIndex.find(LowerAscii(name));
    if (nit == varNameToIndex.end())
        return 0.0;
    const auto vit = varsByIndex.find(nit->second);
    return vit == varsByIndex.end() ? 0.0 : vit->second;
}

void ObScriptInstance::SetVar(const std::string &name, double value)
{
    const std::string lower = LowerAscii(name);
    auto nit = varNameToIndex.find(lower);
    if (nit == varNameToIndex.end()) {
        const uint32_t nextIdx = varsByIndex.empty() ? 1u : (varsByIndex.rbegin()->first + 1u);
        varNameToIndex[lower] = nextIdx;
        varsByIndex[nextIdx] = value;
        return;
    }
    varsByIndex[nit->second] = value;
}

bool ObScriptVm::ValidateBytecode(const EsmObScriptData &data, ObScriptDecodeSummary *summary, std::string *error)
{
    std::vector<DecodedStmt> stmts;
    const bool ok = DecodeStatements(data.compiled, stmts, summary, error);
    if (!ok && summary != nullptr)
        ++summary->invalidScripts;
    return ok;
}

const char *ObScriptVm::BlockTypeName(uint16_t blockType)
{
    switch (blockType) {
    case 0: return "GameMode";
    case 1: return "MenuMode";
    case 2: return "OnActivate";
    case 3: return "OnAdd";
    case 4: return "OnEquip";
    case 5: return "OnUnequip";
    case 6: return "OnDrop";
    case 7: return "OnTrigger";
    case 8: return "OnTriggerEnter";
    case 9: return "OnTriggerLeave";
    case 10: return "OnHit";
    case 11: return "OnHitWith";
    case 12: return "OnDeath";
    case 13: return "OnMurder";
    case 14: return "OnKnockout";
    case 15: return "OnReset";
    case 16: return "OnPackageStart";
    case 17: return "OnPackageDone";
    case 18: return "OnPackageChange";
    case 19: return "OnLoad";
    case 20: return "OnMagicEffectHit";
    case 21: return "OnSell";
    case 22: return "OnStartCombat";
    case 23: return "OnAlarm";
    default: return "GameMode";
    }
}

const char *ObScriptVm::ActorValueName(uint16_t avCode)
{
    switch (avCode) {
    case 0: return "Aggression";
    case 1: return "Confidence";
    case 2: return "Energy";
    case 3: return "Responsibility";
    case 8: return "Health";
    case 9: return "Magicka";
    case 10: return "Fatigue";
    case 16: return "Health";
    case 17: return "Magicka";
    case 18: return "DamageResist";
    case 20: return "Fatigue";
    case 33: return "Aggression";
    case 34: return "Confidence";
    default: return "";
    }
}

ObScriptExecResult ObScriptVm::Execute(const EsmObScriptData &script, const ObScriptHost &host,
                                       const std::string &selfRef, const std::string &blockFilter,
                                       const std::string &actionRef)
{
    ObScriptInstance temp;
    temp.InitFromData("", selfRef, script);
    return ExecuteInstance(temp, host, blockFilter, actionRef);
}

ObScriptExecResult ObScriptVm::ExecuteInstance(ObScriptInstance &instance, const ObScriptHost &host,
                                               const std::string &blockFilter, const std::string &actionRef)
{
    if (instance.data.compiled.empty())
        return ExecuteSourceFallback(instance, host, instance.ownerRef, blockFilter);

    ObScriptExecResult res;
    std::vector<DecodedStmt> stmts;
    if (!DecodeStatements(instance.data.compiled, stmts, nullptr, &res.error))
        return res;

    RuntimeContext ctx{instance, host, instance.ownerRef, actionRef, res};
    const uint8_t *base = instance.data.compiled.data();
    const std::string wantedBlock = LowerAscii(blockFilter);

    for (size_t i = 0; i < stmts.size();) {
        const DecodedStmt &st = stmts[i];
        const uint8_t *pay = base + st.payOffset;
        const size_t len = st.payLen;

        if (st.opcode == 0x001D || st.opcode == 0x0012 || st.opcode == 0x0013 || st.opcode == 0x0014) {
            ++i;
            continue;
        }
        if (st.opcode == 0x0010) { // Begin
            const uint16_t blockType = len >= 2 ? ReadLe16(pay) : 0u;
            const std::string bName = LowerAscii(BlockTypeName(blockType));
            if (!wantedBlock.empty() && bName != wantedBlock && st.endIfJump > i) {
                i = st.endIfJump + 1;
                continue;
            }
            ++i;
            continue;
        }
        if (st.opcode == 0x0011) { // End
            ++i;
            continue;
        }
        if (st.opcode == 0x001E) { // Return
            res.returned = true;
            ++res.statementsExecuted;
            break;
        }

        ++res.statementsExecuted;
        if (res.statementsExecuted > 100000u) {
            res.error = "ObScript watchdog limit exceeded";
            return res;
        }

        if (st.opcode == 0x0015) { // Set
            if (len >= 5) {
                size_t p = 0;
                const uint8_t tag = pay[p];
                bool isGlobal = false, isRemote = false;
                uint16_t targetRef = 0, varIdx = 0;
                if (tag == 'G' && p + 5 <= len) {
                    isGlobal = true;
                    targetRef = ReadLe16(pay + p + 1);
                    p += 3;
                } else if (tag == 'r' && p + 8 <= len && (pay[p + 3] == 's' || pay[p + 3] == 'f')) {
                    isRemote = true;
                    targetRef = ReadLe16(pay + p + 1);
                    varIdx = ReadLe16(pay + p + 4);
                    p += 6;
                } else if ((tag == 's' || tag == 'f') && p + 5 <= len) {
                    varIdx = ReadLe16(pay + p + 1);
                    p += 3;
                } else {
                    ++i;
                    continue;
                }
                if (p + 2 <= len) {
                    const uint16_t exprLen = ReadLe16(pay + p);
                    p += 2;
                    const size_t avail = std::min<size_t>(exprLen, len - p);
                    std::string refHandle;
                    const double val = ctx.EvalRpn(pay + p, avail, &refHandle);
                    if (isGlobal) {
                        const std::string gName = ctx.ResolveRefIndex(targetRef);
                        if (host.setGlobal && !gName.empty())
                            host.setGlobal(gName, val);
                    } else if (isRemote) {
                        const std::string tgt = ctx.ResolveRefIndex(targetRef);
                        if (host.setRefVar && !tgt.empty())
                            host.setRefVar(tgt, varIdx, val);
                    } else {
                        instance.varsByIndex[varIdx] = val;
                        if (!refHandle.empty())
                            instance.refHandlesByIndex[varIdx] = refHandle;
                        else
                            instance.refHandlesByIndex.erase(varIdx);
                    }
                }
            }
            ++i;
            continue;
        }
        if (st.opcode == 0x0016 || st.opcode == 0x0018) { // If / ElseIf
            double cond = 0.0;
            if (len >= 4) {
                const uint16_t exprLen = ReadLe16(pay + 2);
                const size_t avail = std::min<size_t>(exprLen, len - 4);
                cond = ctx.EvalRpn(pay + 4, avail);
            }
            if (cond != 0.0) {
                ++i;
            } else {
                i = (st.matchJump > i) ? (stmts[st.matchJump].opcode == 0x0018 ? st.matchJump : st.matchJump + 1)
                                       : (i + 1);
            }
            continue;
        }
        if (st.opcode == 0x0017) { // Else reached from end of preceding true branch -> skip to EndIf
            i = (st.endIfJump > i) ? (st.endIfJump + 1) : (i + 1);
            continue;
        }
        if (st.opcode == 0x0019) { // EndIf
            ++i;
            continue;
        }

        ctx.CallOpcode(st.opcode, st.refQualIdx, pay, len, false);
        ++i;
    }

    res.ok = res.error.empty();
    return res;
}

} // namespace openck
