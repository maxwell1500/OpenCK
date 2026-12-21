#include "script/MwScript.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string_view>

namespace openck {
namespace {

uint32_t LeU32(const uint8_t *p)
{
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

std::string ZString(const uint8_t *data, size_t size)
{
    size_t len = 0;
    while (len < size && data[len] != 0)
        ++len;
    return std::string(reinterpret_cast<const char *>(data), len);
}

std::string Trim(std::string s)
{
    size_t begin = 0, end = s.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(s[begin])))
        ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(s[end - 1])))
        --end;
    return s.substr(begin, end - begin);
}

std::string Lower(std::string s)
{
    for (char &c : s)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string StripQuotes(const std::string &s)
{
    if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\'')))
        return s.substr(1, s.size() - 2);
    return s;
}

std::string StripComment(const std::string &line)
{
    bool inQuote = false;
    char quote = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (inQuote) {
            if (c == quote)
                inQuote = false;
        } else if (c == '"' || c == '\'') {
            inQuote = true;
            quote = c;
        } else if (c == ';') {
            return line.substr(0, i);
        }
    }
    return line;
}

struct Arg {
    std::string value;
    bool quoted = false;
    bool numeric = false;
};

std::vector<Arg> ParseArgs(const std::string &text)
{
    std::vector<Arg> args;
    size_t pos = 0;
    while (pos < text.size()) {
        while (pos < text.size() && std::isspace(static_cast<unsigned char>(text[pos])))
            ++pos;
        if (pos >= text.size())
            break;
        Arg arg;
        if (text[pos] == '"' || text[pos] == '\'') {
            const char quote = text[pos++];
            const size_t start = pos;
            std::string value;
            while (pos < text.size() && text[pos] != quote) {
                if (text[pos] == '\\' && pos + 1 < text.size()) {
                    ++pos;
                    value.push_back(text[pos++]);
                } else {
                    value.push_back(text[pos++]);
                }
            }
            (void)start;
            if (pos < text.size() && text[pos] == quote)
                ++pos;
            arg.value = value;
            arg.quoted = true;
        } else {
            const size_t start = pos;
            while (pos < text.size() && !std::isspace(static_cast<unsigned char>(text[pos])))
                ++pos;
            arg.value = text.substr(start, pos - start);
            char *end = nullptr;
            const double number = std::strtod(arg.value.c_str(), &end);
            arg.numeric = end != arg.value.c_str() && *end == '\0' && std::isfinite(number);
        }
        args.push_back(std::move(arg));
    }
    return args;
}

std::string JoinArgs(const std::vector<Arg> &args, size_t start)
{
    std::string out;
    for (size_t i = start; i < args.size(); ++i) {
        if (i != start)
            out.push_back(' ');
        out += args[i].value;
    }
    return out;
}

int ToInt(const std::string &text, int fallback = 0)
{
    char *end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end == text.c_str() || !std::isfinite(value))
        return fallback;
    return static_cast<int>(value);
}

struct Value {
    bool string = false;
    double number = 0.0;
    std::string text;

    static Value Num(double v)
    {
        Value out;
        out.number = v;
        return out;
    }
    static Value Str(const std::string &s)
    {
        Value out;
        out.string = true;
        out.text = s;
        return out;
    }
    double asNumber() const
    {
        if (!string)
            return number;
        char *end = nullptr;
        const double value = std::strtod(text.c_str(), &end);
        return end != text.c_str() && std::isfinite(value) ? value : 0.0;
    }
    std::string asString() const { return string ? text : std::to_string(static_cast<int>(number)); }
    bool truthy() const
    {
        if (string)
            return !text.empty() && text != "0";
        return number != 0.0;
    }
};

bool IsIdentStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }
bool IsIdentChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == ':'; }

struct ExprToken {
    enum class Kind { End, Number, String, Ident, Op, LParen, RParen, Comma };
    Kind kind = Kind::End;
    std::string text;
    double number = 0.0;
};

