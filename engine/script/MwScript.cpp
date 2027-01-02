#include "script/MwScript.hpp"
#include "script/MwScriptBcTable.hpp"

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
        while (pos < text.size() &&
               (std::isspace(static_cast<unsigned char>(text[pos])) || text[pos] == ','))
            ++pos;
        if (pos >= text.size())
            break;
        Arg arg;
        if (text[pos] == '"' || text[pos] == '\'') {
            const char quote = text[pos++];
            std::string value;
            while (pos < text.size() && text[pos] != quote) {
                if (text[pos] == '\\' && pos + 1 < text.size() && text[pos + 1] == quote) {
                    ++pos;
                }
                value.push_back(text[pos++]);
            }
            if (pos < text.size() && text[pos] == quote)
                ++pos;
            arg.value = value;
            arg.quoted = true;
        } else {
            const size_t start = pos;
            while (pos < text.size() && !std::isspace(static_cast<unsigned char>(text[pos])) && text[pos] != ',')
                ++pos;
            arg.value = text.substr(start, pos - start);
            char *end = nullptr;
            const double number = std::strtod(arg.value.c_str(), &end);
            arg.numeric = end != arg.value.c_str() && *end == '\0' && std::isfinite(number);
        }
        if (!arg.value.empty() || arg.quoted)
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
                if (text[i] == '\\' && i + 1 < text.size() && text[i + 1] == quote)
                    ++i;
                value.push_back(text[i++]);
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
        if (c == '(' || c == '[') {
            ExprToken token;
            token.kind = ExprToken::Kind::LParen;
            token.text = "(";
            tokens.push_back(token);
            ++i;
            continue;
        }
        if (c == ')' || c == ']') {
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
            if (two == "==" || two == "!=" || two == "<=" || two == ">=" || two == "&&" || two == "||" ||
                two == "->") {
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

bool IsOperatorWord(const std::string &lower)
{
    return lower == "and" || lower == "or" || lower == "not";
}

bool IsStringArgFunction(const std::string &lower, size_t index)
{
    if (index != 0)
        return false;
    static const char *const kStringArg[] = {"getjournalindex", "getitemcount", "getglobal",   "getdistance",
                                             "hassoulgem",     "getspell",    "geteffect",   "getsoundplaying",
                                             "getpos",         "getangle",    "getstartingangle", "getdeadcount",
                                             "getrace",        "getpcrank",   "pcexpelled",  "getpccell",
                                             "scriptrunning",  "hitonme",     "getdetected", "gettarget",
                                             "getspelleffects", "hasitemequipped"};
    for (const char *name : kStringArg) {
        if (lower == name)
            return true;
    }
    return false;
}

bool IsKnownFunction(const std::string &lower)
{
    static const char *const kFunctions[] = {
        "menumode", "getlevel", "gethealth", "gethealthpercent", "getpccrimelevel", "random100",
        "getrandompercent", "getsecondspassed", "getdisabled", "getrace", "getpos", "getangle",
        "getstartingangle", "getspell", "hassoulgem", "geteffect", "getcurrentweather", "getpcrank",
        "getaipackagedone", "saydone", "getcommondisease", "getblightdisease", "getweapondrawn",
        "getsoundplaying", "random", "getpccrimelevel", "getpcsneaking", "getpcrunning", "getpcincombat",
        "getpcjumping", "getcurrentaipackage", "getdeadcount", "getchameleon", "getweapontype",
        "hasitemequipped", "getwerewolfkills", "getpcinjail", "getpctraveling", "getattacked",
        "getdisposition", "getfatigue", "getmagicka", "getinterior", "getparalysis", "getwaterlevel",
        "iswerewolf", "getpcsleep", "getflee", "getlocked", "cellchanged", "getbuttonpressed", "getlos",
        "ondeath", "onknockout", "onmurder", "getstandingpc", "getstandingactor", "getcollidingpc",
        "getcollidingactor", "getsquareroot"};
    for (const char *name : kFunctions) {
        if (lower == name)
            return true;
    }
    return IsStringArgFunction(lower, 0);
}

std::vector<std::string> StringifyHostArgs(const std::vector<Value> &args)
{
    std::vector<std::string> stringArgs;
    stringArgs.reserve(args.size());
    for (const Value &arg : args) {
        if (arg.string)
            stringArgs.push_back(arg.text);
        else if (std::fabs(arg.number - std::round(arg.number)) < 1.0e-9)
            stringArgs.push_back(std::to_string(static_cast<long long>(std::llround(arg.number))));
        else
            stringArgs.push_back(std::to_string(arg.number));
    }
    return stringArgs;
}

// Shared by the source interpreter and the compiled SCDT fallback VM so both
// execute functions through exactly the same host callbacks.
bool TryCallHostFunction(MwScriptHost &host, const std::string &name, const std::vector<Value> &args, Value &out,
                         const std::string &target = std::string())
{
    const std::string lower = Lower(name);
    auto argString = [&](size_t index) {
        return index < args.size() ? args[index].asString() : std::string();
    };
    if (!target.empty() && (host.evaluateFunctionOnTarget || host.evaluateStringFunctionOnTarget)) {
        const std::vector<std::string> stringArgs = StringifyHostArgs(args);
        double number = 0.0;
        if (host.evaluateFunctionOnTarget && host.evaluateFunctionOnTarget(target, lower, stringArgs, number)) {
            out = Value::Num(number);
            return true;
        }
        std::string text;
        if (host.evaluateStringFunctionOnTarget && host.evaluateStringFunctionOnTarget(target, lower, stringArgs, text)) {
            out = Value::Str(text);
            return true;
        }
    }
    if (lower == "getjournalindex") {
        out = Value::Num(host.getJournalIndex ? static_cast<double>(host.getJournalIndex(argString(0))) : 0.0);
        return host.getJournalIndex != nullptr;
    }
    if (lower == "getitemcount") {
        out = Value::Num(host.getItemCount ? static_cast<double>(host.getItemCount(argString(0))) : 0.0);
        return host.getItemCount != nullptr;
    }
    if (lower == "menumode") {
        out = Value::Num(host.menuMode ? static_cast<double>(host.menuMode()) : 0.0);
        return host.menuMode != nullptr;
    }
    if (lower == "getlevel") {
        out = Value::Num(host.getPlayerLevel ? static_cast<double>(host.getPlayerLevel()) : 1.0);
        return host.getPlayerLevel != nullptr;
    }
    if (lower == "gethealth" || lower == "gethealthpercent") {
        out = Value::Num(host.getPlayerHealthPercent ? static_cast<double>(host.getPlayerHealthPercent()) : 100.0);
        return host.getPlayerHealthPercent != nullptr;
    }
    if (lower == "getpccrimelevel") {
        out = Value::Num(host.getPlayerCrimeLevel ? static_cast<double>(host.getPlayerCrimeLevel()) : 0.0);
        return host.getPlayerCrimeLevel != nullptr;
    }
    if (lower == "random100" || lower == "getrandompercent") {
        out = Value::Num(host.getRandom100 ? static_cast<double>(host.getRandom100()) : 50.0);
        return host.getRandom100 != nullptr;
    }
    if (lower == "getglobal") {
        out = Value::Num(host.getGlobalInt ? static_cast<double>(host.getGlobalInt(argString(0))) : 0.0);
        return host.getGlobalInt != nullptr;
    }
    if (lower == "getdistance") {
        out = Value::Num(host.getDistance ? host.getDistance(argString(0)) : 0.0);
        return host.getDistance != nullptr;
    }
    if (lower == "getsecondspassed") {
        out = Value::Num(host.getSecondsPassed ? host.getSecondsPassed() : 0.0);
        return host.getSecondsPassed != nullptr;
    }
    if (host.evaluateFunction || host.evaluateStringFunction) {
        const std::vector<std::string> stringArgs = StringifyHostArgs(args);
        double number = 0.0;
        if (host.evaluateFunction && host.evaluateFunction(lower, stringArgs, number)) {
            out = Value::Num(number);
            return true;
        }
        std::string text;
        if (host.evaluateStringFunction && host.evaluateStringFunction(lower, stringArgs, text)) {
            out = Value::Str(text);
            return true;
        }
    }
    if (lower == "getsquareroot") {
        const double v = !args.empty() ? args[0].asNumber() : 0.0;
        out = Value::Num(v > 0.0 ? std::sqrt(v) : 0.0);
        return true;
    }
    if (lower == "random") {
        const int bound = !args.empty() ? static_cast<int>(std::llround(args[0].asNumber())) : 100;
        if (bound <= 0) {
            out = Value::Num(0.0);
            return true;
        }
        const int r = host.getRandom100 ? host.getRandom100() : 50;
        out = Value::Num(static_cast<double>(std::abs(r) % bound));
        return true;
    }
    return false;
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
            } else if (MatchOp("%")) {
                Value right = ParseUnary();
                const double divisor = right.asNumber();
                left = Value::Num(divisor != 0.0 ? std::fmod(left.asNumber(), divisor) : 0.0);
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

    bool TryCallFunction(const std::string &name, const std::vector<Value> &args, Value &out,
                         const std::string &target = std::string())
    {
        return TryCallHostFunction(mHost, name, args, out, target);
    }

    Value ParseFunctionArg(const std::string &name, size_t index)
    {
        if (IsStringArgFunction(Lower(name), index) &&
            (Peek().kind == ExprToken::Kind::String || Peek().kind == ExprToken::Kind::Ident)) {
            return Value::Str(Take().text);
        }
        return ParseOr();
    }

    bool CanStartUnparenthesizedArg() const
    {
        if (Peek().kind == ExprToken::Kind::Number || Peek().kind == ExprToken::Kind::String)
            return true;
        if (Peek().kind == ExprToken::Kind::Ident)
            return !IsOperatorWord(Lower(Peek().text));
        return false;
    }

    Value ParseFunctionArgsAndCall(const std::string &name, const std::string &target = std::string())
    {
        const std::string lower = Lower(name);
        std::vector<Value> args;
        if (Peek().kind == ExprToken::Kind::LParen) {
            ++mPos;
            if (Peek().kind != ExprToken::Kind::RParen) {
                for (;;) {
                    args.push_back(ParseFunctionArg(lower, args.size()));
                    if (Peek().kind == ExprToken::Kind::Comma) {
                        ++mPos;
                        continue;
                    }
                    break;
                }
            }
            if (Peek().kind == ExprToken::Kind::RParen)
                ++mPos;
        } else {
            if (Peek().kind == ExprToken::Kind::Comma) {
                ++mPos;
                if (CanStartUnparenthesizedArg())
                    args.push_back(ParseFunctionArg(lower, 0));
            } else if (CanStartUnparenthesizedArg()) {
                args.push_back(ParseFunctionArg(lower, 0));
            }
            while (Peek().kind == ExprToken::Kind::Comma) {
                ++mPos;
                if (!CanStartUnparenthesizedArg())
                    break;
                args.push_back(ParseFunctionArg(lower, args.size()));
            }
        }
        Value out;
        if (TryCallFunction(name, args, out, target))
            return out;
        return Value::Num(0.0);
    }

    Value ParseArrowCall(const std::string &targetRef)
    {
        // Supports both Ref->Func args and Ref->(Func args).
        if (Peek().kind == ExprToken::Kind::Ident) {
            const std::string functionName = Take().text;
            return ParseFunctionArgsAndCall(functionName, targetRef);
        }
        if (Peek().kind == ExprToken::Kind::LParen) {
            ++mPos;
            if (Peek().kind != ExprToken::Kind::Ident)
                return Value::Num(0.0);
            const std::string functionName = Take().text;
            Value result = ParseFunctionArgsAndCall(functionName, targetRef);
            if (Peek().kind == ExprToken::Kind::RParen)
                ++mPos;
            return result;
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
            Value value = Value::Str(Take().text);
            if (Peek().kind == ExprToken::Kind::Op && Peek().text == "->") {
                ++mPos;
                return ParseArrowCall(value.text);
            }
            if (Peek().kind == ExprToken::Kind::Op && Peek().text == "." && mPos + 1 < mTokens.size() &&
                mTokens[mPos + 1].kind == ExprToken::Kind::Ident) {
                ++mPos;
                const std::string local = Take().text;
                const double result = mHost.getRefLocal ? mHost.getRefLocal(value.text, local) : 0.0;
                return Value::Num(result);
            }
            if (Peek().kind == ExprToken::Kind::Op && Peek().text == ".") {
                // Tolerate malformed vanilla source like "Torasa Aram". == 2
                ++mPos;
            }
            return value;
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
            if (Peek().kind == ExprToken::Kind::LParen)
                return ParseFunctionArgsAndCall(name);
            if (Peek().kind == ExprToken::Kind::Op && Peek().text == "->") {
                ++mPos;
                return ParseArrowCall(name);
            }
            if (Peek().kind == ExprToken::Kind::Op && Peek().text == "." && mPos + 1 < mTokens.size() &&
                mTokens[mPos + 1].kind == ExprToken::Kind::Ident) {
                ++mPos;
                const std::string local = Take().text;
                const double result = mHost.getRefLocal ? mHost.getRefLocal(name, local) : 0.0;
                return Value::Num(result);
            }
            if (IsKnownFunction(lower) || Peek().kind == ExprToken::Kind::String ||
                Peek().kind == ExprToken::Kind::Number || Peek().kind == ExprToken::Kind::Comma ||
                (Peek().kind == ExprToken::Kind::Ident && !IsOperatorWord(Lower(Peek().text))))
                return ParseFunctionArgsAndCall(name);
            if (const auto it = mLocals.find(lower); it != mLocals.end())
                return Value::Num(it->second);
            if (mHost.evaluateFunction) {
                double number = 0.0;
                if (mHost.evaluateFunction(lower, {}, number))
                    return Value::Num(number);
            }
            if (mHost.getGlobal) {
                double number = 0.0;
                if (mHost.getGlobal(lower, number))
                    return Value::Num(number);
            }
            if (mHost.getGlobalInt)
                return Value::Num(static_cast<double>(mHost.getGlobalInt(lower)));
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

namespace {

enum class BcFuncArg : uint8_t { None = 0, String = 1, Axis = 2, Effect = 3, Random = 4, Operand = 5 };

struct BcFuncInfo {
    uint16_t id;
    const char *name;
    BcFuncArg arg;
};

const char *const kBcAttrGetterNames[] = {"getstrength",    "getintelligence", "getwillpower", "getagility",
                                          "getspeed",       "getendurance",    "getpersonality", "getluck"};
const char *const kBcSkillGetterNames[] = {
    "getblock",         "getarmorer",    "getmediumarmor", "getheavyarmor",  "getbluntweapon",
    "getlongblade",     "getaxe",        "getspear",       "getathletics",   "getenchant",
    "getdestruction",   "getalteration", "getillusion",    "getconjuration", "getmysticism",
    "getrestoration",   "getalchemy",    "getunarmored",   "getsecurity",    "getsneak",
    "getacrobatics",    "getlightarmor", "getshortblade",  "getmarksman",    "getmercantile",
    "getspeechcraft",   "gethandtohand"};

const BcFuncInfo kBcFunctions[] = {
    {0x1001, "getdistance", BcFuncArg::String},
    {0x100a, "getpos", BcFuncArg::Axis},
    {0x100c, "getangle", BcFuncArg::Axis},
    {0x100f, "getstartingangle", BcFuncArg::Axis},
    {0x1012, "getsecondspassed", BcFuncArg::None},
    {0x1018, "onactivate", BcFuncArg::None},
    {0x101d, "scriptrunning", BcFuncArg::String},
    {0x101e, "getbuttonpressed", BcFuncArg::None},
    {0x101f, "cellchanged", BcFuncArg::None},
    {0x1020, "menumode", BcFuncArg::None},
    {0x1021, "random", BcFuncArg::Random},
    {0x108c, "gethealth", BcFuncArg::None},
    {0x108f, "getmagicka", BcFuncArg::None},
    {0x1092, "getfatigue", BcFuncArg::None},
    {0x1098, "getdisposition", BcFuncArg::None},
    {0x109b, "getpccrimelevel", BcFuncArg::None},
    {0x109f, "pcexpelled", BcFuncArg::String},
    {0x10a1, "getcurrentweather", BcFuncArg::None},
    {0x10c3, "getchameleon", BcFuncArg::None},
    {0x10cd, "getjournalindex", BcFuncArg::String},
    {0x10dc, "getdisabled", BcFuncArg::None},
    {0x10e0, "getpcsleep", BcFuncArg::None},
    {0x10ea, "hassoulgem", BcFuncArg::String},
    {0x10f0, "ondeath", BcFuncArg::None},
    {0x10f1, "onknockout", BcFuncArg::None},
    {0x10f2, "onmurder", BcFuncArg::None},
    {0x10fa, "getcurrentaipackage", BcFuncArg::None},
    {0x10fb, "getaipackagedone", BcFuncArg::None},
    {0x10fc, "getlos", BcFuncArg::String},
    {0x10fd, "getitemcount", BcFuncArg::String},
    {0x10fe, "getdeadcount", BcFuncArg::String},
    {0x1102, "getflee", BcFuncArg::None},
    {0x110b, "getinterior", BcFuncArg::None},
    {0x110c, "getpcrank", BcFuncArg::String},
    {0x1112, "getpccell", BcFuncArg::String},
    {0x1113, "getstandingpc", BcFuncArg::None},
    {0x1114, "getstandingactor", BcFuncArg::None},
    {0x1115, "hitonme", BcFuncArg::String},
    {0x111c, "saydone", BcFuncArg::None},
    {0x111f, "getspell", BcFuncArg::String},
    {0x1121, "getspelleffects", BcFuncArg::String},
    {0x1138, "geteffect", BcFuncArg::Effect},
    {0x1139, "getrace", BcFuncArg::String},
    {0x113a, "xbox", BcFuncArg::None},
    {0x1148, "getattacked", BcFuncArg::None},
    {0x1149, "getcommondisease", BcFuncArg::None},
    {0x114a, "getblightdisease", BcFuncArg::None},
    {0x114e, "getdetected", BcFuncArg::String},
    {0x1150, "gettarget", BcFuncArg::String},
    {0x1157, "getlevel", BcFuncArg::None},
    {0x1161, "getlocked", BcFuncArg::None},
    {0x1182, "getparalysis", BcFuncArg::None},
    {0x1188, "getsoundplaying", BcFuncArg::String},
    {0x118a, "getpcsneaking", BcFuncArg::None},
    {0x1190, "getwaterlevel", BcFuncArg::None},
    {0x1197, "getweapontype", BcFuncArg::None},
    {0x1199, "hasitemequipped", BcFuncArg::String},
    {0x11a3, "getcollidingpc", BcFuncArg::None},
    {0x11a4, "getcollidingactor", BcFuncArg::None},
    {0x11ac, "getsquareroot", BcFuncArg::Operand},
    {0x11ae, "getweapondrawn", BcFuncArg::None},
    {0x11b5, "iswerewolf", BcFuncArg::None},
    {0x11b6, "getwerewolfkills", BcFuncArg::None},
    {0x11bb, "getpcinjail", BcFuncArg::None},
    {0x11bc, "getpctraveling", BcFuncArg::None},
};

bool BcFindFunction(uint16_t id, const BcFuncInfo *&out)
{
    for (const BcFuncInfo &info : kBcFunctions) {
        if (info.id == id) {
            out = &info;
            return true;
        }
    }
    return false;
}

std::string BcFunctionName(uint16_t id)
{
    const BcFuncInfo *info = nullptr;
    if (BcFindFunction(id, info))
        return info->name;
    if (id >= 0x1023 && id <= 0x1038 && (id - 0x1023) % 3 == 0)
        return kBcAttrGetterNames[(id - 0x1023) / 3];
    if (id >= 0x103b && id <= 0x1089 && (id - 0x103b) % 3 == 0)
        return kBcSkillGetterNames[(id - 0x103b) / 3];
    return std::string();
}

BcFuncArg BcFunctionArgKind(uint16_t id)
{
    const BcFuncInfo *info = nullptr;
    if (BcFindFunction(id, info))
        return info->arg;
    return BcFuncArg::None;
}

std::string BcFormatNumber(double v)
{
    if (!std::isfinite(v))
        return "0";
    if (std::fabs(v - std::round(v)) < 1.0e-4 && std::fabs(v) < 9.0e15)
        return std::to_string(static_cast<long long>(std::llround(v)));
    std::string s = std::to_string(v);
    while (s.size() > 2 && s.back() == '0')
        s.pop_back();
    return s;
}

std::string BcTrimNuls(std::string s)
{
    while (!s.empty() && s.back() == '\0')
        s.pop_back();
    return s;
}

std::string BcLocalName(const MwScriptRecord &record, int index, bool isFloat, bool isLong)
{
    int offset = 0;
    if (isFloat)
        offset = static_cast<int>(record.numShorts + record.numLongs) + index - 1;
    else if (isLong)
        offset = static_cast<int>(record.numShorts) + index - 1;
    else
        offset = index - 1;
    if (offset >= 0 && static_cast<size_t>(offset) < record.varNames.size()) {
        const std::string lower = Lower(record.varNames[static_cast<size_t>(offset)]);
        if (!lower.empty())
            return lower;
    }
    if (isFloat)
        return "__f" + std::to_string(index);
    if (isLong)
        return "__l" + std::to_string(index);
    return "__s" + std::to_string(index);
}

struct BcArgVal {
    enum class Kind { Text, Number, ExprToken } kind = Kind::Number;
    std::string text;
    double number = 0.0;
    std::vector<uint8_t> token;
};

struct BcVarRef {
    enum class Kind { Local, Global, Member } kind = Kind::Global;
    bool isFloat = false;
    bool isLong = false;
    bool memberFloat = false;
    int index = 0;
    int memberIndex = 0;
    std::string name;
};

struct BcStmt {
    enum class Kind { Cmd, If, ElseIf, Else, EndIf, While, EndWhile, Set, Return, End } kind = Kind::End;
    std::string target;
    std::string command;
    std::vector<BcArgVal> args;
    BcVarRef var;
    std::vector<uint8_t> expr;
};

class BcParser {
public:
    explicit BcParser(const std::vector<uint8_t> &bytes) : mBytes(bytes) {}

    std::vector<BcStmt> Parse()
    {
        std::vector<BcStmt> statements;
        std::string pendingTarget;
        int guard = 0;
        while (mPos + 1 < mBytes.size() && ++guard < 200000) {
            const uint8_t b0 = mBytes[mPos];
            const uint8_t b1 = mBytes[mPos + 1];
            if (b0 == 0x01 && b1 == 0x01) {
                mPos += 2;
                break;
            }
            if (b0 == 0x0c && b1 == 0x01) {
                mPos += 2;
                pendingTarget = ReadString8();
                continue;
            }
            BcStmt stmt;
            stmt.target = pendingTarget;
            pendingTarget.clear();
            if (b0 == 0x06 && b1 == 0x01) {
                mPos += 2;
                (void)U8();
                const size_t len = U8();
                stmt.kind = BcStmt::Kind::If;
                stmt.expr = ReadBytes(len);
            } else if (b0 == 0x07 && b1 == 0x01) {
                mPos += 2;
                (void)U8();
                stmt.kind = BcStmt::Kind::Else;
            } else if (b0 == 0x08 && b1 == 0x01) {
                mPos += 2;
                (void)U8();
                const size_t len = U8();
                stmt.kind = BcStmt::Kind::ElseIf;
                stmt.expr = ReadBytes(len);
            } else if (b0 == 0x0a && b1 == 0x01) {
                mPos += 2;
                (void)U8();
                const size_t len = U8();
                stmt.kind = BcStmt::Kind::While;
                stmt.expr = ReadBytes(len);
            } else if (b0 == 0x0b && b1 == 0x01) {
                mPos += 2;
                stmt.kind = BcStmt::Kind::EndWhile;
            } else if (b0 == 0x09 && b1 == 0x01) {
                mPos += 2;
                stmt.kind = BcStmt::Kind::EndIf;
            } else if (b0 == 0x24 && b1 == 0x01) {
                mPos += 2;
                stmt.kind = BcStmt::Kind::Return;
            } else if (b0 == 0x05 && b1 == 0x01) {
                mPos += 2;
                stmt.kind = BcStmt::Kind::Set;
                stmt.var = ParseVar();
                const size_t len = U8();
                stmt.expr = ReadBytes(len);
            } else {
                const uint16_t opcode = U16();
                const BcCommandInfo *info = FindCommand(opcode);
                if (info == nullptr)
                    throw std::runtime_error("unsupported SCDT opcode " + std::to_string(opcode) + " at byte " +
                                             std::to_string(mPos - 2));
                stmt.kind = BcStmt::Kind::Cmd;
                stmt.command = info->name;
                ParseCommandArgs(stmt, info);
            }
            statements.push_back(std::move(stmt));
        }
        return statements;
    }

    static const BcCommandInfo *FindCommand(uint16_t opcode)
    {
        for (const BcCommandInfo &info : kBcCommands) {
            if (info.opcode == opcode)
                return &info;
        }
        return nullptr;
    }

private:
    uint8_t U8()
    {
        if (mPos >= mBytes.size())
            throw std::runtime_error("truncated SCDT bytecode");
        return mBytes[mPos++];
    }
    uint16_t U16()
    {
        if (mPos + 2 > mBytes.size())
            throw std::runtime_error("truncated SCDT bytecode");
        const uint16_t v = static_cast<uint16_t>(mBytes[mPos] | (mBytes[mPos + 1] << 8));
        mPos += 2;
        return v;
    }
    double F32()
    {
        if (mPos + 4 > mBytes.size())
            throw std::runtime_error("truncated SCDT bytecode");
        float v = 0.0f;
        std::memcpy(&v, mBytes.data() + mPos, 4);
        mPos += 4;
        return static_cast<double>(v);
    }
    std::vector<uint8_t> ReadBytes(size_t n)
    {
        if (mPos + n > mBytes.size())
            throw std::runtime_error("truncated SCDT bytecode");
        std::vector<uint8_t> out(mBytes.begin() + static_cast<std::ptrdiff_t>(mPos),
                                 mBytes.begin() + static_cast<std::ptrdiff_t>(mPos + n));
        mPos += n;
        return out;
    }
    std::string ReadString8()
    {
        const size_t n = U8();
        if (mPos + n > mBytes.size())
            throw std::runtime_error("truncated SCDT string");
        std::string out(reinterpret_cast<const char *>(mBytes.data() + mPos), n);
        mPos += n;
        return out;
    }
    std::string ReadString16()
    {
        const size_t n = U16();
        if (mPos + n > mBytes.size())
            throw std::runtime_error("truncated SCDT string");
        std::string out(reinterpret_cast<const char *>(mBytes.data() + mPos), n);
        mPos += n;
        return out;
    }
    std::string ReadPascalName()
    {
        const size_t n = U8();
        if (mPos + n > mBytes.size())
            throw std::runtime_error("truncated SCDT name");
        std::string out(reinterpret_cast<const char *>(mBytes.data() + mPos), n);
        mPos += n;
        return BcTrimNuls(out);
    }
    BcVarRef ParseVar()
    {
        BcVarRef var;
        const uint8_t type = U8();
        if (type == 0x73 || type == 0x66 || type == 0x74) {
            var.kind = BcVarRef::Kind::Local;
            var.index = U16();
            var.isFloat = type == 0x66;
            var.isLong = type == 0x74;
        } else if (type == 0x56) {
            var.kind = BcVarRef::Kind::Local;
            var.index = -static_cast<int>(U16());
        } else if (type == 0x47) {
            var.kind = BcVarRef::Kind::Global;
            var.name = ReadPascalName();
        } else if (type == 0x72 || type == 0x6d) {
            var.kind = BcVarRef::Kind::Member;
            var.name = ReadPascalName();
            const uint8_t memberType = U8();
            if (memberType != 0x73 && memberType != 0x66 && memberType != 0x74 && memberType != 0x56)
                throw std::runtime_error("unsupported SCDT member variable token");
            var.memberIndex = memberType == 0x56 ? -static_cast<int>(U16()) : static_cast<int>(U16());
            var.memberFloat = memberType == 0x66;
        } else {
            throw std::runtime_error("unsupported SCDT variable token " + std::to_string(type));
        }
        return var;
    }
    void SkipFormatToken()
    {
        const uint8_t type = U8();
        if (type == 0x73 || type == 0x66 || type == 0x74 || type == 0x56) {
            (void)U16();
        } else if (type == 0x47) {
            (void)ReadPascalName();
        } else {
            throw std::runtime_error("unsupported SCDT message format token");
        }
    }
    void ParseCommandArgs(BcStmt &stmt, const BcCommandInfo *info)
    {
        const std::string &name = stmt.command;
        const std::string spec = info->args;
        if (spec == "SPECIAL" || spec == "say" || spec == "aifollow" || spec == "aitravel" || spec == "aiwander" ||
            spec == "modregion" || spec == "changeweather") {
            if (name == "messagebox") {
                BcArgVal text;
                text.kind = BcArgVal::Kind::Text;
                text.text = ReadString16();
                const size_t formatArgs = U8();
                for (size_t i = 0; i < formatArgs; ++i)
                    SkipFormatToken();
                const size_t buttonCount = U8();
                for (size_t i = 0; i < buttonCount; ++i) {
                    const size_t len = U8();
                    (void)ReadBytes(len);
                }
                stmt.args.push_back(std::move(text));
            } else if (name == "say") {
                BcArgVal sound;
                sound.kind = BcArgVal::Kind::Text;
                sound.text = ReadString8();
                BcArgVal text;
                text.kind = BcArgVal::Kind::Text;
                text.text = ReadString16();
                stmt.args.push_back(std::move(sound));
                stmt.args.push_back(std::move(text));
            } else if (name == "aifollow" || name == "aiescort") {
                BcArgVal target;
                target.kind = BcArgVal::Kind::Text;
                target.text = ReadString8();
                stmt.args.push_back(std::move(target));
                const uint16_t duration = U16();
                for (int i = 0; i < 3; ++i) {
                    BcArgVal v;
                    v.kind = BcArgVal::Kind::Number;
                    v.number = F32();
                    stmt.args.push_back(std::move(v));
                }
                (void)U8();
                (void)duration;
            } else if (name == "aitravel") {
                for (int i = 0; i < 3; ++i) {
                    BcArgVal v;
                    v.kind = BcArgVal::Kind::Number;
                    v.number = F32();
                    stmt.args.push_back(std::move(v));
                }
                (void)U8();
            } else if (name == "aiwander") {
                for (int i = 0; i < 3; ++i) {
                    BcArgVal v;
                    v.kind = BcArgVal::Kind::Number;
                    v.number = F32();
                    stmt.args.push_back(std::move(v));
                }
                const uint16_t count = U16();
                for (size_t i = 0; i < count; ++i)
                    (void)U16();
                (void)U8();
            } else if (name == "modregion") {
                BcArgVal region;
                region.kind = BcArgVal::Kind::Text;
                region.text = ReadString8();
                stmt.args.push_back(std::move(region));
                // Morrowind's compiler wrote 8 modifier bytes; Tribunal/Bloodmoon always
                // wrote the full 10. Pick whichever leaves a plausible next statement.
                size_t modifierCount = 8;
                if (!LooksLikeStatementStart(mPos + 8) && LooksLikeStatementStart(mPos + 10))
                    modifierCount = 10;
                for (size_t i = 0; i < modifierCount; ++i) {
                    BcArgVal v;
                    v.kind = BcArgVal::Kind::Number;
                    v.number = U8();
                    stmt.args.push_back(std::move(v));
                }
            } else if (name == "changeweather") {
                BcArgVal region;
                region.kind = BcArgVal::Kind::Text;
                region.text = ReadString8();
                stmt.args.push_back(std::move(region));
                BcArgVal weather;
                weather.kind = BcArgVal::Kind::Number;
                weather.number = U16();
                stmt.args.push_back(std::move(weather));
            } else {
                throw std::runtime_error("unsupported special SCDT command " + name);
            }
            return;
        }

        const bool axisCommand = name == "move" || name == "moveworld" || name == "rotate" ||
                                 name == "rotateworld" || name == "setpos" || name == "setangle";
        size_t typePos = 0;
        int argIndex = 0;
        while (typePos <= spec.size()) {
            const size_t comma = spec.find(',', typePos);
            const std::string type = spec.substr(typePos, comma == std::string::npos ? std::string::npos : comma - typePos);
            if (!type.empty()) {
                if (type == "str") {
                    BcArgVal v;
                    v.kind = BcArgVal::Kind::Text;
                    v.text = ReadString8();
                    stmt.args.push_back(std::move(v));
                } else if (type == "f") {
                    if (mPos + 4 > mBytes.size())
                        throw std::runtime_error("truncated SCDT float");
                    const uint8_t b0 = mBytes[mPos];
                    const uint8_t b1 = mBytes[mPos + 1];
                    const uint8_t b2 = mBytes[mPos + 2];
                    const uint8_t b3 = mBytes[mPos + 3];
                    const int varIdx = b1 | (b2 << 8);
                    // Morrowind CS encodes local variable arguments to float-typed commands as
                    // `[type (0x66/0x73/0x74/0x56), idx_lo, idx_hi, 0x00]` (subnormal float slot).
                    if ((b0 == 0x66 || b0 == 0x73 || b0 == 0x74 || b0 == 0x56) && b3 == 0x00 && b2 < 0x80 &&
                        varIdx >= 1) {
                        BcArgVal v;
                        v.kind = BcArgVal::Kind::ExprToken;
                        v.token = {b0, b1, b2};
                        mPos += 4;
                        stmt.args.push_back(std::move(v));
                    } else {
                        BcArgVal v;
                        v.kind = BcArgVal::Kind::Number;
                        v.number = F32();
                        stmt.args.push_back(std::move(v));
                    }
                } else if (type == "u16") {
                    BcArgVal v;
                    v.kind = BcArgVal::Kind::Number;
                    v.number = U16();
                    stmt.args.push_back(std::move(v));
                } else if (type == "u8") {
                    const uint8_t byte = U8();
                    BcArgVal v;
                    if (axisCommand && argIndex == 0) {
                        v.kind = BcArgVal::Kind::Text;
                        v.text = std::string(1, static_cast<char>(std::tolower(byte)));
                    } else {
                        v.kind = BcArgVal::Kind::Number;
                        v.number = byte;
                    }
                    stmt.args.push_back(std::move(v));
                } else if (type == "exprarg") {
                    const size_t start = mPos;
                    BcArgVal v;
                    const uint8_t first = U8();
                    if (first == 0x73 || first == 0x66 || first == 0x74 || first == 0x56) {
                        mPos = start;
                        (void)ParseVar();
                        if (mPos < mBytes.size() && mBytes[mPos] == 0x00)
                            ++mPos;
                        v.kind = BcArgVal::Kind::ExprToken;
                        v.token.assign(mBytes.begin() + static_cast<std::ptrdiff_t>(start),
                                       mBytes.begin() + static_cast<std::ptrdiff_t>(mPos));
                    } else if (first == 0x47) {
                        mPos = start;
                        (void)ParseVar();
                        if (mPos < mBytes.size() && mBytes[mPos] == 0x00)
                            ++mPos;
                        v.kind = BcArgVal::Kind::ExprToken;
                        v.token.assign(mBytes.begin() + static_cast<std::ptrdiff_t>(start),
                                       mBytes.begin() + static_cast<std::ptrdiff_t>(mPos));
                    } else {
                        mPos = start;
                        v.kind = BcArgVal::Kind::Number;
                        v.number = F32();
                    }
                    stmt.args.push_back(std::move(v));
                }
            }
            ++argIndex;
            if (comma == std::string::npos)
                break;
            typePos = comma + 1;
        }
    }

private:
    bool LooksLikeStatementStart(size_t pos) const
    {
        if (pos + 1 >= mBytes.size())
            return pos >= mBytes.size();
        const uint8_t a = mBytes[pos];
        const uint8_t b = mBytes[pos + 1];
        if (b == 0x01 && (a == 0x01 || a == 0x05 || a == 0x06 || a == 0x07 || a == 0x08 || a == 0x09 || a == 0x0a ||
                          a == 0x0b || a == 0x0c || a == 0x24))
            return true;
        const uint16_t opcode = static_cast<uint16_t>(a | (b << 8));
        return FindCommand(opcode) != nullptr;
    }

    const std::vector<uint8_t> &mBytes;
    size_t mPos = 0;
};

std::string BcCompareValues(const Value &left, const Value &right, const std::string &op)
{
    if (left.string || right.string) {
        const std::string a = left.asString();
        const std::string b = right.asString();
        if (op == "==" || op == "=")
            return Lower(a) == Lower(b) ? "1" : "0";
        if (op == "!=")
            return Lower(a) != Lower(b) ? "1" : "0";
        return "0";
    }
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
    return result ? "1" : "0";
}

struct BcExprTok {
    enum class Kind { Value, LParen, RParen, Cmp, Arith, And, Or, Not };
    Kind kind = Kind::Value;
    Value value;
    std::string op;
};

Value EvalBcFlat(const std::vector<BcExprTok> &toks, size_t lo, size_t hi);

Value EvalBcSequence(const std::vector<BcExprTok> &toks, size_t lo, size_t hi)
{
    std::vector<BcExprTok> flat;
    flat.reserve(hi - lo);
    for (size_t i = lo; i < hi;) {
        if (toks[i].kind == BcExprTok::Kind::LParen) {
            int depth = 1;
            size_t j = i + 1;
            while (j < hi && depth > 0) {
                if (toks[j].kind == BcExprTok::Kind::LParen)
                    ++depth;
                else if (toks[j].kind == BcExprTok::Kind::RParen)
                    --depth;
                ++j;
            }
            const size_t innerEnd = depth == 0 ? j - 1 : j;
            BcExprTok v;
            v.kind = BcExprTok::Kind::Value;
            v.value = EvalBcSequence(toks, i + 1, innerEnd);
            flat.push_back(std::move(v));
            i = j;
        } else if (toks[i].kind == BcExprTok::Kind::RParen) {
            ++i;
        } else {
            flat.push_back(toks[i++]);
        }
    }
    return EvalBcFlat(flat, 0, flat.size());
}

Value EvalBcFlat(const std::vector<BcExprTok> &toks, size_t lo, size_t hi)
{
    if (lo >= hi)
        return Value::Num(0.0);
    // Split left-to-right from lowest precedence (||, then &&, then comparisons).
    for (size_t i = hi; i-- > lo;) {
        if (toks[i].kind == BcExprTok::Kind::Or && i > lo && i + 1 < hi) {
            const Value lhs = EvalBcFlat(toks, lo, i);
            if (lhs.truthy())
                return Value::Num(1.0);
            const Value rhs = EvalBcFlat(toks, i + 1, hi);
            return Value::Num(rhs.truthy() ? 1.0 : 0.0);
        }
    }
    for (size_t i = hi; i-- > lo;) {
        if (toks[i].kind == BcExprTok::Kind::And && i > lo && i + 1 < hi) {
            const Value lhs = EvalBcFlat(toks, lo, i);
            if (!lhs.truthy())
                return Value::Num(0.0);
            const Value rhs = EvalBcFlat(toks, i + 1, hi);
            return Value::Num(rhs.truthy() ? 1.0 : 0.0);
        }
    }
    for (size_t i = lo; i < hi; ++i) {
        if (toks[i].kind == BcExprTok::Kind::Cmp && i > lo && i + 1 < hi) {
            const Value lhs = EvalBcFlat(toks, lo, i);
            const Value rhs = EvalBcFlat(toks, i + 1, hi);
            return Value::Num(BcCompareValues(lhs, rhs, toks[i].op) == "1" ? 1.0 : 0.0);
        }
    }

    // Evaluate RPN / unary / fallback logical or comparison tokens within the segment.
    std::vector<Value> stack;
    bool pendingNeg = false;
    bool pendingNot = false;
    auto pushWithUnary = [&](Value v) {
        if (pendingNeg) {
            v = Value::Num(-v.asNumber());
            pendingNeg = false;
        }
        if (pendingNot) {
            v = Value::Num(v.truthy() ? 0.0 : 1.0);
            pendingNot = false;
        }
        stack.push_back(std::move(v));
    };
    auto popStack = [&]() -> Value {
        if (stack.empty())
            return Value::Num(0.0);
        Value v = stack.back();
        stack.pop_back();
        return v;
    };
    for (size_t i = lo; i < hi; ++i) {
        const BcExprTok &t = toks[i];
        if (t.kind == BcExprTok::Kind::Value) {
            pushWithUnary(t.value);
        } else if (t.kind == BcExprTok::Kind::Not) {
            if (!stack.empty() && (i + 1 >= hi || toks[i + 1].kind != BcExprTok::Kind::Value)) {
                stack.back() = Value::Num(stack.back().truthy() ? 0.0 : 1.0);
            } else {
                pendingNot = !pendingNot;
            }
        } else if (t.kind == BcExprTok::Kind::Arith) {
            if (stack.size() >= 2) {
                const Value rhs = popStack();
                const Value lhs = popStack();
                const double a = lhs.asNumber();
                const double b = rhs.asNumber();
                double r = 0.0;
                if (t.op == "+")
                    r = a + b;
                else if (t.op == "-")
                    r = a - b;
                else if (t.op == "*")
                    r = a * b;
                else if (t.op == "/")
                    r = b != 0.0 ? a / b : 0.0;
                else if (t.op == "%")
                    r = b != 0.0 ? std::fmod(a, b) : 0.0;
                stack.push_back(Value::Num(r));
            } else if (t.op == "-") {
                if (!stack.empty() && (i + 1 >= hi || toks[i + 1].kind != BcExprTok::Kind::Value))
                    stack.back() = Value::Num(-stack.back().asNumber());
                else
                    pendingNeg = !pendingNeg;
            }
        } else if ((t.kind == BcExprTok::Kind::And || t.kind == BcExprTok::Kind::Or ||
                    t.kind == BcExprTok::Kind::Cmp) &&
                   stack.size() >= 2) {
            const Value rhs = popStack();
            const Value lhs = popStack();
            if (t.kind == BcExprTok::Kind::And)
                stack.push_back(Value::Num(lhs.truthy() && rhs.truthy() ? 1.0 : 0.0));
            else if (t.kind == BcExprTok::Kind::Or)
                stack.push_back(Value::Num(lhs.truthy() || rhs.truthy() ? 1.0 : 0.0));
            else
                stack.push_back(Value::Num(BcCompareValues(lhs, rhs, t.op) == "1" ? 1.0 : 0.0));
        }
    }
    return stack.empty() ? Value::Num(0.0) : stack.back();
}

// Shared by MwScript::ExecuteCompiled and MwScript::Execute so host callbacks
// and executeCommand fallbacks behave identically.
void DispatchMwCommand(MwScriptHost &host, const std::string &target, const std::string &command,
                       const std::vector<std::string> &args, MwScriptResult &result)
{
    auto argStr = [&](size_t i) { return i < args.size() ? args[i] : std::string(); };
    auto fallbackExec = [&]() -> bool {
        return host.executeCommand && host.executeCommand(target, command, args);
    };
    if (command == "journal") {
        if (host.journal && args.size() >= 2) {
            if (!host.journal(args[0], ToInt(args[1], 0)) && !fallbackExec())
                ++result.unsupported;
        } else if (!fallbackExec()) {
            ++result.unsupported;
        }
        return;
    }
    if (command == "addtopic") {
        if (!args.empty() && host.addTopic) {
            (void)host.addTopic(args[0]);
        } else if (args.empty() || !fallbackExec()) {
            ++result.unsupported;
        }
        return;
    }
    if (command == "messagebox") {
        const std::string text = argStr(0);
        result.messages.push_back(text);
        if (host.messageBox)
            host.messageBox(text);
        return;
    }
    if (command == "additem" || command == "removeitem") {
        if (args.empty()) {
            ++result.unsupported;
            return;
        }
        const int count = args.size() >= 2 ? ToInt(args[1], 1) : 1;
        if (target.empty() || Lower(target) == "player") {
            if (command == "additem" && host.addItem)
                (void)host.addItem(args[0], count);
            else if (command == "removeitem" && host.removeItem)
                (void)host.removeItem(args[0], count);
            else if (!fallbackExec())
                ++result.unsupported;
        } else if (!fallbackExec()) {
            ++result.unsupported;
        }
        return;
    }
    if (command == "goodbye") {
        if (host.goodbye)
            host.goodbye();
        else if (host.executeCommand)
            (void)host.executeCommand(target, command, args);
        return;
    }
    if (command == "enable" || command == "disable" || command == "unlock") {
        const std::string ref = !target.empty() ? target : argStr(0);
        if (command == "unlock") {
            if (host.unlockRef)
                (void)host.unlockRef(ref);
            else if (!fallbackExec())
                ++result.unsupported;
        } else {
            if (host.setRefEnabled)
                (void)host.setRefEnabled(ref, command == "enable");
            else if (!fallbackExec())
                ++result.unsupported;
        }
        return;
    }
    if (command == "startscript" || command == "stopscript") {
        if (args.empty()) {
            ++result.unsupported;
            return;
        }
        if (command == "startscript" && host.startScript)
            (void)host.startScript(args[0]);
        else if (command == "stopscript" && host.stopScript)
            (void)host.stopScript(args[0]);
        else if (!fallbackExec())
            ++result.unsupported;
        return;
    }
    if (command == "playsound") {
        if (args.empty()) {
            ++result.unsupported;
            return;
        }
        if (host.playSound)
            host.playSound(args[0]);
        else if (!fallbackExec())
            ++result.unsupported;
        return;
    }
    if (command == "addspell" || command == "removespell") {
        if (args.empty()) {
            ++result.unsupported;
            return;
        }
        if (target.empty() || Lower(target) == "player") {
            if (command == "addspell" && host.addSpell)
                (void)host.addSpell(args[0]);
            else if (command == "removespell" && host.removeSpell)
                (void)host.removeSpell(args[0]);
            else if (!fallbackExec())
                ++result.unsupported;
        } else if (!fallbackExec()) {
            ++result.unsupported;
        }
        return;
    }
    if (!fallbackExec())
        ++result.unsupported;
}

bool CommandExpectsNumericArg(const std::string &command, size_t argIndex)
{
    if (command == "placeitem")
        return argIndex >= 1 && argIndex <= 4;
    if (command == "placeitemcell")
        return argIndex >= 2 && argIndex <= 5;
    if (command == "position" || command == "positioncell")
        return argIndex <= 3;
    if (command == "move" || command == "moveworld" || command == "rotate" || command == "rotateworld" ||
        command == "setpos" || command == "setangle")
        return argIndex == 1;
    if (command == "journal" || command == "additem" || command == "removeitem" || command == "drop")
        return argIndex == 1;
    if (command == "placeatpc" || command == "placeatme")
        return argIndex >= 1 && argIndex <= 3;
    if (command == "aiescort" || command == "aifollow")
        return argIndex >= 1 && argIndex <= 4;
    if (command == "aitravel" || command == "aiwander")
        return argIndex <= 3;
    if (command == "changeweather")
        return argIndex == 1;
    if (command == "modfactionreaction")
        return argIndex == 2;
    if (command == "modpcfacrep")
        return argIndex == 0;
    if (command == "lock" || command == "setalarm" || command == "setscale" || command == "setwaterlevel" ||
        command == "modwaterlevel" || command == "hurtcollidingactor" || command == "hurtstandingactor" ||
        command == "fadein" || command == "fadeout" || command == "setfight" || command == "modfight" ||
        command == "setflee" || command == "sethello" || command == "setdisposition" ||
        command == "moddisposition" || command == "modreputation" || command == "setpccrimelevel" ||
        command == "setdelete" || command == "sethealth" || command == "modhealth" ||
        command == "modcurrenthealth" || command == "setmagicka" || command == "modmagicka" ||
        command == "modcurrentmagicka" || command == "setfatigue" || command == "modfatigue" ||
        command == "modcurrentfatigue" || command.rfind("modresist", 0) == 0)
        return argIndex == 0;
    return false;
}

} // namespace

MwScriptResult MwScript::ExecuteRecord(const MwScriptRecord &record, MwScriptHost &host,
                                       const std::map<std::string, double> *initialLocals)
{
    if (!record.present)
        return MwScriptResult{};
    if (!record.source.empty())
        return Execute(record.source, host, initialLocals);
    if (!record.compiled.empty())
        return ExecuteCompiled(record, host, initialLocals);
    return MwScriptResult{};
}

MwScriptResult MwScript::ExecuteCompiled(const MwScriptRecord &record, MwScriptHost &host,
                                         const std::map<std::string, double> *initialLocals)
{
    MwScriptResult result;
    if (record.compiled.empty()) {
        result.error = "empty SCDT bytecode";
        result.ok = false;
        return result;
    }
    std::vector<BcStmt> statements;
    try {
        BcParser parser(record.compiled);
        statements = parser.Parse();
    } catch (const std::exception &ex) {
        result.error = ex.what();
        result.ok = false;
        return result;
    }

    std::map<std::string, double> locals;
    if (initialLocals != nullptr)
        locals = *initialLocals;
    // Declare every SCVR local up front so untouched values survive the
    // result.locals round-trip (the source interpreter declares them per line).
    for (uint32_t i = 0; i < record.numShorts; ++i)
        locals.try_emplace(BcLocalName(record, static_cast<int>(i) + 1, false, false), 0.0);
    for (uint32_t i = 0; i < record.numLongs; ++i)
        locals.try_emplace(BcLocalName(record, static_cast<int>(i) + 1, false, true), 0.0);
    for (uint32_t i = 0; i < record.numFloats; ++i)
        locals.try_emplace(BcLocalName(record, static_cast<int>(i) + 1, true, false), 0.0);

    auto getLocal = [&](int index, bool isFloat, bool isLong) -> double {
        const std::string name = index < 0 ? ("__unresolved_" + std::to_string(-index))
                                           : BcLocalName(record, index, isFloat, isLong);
        const auto it = locals.find(name);
        if (it != locals.end())
            return it->second;
        locals.emplace(name, 0.0);
        return 0.0;
    };

    auto evalExpr = [&](const std::vector<uint8_t> &blob, const std::string &target, Value &out) -> bool {
        try {
            size_t p = 0;
            const size_t n = blob.size();
            std::vector<BcExprTok> toks;
            auto skipNoise = [&]() {
                while (p < n && (blob[p] == 0x00 || blob[p] == 0x2c))
                    ++p;
            };
            auto isPushType = [](uint8_t t) {
                return t == 0x47 || t == 0x56 || t == 0x58 || (t >= 0x61 && t <= 0x6f) || t == 0x72 ||
                       t == 0x73 || t == 0x74;
            };
            auto pushValueTok = [&](Value v) {
                BcExprTok tok;
                tok.kind = BcExprTok::Kind::Value;
                tok.value = std::move(v);
                toks.push_back(std::move(tok));
            };
            auto pushOpToken = [&](const std::string &token) {
                char *end = nullptr;
                const double number = std::strtod(token.c_str(), &end);
                const bool numeric = end != token.c_str() && *end == '\0' && std::isfinite(number);
                if (numeric) {
                    pushValueTok(Value::Num(number));
                } else if (token == "(") {
                    BcExprTok tok;
                    tok.kind = BcExprTok::Kind::LParen;
                    toks.push_back(std::move(tok));
                } else if (token == ")") {
                    BcExprTok tok;
                    tok.kind = BcExprTok::Kind::RParen;
                    toks.push_back(std::move(tok));
                } else if (token == "||" || Lower(token) == "or") {
                    BcExprTok tok;
                    tok.kind = BcExprTok::Kind::Or;
                    tok.op = "||";
                    toks.push_back(std::move(tok));
                } else if (token == "&&" || Lower(token) == "and") {
                    BcExprTok tok;
                    tok.kind = BcExprTok::Kind::And;
                    tok.op = "&&";
                    toks.push_back(std::move(tok));
                } else if (token == "==" || token == "=" || token == "!=" || token == "<" || token == "<=" ||
                           token == ">" || token == ">=") {
                    BcExprTok tok;
                    tok.kind = BcExprTok::Kind::Cmp;
                    tok.op = token;
                    toks.push_back(std::move(tok));
                } else if (token == "+" || token == "-" || token == "*" || token == "/" || token == "%") {
                    BcExprTok tok;
                    tok.kind = BcExprTok::Kind::Arith;
                    tok.op = token;
                    toks.push_back(std::move(tok));
                } else if (token == "!" || Lower(token) == "not") {
                    BcExprTok tok;
                    tok.kind = BcExprTok::Kind::Not;
                    tok.op = "!";
                    toks.push_back(std::move(tok));
                }
            };
            auto readGlobalVal = [&](const std::string &rawName) -> double {
                const std::string name = Lower(BcTrimNuls(rawName));
                double gv = 0.0;
                if (host.getGlobal) {
                    if (!host.getGlobal(name, gv)) {
                        if (host.getGlobalInt)
                            gv = static_cast<double>(host.getGlobalInt(name));
                        else if (const auto it = locals.find(name); it != locals.end())
                            gv = it->second;
                    }
                } else if (host.getGlobalInt) {
                    gv = static_cast<double>(host.getGlobalInt(name));
                } else if (const auto it = locals.find(name); it != locals.end()) {
                    gv = it->second;
                }
                return gv;
            };
            auto readRefOrMember = [&]() -> bool {
                if (p >= n)
                    return false;
                const uint8_t len = blob[p++];
                if (p + len > n)
                    return false;
                std::string ref(reinterpret_cast<const char *>(blob.data() + p), len);
                p += len;
                ref = BcTrimNuls(ref);
                if (p < n && (blob[p] == 0x73 || blob[p] == 0x66 || blob[p] == 0x74 || blob[p] == 0x56)) {
                    const uint8_t memberType = blob[p++];
                    if (p + 2 > n)
                        return false;
                    const int index = blob[p] | (blob[p + 1] << 8);
                    p += 2;
                    double memberValue = 0.0;
                    if (memberType == 0x56) {
                        const auto it = locals.find(Lower(ref) + ".__unresolved_" + std::to_string(index));
                        if (it != locals.end())
                            memberValue = it->second;
                    } else if (!host.getRefLocalIndexed ||
                               !host.getRefLocalIndexed(ref, index, memberType == 0x66, memberValue)) {
                        const auto it = locals.find(Lower(ref) + ".__m" + std::to_string(index));
                        if (it != locals.end())
                            memberValue = it->second;
                    }
                    pushValueTok(Value::Num(memberValue));
                } else {
                    pushValueTok(Value::Str(ref));
                }
                return true;
            };
            while (p < n) {
                skipNoise();
                if (p >= n)
                    break;
                if (blob[p] != 0x20 || p + 1 >= n || !isPushType(blob[p + 1])) {
                    if (blob[p] == 0x20) {
                        ++p;
                        continue;
                    }
                    // Compact operands/operators are stored as raw ASCII with no 0x20 push prefix.
                    const uint8_t c = blob[p];
                    const bool negLit = c == '-' && p + 1 < n &&
                                        ((blob[p + 1] >= '0' && blob[p + 1] <= '9') || blob[p + 1] == '.');
                    const bool numStart = (c >= '0' && c <= '9') || c == '.' || negLit;
                    size_t q = p + 1;
                    std::string token(1, static_cast<char>(c));
                    if (numStart) {
                        while (q < n && ((blob[q] >= '0' && blob[q] <= '9') || blob[q] == '.')) {
                            token.push_back(static_cast<char>(blob[q]));
                            ++q;
                        }
                    } else if (c == '(' || c == ')' || c == '!') {
                        // keep single character
                    } else if (q < n && std::isalpha(static_cast<unsigned char>(c))) {
                        while (q < n && std::isalnum(static_cast<unsigned char>(blob[q]))) {
                            token.push_back(static_cast<char>(blob[q]));
                            ++q;
                        }
                    } else if (q < n) {
                        const char two[3] = {static_cast<char>(c), static_cast<char>(blob[q]), 0};
                        if (std::strcmp(two, "==") == 0 || std::strcmp(two, "!=") == 0 ||
                            std::strcmp(two, "<=") == 0 || std::strcmp(two, ">=") == 0 ||
                            std::strcmp(two, "&&") == 0 || std::strcmp(two, "||") == 0) {
                            token.push_back(static_cast<char>(blob[q]));
                            ++q;
                        }
                    }
                    p = q;
                    pushOpToken(token);
                    continue;
                }
                ++p;
                if (p >= n)
                    break;
                const uint8_t type = blob[p++];
                if (type == 0x58) {
                    if (p + 2 > n)
                        return false;
                    const uint16_t fid = static_cast<uint16_t>(blob[p] | (blob[p + 1] << 8));
                    p += 2;
                    const std::string name = BcFunctionName(fid);
                    const BcFuncArg argKind = BcFunctionArgKind(fid);
                    std::vector<Value> fargs;
                    if (argKind == BcFuncArg::String) {
                        while (p < n && blob[p] == 0x2c)
                            ++p;
                        if (p < n && blob[p] == 0x20)
                            ++p;
                        if (p >= n)
                            return false;
                        (void)blob[p++];
                        if (p >= n)
                            return false;
                        const uint8_t len = blob[p++];
                        if (p + len > n)
                            return false;
                        std::string text(reinterpret_cast<const char *>(blob.data() + p), len);
                        p += len;
                        fargs.push_back(Value::Str(BcTrimNuls(text)));
                    } else if (argKind == BcFuncArg::Axis) {
                        if (p >= n)
                            return false;
                        const char axis = static_cast<char>(std::tolower(blob[p++]));
                        fargs.push_back(Value::Str(std::string(1, axis)));
                    } else if (argKind == BcFuncArg::Effect) {
                        if (p >= n)
                            return false;
                        fargs.push_back(Value::Num(static_cast<double>(blob[p++])));
                    } else if (argKind == BcFuncArg::Random) {
                        if (p + 2 > n)
                            return false;
                        const uint16_t value = static_cast<uint16_t>(blob[p] | (blob[p + 1] << 8));
                        p += 2;
                        const std::string digits = std::to_string(value);
                        const size_t suffix = digits.size() > 1 ? digits.size() - 1 : 0;
                        if (suffix > 0 && p + suffix <= n &&
                            std::memcmp(blob.data() + p, digits.data() + 1, suffix) == 0)
                            p += suffix;
                        fargs.push_back(Value::Num(value));
                    } else if (argKind == BcFuncArg::Operand) {
                        while (p < n && blob[p] == 0x20 && (p + 1 >= n || !isPushType(blob[p + 1])))
                            ++p;
                        if (p + 3 < n && blob[p] == 0x20 && blob[p + 1] == 0x47) {
                            p += 2;
                            const uint8_t len = blob[p++];
                            if (p + len > n)
                                return false;
                            const std::string gname(reinterpret_cast<const char *>(blob.data() + p), len);
                            p += len;
                            fargs.push_back(Value::Num(readGlobalVal(gname)));
                        } else if (p + 3 < n && blob[p] == 0x20 &&
                                   (blob[p + 1] == 0x66 || blob[p + 1] == 0x73 || blob[p + 1] == 0x74 ||
                                    blob[p + 1] == 0x56)) {
                            const uint8_t lt = blob[p + 1];
                            const int index = blob[p + 2] | (blob[p + 3] << 8);
                            p += 4;
                            fargs.push_back(Value::Num(
                                lt == 0x56 ? getLocal(-index, false, false)
                                           : getLocal(index, lt == 0x66, lt == 0x74)));
                        } else if (p < n) {
                            size_t q = p;
                            while (q < n && blob[q] != 0x20 && blob[q] != 0x00 && blob[q] != 0x2c)
                                ++q;
                            const std::string text(reinterpret_cast<const char *>(blob.data() + p), q - p);
                            p = q;
                            fargs.push_back(Value::Num(std::strtod(text.c_str(), nullptr)));
                        }
                    }
                    Value fv;
                    if (!name.empty() && TryCallHostFunction(host, name, fargs, fv, target))
                        pushValueTok(fv);
                    else
                        pushValueTok(Value::Num(0.0));
                } else if (type == 0x73 || type == 0x66 || type == 0x74) {
                    if (p + 2 > n)
                        return false;
                    const int index = blob[p] | (blob[p + 1] << 8);
                    p += 2;
                    pushValueTok(Value::Num(getLocal(index, type == 0x66, type == 0x74)));
                } else if (type == 0x56) {
                    if (p + 2 > n)
                        return false;
                    const int index = blob[p] | (blob[p + 1] << 8);
                    p += 2;
                    pushValueTok(Value::Num(getLocal(-index, false, false)));
                } else if (type == 0x47) {
                    if (p >= n)
                        return false;
                    const uint8_t len = blob[p++];
                    if (p + len > n)
                        return false;
                    const std::string name(reinterpret_cast<const char *>(blob.data() + p), len);
                    p += len;
                    pushValueTok(Value::Num(readGlobalVal(name)));
                } else if (type == 0x72 || type == 0x6d) {
                    if (!readRefOrMember())
                        return false;
                } else if ((type >= 0x61 && type <= 0x6f) || type == 0x74) {
                    if (p >= n)
                        return false;
                    const uint8_t len = blob[p++];
                    if (p + len > n)
                        return false;
                    std::string text(reinterpret_cast<const char *>(blob.data() + p), len);
                    p += len;
                    pushValueTok(Value::Str(BcTrimNuls(text)));
                } else {
                    const size_t start = p - 1;
                    size_t q = p;
                    while (q < n && blob[q] != 0x20 && blob[q] != 0x00 && blob[q] != 0x2c)
                        ++q;
                    pushOpToken(std::string(reinterpret_cast<const char *>(blob.data() + start), q - start));
                    p = q;
                }
            }
            out = EvalBcSequence(toks, 0, toks.size());
            return true;
        } catch (...) {
            return false;
        }
    };

    auto evalArgValue = [&](const BcArgVal &arg, const std::string &target, Value &out) -> bool {
        if (arg.kind == BcArgVal::Kind::Text) {
            out = Value::Str(arg.text);
            return true;
        }
        if (arg.kind == BcArgVal::Kind::Number) {
            out = Value::Num(arg.number);
            return true;
        }
        // Expression token stored without a leading 0x20.
        const std::vector<uint8_t> &token = arg.token;
        if (token.empty())
            return false;
        const uint8_t type = token[0];
        if (type == 0x73 || type == 0x66 || type == 0x74 || type == 0x56) {
            if (token.size() < 3)
                return false;
            const int index = token[1] | (token[2] << 8);
            out = Value::Num(type == 0x56 ? getLocal(-index, false, false)
                                          : getLocal(index, type == 0x66, type == 0x74));
            return true;
        }
        if (type == 0x47) {
            if (token.size() < 2)
                return false;
            const uint8_t len = token[1];
            if (token.size() < static_cast<size_t>(2 + len))
                return false;
            std::string name(reinterpret_cast<const char *>(token.data() + 2), len);
            name = Lower(BcTrimNuls(name));
            double gv = 0.0;
            if (host.getGlobal)
                (void)host.getGlobal(name, gv);
            else if (host.getGlobalInt)
                gv = static_cast<double>(host.getGlobalInt(name));
            out = Value::Num(gv);
            return true;
        }
        (void)target;
        return false;
    };

    auto buildArgs = [&](const BcStmt &stmt) -> std::vector<std::string> {
        std::vector<std::string> args;
        args.reserve(stmt.args.size());
        for (const BcArgVal &arg : stmt.args) {
            if (arg.kind == BcArgVal::Kind::Text) {
                args.push_back(arg.text);
            } else if (arg.kind == BcArgVal::Kind::Number) {
                args.push_back(BcFormatNumber(arg.number));
            } else {
                Value v;
                if (evalArgValue(arg, stmt.target, v))
                    args.push_back(v.string ? v.text : BcFormatNumber(v.number));
                else
                    args.push_back("0");
            }
        }
        return args;
    };

    struct Control {
        bool parentActive = true;
        bool active = true;
        bool branchTaken = false;
        bool isLoop = false;
        std::vector<uint8_t> loopExpr;
        std::string loopTarget;
        size_t loopStart = 0;
    };
    std::vector<Control> control;
    auto isActive = [&]() {
        for (const Control &frame : control) {
            if (!frame.active)
                return false;
        }
        return true;
    };

    size_t pc = 0;
    int guard = 0;
    while (pc < statements.size() && ++guard <= 200000) {
        const BcStmt &stmt = statements[pc++];
        if (stmt.kind == BcStmt::Kind::End)
            break;
        ++result.statements;
        if (stmt.kind == BcStmt::Kind::If) {
            const bool parent = isActive();
            bool condition = false;
            if (parent) {
                Value v;
                if (evalExpr(stmt.expr, stmt.target, v))
                    condition = v.truthy();
                else
                    ++result.unsupported;
            }
            control.push_back(Control{parent, parent && condition, parent && condition});
            continue;
        }
        if (stmt.kind == BcStmt::Kind::While) {
            const bool parent = isActive();
            bool condition = false;
            if (parent) {
                Value v;
                if (evalExpr(stmt.expr, stmt.target, v))
                    condition = v.truthy();
                else
                    ++result.unsupported;
            }
            Control frame;
            frame.parentActive = parent;
            frame.active = parent && condition;
            frame.isLoop = true;
            frame.loopExpr = stmt.expr;
            frame.loopTarget = stmt.target;
            frame.loopStart = pc;
            control.push_back(std::move(frame));
            continue;
        }
        if (stmt.kind == BcStmt::Kind::EndWhile) {
            if (control.empty() || !control.back().isLoop)
                continue;
            Control &frame = control.back();
            if (!frame.parentActive) {
                control.pop_back();
                continue;
            }
            bool condition = false;
            Value v;
            if (evalExpr(frame.loopExpr, frame.loopTarget, v))
                condition = v.truthy();
            else
                ++result.unsupported;
            if (condition) {
                pc = frame.loopStart;
            } else {
                control.pop_back();
            }
            continue;
        }
        if (stmt.kind == BcStmt::Kind::ElseIf) {
            if (control.empty())
                continue;
            Control &frame = control.back();
            if (!frame.parentActive || frame.branchTaken) {
                frame.active = false;
            } else {
                Value v;
                bool condition = false;
                if (evalExpr(stmt.expr, stmt.target, v))
                    condition = v.truthy();
                else
                    ++result.unsupported;
                frame.active = condition;
                if (condition)
                    frame.branchTaken = true;
            }
            continue;
        }
        if (stmt.kind == BcStmt::Kind::Else) {
            if (control.empty())
                continue;
            Control &frame = control.back();
            frame.active = frame.parentActive && !frame.branchTaken;
            frame.branchTaken = true;
            continue;
        }
        if (stmt.kind == BcStmt::Kind::EndIf) {
            if (!control.empty())
                control.pop_back();
            continue;
        }
        if (stmt.kind == BcStmt::Kind::Return) {
            if (isActive())
                break;
            continue;
        }
        if (!isActive())
            continue;
        if (stmt.kind == BcStmt::Kind::Set) {
            Value value;
            if (!evalExpr(stmt.expr, stmt.target, value)) {
                ++result.unsupported;
                continue;
            }
            const double assigned = value.asNumber();
            const BcVarRef &var = stmt.var;
            if (var.kind == BcVarRef::Kind::Member) {
                const std::string key = var.memberIndex < 0
                                            ? (Lower(var.name) + ".__unresolved_" + std::to_string(-var.memberIndex))
                                            : (Lower(var.name) + ".__m" + std::to_string(var.memberIndex));
                bool ok = false;
                if (var.memberIndex < 0) {
                    locals[key] = assigned;
                    ok = true;
                } else if (host.setRefLocalIndexed) {
                    ok = host.setRefLocalIndexed(var.name, var.memberIndex, var.memberFloat, assigned);
                }
                if (ok) {
                    result.locals[key] = assigned;
                } else {
                    ++result.unsupported;
                }
                continue;
            }
            if (var.kind == BcVarRef::Kind::Local) {
                const std::string name = var.index < 0 ? "__unresolved_" + std::to_string(-var.index)
                                                       : BcLocalName(record, var.index, var.isFloat, var.isLong);
                locals[name] = assigned;
                result.locals[name] = assigned;
                continue;
            }
            const std::string varName = Lower(var.name);
            const auto existing = locals.find(varName);
            if (existing != locals.end()) {
                existing->second = assigned;
                result.locals[varName] = assigned;
            } else if (host.setGlobal && host.setGlobal(varName, assigned)) {
                result.locals[varName] = assigned;
            } else {
                locals[varName] = assigned;
                result.locals[varName] = assigned;
            }
            continue;
        }
        if (stmt.kind != BcStmt::Kind::Cmd)
            continue;
        const std::vector<std::string> args = buildArgs(stmt);
        DispatchMwCommand(host, stmt.target, stmt.command, args, result);
    }
    result.locals = std::move(locals);
    result.ok = result.error.empty();
    return result;
}

MwScriptResult MwScript::Execute(const std::string &source, MwScriptHost &host,
                                 const std::map<std::string, double> *initialLocals)
{
    MwScriptResult result;
    std::map<std::string, double> locals;
    if (initialLocals != nullptr)
        locals = *initialLocals;
    struct Control {
        bool parentActive = true;
        bool branchTaken = false;
        bool active = true;
        bool isLoop = false;
        std::string condition;
        size_t loopStart = 0;
        int iterations = 0;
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

    std::vector<std::string> lines;
    for (size_t splitPos = 0; splitPos <= source.size();) {
        size_t end = splitPos;
        while (end < source.size() && source[end] != '\n' && source[end] != '\r')
            ++end;
        lines.push_back(Trim(StripComment(source.substr(splitPos, end - splitPos))));
        if (end >= source.size())
            break;
        splitPos = end + 1;
        if (source[end] == '\r' && splitPos < source.size() && source[splitPos] == '\n')
            ++splitPos;
    }
    size_t pc = 0;
    int lineGuard = 0;
    while (pc < lines.size() && ++lineGuard <= 200000) {
        std::string line = lines[pc++];
        // Old CS/Tribunal/Bloodmoon sources encode indentation as leading dots (".if", "..command").
        while (!line.empty() && (line.front() == '.' || line.front() == ' ' || line.front() == '\t'))
            line.erase(line.begin());
        if (line.empty())
            continue;
        ++result.statements;

        // Target->Command forms like Player->AddItem, "Ref"->Enable/Disable/Unlock.
        // Control/assignment lines keep their arrows for expression targets (Player->GetJournalIndex).
        std::string target;
        size_t firstWordEnd = 0;
        while (firstWordEnd < line.size() && !std::isspace(static_cast<unsigned char>(line[firstWordEnd])))
            ++firstWordEnd;
        const std::string firstWord = Lower(line.substr(0, firstWordEnd));
        const bool expressionLine =
            firstWord == "if" || firstWord == "elseif" || firstWord == "while" || firstWord == "set" ||
            firstWord == "short" || firstWord == "long" || firstWord == "float" || firstWord == "return";
        size_t arrow = expressionLine ? std::string::npos : line.find("->");
        if (arrow != std::string::npos) {
            target = StripQuotes(Trim(line.substr(0, arrow)));
            line = Trim(line.substr(arrow + 2));
        }
        if (line.empty())
            continue;

        size_t cmdEnd = 0;
        while (cmdEnd < line.size() && !std::isspace(static_cast<unsigned char>(line[cmdEnd])))
            ++cmdEnd;
        std::string command = Lower(line.substr(0, cmdEnd));
        while (!command.empty() && command.back() == ',')
            command.pop_back();
        const std::string rest = Trim(line.substr(cmdEnd));

        if (command == "begin" || command == "end") {
            continue;
        }
        if (command == "return") {
            if (isActive()) {
                control.clear();
                break;
            }
            continue;
        }
        if (command == "while") {
            const bool parent = isActive();
            const bool condition = parent && evalCondition(rest);
            Control frame;
            frame.parentActive = parent;
            frame.active = condition;
            frame.isLoop = true;
            frame.condition = rest;
            frame.loopStart = pc;
            frame.iterations = 1;
            control.push_back(std::move(frame));
            continue;
        }
        if (command == "endwhile") {
            if (control.empty() || !control.back().isLoop) {
                if (result.error.empty())
                    result.error = "endwhile without while";
                continue;
            }
            Control frame = control.back();
            control.pop_back();
            if (!frame.parentActive)
                continue;
            if (frame.iterations >= 4096) {
                if (result.error.empty())
                    result.error = "while loop iteration limit exceeded";
                continue;
            }
            if (evalCondition(frame.condition)) {
                ++frame.iterations;
                frame.active = true;
                const size_t loopStart = frame.loopStart;
                control.push_back(std::move(frame));
                pc = loopStart;
            }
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
                const std::string lowerName = Lower(name);
                if (equal != std::string::npos) {
                    Value value;
                    std::string evalError;
                    if (EvalExpr(decl.substr(equal + 1), host, locals, value, evalError))
                        initial = value.asNumber();
                } else if (const auto existing = locals.find(lowerName); existing != locals.end()) {
                    initial = existing->second; // preserve persistent locals across script ticks
                }
                locals[lowerName] = initial;
                result.locals[lowerName] = initial;
            }
            continue;
        }
        if (command == "set") {
            if (!isActive())
                continue;
            size_t p = 0;
            const size_t n = rest.size();
            auto skipSpaces = [&]() {
                while (p < n && std::isspace(static_cast<unsigned char>(rest[p])))
                    ++p;
            };
            skipSpaces();
            std::string lhs;
            if (p < n && (rest[p] == '"' || rest[p] == '\'')) {
                const char quote = rest[p++];
                const size_t q = rest.find(quote, p);
                if (q == std::string::npos) {
                    result.error = "unterminated quoted variable in set";
                    continue;
                }
                lhs = rest.substr(p, q - p);
                p = q + 1;
            } else {
                const size_t begin = p;
                while (p < n && !std::isspace(static_cast<unsigned char>(rest[p])) && rest[p] != '.' &&
                       rest[p] != ',' && rest[p] != '=')
                    ++p;
                lhs = rest.substr(begin, p - begin);
            }
            std::string member;
            if (p < n && rest[p] == '.') {
                ++p;
                const size_t begin = p;
                while (p < n && !std::isspace(static_cast<unsigned char>(rest[p])) && rest[p] != ',')
                    ++p;
                member = rest.substr(begin, p - begin);
            }
            skipSpaces();
            if (p < n && rest[p] == ',') {
                ++p;
                skipSpaces();
            }
            if (p < n && rest[p] == '=') {
                ++p;
                skipSpaces();
            } else if (p + 2 <= n && Lower(rest.substr(p, 2)) == "to" &&
                       (p + 2 == n || std::isspace(static_cast<unsigned char>(rest[p + 2])) ||
                        rest[p + 2] == ',' || rest[p + 2] == '=')) {
                p += 2;
                skipSpaces();
                if (p < n && rest[p] == ',') {
                    ++p;
                    skipSpaces();
                }
                if (p < n && rest[p] == '=') {
                    ++p;
                    skipSpaces();
                }
            } else {
                result.error = "expected 'to' or '=' in set";
                ++result.unsupported;
                continue;
            }
            const std::string exprText = Trim(rest.substr(p));
            if (lhs.empty() || exprText.empty()) {
                ++result.unsupported;
                continue;
            }
            Value value;
            std::string evalError;
            if (!EvalExpr(exprText, host, locals, value, evalError)) {
                if (result.error.empty())
                    result.error = evalError;
                ++result.unsupported;
                continue;
            }
            const double assigned = value.asNumber();
            if (!member.empty()) {
                if (host.setRefLocal && host.setRefLocal(lhs, member, assigned)) {
                    result.locals[Lower(lhs) + "." + Lower(member)] = assigned;
                    continue;
                }
                ++result.unsupported;
                continue;
            }
            const std::string varName = Lower(lhs);
            const auto existing = locals.find(varName);
            if (existing != locals.end()) {
                existing->second = assigned;
                result.locals[varName] = assigned;
            } else if (host.setGlobal && host.setGlobal(varName, assigned)) {
                result.locals[varName] = assigned;
            } else {
                locals[varName] = assigned;
                result.locals[varName] = assigned;
            }
            continue;
        }
        if (command == "if") {
            const bool parent = isActive();
            const bool condition = parent && evalCondition(rest);
            control.push_back(Control{parent, condition, parent && condition});
            continue;
        }
        if (command == "elseif") {
            if (control.empty())
                continue; // vanilla scripts contain stray elseif/else/endif lines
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
            if (control.empty())
                continue;
            Control &frame = control.back();
            frame.active = frame.parentActive && !frame.branchTaken;
            frame.branchTaken = true;
            continue;
        }
        if (command == "endif") {
            if (!control.empty())
                control.pop_back();
            continue;
        }
        if (!isActive())
            continue;

        if (command == "getjournalindex" || command == "getitemcount" || command == "menumode" ||
            (command != "onactivate" && command != "pcexpelled" && IsKnownFunction(command))) {
            Value ignored;
            std::string evalError;
            const std::string exprLine = target.empty() ? line : (target + "->" + line);
            EvalExpr(exprLine, host, locals, ignored, evalError);
            continue;
        }
        const std::vector<Arg> args = ParseArgs(rest);
        std::vector<std::string> values;
        if (command == "addtopic" || command == "messagebox" || command == "playsound") {
            if (!args.empty())
                values.push_back(JoinArgs(args, 0));
        } else {
            values.reserve(args.size());
            for (size_t i = 0; i < args.size(); ++i) {
                const Arg &arg = args[i];
                if (!arg.quoted && !arg.numeric && CommandExpectsNumericArg(command, i)) {
                    const std::string lowerVar = Lower(arg.value);
                    double v = 0.0;
                    if (const auto it = locals.find(lowerVar); it != locals.end()) {
                        values.push_back(BcFormatNumber(it->second));
                        continue;
                    }
                    if (host.getGlobal && host.getGlobal(lowerVar, v)) {
                        values.push_back(BcFormatNumber(v));
                        continue;
                    }
                }
                values.push_back(arg.value);
            }
        }
        DispatchMwCommand(host, target, command, values, result);
    }
    if (!control.empty() && result.error.empty())
        result.error = "unterminated if block";
    result.locals = locals;
    result.ok = result.error.empty();
    return result;
}

} // namespace openck