std::vector<ExprToken> TokenizeExpr(const std::string &text)
{
    std::vector<ExprToken> tokens;
    size_t i = 0;
    while (i < text.size()) {
        const char c = text[i];
        if (std::isspace(static_cast<unsigned char>(c))) {
            ++i;
            continue;
        }
        if (c == '"' || c == '\'') {
            const char quote = c;
            ++i;
            std::string value;
            while (i < text.size() && text[i] != quote) {
                if (text[i] == '\\' && i + 1 < text.size()) {
                    ++i;
                    value.push_back(text[i++]);
                } else {
                    value.push_back(text[i++]);
                }
            }
            if (i < text.size() && text[i] == quote)
                ++i;
            ExprToken token;
            token.kind = ExprToken::Kind::String;
            token.text = value;
            tokens.push_back(std::move(token));
            continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c)) ||
            (c == '.' && i + 1 < text.size() && std::isdigit(static_cast<unsigned char>(text[i + 1])))) {
            const size_t start = i;
            while (i < text.size() &&
                   (std::isdigit(static_cast<unsigned char>(text[i])) || text[i] == '.' || text[i] == 'e' ||
                    text[i] == 'E' || text[i] == '+' || text[i] == '-')) {
                if ((text[i] == '+' || text[i] == '-') && i > start && text[i - 1] != 'e' && text[i - 1] != 'E')
                    break;
                ++i;
            }
            ExprToken token;
            token.kind = ExprToken::Kind::Number;
            token.text = text.substr(start, i - start);
            token.number = std::strtod(token.text.c_str(), nullptr);
            tokens.push_back(std::move(token));
            continue;
        }
        if (IsIdentStart(c)) {
            const size_t start = i;
            ++i;
            while (i < text.size() && (IsIdentChar(text[i]) || text[i] == '.'))
                ++i;
            ExprToken token;
            token.kind = ExprToken::Kind::Ident;
            token.text = text.substr(start, i - start);
            tokens.push_back(std::move(token));
            continue;
        }
        if (c == '(') {
            ExprToken token;
            token.kind = ExprToken::Kind::LParen;
            token.text = "(";
            tokens.push_back(token);
            ++i;
            continue;
        }
        if (c == ')') {
            ExprToken token;
            token.kind = ExprToken::Kind::RParen;
            token.text = ")";
            tokens.push_back(token);
            ++i;
            continue;
        }
        if (c == ',') {
            ExprToken token;
            token.kind = ExprToken::Kind::Comma;
            token.text = ",";
            tokens.push_back(token);
            ++i;
            continue;
        }
        if (i + 1 < text.size()) {
            const std::string two = text.substr(i, 2);
            if (two == "==" || two == "!=" || two == "<=" || two == ">=" || two == "&&" || two == "||") {
                ExprToken token;
                token.kind = ExprToken::Kind::Op;
                token.text = two;
                tokens.push_back(token);
                i += 2;
                continue;
            }
        }
        ExprToken token;
        token.kind = ExprToken::Kind::Op;
        token.text = std::string(1, c);
        tokens.push_back(token);
        ++i;
    }
    ExprToken end;
    end.kind = ExprToken::Kind::End;
    tokens.push_back(end);
    return tokens;
}

class ExprParser {
public:
    ExprParser(const std::string &text, MwScriptHost &host, std::map<std::string, double> &locals)
        : mTokens(TokenizeExpr(text)), mHost(host), mLocals(locals)
    {
    }

    bool Parse(Value &out, std::string &error)
    {
        try {
            out = ParseOr();
            if (Peek().kind != ExprToken::Kind::End) {
                error = "unexpected token '" + Peek().text + "'";
                return false;
            }
            return true;
        } catch (const std::exception &ex) {
            error = ex.what();
            return false;
        }
    }

private:
    const ExprToken &Peek() const { return mTokens[mPos]; }
    const ExprToken &Take() { return mTokens[mPos++]; }
    bool MatchOp(const char *op)
    {
        if (Peek().kind == ExprToken::Kind::Op && Peek().text == op) {
            ++mPos;
            return true;
        }
        return false;
    }
    bool MatchWord(const char *word)
    {
        if (Peek().kind == ExprToken::Kind::Ident && Lower(Peek().text) == word) {
            ++mPos;
            return true;
        }
        return false;
    }

    Value ParseOr()
    {
        Value left = ParseAnd();
        while (MatchOp("||") || MatchWord("or")) {
            Value right = ParseAnd();
            left = Value::Num(left.truthy() || right.truthy() ? 1.0 : 0.0);
        }
        return left;
    }
    Value ParseAnd()
    {
        Value left = ParseComparison();
        while (MatchOp("&&") || MatchWord("and")) {
            Value right = ParseComparison();
            left = Value::Num(left.truthy() && right.truthy() ? 1.0 : 0.0);
        }
        return left;
    }
    Value ParseComparison()
    {
        Value left = ParseAdd();
        for (;;) {
            std::string op;
            if (Peek().kind == ExprToken::Kind::Op &&
                (Peek().text == "==" || Peek().text == "=" || Peek().text == "!=" || Peek().text == "<" ||
                 Peek().text == "<=" || Peek().text == ">" || Peek().text == ">=")) {
                op = Take().text;
            } else {
                break;
            }
            Value right = ParseAdd();
            if (left.string || right.string) {
                const std::string a = left.asString();
                const std::string b = right.asString();
                bool result = false;
                if (op == "==" || op == "=")
                    result = Lower(a) == Lower(b);
                else if (op == "!=")
                    result = Lower(a) != Lower(b);
                left = Value::Num(result ? 1.0 : 0.0);
            } else {
                const double a = left.number;
                const double b = right.number;
                bool result = false;
                if (op == "==" || op == "=")
                    result = a == b;
                else if (op == "!=")
                    result = a != b;
                else if (op == "<")
                    result = a < b;
                else if (op == "<=")
                    result = a <= b;
                else if (op == ">")
                    result = a > b;
                else if (op == ">=")
                    result = a >= b;
                left = Value::Num(result ? 1.0 : 0.0);
            }
        }
        return left;
    }
    Value ParseAdd()
    {
        Value left = ParseMul();
        for (;;) {
            if (MatchOp("+")) {
                Value right = ParseMul();
                left = Value::Num(left.asNumber() + right.asNumber());
            } else if (MatchOp("-")) {
                Value right = ParseMul();
                left = Value::Num(left.asNumber() - right.asNumber());
            } else {
                break;
            }
        }
        return left;
    }
    Value ParseMul()
    {
        Value left = ParseUnary();
        for (;;) {
            if (MatchOp("*")) {
                Value right = ParseUnary();
                left = Value::Num(left.asNumber() * right.asNumber());
            } else if (MatchOp("/")) {
                Value right = ParseUnary();
                const double divisor = right.asNumber();
                left = Value::Num(divisor != 0.0 ? left.asNumber() / divisor : 0.0);
            } else {
                break;
            }
        }
        return left;
    }
    Value ParseUnary()
    {
        if (MatchOp("!") || MatchWord("not")) {
            Value inner = ParseUnary();
            return Value::Num(inner.truthy() ? 0.0 : 1.0);
        }
        if (MatchOp("-")) {
            Value inner = ParseUnary();
            return Value::Num(-inner.asNumber());
        }
        if (MatchOp("+"))
            return ParseUnary();
        return ParsePrimary();
    }
    Value CallFunction(const std::string &name, const std::vector<Value> &args)
    {
        const std::string lower = Lower(name);
        if (lower == "getjournalindex") {
            const std::string id = args.empty() ? std::string() : args[0].asString();
            return Value::Num(mHost.getJournalIndex ? static_cast<double>(mHost.getJournalIndex(id)) : 0.0);
        }
        if (lower == "getitemcount") {
            const std::string id = args.empty() ? std::string() : args[0].asString();
            return Value::Num(mHost.getItemCount ? static_cast<double>(mHost.getItemCount(id)) : 0.0);
        }
        if (lower == "menumode") {
            return Value::Num(mHost.menuMode ? static_cast<double>(mHost.menuMode()) : 0.0);
        }
        return Value::Num(0.0);
    }
    Value ParsePrimary()
    {
        const ExprToken &token = Peek();
        if (token.kind == ExprToken::Kind::Number) {
            ++mPos;
            return Value::Num(token.number);
        }
        if (token.kind == ExprToken::Kind::String) {
            ++mPos;
            return Value::Str(token.text);
        }
        if (Peek().kind == ExprToken::Kind::LParen) {
            ++mPos;
            Value inner = ParseOr();
            if (Peek().kind == ExprToken::Kind::RParen)
                ++mPos;
            return inner;
        }
        if (token.kind == ExprToken::Kind::Ident) {
            const std::string name = Take().text;
            const std::string lower = Lower(name);
            if (lower == "true")
                return Value::Num(1.0);
            if (lower == "false")
                return Value::Num(0.0);
            if (Peek().kind == ExprToken::Kind::LParen) {
                ++mPos;
                std::vector<Value> args;
                if (Peek().kind != ExprToken::Kind::RParen) {
                    for (;;) {
                        args.push_back(ParseOr());
                        if (Peek().kind == ExprToken::Kind::Comma) {
                            ++mPos;
                            continue;
                        }
                        break;
                    }
                }
                if (Peek().kind == ExprToken::Kind::RParen)
                    ++mPos;
                return CallFunction(name, args);
            }
            if (lower == "getjournalindex" || lower == "getitemcount") {
                std::vector<Value> args;
                args.push_back(ParsePrimary());
                return CallFunction(name, args);
            }
            if (lower == "menumode")
                return CallFunction(name, {});
            if (const auto it = mLocals.find(lower); it != mLocals.end())
                return Value::Num(it->second);
            return Value::Num(0.0);
        }
        throw std::runtime_error("unexpected expression token");
    }

    std::vector<ExprToken> mTokens;
    size_t mPos = 0;
    MwScriptHost &mHost;
    std::map<std::string, double> &mLocals;
};

bool EvalExpr(const std::string &text, MwScriptHost &host, std::map<std::string, double> &locals, Value &out,
              std::string &error)
{
    ExprParser parser(text, host, locals);
    if (!parser.Parse(out, error))
        return false;
    return true;
}

} // namespace

bool ParseMwScriptRecord(const uint8_t *payload, size_t size, MwScriptRecord &out, std::string &error)
{
    out = MwScriptRecord{};
    error.clear();
    if (payload == nullptr || size < 8) {
        error = "empty or truncated SCPT record";
        return false;
    }
    bool sawHeader = false;
    size_t pos = 0;
    while (pos + 8 <= size) {
        const char *tag = reinterpret_cast<const char *>(payload + pos);
        const uint32_t subSize = LeU32(payload + pos + 4);
        pos += 8;
        if (size_t(subSize) > size - pos) {
            error = "SCPT subrecord extends past record";
            return false;
        }
        const uint8_t *body = payload + pos;
        pos += subSize;
        if (std::memcmp(tag, "SCHD", 4) == 0) {
            if (subSize < 52) {
                error = "truncated SCPT SCHD subrecord";
                return false;
            }
            sawHeader = true;
            out.present = true;
            out.id = ZString(body, 32);
            out.numShorts = LeU32(body + 32);
            out.numLongs = LeU32(body + 36);
            out.numFloats = LeU32(body + 40);
            out.scriptDataSize = LeU32(body + 44);
            out.stringTableSize = LeU32(body + 48);
        } else if (std::memcmp(tag, "SCTX", 4) == 0) {
            out.source = ZString(body, subSize);
        } else if (std::memcmp(tag, "SCVR", 4) == 0) {
            size_t start = 0;
            for (size_t i = 0; i <= subSize; ++i) {
                if (i == subSize || body[i] == 0 || body[i] == '\r') {
                    if (i > start)
                        out.varNames.emplace_back(reinterpret_cast<const char *>(body + start), i - start);
                    start = i + 1;
                }
            }
        } else if (std::memcmp(tag, "SCDT", 4) == 0) {
            out.compiled.assign(body, body + subSize);
        } else if (std::memcmp(tag, "DELE", 4) == 0) {
            out.deleted = true;
        }
    }
    if (pos != size) {
        error = "trailing bytes in SCPT record";
        return false;
    }
    if (!sawHeader) {
        error = "SCPT record is missing SCHD";
        return false;
    }
    return true;
}

MwScriptResult MwScript::ExecuteRecord(const MwScriptRecord &record, MwScriptHost &host)
{
    if (!record.present)
        return MwScriptResult{};
    return Execute(record.source, host);
}

MwScriptResult MwScript::Execute(const std::string &source, MwScriptHost &host)
{
    MwScriptResult result;
    std::map<std::string, double> locals;
    struct Control {
        bool parentActive = true;
        bool branchTaken = false;
        bool active = true;
    };
    std::vector<Control> control;
    auto isActive = [&]() {
        for (const Control &frame : control) {
            if (!frame.active)
                return false;
        }
        return true;
    };
    auto evalCondition = [&](const std::string &expr) {
        Value value;
        std::string evalError;
        if (!EvalExpr(expr, host, locals, value, evalError)) {
            if (result.error.empty())
                result.error = evalError;
            ++result.unsupported;
            return false;
        }
        return value.truthy();
    };

    size_t pos = 0;
    while (pos <= source.size()) {
        size_t end = pos;
        while (end < source.size() && source[end] != '\n' && source[end] != '\r')
            ++end;
        std::string line = Trim(StripComment(source.substr(pos, end - pos)));
        if (end >= source.size()) {
            if (line.empty())
                break;
            pos = source.size() + 1;
        } else {
            pos = end + 1;
            if (source[end] == '\r' && pos < source.size() && source[pos] == '\n')
                ++pos;
        }
        if (line.empty())
            continue;
        ++result.statements;

        // Target->Command forms like Player->AddItem, "Ref"->Enable/Disable/Unlock.
        std::string target;
        size_t arrow = line.find("->");
        if (arrow != std::string::npos) {
            target = StripQuotes(Trim(line.substr(0, arrow)));
            line = Trim(line.substr(arrow + 2));
        }
        if (line.empty())
            continue;

        size_t cmdEnd = 0;
        while (cmdEnd < line.size() && !std::isspace(static_cast<unsigned char>(line[cmdEnd])))
            ++cmdEnd;
        const std::string command = Lower(line.substr(0, cmdEnd));
        const std::string rest = Trim(line.substr(cmdEnd));

        if (command == "begin" || command == "end") {
            continue;
        }
        if (command == "short" || command == "long" || command == "float") {
            if (!isActive())
                continue;
            std::string decl = rest;
            const size_t equal = decl.find('=');
            std::string name = Trim(equal == std::string::npos ? decl : decl.substr(0, equal));
            if (!name.empty()) {
                double initial = 0.0;
                if (equal != std::string::npos) {
                    Value value;
                    std::string evalError;
                    if (EvalExpr(decl.substr(equal + 1), host, locals, value, evalError))
                        initial = value.asNumber();
                }
                locals[Lower(name)] = initial;
                result.locals[Lower(name)] = initial;
            }
            continue;
        }
        if (command == "set") {
            if (!isActive())
                continue;
            std::vector<Arg> args = ParseArgs(rest);
            if (args.size() < 2) {
                result.unsupported++;
                continue;
            }
            std::string varName = Lower(args[0].value);
            size_t exprStart = 1;
            if (args[1].value == "to" || args[1].value == "=")
                exprStart = 2;
            else if (!args[1].value.empty() && args[1].value[0] == '=') {
                exprStart = 1;
            }
            std::string exprText;
            if (args.size() <= exprStart) {
                result.unsupported++;
                continue;
            }
            // Reconstruct expression preserving quoted strings.
            for (size_t i = exprStart; i < args.size(); ++i) {
                if (!exprText.empty())
                    exprText.push_back(' ');
                if (args[i].quoted)
                    exprText += "\"" + args[i].value + "\"";
                else
                    exprText += args[i].value;
            }
            Value value;
            std::string evalError;
            if (!EvalExpr(exprText, host, locals, value, evalError)) {
                if (result.error.empty())
                    result.error = evalError;
                ++result.unsupported;
                continue;
            }
            locals[varName] = value.asNumber();
            result.locals[varName] = value.asNumber();
            continue;
        }
        if (command == "if") {
            const bool parent = isActive();
            const bool condition = parent && evalCondition(rest);
            control.push_back(Control{parent, condition, parent && condition});
            continue;
        }
        if (command == "elseif") {
            if (control.empty()) {
                if (result.error.empty())
                    result.error = "elseif without if";
                continue;
            }
            Control &frame = control.back();
            if (!frame.parentActive || frame.branchTaken) {
                frame.active = false;
            } else {
                const bool condition = evalCondition(rest);
                frame.active = condition;
                if (condition)
                    frame.branchTaken = true;
            }
            continue;
        }
        if (command == "else") {
            if (control.empty()) {
                if (result.error.empty())
                    result.error = "else without if";
                continue;
            }
            Control &frame = control.back();
            frame.active = frame.parentActive && !frame.branchTaken;
            frame.branchTaken = true;
            continue;
        }
        if (command == "endif") {
            if (control.empty()) {
                if (result.error.empty())
                    result.error = "endif without if";
                continue;
            }
            control.pop_back();
            continue;
        }
        if (!isActive())
            continue;

        if (command == "journal") {
            const std::vector<Arg> args = ParseArgs(rest);
            if (args.size() >= 2 && host.journal)
                host.journal(args[0].value, ToInt(args[1].value));
            else
                result.unsupported++;
            continue;
        }
        if (command == "addtopic") {
            const std::vector<Arg> args = ParseArgs(rest);
            if (!args.empty() && host.addTopic)
                host.addTopic(JoinArgs(args, 0));
            else
                result.unsupported++;
            continue;
        }
        if (command == "messagebox") {
            const std::vector<Arg> args = ParseArgs(rest);
            const std::string text = JoinArgs(args, 0);
            result.messages.push_back(text);
            if (host.messageBox)
                host.messageBox(text);
            continue;
        }
        if (command == "additem" || command == "removeitem") {
            const std::vector<Arg> args = ParseArgs(rest);
            if (args.empty()) {
                result.unsupported++;
                continue;
            }
            const int count = args.size() >= 2 ? ToInt(args[1].value, 1) : 1;
            if (target.empty() || Lower(target) == "player") {
                if (command == "additem" && host.addItem)
                    host.addItem(args[0].value, count);
                else if (command == "removeitem" && host.removeItem)
                    host.removeItem(args[0].value, count);
            } else {
                result.unsupported++;
            }
            continue;
        }
        if (command == "goodbye") {
            if (host.goodbye)
                host.goodbye();
            continue;
        }
        if (command == "enable" || command == "disable" || command == "unlock") {
            const std::vector<Arg> args = ParseArgs(rest);
            std::string ref = !target.empty() ? target : (args.empty() ? std::string() : args[0].value);
            if (command == "unlock") {
                if (host.unlockRef)
                    host.unlockRef(ref);
            } else if (host.setRefEnabled) {
                host.setRefEnabled(ref, command == "enable");
            }
            continue;
        }
        if (command == "getjournalindex" || command == "getitemcount" || command == "menumode") {
            Value ignored;
            std::string evalError;
            EvalExpr(line, host, locals, ignored, evalError);
            continue;
        }
        ++result.unsupported;
    }
    if (!control.empty() && result.error.empty())
        result.error = "unterminated if block";
    result.locals = locals;
    result.ok = result.error.empty();
    return result;
}

} // namespace openck
