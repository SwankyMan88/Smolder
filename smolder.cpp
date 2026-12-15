// smolder.cpp - the Smolder compiler, in one file.
//
// Turns a Smolder source file (.smd) into a Windows x86-64 .exe.
// The everyday build writes the machine code and the .exe file itself:
// no C backend, no linker, nothing to install. The speed build
// (smolder --speed) hands LLVM IR to clang instead, for the finished game.
//
// Build:  build.bat, or g++ -std=c++20 -O2 -static -Wl,--stack,536870912 -o smolder.exe smolder.cpp
//         (the big stack is for very deeply nested programs)
// Use:    smolder hello.smd            writes hello.exe
//         smolder run hello.smd        writes hello.exe and runs it
//
// Stages: tokenizer -> parser -> checker -> code generator -> PE writer.
// Small file in, small fire out.
//
// AST nodes are never freed: the compiler runs once and exits, and
// Windows sweeps up after it.
//
// House rules for this file are in STYLE.md.

// Bump these two for a release: smolder --version prints them.
#define VERSION "1.2.0"
#define UPDATED "2026-12-15"
#define HOLDER "SwankyMan88"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <tuple>
#include <windows.h>
#include <string>
#include <vector>
#include <process.h>

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;

// ---------------------------------------------------------------
// Errors
// ---------------------------------------------------------------

// Source files: 0 is the built-in library, 1 the program, then imports.
static std::vector<std::string> fileNames;

struct Pos
{
    int line = 1;
    int col = 1;
    int file = 1;
};

static std::string fileName(int f)
{
    return f >= 0 && f < (int)fileNames.size() ? fileNames[f] : "?";
}

// Print "file:line:col: error: msg" and stop.
[[noreturn]] static void fail(Pos p, const std::string& msg)
{
    fprintf(stderr, "%s:%d:%d: error: %s\n",
            fileName(p.file).c_str(), p.line, p.col, msg.c_str());
    exit(1);
}

static std::string lineOf(Pos p) { return std::to_string(p.line); }

// ---------------------------------------------------------------
// Tokenizer
// ---------------------------------------------------------------

enum Tok
{
    T_EOF, T_NEWLINE, T_IDENT, T_INT, T_FLOAT, T_STR,

    // keywords
    T_FN, T_VAR, T_STRUCT, T_ENUM, T_IF, T_ELSE, T_WHILE, T_FOR, T_IN,
    T_RETURN, T_BREAK, T_CONTINUE, T_DEFER, T_MATCH, T_IMPORT, T_EXTERN,
    T_TRUE, T_FALSE, T_NIL,

    // punctuation
    T_LPAREN, T_RPAREN, T_LBRACE, T_RBRACE, T_LBRACK, T_RBRACK,
    T_COMMA, T_DOT, T_DOTDOT, T_DOTDOTEQ, T_COLON, T_COLON2,
    T_ASSIGN, T_EQ, T_NE, T_LT, T_LE, T_GT, T_GE,
    T_PLUS, T_MINUS, T_STAR, T_SLASH, T_PERCENT,
    T_PLUS_EQ, T_MINUS_EQ, T_STAR_EQ, T_SLASH_EQ,
    T_ARROW, T_FAT_ARROW, T_CARET, T_NOT, T_AND, T_OR,
    // bits: & | ~ << >>, and their x= forms (and %=)
    T_AMP, T_PIPE, T_TILDE, T_SHL, T_SHR,
    T_AMP_EQ, T_PIPE_EQ, T_TILDE_EQ, T_SHL_EQ, T_SHR_EQ, T_PERCENT_EQ,
    T_DOLLAR,  // $ (not used)
    T_CONST, T_LET, T_DECL,  // const, let, :=
};

struct Spelling
{
    const char* s;
    Tok k;
};

static const Spelling keywords[] = {
    {"fn", T_FN}, {"var", T_VAR}, {"struct", T_STRUCT}, {"enum", T_ENUM},
    {"if", T_IF}, {"else", T_ELSE}, {"while", T_WHILE}, {"for", T_FOR},
    {"in", T_IN}, {"return", T_RETURN}, {"break", T_BREAK},
    {"continue", T_CONTINUE}, {"defer", T_DEFER}, {"match", T_MATCH},
    {"import", T_IMPORT}, {"extern", T_EXTERN}, {"const", T_CONST}, {"let", T_LET},
    {"true", T_TRUE}, {"false", T_FALSE}, {"nil", T_NIL},
};

// Longest first, so "..=" wins over ".." and ".".
static const Spelling puncts[] = {
    {"..=", T_DOTDOTEQ}, {"<<=", T_SHL_EQ}, {">>=", T_SHR_EQ},
    {"::", T_COLON2}, {":=", T_DECL}, {"..", T_DOTDOT}, {"->", T_ARROW}, {"=>", T_FAT_ARROW},
    {"==", T_EQ}, {"!=", T_NE}, {"<=", T_LE}, {">=", T_GE},
    {"+=", T_PLUS_EQ}, {"-=", T_MINUS_EQ}, {"*=", T_STAR_EQ},
    {"/=", T_SLASH_EQ}, {"%=", T_PERCENT_EQ}, {"&=", T_AMP_EQ},
    {"|=", T_PIPE_EQ}, {"~=", T_TILDE_EQ}, {"&&", T_AND}, {"||", T_OR},
    {"<<", T_SHL}, {">>", T_SHR}, {"&", T_AMP}, {"|", T_PIPE}, {"~", T_TILDE}, {"$", T_DOLLAR},
    {"(", T_LPAREN}, {")", T_RPAREN}, {"{", T_LBRACE}, {"}", T_RBRACE},
    {"[", T_LBRACK}, {"]", T_RBRACK}, {",", T_COMMA}, {".", T_DOT},
    {":", T_COLON}, {"=", T_ASSIGN}, {"<", T_LT}, {">", T_GT},
    {"+", T_PLUS}, {"-", T_MINUS}, {"*", T_STAR}, {"/", T_SLASH},
    {"%", T_PERCENT}, {"^", T_CARET}, {"!", T_NOT},
};

struct Token
{
    Tok kind;
    std::string text;
    Pos pos;
};

// How a token kind is shown in error messages.
static std::string show(Tok k)
{
    for (auto& x : keywords)
        if (x.k == k) return std::string("'") + x.s + "'";
    for (auto& x : puncts)
        if (x.k == k) return std::string("'") + x.s + "'";
    return "?";
}

static std::string show(const Token& t)
{
    switch (t.kind)
    {
    case T_EOF: return "end of file";
    case T_NEWLINE: return "end of line";
    case T_IDENT: return "'" + t.text + "'";
    case T_INT:
    case T_FLOAT: return "number " + t.text;
    case T_STR: return "a string";
    default: return show(t.kind);
    }
}

static bool isAlpha(char c)
{
    return isalpha((unsigned char)c) || c == '_';
}

static bool isDigit(char c)
{
    return isdigit((unsigned char)c);
}

struct Lexer
{
    const std::string& s;
    size_t i = 0;
    Pos pos;
    // Open brackets, innermost last. New lines are ignored when the
    // innermost one is ( or [, but count again inside { }.
    std::vector<Tok> nest;
    std::vector<Token> out;

    Lexer(const std::string& src, Pos start = Pos{}) : s(src), pos(start) {}

    char peek(size_t k = 0) const
    {
        return i + k < s.size() ? s[i + k] : 0;
    }

    char next()
    {
        char c = s[i++];
        if (c == '\n')
        {
            pos.line++;
            pos.col = 1;
        }
        else
        {
            pos.col++;
        }
        return c;
    }

    void add(Tok k, Pos p, const std::string& text = "")
    {
        out.push_back({k, text, p});
    }

    // True if the last token means the statement goes on to the next line.
    bool continues() const
    {
        if (out.empty()) return true;
        switch (out.back().kind)
        {
        case T_NEWLINE: case T_LPAREN: case T_LBRACK: case T_LBRACE:
        case T_COMMA: case T_DOT: case T_COLON: case T_COLON2:
        case T_ASSIGN: case T_EQ: case T_NE: case T_LT: case T_LE:
        case T_GT: case T_GE: case T_PLUS: case T_MINUS: case T_STAR:
        case T_SLASH: case T_PERCENT: case T_PLUS_EQ: case T_MINUS_EQ:
        case T_STAR_EQ: case T_SLASH_EQ: case T_ARROW: case T_FAT_ARROW:
        case T_NOT: case T_AND: case T_OR: case T_DOTDOT: case T_DOTDOTEQ:
        case T_AMP: case T_PIPE: case T_TILDE: case T_SHL: case T_SHR:
        case T_AMP_EQ: case T_PIPE_EQ: case T_TILDE_EQ: case T_SHL_EQ:
        case T_SHR_EQ: case T_PERCENT_EQ: case T_DECL:
            return true;
        default:
            return false;
        }
    }

    void newline(Pos p)
    {
        if (!nest.empty() && nest.back() != T_LBRACE) return;
        if (continues()) return;
        add(T_NEWLINE, p);
    }

    void digits(std::string& t)
    {
        while (isDigit(peek()) || peek() == '_')
        {
            char d = next();
            if (d != '_') t += d;
        }
    }

    void number(Pos p)
    {
        std::string t;
        Tok k = T_INT;
        if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X'))
        {
            next();
            next();
            t = "0x";
            while (isxdigit((unsigned char)peek()) || peek() == '_')
            {
                char d = next();
                if (d != '_') t += d;
            }
            if (t.size() == 2) fail(p, "expected hex digits after 0x");
        }
        else if (peek() == '0' && (peek(1) == 'b' || peek(1) == 'B'))
        {
            next();
            next();
            t = "0b";
            while (peek() == '0' || peek() == '1' || peek() == '_')
            {
                char d = next();
                if (d != '_') t += d;
            }
            if (t.size() == 2) fail(p, "expected 0s and 1s after 0b");
            if (isDigit(peek())) fail(pos, "only 0 and 1 can follow 0b");
        }
        else
        {
            digits(t);
            if (peek() == '.' && isDigit(peek(1)))
            {
                k = T_FLOAT;
                t += next();
                digits(t);
            }
            // 1.5e3, 2e-4
            bool sign = peek(1) == '+' || peek(1) == '-';
            if ((peek() == 'e' || peek() == 'E') && isDigit(peek(sign ? 2 : 1)))
            {
                k = T_FLOAT;
                t += next();
                if (sign) t += next();
                digits(t);
            }
        }
        if (isAlpha(peek())) fail(pos, "unexpected letter after number");
        add(k, p, t);
    }

    // A string literal. Text inside {...} is kept as written (it is
    // parsed later), and may hold strings of its own.
    void string(Pos p)
    {
        next();  // opening quote
        std::string t;
        int braces = 0;
        while (true)
        {
            if (i >= s.size() || peek() == '\n') fail(p, "string is not closed");
            char c = next();

            if (braces > 0)
            {
                t += c;
                if (c == '{') braces++;
                if (c == '}') braces--;
                if (c == '"') innerString(p, t);
                continue;
            }

            if (c == '"') break;
            if (c == '{' && peek() == '{')
            {
                t += c;
                t += next();
                continue;
            }
            if (c == '{') braces++;
            if (c != '\\')
            {
                t += c;
                continue;
            }
            Pos ep = pos;
            if (i >= s.size()) fail(p, "string is not closed");
            char e = next();
            switch (e)
            {
            case 'n': t += '\n'; break;
            case 't': t += '\t'; break;
            case 'r': t += '\r'; break;
            case '0': t += '\0'; break;
            case 'e': t += '\x1b'; break;  // escape, for terminal codes
            case '\\': t += '\\'; break;
            case '"': t += '"'; break;
            default: fail(ep, std::string("unknown escape '\\") + e + "'");
            }
        }
        add(T_STR, p, t);
    }

    // 'a' is the number of the character a (97), as an int.
    void charLit(Pos p)
    {
        next();  // opening quote
        if (i >= s.size() || peek() == '\n') fail(p, "character is not closed");
        int v = (unsigned char)next();
        if (v == '\\')
        {
            char e = next();
            switch (e)
            {
            case 'n': v = '\n'; break;
            case 't': v = '\t'; break;
            case 'r': v = '\r'; break;
            case '0': v = 0; break;
            case 'e': v = 27; break;
            case '\\': v = '\\'; break;
            case '\'': v = '\''; break;
            default: fail(p, std::string("unknown escape '\\") + e + "'");
            }
        }
        else if (v >= 0x80)
        {
            fail(p, "a character in ' ' must be one plain (ASCII) character");
        }
        if (peek() != '\'') fail(p, "a character in ' ' must be one character; use \" \" for text");
        next();
        add(T_INT, p, std::to_string(v));
    }

    // Copy a string inside {...} as written, up to its closing quote.
    void innerString(Pos p, std::string& t)
    {
        while (true)
        {
            if (i >= s.size() || peek() == '\n') fail(p, "string is not closed");
            char c = next();
            t += c;
            if (c == '"') return;
            if (c == '\\' && i < s.size()) t += next();
        }
    }

    void run()
    {
        // Skip a UTF-8 byte order mark.
        if (s.compare(0, 3, "\xEF\xBB\xBF") == 0) i = 3;

        while (i < s.size())
        {
            Pos p = pos;
            char c = peek();

            if (c == '\n')
            {
                next();
                newline(p);
            }
            else if (c == ' ' || c == '\t' || c == '\r')
            {
                next();
            }
            else if (c == '/' && peek(1) == '/')
            {
                while (i < s.size() && peek() != '\n') next();
            }
            else if (c == '/' && peek(1) == '*')
            {
                next();
                next();
                while (!(peek() == '*' && peek(1) == '/'))
                {
                    if (i >= s.size()) fail(p, "comment is not closed");
                    next();
                }
                next();
                next();
            }
            else if (isAlpha(c))
            {
                size_t a = i;
                while (isAlpha(peek()) || isDigit(peek())) next();
                std::string w = s.substr(a, i - a);
                Tok k = T_IDENT;
                for (auto& x : keywords)
                    if (w == x.s) k = x.k;
                add(k, p, w);
            }
            else if (isDigit(c))
            {
                number(p);
            }
            else if (c == '"')
            {
                string(p);
            }
            else if (c == '\'')
            {
                charLit(p);
            }
            else
            {
                punct(p);
            }
        }
        if (!out.empty() && out.back().kind != T_NEWLINE) add(T_NEWLINE, pos);
        add(T_EOF, pos);
    }

    void punct(Pos p)
    {
        for (auto& x : puncts)
        {
            size_t n = strlen(x.s);
            if (s.compare(i, n, x.s) != 0) continue;
            for (size_t j = 0; j < n; j++) next();
            if (x.k == T_LPAREN || x.k == T_LBRACK || x.k == T_LBRACE) nest.push_back(x.k);
            if ((x.k == T_RPAREN || x.k == T_RBRACK || x.k == T_RBRACE) && !nest.empty())
                nest.pop_back();
            add(x.k, p);
            return;
        }
        if (peek() == ';')
        {
            // for (i = 0; i < n; i++) from C or JavaScript
            size_t k = out.size();
            while (k > 0 && out[k - 1].pos.line == p.line) k--;
            bool isFor = k < out.size() && (out[k].kind == T_FOR || out[k].text == "for");
            if (isFor && k + 1 < out.size() && out[k + 1].kind == T_LPAREN)
                fail(p, "a for loop is written 'for i in 0..10 { }' or 'for x in list { }'");
            fail(p, "Smolder does not use ';' - end the line instead");
        }
        fail(p, std::string("unexpected character '") + peek() + "'");
    }
};

// ---------------------------------------------------------------
// Types
// ---------------------------------------------------------------

// K_CFN: a C function's address, called the Windows x64 way (extern fn).
enum Kind { K_VOID, K_INT, K_BOOL, K_STR, K_STRUCT, K_ENUM, K_PTR, K_LIST, K_ARRAY, K_FLOAT, K_FN, K_CFN };

struct Fn;
struct StructDecl;
struct EnumDecl;

struct TypeInfo
{
    Kind kind;
    std::string name;
    int slots;                          // 8-byte slots a value takes
    StructDecl* st = nullptr;           // K_STRUCT
    EnumDecl* en = nullptr;             // K_ENUM
    TypeInfo* elem = nullptr;           // K_PTR, K_LIST, K_ARRAY: the inner type
    int64_t count = 0;                  // K_ARRAY: number of elements
    TypeInfo* ptr = nullptr;            // pointer to this type, once made
    TypeInfo* list = nullptr;           // list of this type, once made
    std::map<int64_t, TypeInfo*> arrays;  // arrays of this type, by size
    std::map<std::string, Fn*> methods; // functions declared as Type.name
    int bits = 64;                      // K_INT, K_FLOAT: i8 is 8, f32 is 32
    bool unsig = false;                 // K_INT: u8, u16, u32
    std::vector<TypeInfo*> params;      // K_FN, K_CFN: parameter types (as Smolder sees them)
    TypeInfo* ret = nullptr;            // K_FN, K_CFN: result type
    std::vector<int> cks;               // K_CFN: each parameter's C type (CKind)
    int retCk = 0;                      // K_CFN: the result's C type
    TypeInfo* key = nullptr;            // a map: the key type (elem is the value type)

    TypeInfo(Kind k, const std::string& n, int s, int b = 64, bool u = false)
        : kind(k), name(n), slots(s), bits(b), unsig(u) {}
};

using Type = TypeInfo*;

static TypeInfo voidInfo(K_VOID, "nothing", 0);
static TypeInfo intInfo(K_INT, "int", 1);
static TypeInfo boolInfo(K_BOOL, "bool", 1);
static TypeInfo strInfo(K_STR, "str", 2);  // pointer and length
static TypeInfo f64Info(K_FLOAT, "f64", 1);

// Small numbers. Each still takes a whole slot (8 bytes), but every
// result is cut to its size, so a u8 goes 255 + 1 = 0. An f32 is kept
// as an f64 rounded to f32 after each step, which gives exactly the
// f32 answer.
static TypeInfo i8Info(K_INT, "i8", 1, 8), i16Info(K_INT, "i16", 1, 16), i32Info(K_INT, "i32", 1, 32);
static TypeInfo u8Info(K_INT, "u8", 1, 8, true), u16Info(K_INT, "u16", 1, 16, true),
    u32Info(K_INT, "u32", 1, 32, true);
static TypeInfo f32Info(K_FLOAT, "f32", 1, 32);

static Type const TY_NONE = nullptr;
static Type const TY_VOID = &voidInfo;
static Type const TY_INT = &intInfo;
static Type const TY_BOOL = &boolInfo;
static Type const TY_STR = &strInfo;
static Type const TY_F64 = &f64Info;
static Type const TY_F32 = &f32Info;

// Number types by name; i64 is another name for int.
static Type numType(const std::string& n)
{
    static const std::pair<const char*, Type> names[] = {
        {"int", &intInfo}, {"i64", &intInfo}, {"f64", &f64Info}, {"f32", &f32Info},
        {"i8", &i8Info}, {"i16", &i16Info}, {"i32", &i32Info},
        {"u8", &u8Info}, {"u16", &u16Info}, {"u32", &u32Info},
    };
    for (auto& x : names)
        if (n == x.first) return x.second;
    return TY_NONE;
}

static bool isInt(Type t) { return t && t->kind == K_INT; }
static bool isFloat(Type t) { return t && t->kind == K_FLOAT; }
static bool isNum(Type t) { return isInt(t) || isFloat(t); }
static bool isSmall(Type t) { return t && t->kind == K_INT && t->bits < 64; }

// List items of bool, u8 and i8 take 1 byte (variables and fields still
// take a whole slot). A []bool of 20 million items is 20 MB, not 160.
static bool packed(Type t)
{
    return t && (t->kind == K_BOOL || (t->kind == K_INT && t->bits == 8));
}

// In a list or a map, f32 items take 4 bytes, as C's floats do, so a
// []f32 is half the memory and loops over it use twice as many lanes.
// A pointer to an f32 (^f32) points at 4 bytes too.
static bool narrow(Type t) { return packed(t) || t == TY_F32; }
static int itemSize(Type t) { return packed(t) ? 1 : t == TY_F32 ? 4 : 8 * t->slots; }

// Does n fit in the int type t?
static bool fits(Type t, int64_t n)
{
    if (t->bits == 64) return true;
    if (t->unsig) return n >= 0 && n < ((int64_t)1 << t->bits);
    int64_t half = (int64_t)1 << (t->bits - 1);
    return n >= -half && n < half;
}

// n cut to the size of the int type t, as the program does at run time.
static int64_t wrap(Type t, int64_t n)
{
    switch (t->bits)
    {
    case 8: return t->unsig ? (int64_t)(uint8_t)n : (int64_t)(int8_t)n;
    case 16: return t->unsig ? (int64_t)(uint16_t)n : (int64_t)(int16_t)n;
    case 32: return t->unsig ? (int64_t)(uint32_t)n : (int64_t)(int32_t)n;
    default: return n;
    }
}

// An f64 is kept as its 64 bits, in the same places an int would be.
static int64_t f64Bits(double d)
{
    int64_t b;
    memcpy(&b, &d, 8);
    return b;
}

static double bitsF64(int64_t b)
{
    double d;
    memcpy(&d, &b, 8);
    return d;
}

static std::string typeName(Type t) { return t ? t->name : "?"; }

static int slots(Type t) { return t->slots; }

// Fits in one register.
static bool isScalar(Type t)
{
    return t && (t->kind == K_INT || t->kind == K_BOOL || t->kind == K_ENUM ||
                 t->kind == K_PTR || t->kind == K_LIST || t->kind == K_FLOAT || t->kind == K_FN ||
                 t->kind == K_CFN);
}

// Kept in memory and copied as a block of slots: structs and arrays.
static bool isBlock(Type t)
{
    return t && (t->kind == K_STRUCT || t->kind == K_ARRAY);
}

static Type ptrTo(Type t)
{
    if (!t->ptr)
    {
        t->ptr = new TypeInfo(K_PTR, "^" + t->name, 1);
        t->ptr->elem = t;
    }
    return t->ptr;
}

// A list is one slot: a pointer to its header {data, length, capacity}.
static Type listOf(Type t)
{
    if (!t->list)
    {
        t->list = new TypeInfo(K_LIST, "[]" + t->name, 1);
        t->list->elem = t;
    }
    return t->list;
}

// An array is its elements, one after another. The element type's size
// must be known (structs laid out) before this is called.
static Type arrayOf(Type t, int64_t n)
{
    Type& a = t->arrays[n];
    if (!a)
    {
        a = new TypeInfo(K_ARRAY, "[" + std::to_string(n) + "]" + t->name,
                         (int)(n * t->slots));
        a->elem = t;
        a->count = n;
    }
    return a;
}

// C types, for extern functions and extern structs. In Smolder code a
// C integer is an int, a C float or double is an f64, and a C bool is
// a bool; values are changed on the way in and out.
enum CKind
{
    CK_NONE,  // a Smolder value (or an extern struct)
    CK_U8, CK_I8, CK_U16, CK_I16, CK_U32, CK_I32, CK_I64, CK_U64,
    CK_F32, CK_F64, CK_BOOL,
    CK_STR    // const char*: a str, made 0-terminated on the way in
};

static int cSize(int ck)
{
    switch (ck)
    {
    case CK_U8: case CK_I8: case CK_BOOL: return 1;
    case CK_U16: case CK_I16: return 2;
    case CK_U32: case CK_I32: case CK_F32: return 4;
    default: return 8;
    }
}

static bool cFloat(int ck) { return ck == CK_F32 || ck == CK_F64; }

// ---------------------------------------------------------------
// Syntax tree
// ---------------------------------------------------------------

// A type as written in the source, resolved by the checker.
struct Expr;

struct TypeExpr
{
    std::string name;
    std::string qual;            // math.Vec2: "math"
    Pos pos;
    bool ptr = false;            // ^Name
    bool list = false;           // []T
    Expr* count = nullptr;       // [N]T: the N
    TypeExpr* elem = nullptr;    // T in []T and [N]T
    std::vector<TypeExpr*> tuple;  // (A, B): several return values
    bool fn = false;               // fn(A, B) -> R: a function value
    bool cfn = false;              // extern fn(A, B) -> R: a C function's address
    std::vector<TypeExpr*> params;
    TypeExpr* ret = nullptr;
    TypeExpr* key = nullptr;       // map[K]V: K (and elem is V)
    bool generic = false;          // T in fn<T>(...): any type
};

struct Stmt;

struct Var
{
    std::string name;
    Pos pos;
    TypeExpr* texpr = nullptr;  // parameters: the written type
    Type type = TY_NONE;
    bool mut = true;   // false for loop variables
    bool isConst = false;  // const x = ... inside a function: cannot be set again
    bool packed = false;    // a for loop's item of a 1-byte list (see packed())
    bool addrTaken = false;  // &x is used, so x must stay in memory
    bool ref = false;  // holds the address of the value (for x in list)
    // for x in a list: where the list and the index are kept, and the
    // item size. x's address is worked out from them at each use, since
    // the list's items move when it grows.
    int listAt = 0, listIdx = 0, itemBytes = 0;
    bool sure = false; // a pointer that is never nil (a method's self)
    int reg = -1;      // the CPU register it lives in, or -1 for memory
    int xreg = -1;     // a decimal kept in xmm8..xmm15 instead, or -1
    int ck = CK_NONE;  // extern function parameters: the C type
    int addr = 0;      // offset from rbp (or in the globals), set by the code generator

    // Global variables
    bool global = false;
    bool prelude = false;    // part of the built-in library
    Stmt* decl = nullptr;    // the 'var' statement
    int order = 0;           // position among the globals
    int state = 0;           // checker: 0 not done, 1 working on it, 2 done
};

struct Expr;

struct Const
{
    std::string name;
    Pos pos;
    Expr* init = nullptr;
    int state = 0;  // checker: 0 not done, 1 working on it, 2 done
    Type type = TY_NONE;
    int64_t num = 0;    // int, bool or enum value
    std::string text;   // str value
};

struct Field
{
    std::string name;
    Pos pos;
    TypeExpr* texpr = nullptr;
    Expr* init = nullptr;    // default value, if any
    Type type = TY_NONE;
    int off = 0;             // byte offset in the struct
    int ck = CK_NONE;        // extern struct: the field's C type
    bool hasDef = false;    // the default, worked out while compiling
    int64_t num = 0;
    std::string text;
    // A default written as a struct literal (pos = Vec2{ x = 1.0 }): the
    // struct's own defaults, then these fields set over them, each at
    // its offset inside this field.
    struct Sub;
    std::vector<Sub> subs;
};

struct Field::Sub
{
    int off = 0;
    Field value;  // its type, and the default (hasDef, num, text)
};

struct StructDecl
{
    std::string name;
    Pos pos;
    std::vector<Field*> fields;
    Type type = TY_NONE;
    int state = 0;  // layout: 0 not done, 1 working on it, 2 done
    bool cLayout = false;  // extern struct: laid out like C
    int cBytes = 0;        // its size and alignment in C
    int cAlign = 1;
    bool tuple = false;     // several values, like (int, str): fields "0", "1", ...
    bool map = false;       // map[K]V: lists of keys, values and hash slots
    EnumDecl* tagged = nullptr;  // an enum with values (see EnumDecl)
};

static bool isTagged(Type t)
{
    return t && t->kind == K_STRUCT && t->st->tagged;
}

static bool isTuple(Type t)
{
    return t && t->kind == K_STRUCT && t->st->tuple;
}

// A map is a struct of three lists, so copies share the same entries,
// like lists do: (keys) []K, (vals) []V, and (slots) []int, the hash
// table (each slot holds an entry's index + 1, or 0 if empty).
static bool isMap(Type t)
{
    return t && t->kind == K_STRUCT && t->st->map;
}

enum { MAP_KEYS, MAP_VALS, MAP_SLOTS };

struct EnumDecl
{
    std::string name;
    Pos pos;
    std::vector<std::string> items;
    std::vector<Pos> itemPos;
    Type type = TY_NONE;
    // Members with values, like Circle(radius: f64). Then the enum is a
    // struct: a (tag) of the plain enum type, then each member's values,
    // all starting at the same place (only one member's are used).
    bool hasData = false;
    std::vector<std::vector<Field*>> data;  // per member; names like "Circle.radius"
    Type tagged = TY_NONE;                  // that struct type
};

static bool isTagged(Type t);

enum ExprKind
{
    E_INT, E_FLOAT, E_BOOL, E_STR, E_INTERP, E_NAME, E_CALL, E_UNARY, E_BINARY,
    E_FIELD,      // a.b
    E_DOTNAME,    // .Name, an enum member whose enum comes from context
    E_STRUCTLIT,  // Name{ a = 1 }
    E_ENUMVAL,    // an enum member, once the checker knows which
    E_INDEX,      // a[i]
    E_LIST,       // [a, b, c]
    E_LEN,        // x.len, once the checker knows x has a length
    E_DEREF,      // p^: the value a pointer points to
    E_NIL,        // nil, until the checker knows which pointer type
    E_IF,         // if c { a } else { b }: lhs = c, rhs = a, args[0] = b
    E_TUPLE,      // a, b: several values, until the checker makes it a struct literal
    E_FNREF,      // a function used as a value: fn
    E_MAPAT,      // m[k]: lhs = m, rhs = k; fn finds (num 0) or makes (num 1) the entry
    E_MATCH,      // match x { p => a }: lhs = x, args = values, pats = patterns per arm
    E_ADDR,       // &x: the address of a variable, field or list item
    E_CALLBACK,   // a Smolder fn handed to C: fn is the function, type the extern fn type
    E_RETYPE      // T(x) for an extern fn type T: lhs's value, as a T
};

struct Expr
{
    ExprKind kind;
    Pos pos;
    Tok op = T_EOF;           // E_UNARY, E_BINARY
    int64_t num = 0;          // E_INT, E_BOOL, E_ENUMVAL; E_FLOAT: the f64's bits
    std::string text;         // E_STR bytes; a name for the others
    Expr* lhs = nullptr;      // operand, left side, callee, or a.b's a
    Expr* rhs = nullptr;      // E_BINARY right side, E_INDEX index
    std::vector<Expr*> args;  // call arguments, string parts, field values
    std::vector<std::string> names;  // E_STRUCTLIT field names
    std::vector<Pos> namePos;
    std::string qual;         // E_STRUCTLIT math.Vec2{...}: "math"
    std::vector<std::vector<Expr*>> pats;  // E_MATCH: each arm's patterns (none: else)
    int scope = -1;           // E_NAME math.x: look x up in this file

    // Set by the checker.
    Type type = TY_NONE;
    Var* var = nullptr;            // E_NAME that is a variable
    Const* con = nullptr;          // E_NAME that is a constant
    Field* field = nullptr;        // E_FIELD
    std::vector<Field*> fields;    // E_STRUCTLIT, matching args
    Fn* fn = nullptr;              // E_CALL: the function called
    Expr* self = nullptr;          // E_CALL of a method: the value before '.'
    int selfMode = 0;             // bit 1: pass a pointer, bit 2: self is a pointer
    int listOp = 0;               // E_CALL of a list method (LOP_...)
};

// List methods: list.add(x) and so on.
enum { LOP_NONE, LOP_ADD, LOP_INSERT, LOP_REMOVE, LOP_POP, LOP_CLEAR, LOP_SLICE,
       LOP_MAPDEL, LOP_MAPCLEAR };

enum StmtKind
{
    S_EXPR, S_VAR, S_ASSIGN, S_IF, S_WHILE, S_FOR, S_MATCH,
    S_RETURN, S_BREAK, S_CONTINUE, S_DEFER
};

struct Stmt;

struct Arm
{
    Pos pos;
    bool other = false;            // the 'else' arm
    std::vector<Expr*> pats;
    std::vector<int64_t> vals;     // pattern values, set by the checker
    std::vector<std::string> texts;  // pattern values of a match on str
    std::vector<Stmt*> body;
};

struct Stmt
{
    StmtKind kind;
    Pos pos;
    Expr* e = nullptr;          // value, condition, subject, or range start
    Expr* e2 = nullptr;         // S_ASSIGN target, S_FOR range end
    Var* var = nullptr;         // S_VAR, S_FOR
    Var* var2 = nullptr;        // S_FOR over a list: the index (for x, i in ...)
    bool each = false;          // S_FOR over a list or array, not a range
    TypeExpr* texpr = nullptr;  // S_VAR: the written type, if any
    bool incl = false;          // S_FOR: ..= includes the end
    bool tail = false;          // last value of a function: its result
    int unpack = 0;             // S_VAR of var a, b = ...: how many names
    std::string label;          // outer: for ...: the loop's name; break outer: the target
    std::vector<Stmt*> body;    // S_IF then-part, S_WHILE, S_FOR, S_DEFER
    std::vector<Stmt*> els;     // S_IF else-part
    std::vector<Arm> arms;      // S_MATCH
};

struct Fn
{
    std::string name;            // "heal", or "Player.heal" for a method
    std::string ownerName;      // "Player" for a method
    Pos pos;
    std::vector<Var*> params;
    TypeExpr* retExpr = nullptr;
    Type owner = TY_NONE;
    Type retWritten = TY_NONE;  // from '-> T', if written
    Type ret = TY_NONE;          // set by the checker
    std::vector<Stmt*> body;
    int state = 0;   // checker: 0 not done, 1 working on it, 2 done
    int label = -1;  // set by the code generator
    bool prelude = false;      // part of the built-in library
    // A fn written inline: the variables around it, and the ones it uses
    // (outer variable, its copy inside). The copies are made when the fn
    // value is made, and kept in its record: {code, copies...}.
    bool lambda = false;
    std::vector<Var*> outer;
    std::vector<std::pair<Var*, Var*>> captures;
    Fn* parent = nullptr;  // the function it is written in
    // Generic functions (fn<T>(list: []T)): the type names, in
    // order, and a copy made for each set of types it is called with.
    std::vector<std::string> tparams;
    std::map<std::vector<TypeInfo*>, Fn*> copies;
    std::map<std::string, TypeInfo*> binds;  // in a copy: T -> int, ...
    std::vector<Fn*> calls;    // functions this one calls

    // extern "dll" fn: a function in a DLL, called the Windows way.
    bool ext = false;
    std::string dll, sym;
    int retCk = CK_NONE;
};

// name :: import "path"
struct ImportDecl
{
    std::string alias;
    std::string path;
    Pos pos;
    int target = -1;  // the file it names
};

// Name :: extern fn(...) -> T: a name for a C function type.
struct CTypeDecl
{
    std::string name;
    Pos pos;
    TypeExpr* te = nullptr;
    Type type = TY_NONE;
    int state = 0;  // checker: 0 not done, 1 working on it, 2 done
};

struct Module
{
    std::vector<ImportDecl> imports;
    std::vector<CTypeDecl*> ctypes;
    std::vector<Fn*> fns;
    std::vector<Const*> consts;
    std::vector<StructDecl*> structs;
    std::vector<EnumDecl*> enums;
    std::vector<Stmt*> globals;  // top-level 'var' statements, in order
};

// ---------------------------------------------------------------
// Parser
// ---------------------------------------------------------------

struct Parser
{
    // How deep the blocks and expressions are right now. Past DEEP the
    // program is almost surely a mistake, so say so instead of running
    // the compiler out of stack.
    int depth = 0;
    static constexpr int DEEP = 1000;
    struct Deeper
    {
        int& d;
        Deeper(int& depth, Pos pos) : d(depth)
        {
            if (++d > DEEP) fail(pos, "this is nested too deeply (more than 1000 levels)");
        }
        ~Deeper() { d--; }
    };

    std::vector<Token>& t;
    size_t i = 0;
    bool noLit = false;  // in an if/while/for/match head: '{' starts the block

    Parser(std::vector<Token>& toks) : t(toks) {}

    Token& cur() { return t[i]; }
    bool at(Tok k) { return t[i].kind == k; }

    Token& take()
    {
        Token& x = t[i];
        if (x.kind != T_EOF) i++;
        return x;
    }

    bool accept(Tok k)
    {
        if (!at(k)) return false;
        take();
        return true;
    }

    Token& expect(Tok k, const std::string& what)
    {
        if (!at(k)) fail(cur().pos, "expected " + what + ", found " + show(cur()) + tokHint(i, k));
        return take();
    }

    // A hint for a token that was not expected (at index at), for the
    // habits of other languages. want: the token that was expected, if
    // one was.
    std::string tokHint(size_t at, Tok want = T_EOF)
    {
        const Token& k = t[at];
        Tok before = at > 0 ? t[at - 1].kind : T_EOF;
        if (k.kind == T_ASSIGN && before == T_EQ) return "; Smolder has no '===': '==' already compares exactly";
        if (k.kind == T_ASSIGN && before == T_NE) return "; Smolder has no '!==': '!=' already compares exactly";
        if (k.kind == T_ASSIGN && want == T_LBRACE) return "; to compare, write '=='";
        if (k.kind == T_PLUS && before == T_PLUS) return "; Smolder has no '++': write 'x += 1'";
        if (k.kind == T_MINUS && before == T_MINUS) return "; Smolder has no '--': write 'x -= 1'";
        if (k.kind == T_IDENT && k.text == "elif") return "; write 'else if'";
        if (k.kind == T_IDENT && before == T_IDENT && t[at - 1].text == "function")
            return "; a function is written 'name :: fn(a: int) -> int { ... }'";
        return "";
    }

    void skipLines()
    {
        while (at(T_NEWLINE)) take();
    }

    // A statement must end at a new line or just before a '}'.
    void endLine()
    {
        if (at(T_RBRACE)) return;
        expect(T_NEWLINE, "end of line");
    }

    // Items in { } are split by ',' or new lines.
    void endItem(const char* what)
    {
        if (accept(T_COMMA) || at(T_RBRACE))
        {
            skipLines();
            return;
        }
        expect(T_NEWLINE, std::string("',' or a new line between ") + what);
        skipLines();
    }

    // The head of if/while/for/match, where '{' starts the block.
    Expr* parseHead()
    {
        bool old = noLit;
        noLit = true;
        Expr* e = parseExpr();
        noLit = old;
        return e;
    }

    // An expression inside ( ) or { }, where struct literals are fine.
    Expr* parseInner()
    {
        bool old = noLit;
        noLit = false;
        Expr* e = parseExpr();
        noLit = old;
        return e;
    }

    // Add the declarations of one file to m. prelude: the file is the
    // built-in library.
    Module* mod = nullptr;       // where functions written inline go
    bool inPrelude = false;

    void parse(Module& m, bool prelude)
    {
        mod = &m;
        inPrelude = prelude;
        skipLines();
        while (!at(T_EOF))
        {
            if (at(T_CONST))
            {
                // const NAME = value: the same as NAME :: value
                take();
                Const* c = new Const;
                Token& n = expect(T_IDENT, "a name after 'const'");
                c->name = n.text;
                c->pos = n.pos;
                expect(T_ASSIGN, "'=' after the constant's name");
                c->init = parseExpr();
                m.consts.push_back(c);
                endLine();
                skipLines();
                continue;
            }
            if (at(T_IDENT) && t[i + 1].kind == T_DECL) t[i + 1].kind = T_ASSIGN;  // score := 0 is var score = 0
            if (at(T_VAR) || at(T_LET) || (at(T_IDENT) && t[i + 1].kind == T_ASSIGN))
            {
                Stmt* s = new Stmt;
                s->pos = cur().pos;
                if (!at(T_IDENT)) take();
                parseVar(s);
                if (!pending.empty()) fail(s->pos, "global variables are declared one at a time");
                s->var->global = true;
                s->var->prelude = prelude;
                m.globals.push_back(s);
                endLine();
                skipLines();
                continue;
            }
            if (at(T_VAR))
            {
                Stmt* s = new Stmt;
                s->pos = take().pos;
                parseVar(s);
                if (!pending.empty()) fail(s->pos, "global variables are declared one at a time");
                s->var->global = true;
                s->var->prelude = prelude;
                m.globals.push_back(s);
                endLine();
                skipLines();
                continue;
            }
            Token& name = expect(T_IDENT, "a declaration like 'main :: fn() { }'");
            std::string owner;
            std::string full = name.text;
            if (accept(T_DOT))
            {
                owner = name.text;
                full += "." + expect(T_IDENT, "a function name after '.'").text;
            }
            expect(T_COLON2, "'::' after '" + full + "'");

            if (at(T_FN))
            {
                Fn* f = parseFn(name);
                f->name = full;
                f->ownerName = owner;
                f->prelude = prelude;
                m.fns.push_back(f);
            }
            else if (!owner.empty())
            {
                fail(cur().pos, "only functions can be declared on a type");
            }
            else if (at(T_STRUCT))
            {
                m.structs.push_back(parseStruct(name));
            }
            else if (at(T_ENUM))
            {
                m.enums.push_back(parseEnum(name));
            }
            else if (at(T_IMPORT))
            {
                take();
                ImportDecl im;
                im.alias = name.text;
                im.pos = name.pos;
                im.path = expect(T_STR, "a file name in quotes, like import \"math\"").text;
                m.imports.push_back(im);
            }
            else if (at(T_EXTERN) && t[i + 1].kind == T_FN)
            {
                // name :: extern fn(...) -> T: a C function type
                CTypeDecl* d = new CTypeDecl;
                d->name = name.text;
                d->pos = name.pos;
                d->te = parseType();
                m.ctypes.push_back(d);
            }
            else if (at(T_EXTERN))
            {
                take();
                if (at(T_STRUCT))
                {
                    // name :: extern struct { ... }: laid out like C
                    StructDecl* sd = parseStruct(name);
                    sd->cLayout = true;
                    m.structs.push_back(sd);
                }
                else
                {
                    // name :: extern "file.dll" ["Symbol"] fn(...) -> T
                    Fn* f = new Fn;
                    f->ext = true;
                    f->dll = expect(T_STR, "a DLL name in quotes, like extern \"user32.dll\"").text;
                    f->sym = name.text;
                    if (at(T_STR)) f->sym = take().text;
                    if (!at(T_FN)) fail(cur().pos, "expected 'fn' or 'struct' after extern");
                    parseSig(f);
                    f->pos = name.pos;
                    f->name = name.text;
                    f->prelude = prelude;
                    m.fns.push_back(f);
                }
            }
            else
            {
                Const* c = new Const;
                c->name = name.text;
                c->pos = name.pos;
                c->init = parseExpr();
                m.consts.push_back(c);
            }
            endLine();
            skipLines();
        }
    }

    TypeExpr* parseType()
    {
        TypeExpr* te = new TypeExpr;
        te->pos = cur().pos;
        if (at(T_EXTERN) && t[i + 1].kind == T_FN)
        {
            take();
            te->cfn = true;
        }
        if (accept(T_FN))
        {
            // fn(int, str) -> bool, or extern fn(n: i32, p: ^u8) -> u32
            te->fn = true;
            expect(T_LPAREN, "'(' after fn");
            while (!at(T_RPAREN))
            {
                // A C function type may name its parameters, as C does.
                if (te->cfn && at(T_IDENT) && t[i + 1].kind == T_COLON)
                {
                    take();
                    take();
                }
                te->params.push_back(parseType());
                if (!accept(T_COMMA)) break;
            }
            expect(T_RPAREN, "')'");
            if (accept(T_ARROW)) te->ret = parseType();
            return te;
        }
        if (accept(T_LBRACK))
        {
            if (accept(T_RBRACK))
            {
                te->list = true;
            }
            else
            {
                te->count = parseInner();
                expect(T_RBRACK, "']' after the array size");
            }
            te->elem = parseType();
            return te;
        }
        if (at(T_IDENT) && cur().text == "map" && t[i + 1].kind == T_LBRACK)
        {
            // map[K]V
            take();
            take();
            te->key = parseType();
            expect(T_RBRACK, "']' after the key type");
            te->elem = parseType();
            return te;
        }
        te->ptr = accept(T_CARET);
        te->name = expect(T_IDENT, "a type").text;
        if (accept(T_DOT))
        {
            te->qual = te->name;
            te->name = expect(T_IDENT, "a type name after '" + te->qual + ".'").text;
        }
        return te;
    }

    Fn* parseFn(Token& name)
    {
        Fn* f = new Fn;
        f->pos = name.pos;
        parseSig(f);
        f->body = parseBlock();
        return f;
    }

    // Mark the uses of the type names in fn<T, U> in a parameter's type.
    static void typeParams(TypeExpr* te, const std::vector<std::string>& names)
    {
        if (!te) return;
        if (te->qual.empty() && std::find(names.begin(), names.end(), te->name) != names.end())
            te->generic = true;
        typeParams(te->elem, names);
        typeParams(te->key, names);
        typeParams(te->ret, names);
        for (TypeExpr* x : te->params) typeParams(x, names);
    }

    // fn<T>(a: T, ...) -> R
    void parseSig(Fn* f)
    {
        expect(T_FN, "'fn'");
        if (accept(T_LT))
        {
            // fn<T, U>: works for any types T and U
            do
            {
                Token& n = expect(T_IDENT, "a type name, like T");
                if (numType(n.text) || n.text == "str" || n.text == "bool")
                    fail(n.pos, "'" + n.text + "' is already a type; use a new name, like T");
                f->tparams.push_back(n.text);
            } while (accept(T_COMMA));
            expect(T_GT, "'>' after the type names");
        }
        expect(T_LPAREN, "'('");
        while (!at(T_RPAREN))
        {
            Token& pn = expect(T_IDENT, "a parameter name");
            if (!at(T_COLON))
            {
                fail(cur().pos, "parameter '" + pn.text + "' needs a type, like '" +
                                pn.text + ": int'");
            }
            take();
            Var* v = new Var;
            v->name = pn.text;
            v->pos = pn.pos;
            v->texpr = parseType();
            typeParams(v->texpr, f->tparams);
            f->params.push_back(v);
            if (!accept(T_COMMA)) break;
        }
        expect(T_RPAREN, "')'");
        if (accept(T_ARROW))
        {
            if (at(T_LPAREN))
            {
                // -> (int, str): several values
                TypeExpr* te = new TypeExpr;
                te->pos = take().pos;
                do
                {
                    te->tuple.push_back(parseType());
                } while (accept(T_COMMA));
                expect(T_RPAREN, "')' after the return types");
                if (te->tuple.size() < 2) fail(te->pos, "write one return type without ( )");
                f->retExpr = te;
            }
            else
            {
                f->retExpr = parseType();
            }
        }
    }

    StructDecl* parseStruct(Token& name)
    {
        StructDecl* s = new StructDecl;
        s->name = name.text;
        s->pos = name.pos;
        take();  // struct
        expect(T_LBRACE, "'{' after 'struct'");
        skipLines();
        while (!at(T_RBRACE))
        {
            Token& n = expect(T_IDENT, "a field name");
            Field* f = new Field;
            f->name = n.text;
            f->pos = n.pos;
            if (accept(T_COLON)) f->texpr = parseType();
            if (accept(T_ASSIGN)) f->init = parseInner();
            if (!f->texpr && !f->init)
            {
                fail(n.pos, "field '" + n.text + "' needs a type or a default, like '" +
                            n.text + " = 0'");
            }
            s->fields.push_back(f);
            endItem("fields");
        }
        take();
        return s;
    }

    EnumDecl* parseEnum(Token& name)
    {
        EnumDecl* en = new EnumDecl;
        en->name = name.text;
        en->pos = name.pos;
        take();  // enum
        expect(T_LBRACE, "'{' after 'enum'");
        skipLines();
        while (!at(T_RBRACE))
        {
            Token& n = expect(T_IDENT, "an enum member name");
            if (at(T_ASSIGN)) fail(cur().pos, "enum members with set values are not supported yet");
            en->items.push_back(n.text);
            en->itemPos.push_back(n.pos);
            // Circle(radius: f64): a member that carries values
            std::vector<Field*> data;
            if (accept(T_LPAREN))
            {
                while (!at(T_RPAREN))
                {
                    Field* f = new Field;
                    Token& fn = expect(T_IDENT, "a name for the value, like radius: f64");
                    f->name = n.text + "." + fn.text;
                    f->pos = fn.pos;
                    expect(T_COLON, "':' and a type after '" + fn.text + "'");
                    f->texpr = parseType();
                    data.push_back(f);
                    if (!accept(T_COMMA)) break;
                }
                expect(T_RPAREN, "')'");
                en->hasData = true;
            }
            en->data.push_back(data);
            endItem("enum members");
        }
        take();
        return en;
    }

    std::vector<Stmt*> parseBlock()
    {
        Deeper deeper(depth, t[i].pos);
        std::vector<Stmt*> list;
        Pos open = expect(T_LBRACE, "'{'").pos;
        skipLines();
        while (!at(T_RBRACE))
        {
            if (at(T_EOF)) fail(open, "this '{' is never closed");
            addStmt(list);
            endLine();
            skipLines();
        }
        take();
        return list;
    }

    Stmt* parseStmt()
    {
        Stmt* s = new Stmt;
        s->pos = cur().pos;

        // outer: for ... { }  names a loop for 'break outer'.
        if (at(T_IDENT) && t[i + 1].kind == T_COLON &&
            (t[i + 2].kind == T_FOR || t[i + 2].kind == T_WHILE))
        {
            std::string label = take().text;
            take();
            Stmt* loop = parseStmt();
            loop->label = label;
            return loop;
        }

        // x := 1 and a, b := f() are var x = 1 and var a, b = f().
        if (declAhead())
        {
            size_t j = i;
            while (t[j].kind != T_DECL) j++;
            t[j].kind = T_ASSIGN;
            parseVar(s);
            return s;
        }

        switch (cur().kind)
        {
        case T_VAR:
        case T_LET:
            take();
            parseVar(s);
            return s;
        case T_CONST:
        {
            // Inside a function: a variable that cannot be set again.
            take();
            parseVar(s);
            if (!s->e) fail(s->pos, "a const needs a value, like 'const max = 10'");
            if (s->unpack)
            {
                for (Stmt* p : pending) p->var->isConst = true;
            }
            else
            {
                s->var->isConst = true;
            }
            return s;
        }
        case T_IF:
            take();
            parseIf(s);
            return s;
        case T_WHILE:
            take();
            s->kind = S_WHILE;
            s->e = parseHead();
            s->body = parseBlock();
            return s;
        case T_FOR:
            take();
            parseFor(s);
            return s;
        case T_MATCH:
            take();
            parseMatch(s);
            return s;
        case T_BREAK:
            take();
            s->kind = S_BREAK;
            if (at(T_IDENT)) s->label = take().text;
            return s;
        case T_CONTINUE:
            take();
            s->kind = S_CONTINUE;
            if (at(T_IDENT)) s->label = take().text;
            return s;
        case T_RETURN:
            take();
            s->kind = S_RETURN;
            if (!at(T_NEWLINE) && !at(T_RBRACE)) s->e = parseValues();
            return s;
        case T_DEFER:
        {
            take();
            s->kind = S_DEFER;
            if (at(T_LBRACE)) s->body = parseBlock();
            else addStmt(s->body);
            return s;
        }
        default:
            break;
        }

        Expr* e = parseExpr();
        if (at(T_COMMA))
        {
            // a, b = b, a or x, y = f(): set several at once.
            std::vector<Expr*> targets = {e};
            while (accept(T_COMMA)) targets.push_back(parseExpr());
            if (!at(T_ASSIGN))
                fail(cur().pos, "expected '=' after the names; to give several values, write 'return a, b'");
            take();
            Expr* v = parseValues();
            Var* tmp = unpackInto(s, v, targets.size());
            for (size_t k = 0; k < targets.size(); k++)
            {
                Expr* x = targets[k];
                if (x->kind == E_NAME && x->text == "_") continue;
                Stmt* a = new Stmt;
                a->kind = S_ASSIGN;
                a->pos = x->pos;
                a->e2 = x;
                a->e = valueOf(tmp, k, x->pos);
                pending.push_back(a);
            }
            return s;
        }
        Tok op = cur().kind;
        Tok bop = assignOp(op);
        if (op == T_ASSIGN || bop != T_EOF)
        {
            Pos opos = take().pos;
            Expr* v = parseExpr();
            // x += v becomes x = x + v
            if (op != T_ASSIGN) v = binary(bop, e, v, opos);
            s->kind = S_ASSIGN;
            s->e2 = e;
            s->e = v;
            return s;
        }
        s->kind = S_EXPR;
        s->e = e;
        return s;
    }

    void parseVar(Stmt* s)
    {
        Token& n = expect(T_IDENT, "a variable name");
        if (at(T_COMMA))
        {
            // var a, b = f(): one variable for each value.
            std::vector<Token> names = {n};
            while (accept(T_COMMA)) names.push_back(expect(T_IDENT, "a variable name"));
            if (at(T_COLON))
                fail(cur().pos, "types cannot be written here; they come from the values");
            expect(T_ASSIGN, "'=' and the values");
            Expr* v = parseValues();
            Var* tmp = unpackInto(s, v, names.size());
            for (size_t k = 0; k < names.size(); k++)
            {
                if (names[k].text == "_") continue;
                Stmt* d = new Stmt;
                d->kind = S_VAR;
                d->pos = names[k].pos;
                d->var = new Var;
                d->var->name = names[k].text;
                d->var->pos = names[k].pos;
                d->e = valueOf(tmp, k, names[k].pos);
                pending.push_back(d);
            }
            return;
        }
        s->kind = S_VAR;
        s->var = new Var;
        s->var->name = n.text;
        s->var->pos = n.pos;
        if (accept(T_COLON)) s->texpr = parseType();
        if (accept(T_ASSIGN)) s->e = parseValues();
    }

    // Is this 'name :=' or 'a, b :='?
    bool declAhead()
    {
        size_t j = i;
        if (t[j].kind != T_IDENT) return false;
        j++;
        while (t[j].kind == T_COMMA && t[j + 1].kind == T_IDENT) j += 2;
        return t[j].kind == T_DECL;
    }

    // Statements made by parseStmt beyond the one it returns.
    std::vector<Stmt*> pending;
    int tmpCount = 0;

    void addStmt(std::vector<Stmt*>& list)
    {
        list.push_back(parseStmt());
        for (Stmt* p : pending) list.push_back(p);
        pending.clear();
    }

    // a, b, c: one value, or several (for return and var a, b = ...).
    Expr* parseValues()
    {
        Expr* e = parseExpr();
        if (!at(T_COMMA)) return e;
        Expr* t = new Expr;
        t->kind = E_TUPLE;
        t->pos = e->pos;
        t->args.push_back(e);
        while (accept(T_COMMA)) t->args.push_back(parseExpr());
        return t;
    }

    // Make s a hidden variable holding the n values of v.
    Var* unpackInto(Stmt* s, Expr* v, size_t n)
    {
        s->kind = S_VAR;
        s->var = new Var;
        s->var->name = "(values " + std::to_string(++tmpCount) + ")";  // cannot be typed
        s->var->pos = s->pos;
        s->e = v;
        s->unpack = (int)n;
        return s->var;
    }

    // Value number k of the hidden variable.
    static Expr* valueOf(Var* tmp, size_t k, Pos p)
    {
        Expr* name = new Expr;
        name->kind = E_NAME;
        name->pos = p;
        name->text = tmp->name;
        Expr* f = new Expr;
        f->kind = E_FIELD;
        f->pos = p;
        f->lhs = name;
        f->text = std::to_string(k);
        return f;
    }

    void parseIf(Stmt* s)
    {
        s->kind = S_IF;
        s->e = parseHead();
        s->body = parseBlock();

        // 'else' may be on the same line as '}' or the next one, but
        // 'else =>' starts the next arm of a match.
        size_t j = i;
        while (t[j].kind == T_NEWLINE) j++;
        if (t[j].kind != T_ELSE || t[j + 1].kind == T_FAT_ARROW) return;
        i = j;
        take();
        if (at(T_IF))
        {
            Stmt* in = new Stmt;
            in->pos = take().pos;
            parseIf(in);
            s->els.push_back(in);
        }
        else
        {
            s->els = parseBlock();
        }
    }

    // for i in 0..10, for x in list, for x, i in list
    void parseFor(Stmt* s)
    {
        if (at(T_LPAREN))
            fail(cur().pos, "a for loop is written 'for i in 0..10 { }' or 'for x in list { }', with no ( )");
        Token& n = expect(T_IDENT, "a loop variable name");
        s->kind = S_FOR;
        s->var = new Var;
        s->var->name = n.text;
        s->var->pos = n.pos;
        if (accept(T_COMMA))
        {
            Token& n2 = expect(T_IDENT, "a name for the index");
            s->var2 = new Var;
            s->var2->name = n2.text;
            s->var2->pos = n2.pos;
        }
        expect(T_IN, "'in'");
        s->e = parseHead();
        if (accept(T_DOTDOTEQ))
        {
            s->incl = true;
        }
        else if (!accept(T_DOTDOT))
        {
            s->each = true;
        }
        if (s->var2 && !s->each)
            fail(s->var2->pos, "a range loop has no separate index; use 'for i in a..b'");
        if (!s->each) s->e2 = parseHead();
        s->body = parseBlock();
    }

    // match x {
    //     .A, .B => one statement
    //     .C => { a block }
    //     else => ...
    // }
    void parseMatch(Stmt* s)
    {
        s->kind = S_MATCH;
        s->e = parseHead();
        expect(T_LBRACE, "'{' after the match value");
        skipLines();
        while (!at(T_RBRACE))
        {
            if (at(T_EOF)) fail(s->pos, "this match is never closed with '}'");
            Arm arm;
            arm.pos = cur().pos;
            if (accept(T_ELSE))
            {
                arm.other = true;
            }
            else
            {
                do
                {
                    arm.pats.push_back(parseExpr());
                } while (accept(T_COMMA));
            }
            expect(T_FAT_ARROW, "'=>'");
            if (at(T_LBRACE)) arm.body = parseBlock();
            else addStmt(arm.body);
            s->arms.push_back(arm);
            endLine();
            skipLines();
        }
        take();
    }

    // The operator in x op= v, or T_EOF if op is not one of these.
    static Tok assignOp(Tok op)
    {
        switch (op)
        {
        case T_PLUS_EQ: return T_PLUS;
        case T_MINUS_EQ: return T_MINUS;
        case T_STAR_EQ: return T_STAR;
        case T_SLASH_EQ: return T_SLASH;
        case T_PERCENT_EQ: return T_PERCENT;
        case T_AMP_EQ: return T_AMP;
        case T_PIPE_EQ: return T_PIPE;
        case T_TILDE_EQ: return T_TILDE;
        case T_SHL_EQ: return T_SHL;
        case T_SHR_EQ: return T_SHR;
        default: return T_EOF;
        }
    }

    // Binding strength of binary operators; 0 means not one. Like Go,
    // & and the shifts bind like *, and | and ~ like +, so
    // 'flags & MASK == 0' means '(flags & MASK) == 0'.
    static int prec(Tok k)
    {
        switch (k)
        {
        case T_OR: return 1;
        case T_AND: return 2;
        case T_EQ: case T_NE: case T_LT: case T_LE: case T_GT: case T_GE: return 3;
        case T_PLUS: case T_MINUS: case T_PIPE: case T_TILDE: return 4;
        case T_STAR: case T_SLASH: case T_PERCENT: case T_AMP: case T_SHL: case T_SHR: return 5;
        default: return 0;
        }
    }

    static Expr* binary(Tok op, Expr* l, Expr* r, Pos p)
    {
        Expr* e = new Expr;
        e->kind = E_BINARY;
        e->pos = p;
        e->op = op;
        e->lhs = l;
        e->rhs = r;
        return e;
    }

    Expr* parseExpr(int min = 1)
    {
        Expr* l = parseUnary();
        while (prec(cur().kind) >= min)
        {
            Tok op = cur().kind;
            int pr = prec(op);
            Pos p = take().pos;
            Expr* r = parseExpr(pr + 1);
            l = binary(op, l, r, p);
            if (pr == 3 && prec(cur().kind) == 3)
                fail(cur().pos, "comparisons cannot be chained; join them with &&");
        }
        return l;
    }

    Expr* parseUnary()
    {
        Deeper deeper(depth, t[i].pos);
        if (at(T_AMP))
        {
            // &x: a pointer to x
            Token& k = take();
            Expr* e = new Expr;
            e->kind = E_ADDR;
            e->pos = k.pos;
            e->lhs = parseUnary();
            return e;
        }
        if (at(T_MINUS) || at(T_NOT) || at(T_TILDE))
        {
            Token& k = take();
            Expr* e = new Expr;
            e->kind = E_UNARY;
            e->pos = k.pos;
            e->op = k.kind;
            e->lhs = parseUnary();
            return e;
        }
        return parsePostfix();
    }

    Expr* parsePostfix()
    {
        Expr* e = parsePrimary();
        while (true)
        {
            if (at(T_LPAREN))
            {
                take();
                Expr* c = new Expr;
                c->kind = E_CALL;
                c->pos = e->pos;
                c->lhs = e;
                while (!at(T_RPAREN))
                {
                    c->args.push_back(parseInner());
                    if (!accept(T_COMMA)) break;
                }
                expect(T_RPAREN, "')'");
                e = c;
            }
            else if (at(T_DOT))
            {
                take();
                Token& n = expect(T_IDENT, "a name after '.'");
                Expr* f = new Expr;
                f->kind = E_FIELD;
                f->pos = n.pos;
                f->lhs = e;
                f->text = n.text;
                e = f;
            } else if (at(T_LBRACE) && !noLit &&
                       (e->kind == E_NAME || (e->kind == E_FIELD && e->lhs->kind == E_NAME)))
            {
                e = parseStructLit(e);
            }
            else if (at(T_CARET))
            {
                Expr* d = new Expr;
                d->kind = E_DEREF;
                d->pos = take().pos;
                d->lhs = e;
                e = d;
            }
            else if (at(T_LBRACK))
            {
                Pos p = take().pos;
                Expr* x = new Expr;
                x->kind = E_INDEX;
                x->pos = p;
                x->lhs = e;
                x->rhs = parseInner();
                expect(T_RBRACK, "']'");
                e = x;
            }
            else
            {
                return e;
            }
        }
    }

    // Name{ a = 1, b = 2 }
    Expr* parseStructLit(Expr* name)
    {
        Expr* e = new Expr;
        e->kind = E_STRUCTLIT;
        e->pos = name->pos;
        e->text = name->text;
        if (name->kind == E_FIELD) e->qual = name->lhs->text;  // math.Vec2{...}
        take();  // {
        skipLines();
        while (!at(T_RBRACE))
        {
            Token& n = expect(T_IDENT, "a field name");
            expect(T_ASSIGN, "'=' after field '" + n.text + "'");
            e->names.push_back(n.text);
            e->namePos.push_back(n.pos);
            e->args.push_back(parseInner());
            endItem("fields");
        }
        take();
        return e;
    }

    Expr* parsePrimary()
    {
        Token& k = cur();
        Expr* e = new Expr;
        e->pos = k.pos;
        switch (k.kind)
        {
        case T_STR:
            take();
            return stringExpr(k);
        case T_INT:
            take();
            e->kind = E_INT;
            e->num = toInt(k);
            return e;
        case T_NIL:
            take();
            e->kind = E_NIL;
            return e;
        case T_TRUE:
        case T_FALSE:
            take();
            e->kind = E_BOOL;
            e->num = k.kind == T_TRUE;
            return e;
        case T_IDENT:
            take();
            e->kind = E_NAME;
            e->text = k.text;
            return e;
        case T_LBRACK:
        {
            // [a, b, c]
            take();
            e->kind = E_LIST;
            skipLines();
            while (!at(T_RBRACK))
            {
                e->args.push_back(parseInner());
                if (!accept(T_COMMA)) break;
                skipLines();
            }
            skipLines();
            expect(T_RBRACK, "']' to end the list");
            return e;
        }
        case T_DOT:
            take();
            e->kind = E_DOTNAME;
            e->text = expect(T_IDENT, "an enum member name after '.'").text;
            return e;
        case T_LPAREN:
        {
            take();
            Expr* in = parseInner();
            expect(T_RPAREN, "')'");
            return in;
        }
        case T_FLOAT:
            take();
            e->kind = E_FLOAT;
            e->num = f64Bits(strtod(k.text.c_str(), nullptr));
            return e;
        case T_IF:
            take();
            return parseIfExpr(e);
        case T_MATCH:
        {
            // match x { .A, .B => 1  else => 2 }: one value per arm
            take();
            e->kind = E_MATCH;
            e->lhs = parseHead();
            expect(T_LBRACE, "'{' after the match value");
            skipLines();
            while (!at(T_RBRACE))
            {
                std::vector<Expr*> ps;
                if (!accept(T_ELSE))
                {
                    do
                    {
                        ps.push_back(parseExpr());
                    } while (accept(T_COMMA));
                }
                expect(T_FAT_ARROW, "'=>'");
                e->pats.push_back(ps);
                e->args.push_back(parseInner());
                endItem("arms");
            }
            take();
            return e;
        }
        case T_FN:
        {
            // fn(x: int) { x * 2 }: a function written inline. It becomes
            // a hidden function of its own, used as a value.
            Fn* f = new Fn;
            f->pos = k.pos;
            parseSig(f);
            if (!f->tparams.empty()) fail(k.pos, "a fn written inline cannot have <T> types");
            f->body = parseBlock();
            f->name = "fn on line " + std::to_string(k.pos.line) + ":" + std::to_string(k.pos.col);
            f->prelude = inPrelude;
            f->lambda = true;
            mod->fns.push_back(f);
            e->kind = E_NAME;
            e->text = f->name;
            e->fn = f;  // found by this, not by name (copies of generic fns copy it)
            return e;
        }
        default:
            fail(k.pos, "expected a value, found " + show(k) + tokHint(&k - &t[0]));
        }
    }

    // if c { a } else { b }, used as a value. Each branch is one value;
    // 'else if' chains work, and 'else' is required.
    Expr* parseIfExpr(Expr* e)
    {
        e->kind = E_IF;
        e->lhs = parseHead();
        e->rhs = branchValue();
        size_t j = i;
        while (t[j].kind == T_NEWLINE) j++;
        if (t[j].kind != T_ELSE)
            fail(cur().pos, "an 'if' used as a value needs an 'else' (which value otherwise?)");
        i = j;
        take();
        if (at(T_IF))
        {
            Expr* in = new Expr;
            in->pos = take().pos;
            e->args.push_back(parseIfExpr(in));
        }
        else
        {
            e->args.push_back(branchValue());
        }
        return e;
    }

    // { value } of an if used as a value.
    Expr* branchValue()
    {
        expect(T_LBRACE, "'{'");
        skipLines();
        if (at(T_RBRACE)) fail(cur().pos, "this branch needs a value");
        Expr* v = parseInner();
        skipLines();
        if (!at(T_RBRACE))
            fail(cur().pos, "a branch of an 'if' used as a value holds one value; "
                            "use an if statement for more");
        take();
        return v;
    }

    static int64_t toInt(const Token& k)
    {
        const std::string& s = k.text;
        bool bin = s.size() > 2 && s[1] == 'b';
        bool hex = (s.size() > 2 && s[1] == 'x') || bin;  // 0x and 0b: all 64 bits
        u64 base = bin ? 2 : hex ? 16 : 10;
        u64 v = 0;
        for (size_t j = hex ? 2 : 0; j < s.size(); j++)
        {
            char c = (char)tolower((unsigned char)s[j]);
            u64 d = isDigit(c) ? (u64)(c - '0') : (u64)(c - 'a' + 10);
            if (v > (UINT64_MAX - d) / base) fail(k.pos, "number is too big");
            v = v * base + d;
        }
        if (!hex && v > (u64)INT64_MAX) fail(k.pos, "number is too big for int");
        return (int64_t)v;
    }

    // A string literal. "{x}" inside it inserts the value of x;
    // {{ and }} are plain braces.
    Expr* stringExpr(const Token& k)
    {
        const std::string& s = k.text;
        std::vector<Expr*> parts;
        std::string lit;

        for (size_t j = 0; j < s.size(); j++)
        {
            char c = s[j];
            if ((c == '{' || c == '}') && j + 1 < s.size() && s[j + 1] == c)
            {
                lit += c;
                j++;
                continue;
            }
            if (c == '}') fail(k.pos, "'}' in a string must be written as }}");
            if (c != '{')
            {
                lit += c;
                continue;
            }
            size_t close = findClose(s, j);
            if (close == std::string::npos)
                fail(k.pos, "'{' in a string is not closed (write {{ for a plain '{')");
            if (!lit.empty()) parts.push_back(strLit(lit, k.pos));
            lit.clear();

            // Column is exact unless an escape like \n comes earlier.
            Pos p = k.pos;
            p.col += 2 + (int)j;
            parts.push_back(subExpr(s.substr(j + 1, close - j - 1), p));
            j = close;
        }

        if (parts.empty()) return strLit(lit, k.pos);
        if (!lit.empty()) parts.push_back(strLit(lit, k.pos));
        Expr* e = new Expr;
        e->kind = E_INTERP;
        e->pos = k.pos;
        e->args = parts;
        return e;
    }

    // Find the '}' that closes the '{' at s[open], skipping nested
    // braces and strings.
    static size_t findClose(const std::string& s, size_t open)
    {
        int depth = 0;
        for (size_t j = open; j < s.size(); j++)
        {
            char c = s[j];
            if (c == '{') depth++;
            if (c == '}' && --depth == 0) return j;
            if (c == '"')
            {
                for (j++; j < s.size() && s[j] != '"'; j++)
                    if (s[j] == '\\') j++;
            }
        }
        return std::string::npos;
    }

    static Expr* strLit(const std::string& s, Pos p)
    {
        Expr* e = new Expr;
        e->kind = E_STR;
        e->pos = p;
        e->text = s;
        return e;
    }

    // Parse the expression inside {} in a string.
    Expr* subExpr(const std::string& src, Pos p)
    {
        Lexer lex(src, p);
        lex.run();
        Parser ps(lex.out);
        ps.mod = mod;  // a fn written inline in the string goes with the others
        ps.inPrelude = inPrelude;
        if (ps.at(T_NEWLINE) || ps.at(T_EOF)) fail(p, "empty {} in string");
        Expr* e = ps.parseExpr();
        if (!ps.at(T_NEWLINE) && !ps.at(T_EOF))
        {
            fail(ps.cur().pos, "expected '}' to end the value in the string, found " +
                               show(ps.cur()));
        }
        return e;
    }
};

// ---------------------------------------------------------------
// Type checker
// ---------------------------------------------------------------

// A pointer made with & to a list item points into the list's memory,
// and that memory moves when the list grows (or is cleared, or set to a
// new list). This walks a function in order and stops with an error
// when such a pointer is used after its list may have moved. A loop is
// walked twice, so a grow at its end counts against a use at its start.
//
// It follows pointers kept in variables and in their fields (h.p), and
// a list grown by a function it is handed to, or a global list grown by
// a function called. A pointer handed to another function is not
// followed into it.
struct Grows
{
    // Can calling g grow (or clear, or replace) what its k-th parameter
    // holds? Worked out once per function and parameter.
    std::map<std::pair<Fn*, int>, int> params;  // 1 working on it, 2 no, 3 yes
    std::map<Fn*, std::set<Var*>> globals;      // global lists g may grow
    std::set<Fn*> doing;

    static Var* root(Expr* e)
    {
        while (e && (e->kind == E_FIELD || e->kind == E_INDEX || e->kind == E_DEREF || e->kind == E_ADDR))
            e = e->lhs;
        return e && e->kind == E_NAME ? e->var : nullptr;
    }

    // For each argument of a call (the value before '.' first, for a
    // method), the parameter of e->fn it goes to.
    template <class F> static void eachArg(Expr* e, F f)
    {
        Fn* g = e->fn;
        int first = 0;
        if (e->self && e->listOp == LOP_NONE)
        {
            f(e->self, 0);
            first = 1;
        }
        for (size_t k = 0; k < e->args.size(); k++) f(e->args[k], first + (int)k);
        (void)g;
    }

    bool growsParam(Fn* g, int k)
    {
        if (!g || g->ext || k >= (int)g->params.size()) return false;
        auto key = std::make_pair(g, k);
        auto it = params.find(key);
        if (it != params.end()) return it->second == 3;  // 1: a loop of calls, so no
        params[key] = 1;
        Var* p = g->params[k];
        bool yes = false;
        for (Stmt* s : g->body) yes = yes || stmtGrows(s, [&](Var* v) { return v == p; });
        params[key] = yes ? 3 : 2;
        return yes;
    }

    std::set<Var*>& globalsOf(Fn* g)
    {
        auto it = globals.find(g);
        if (it != globals.end() || doing.count(g)) return globals[g];
        doing.insert(g);
        std::set<Var*> out;
        for (Stmt* s : g->body)
            stmtGrows(s, [&](Var* v) {
                if (v->global) out.insert(v);
                return false;
            });
        doing.erase(g);
        return globals[g] = out;
    }

    // Does any of this grow a list whose root variable is(v)? Calls are
    // followed (globals they grow are passed to is() too).
    template <class Is> bool exprGrows(Expr* e, Is is)
    {
        if (!e) return false;
        bool yes = exprGrows(e->self, is) || exprGrows(e->lhs, is) || exprGrows(e->rhs, is);
        for (Expr* x : e->args) yes = exprGrows(x, is) || yes;
        if (e->kind != E_CALL) return yes;
        if (e->listOp != LOP_NONE && e->listOp != LOP_SLICE)
        {
            Var* r = root(e->self);
            return (r && is(r)) || yes;
        }
        if (e->fn && !e->fn->ext)
        {
            eachArg(e, [&](Expr* x, int k) {
                Var* r = root(x);
                if (r && is(r) && growsParam(e->fn, k)) yes = true;
            });
            for (Var* gv : globalsOf(e->fn))
                if (is(gv)) yes = true;
        }
        return yes;
    }

    template <class Is> bool stmtGrows(Stmt* s, Is is)
    {
        bool yes = exprGrows(s->e, is) || exprGrows(s->e2, is);
        if (s->kind == S_ASSIGN && s->e2 && s->e2->kind == E_NAME && s->e2->var &&
            s->e2->var->type->kind == K_LIST && s->e2->var->global && is(s->e2->var))
            yes = true;  // a global list set to a new one
        for (Stmt* x : s->body) yes = stmtGrows(x, is) || yes;
        for (Stmt* x : s->els) yes = stmtGrows(x, is) || yes;
        for (Arm& arm : s->arms)
            for (Stmt* x : arm.body) yes = stmtGrows(x, is) || yes;
        return yes;
    }
};

struct ItemPtrs
{
    struct Made { Var* list; Pos at; int when; };
    struct Grew { Pos at; int when; };
    Grows& grows;
    std::map<std::string, Made> ptrs;  // where a pointer is kept -> the list it points into
    std::map<Var*, Grew> grew;         // list variable -> when it last moved
    int now = 0;

    // quiet: looking inside a called function; a stale use is noted in
    // found instead of being an error.
    bool quiet = false, found = false;
    Pos foundAt, grewAt;

    ItemPtrs(Grows& g) : grows(g) {}

    // Does g use its k-th parameter (a pointer into list) after list may
    // have grown? list is g's own list parameter, or a global list.
    bool usesStale(Fn* g, int k, Var* list, Pos* use, Pos* grow)
    {
        static std::map<std::tuple<Fn*, int, Var*>, int> memo;  // 1 working, 2 no, 3 yes
        static std::map<std::tuple<Fn*, int, Var*>, std::pair<Pos, Pos>> where;
        auto key = std::make_tuple(g, k, list);
        auto it = memo.find(key);
        if (it != memo.end())
        {
            if (it->second == 3) *use = where[key].first, *grow = where[key].second;
            return it->second == 3;  // 1: a loop of calls, so no
        }
        memo[key] = 1;
        ItemPtrs in(grows);
        in.quiet = true;
        Var* p = g->params[k];
        in.ptrs[std::to_string((uintptr_t)p)] = Made{list, p->pos, 0};
        in.block(g->body);
        memo[key] = in.found ? 3 : 2;
        if (in.found) where[key] = {in.foundAt, in.grewAt}, *use = in.foundAt, *grow = in.grewAt;
        return in.found;
    }

    // The list a pointer argument points into, if it is still good.
    Var* pointsInto(Expr* x)
    {
        if (Var* l = itemOf(x)) return l;
        auto it = ptrs.find(place(x));
        if (it == ptrs.end() || place(x).empty()) return nullptr;
        auto g = grew.find(it->second.list);
        if (g != grew.end() && g->second.when > it->second.when) return nullptr;  // reported at its use
        return it->second.list;
    }

    // A call handed a pointer into a list: if the function can grow that
    // list (handed to it too, or a global one) and then uses the pointer,
    // that is the same mistake as inside one function.
    void callUses(Expr* e)
    {
        Fn* g = e->fn;
        std::vector<Expr*> args(g->params.size(), nullptr);
        Grows::eachArg(e, [&](Expr* x, int k) {
            if (k < (int)args.size()) args[k] = x;
        });
        for (size_t k = 0; k < args.size(); k++)
        {
            if (!args[k] || args[k]->type->kind != K_PTR) continue;
            Var* l = pointsInto(args[k]);
            if (!l) continue;
            std::vector<Var*> targets;
            for (size_t j = 0; j < args.size(); j++)
                if (j != k && args[j] && args[j]->type->kind == K_LIST && Grows::root(args[j]) == l)
                    targets.push_back(g->params[j]);
            if (l->global) targets.push_back(l);
            for (Var* t : targets)
            {
                Pos use, grow;
                if (!usesStale(g, (int)k, t, &use, &grow)) continue;
                if (quiet)
                {
                    found = true;
                    foundAt = use, grewAt = grow;  // where it happens, deeper down
                    return;
                }
                fail(e->pos, "'" + g->name + "' is handed a pointer to an item of '" + l->name +
                                 "', but it can grow that list (line " + lineOf(grow) +
                                 ") and then uses the pointer (line " + lineOf(use) +
                                 "); the list's items move when it grows, so hand it the index instead");
            }
        }
    }

    // Where a value is kept, as text: a variable, or a field of one
    // (h.p, h.a.b). "" for anything else.
    static std::string place(Expr* e)
    {
        if (!e) return "";
        if (e->kind == E_NAME && e->var) return std::to_string((uintptr_t)e->var);
        if (e->kind == E_FIELD)
        {
            std::string in = place(e->lhs);
            return in.empty() ? "" : in + "." + e->text;
        }
        return "";
    }

    static std::string nameOf(Expr* e)
    {
        if (e->kind == E_FIELD) return nameOf(e->lhs) + "." + e->text;
        return e->kind == E_NAME ? e->text : "?";
    }

    // The list variable that &x points into, if x is a list item.
    static Var* itemOf(Expr* e)
    {
        if (!e || e->kind != E_ADDR) return nullptr;
        Expr* x = e->lhs;
        while (x->kind == E_FIELD) x = x->lhs;
        if (x->kind != E_INDEX || x->lhs->type->kind != K_LIST) return nullptr;
        return Grows::root(x->lhs);
    }

    void moved(Var* list, Pos at)
    {
        if (list) grew[list] = Grew{at, ++now};
    }

    // A value is put at place to: if it is &list[i], remember that (a
    // struct literal's fields too); anything else there forgets it.
    void keep(const std::string& to, Expr* value)
    {
        if (to.empty()) return;
        for (auto it = ptrs.lower_bound(to); it != ptrs.end() && it->first.compare(0, to.size(), to) == 0;)
        {
            const std::string& k = it->first;
            if (k.size() == to.size() || k[to.size()] == '.') it = ptrs.erase(it);
            else ++it;
        }
        if (Var* l = itemOf(value)) ptrs[to] = Made{l, value->pos, ++now};
        if (value && value->kind == E_STRUCTLIT)
            for (size_t k = 0; k < value->args.size() && k < value->names.size(); k++)
                keep(to + "." + value->names[k], value->args[k]);
    }

    void check(Expr* e)
    {
        std::string at = place(e);
        if (at.empty()) return;
        auto it = ptrs.find(at);
        if (it == ptrs.end()) return;
        Made& m = it->second;
        auto g = grew.find(m.list);
        if (g != grew.end() && g->second.when > m.when && quiet)
        {
            found = true;
            foundAt = e->pos, grewAt = g->second.at;
            return;
        }
        if (g != grew.end() && g->second.when > m.when)
            fail(e->pos, "'" + nameOf(e) + "' points at an item of '" + m.list->name +
                         "' (line " + lineOf(m.at) + "), but the list can grow on line " +
                         lineOf(g->second.at) + ", which moves its items; take the & again "
                         "after that, or keep the index instead");
    }

    void expr(Expr* e)
    {
        if (!e) return;
        now++;
        if (e->kind == E_NAME || e->kind == E_FIELD) check(e);
        if (e->kind != E_FIELD || place(e).empty()) expr(e->lhs);  // h.p: h itself is not the pointer
        expr(e->self);
        expr(e->rhs);
        for (Expr* x : e->args) expr(x);
        if (e->kind != E_CALL) return;
        if (e->listOp != LOP_NONE && e->listOp != LOP_SLICE)
        {
            moved(Grows::root(e->self), e->pos);
            return;
        }
        if (e->fn && !e->fn->ext)
        {
            callUses(e);
            Grows::eachArg(e, [&](Expr* x, int k) {
                Var* r = Grows::root(x);
                if (r && grows.growsParam(e->fn, k)) moved(r, e->pos);
            });
            for (Var* gv : grows.globalsOf(e->fn)) moved(gv, e->pos);
        }
    }

    void block(std::vector<Stmt*>& list)
    {
        for (Stmt* s : list) stmt(s);
    }

    void stmt(Stmt* s)
    {
        switch (s->kind)
        {
        case S_VAR:
            expr(s->e);
            if (s->var) keep(std::to_string((uintptr_t)s->var), s->e);
            break;
        case S_ASSIGN:
        {
            expr(s->e);
            std::string to = place(s->e2);
            if (to.empty()) expr(s->e2);
            else
            {
                keep(to, s->e);
                if (s->e2->kind == E_NAME && s->e2->var->type->kind == K_LIST) moved(s->e2->var, s->pos);
            }
            break;
        }
        case S_WHILE:
        case S_FOR:
            for (int k = 0; k < 2; k++)
            {
                expr(s->e);
                expr(s->e2);
                block(s->body);
            }
            break;
        case S_IF:
            expr(s->e);
            block(s->body);
            block(s->els);
            break;
        case S_MATCH:
            expr(s->e);
            for (Arm& arm : s->arms) block(arm.body);
            break;
        case S_DEFER:
            break;
        default:
            expr(s->e);
            break;
        }
    }
};

struct Checker
{
    std::vector<Fn*> checked;  // the program's functions, as they are checked
    Module& m;

    // Names of one kind, for every file. A lookup sees the names of
    // the current file, then those of the built-in library (file 0).
    template <class T>
    struct Table
    {
        std::map<std::pair<int, std::string>, T> m;
        int* file;

        T get(const std::string& n) const
        {
            auto it = m.find({*file, n});
            if (it != m.end()) return it->second;
            if (*file != 0)
            {
                it = m.find({0, n});
                if (it != m.end()) return it->second;
            }
            return T();
        }
        bool count(const std::string& n) const { return get(n) != T(); }
        // The names in view: this file's and the built-in library's.
        std::vector<std::string> names() const
        {
            std::vector<std::string> out;
            for (auto& [k, v] : m)
                if (k.first == *file || k.first == 0) out.push_back(k.second);
            return out;
        }
        T operator[](const std::string& n) const { return get(n); }
        void set(int f, const std::string& n, T v) { m[{f, n}] = v; }
    };

    int file = 1;  // the file whose names are in view
    Table<Fn*> fns{{}, &file};
    Table<Const*> consts{{}, &file};
    Table<Type> types{{}, &file};
    Table<Var*> globals{{}, &file};
    Table<CTypeDecl*> ctypes{{}, &file};  // Name :: extern fn(...)
    std::map<std::pair<int, std::string>, int> imports;  // (file, alias) -> file

    // Switch to another file's names until the end of the block.
    struct InFile
    {
        int& at;
        int old;
        InFile(int& f, int to) : at(f), old(f) { at = to; }
        ~InFile() { at = old; }
    };

    // If e names an import (and not a variable), the file it imports.
    int importOf(Expr* e)
    {
        if (e->kind != E_NAME || findVar(e->text)) return -1;
        auto it = imports.find({file, e->text});
        return it == imports.end() ? -1 : it->second;
    }

    // math._x: names starting with _ stay inside their file.
    void notPrivate(const std::string& n, Pos p)
    {
        if (!n.empty() && n[0] == '_') fail(p, "'" + n + "' is private to its file");
    }

    // Stands in for a function while global variables' starting values
    // are checked. The functions it calls run before main.
    Fn initFn;
    Fn* mainFn = nullptr;
    bool writesF64 = false;  // some f64 may be printed
    int initOrder = 0;  // the global whose starting value is being checked

    // State for the function being checked.
    Fn* cur = nullptr;
    std::vector<Var*> vis;  // variables in scope, innermost last
    int loops = 0;          // how many loops we are inside
    std::vector<std::pair<Pos, Type>> rets;  // what each return gives

    Checker(Module& mod) : m(mod)
    {
        initFn.name = "(global setup)";
        initFn.ret = TY_VOID;
    }

    // Names starting with _smolder belong to the built-in library and are
    // hidden from programs.
    static bool isPrivate(const std::string& n) { return n.rfind("_smolder", 0) == 0; }
    bool inPrelude() { return cur && cur->prelude; }
    bool hidden(const std::string& n) { return isPrivate(n) && !inPrelude(); }

    // ---- hints for mistyped names ----

    // How many letters to add, drop, change or swap to turn a into b
    // (a difference only in capitals counts as half a change).
    static int distance(const std::string& a, const std::string& b)
    {
        size_t n = a.size(), m = b.size();
        std::vector<std::vector<int>> d(n + 1, std::vector<int>(m + 1));
        for (size_t i = 0; i <= n; i++) d[i][0] = (int)i * 2;
        for (size_t j = 0; j <= m; j++) d[0][j] = (int)j * 2;
        for (size_t i = 1; i <= n; i++)
            for (size_t j = 1; j <= m; j++)
            {
                int c = a[i - 1] == b[j - 1] ? 0 : tolower((unsigned char)a[i - 1]) == tolower((unsigned char)b[j - 1]) ? 1 : 2;
                d[i][j] = std::min({d[i - 1][j] + 2, d[i][j - 1] + 2, d[i - 1][j - 1] + c});
                if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1])
                    d[i][j] = std::min(d[i][j], d[i - 2][j - 2] + 2);
            }
        return d[n][m];
    }

    // "; did you mean 'score'?" when one of names is close to n, else "".
    std::string hint(const std::string& n, const std::vector<std::string>& names)
    {
        int limit = n.size() <= 3 ? 2 : n.size() <= 6 ? 4 : 6;  // 1, 2 or 3 changes
        std::string best;
        int bestD = limit + 1;
        for (const std::string& c : names)
        {
            if (c == n || c.empty() || (isPrivate(c) && !inPrelude()) || c[0] == '(' || c.find('.') != std::string::npos)
                continue;
            int d = distance(n, c);
            if (d < bestD) bestD = d, best = c;
        }
        return best.empty() ? "" : "; did you mean '" + best + "'?";
    }

    // Every name a value could have here: variables, functions,
    // constants, globals and the built-in functions.
    std::vector<std::string> valueNames()
    {
        std::vector<std::string> out;
        for (Var* v : vis) out.push_back(v->name);
        for (const std::string& n : fns.names()) out.push_back(n);
        for (const std::string& n : consts.names()) out.push_back(n);
        for (const std::string& n : globals.names()) out.push_back(n);
        for (const char* b : {"print", "write", "len", "sqrt", "floor", "ceil", "abs", "min", "max", "clamp",
                              "read_file", "write_file", "append_file", "file_exists", "delete_file", "exit"})
            out.push_back(b);
        return out;
    }

    static std::vector<std::string> fieldNames(Type t)
    {
        std::vector<std::string> out;
        if (t && t->kind == K_STRUCT)
            for (Field* f : t->st->fields) out.push_back(f->name);
        return out;
    }

    static std::vector<std::string> methodNames(Type t)
    {
        std::vector<std::string> out;
        if (t)
            for (auto& [n, g] : t->methods) out.push_back(n);
        return out;
    }

    void run()
    {
        for (ImportDecl& im : m.imports)
        {
            topName(im.alias, im.pos);
            imports[{im.pos.file, im.alias}] = im.target;
        }
        for (StructDecl* s : m.structs)
        {
            topName(s->name, s->pos);
            s->type = new TypeInfo(K_STRUCT, s->name, 0);
            s->type->st = s;
            types.set(s->pos.file, s->name, s->type);
        }
        for (EnumDecl* en : m.enums)
        {
            topName(en->name, en->pos);
            for (size_t k = 0; k < en->items.size(); k++)
                for (size_t j = 0; j < k; j++)
                    if (en->items[j] == en->items[k])
                        fail(en->itemPos[k], "'" + en->items[k] + "' is already in this enum");
            en->type = new TypeInfo(K_ENUM, en->name, 1);
            en->type->en = en;
            if (en->hasData)
            {
                // The name stands for the struct; the plain enum is its tag.
                StructDecl* s = new StructDecl;
                s->name = en->name;
                s->pos = en->pos;
                s->tagged = en;
                Field* tag = new Field;
                tag->name = "(tag)";
                tag->type = en->type;
                s->fields.push_back(tag);
                for (auto& d : en->data)
                    for (Field* f : d) s->fields.push_back(f);
                en->tagged = new TypeInfo(K_STRUCT, en->name, 0);
                en->tagged->st = s;
                s->type = en->tagged;
                types.set(en->pos.file, en->name, en->tagged);
                continue;
            }
            types.set(en->pos.file, en->name, en->type);
        }
        for (CTypeDecl* d : m.ctypes)
        {
            topName(d->name, d->pos);
            ctypes.set(d->pos.file, d->name, d);
        }
        for (Const* c : m.consts)
        {
            topName(c->name, c->pos);
            consts.set(c->pos.file, c->name, c);
        }
        for (Fn* f : m.fns)
        {
            if (!f->ownerName.empty()) continue;
            topName(f->name, f->pos);
            fns.set(f->pos.file, f->name, f);
        }
        int order = 0;
        for (Stmt* s : m.globals)
        {
            Var* v = s->var;
            topName(v->name, v->pos);
            v->decl = s;
            v->order = order++;
            globals.set(v->pos.file, v->name, v);
        }

        for (StructDecl* s : m.structs) layout(s);
        for (EnumDecl* en : m.enums)
            if (en->tagged) layout(en->tagged->st);
        for (Fn* f : m.fns) signature(f);

        file = 1;
        mainFn = fns["main"];
        if (!mainFn || mainFn->prelude)
            fail(Pos{}, "no main function; add: main :: fn() { }");
        Fn* mf = mainFn;
        if (!mf->params.empty()) fail(mf->params[0]->pos, "main takes no parameters");

        for (Const* c : m.consts) evalConst(c);
        for (Stmt* s : m.globals) checkGlobal(s->var);
        // A fn written inline is checked where it is; a generic one, per copy.
        for (size_t k = 0; k < m.fns.size(); k++)
            if (!m.fns[k]->lambda && m.fns[k]->tparams.empty()) checkFn(m.fns[k]);
        // With every function checked, look for pointers into lists
        // used after the list may have grown.
        Grows grows;
        for (Fn* f : checked)
        {
            ItemPtrs look(grows);
            look.block(f->body);
        }
        file = 0;
        if (writesF64) initFn.calls.push_back(fns["_smolder_write_float"]);

        if (mf->ret != TY_VOID && mf->ret != TY_INT)
            fail(mf->pos, "main must return nothing or an int (the exit code)");
    }

    void topName(const std::string& n, Pos p)
    {
        InFile in(file, p.file);
        if (imports.count({p.file, n})) fail(p, "'" + n + "' is already the name of an import");
        auto taken = [&](Pos q, bool prelude) {
            // A program's own name wins over one from the built-in
            // library (its own 'log', say), in that program's files.
            if (prelude && p.file != 0) return;
            if (prelude) fail(p, "'" + n + "' is built in and cannot be redefined");
            fail(p, "'" + n + "' is already declared on line " + lineOf(q));
        };
        if (builtin(n)) fail(p, "'" + n + "' is built in and cannot be redefined");
        if (fns.count(n)) taken(fns[n]->pos, fns[n]->prelude);
        if (globals.count(n)) taken(globals[n]->pos, globals[n]->prelude);
        if (consts.count(n)) taken(consts[n]->pos, false);
        if (types.count(n))
        {
            Type t = types[n];
            taken(t->st ? t->st->pos : t->en->pos, false);
        }
        if (ctypes.count(n)) taken(ctypes[n]->pos, false);
    }

    // Name :: extern fn(...): its type, worked out the first time it is used.
    Type ctypeOf(CTypeDecl* d)
    {
        if (d->state == 2) return d->type;
        if (d->state == 1) fail(d->pos, "the type '" + d->name + "' is made of itself");
        InFile in(file, d->pos.file);
        d->state = 1;
        d->type = resolve(d->te);
        d->state = 2;
        return d->type;
    }

    // The C function type named n here, if there is one.
    Type ctypeNamed(const std::string& n)
    {
        CTypeDecl* d = ctypes.get(n);
        return d ? ctypeOf(d) : TY_NONE;
    }

    // Functions the compiler itself provides.
    static bool builtin(const std::string& n)
    {
        static const char* names[] = {
            "print", "write", "draw", "color", "background",
            "key_down", "key_pressed", "exit", "free", "new",
            "int", "f64", "sqrt", "floor", "ceil", "abs", "char", "min", "max", "clamp",
            "read_file", "write_file", "append_file", "file_exists", "delete_file"
        };
        for (const char* s : names)
            if (n == s) return true;
        if (numType(n)) return true;  // u8(x), f32(x), ...
        return intrinsic(n) != nullptr;
    }

    // Small functions written in machine code, used by the built-in
    // library. All parameters are ints.
    struct Intrinsic
    {
        const char* name;
        int params;
        Type ret;
    };

    static const Intrinsic* intrinsic(const std::string& n)
    {
        static const Intrinsic list[] = {
            {"exit", 1, TY_VOID},
            {"_smolder_flush", 0, TY_VOID},
            {"_smolder_time_ms", 0, TY_INT},
            {"_smolder_time_seed", 0, TY_INT},
            {"_smolder_sleep", 1, TY_VOID},
            {"_smolder_key", 1, TY_BOOL},
            {"_smolder_key_pressed", 1, TY_BOOL},
            {"_smolder_read_chunk", 0, TY_STR},
            {"_smolder_tsc", 0, TY_INT},
            {"_smolder_qpc_freq", 0, TY_INT},
            {"_smolder_prof_n", 0, TY_INT},
            {"_smolder_prof_names", 0, TY_STR},
            {"_smolder_prof_value", 2, TY_INT},
            {"_smolder_prof_path", 0, TY_STR},
            {"_smolder_cmdline", 0, TY_STR},
            {"_smolder_alloc", 1, TY_INT},
            {"_smolder_free", 1, TY_VOID},
            {"_smolder_cstr", 1, TY_STR},
            {"_smolder_spawn", 1, TY_INT},
            {"_smolder_f64_bits", 1, TY_F64},
            {"_smolder_bits_of", 1, TY_INT},  // takes an f64
            {"_smolder_peek", 1, TY_INT},
            {"_smolder_poke", 2, TY_VOID},
            {"_smolder_teb", 0, TY_INT},
        };
        for (const Intrinsic& x : list)
            if (n == x.name) return &x;
        return nullptr;
    }

    // ---- global variables ----

    // Work out a global's type from its 'var' statement.
    void checkGlobal(Var* v)
    {
        if (v->state == 2) return;
        InFile in(file, v->pos.file);
        if (v->state == 1)
        {
            fail(v->pos, "global '" + v->name + "' is used while its starting value is "
                         "worked out; write its type, like 'var " + v->name + ": int = ...'");
        }
        v->state = 1;

        Fn* oldCur = cur;
        std::vector<Var*> oldVis = vis;
        int oldLoops = loops;
        auto oldRets = rets;
        int oldOrder = initOrder;
        cur = &initFn;
        initFn.prelude = v->prelude;
        initOrder = v->order;
        vis.clear();
        loops = 0;
        rets.clear();

        Stmt* s = v->decl;
        Type t = resolve(s->texpr);
        if (s->e)
        {
            Type et = expr(s->e, t);
            needValue(s->e, et);
            if (t) needType(s->e, et, t, "'" + v->name + "'");
            t = et;
        }
        else if (t == TY_NONE)
        {
            fail(s->pos, "'" + v->name + "' needs a type or a value, like 'var " +
                         v->name + " = 0'");
        }
        v->type = t;

        initOrder = oldOrder;
        cur = oldCur;
        vis = oldVis;
        loops = oldLoops;
        rets = oldRets;
        v->state = 2;
    }

    // The copy of n inside fn p (written inline), made if p does not
    // have one yet; it may come from further out. nullptr if no fn
    // around has an n.
    Var* captureUp(Fn* p, const std::string& n, Pos at)
    {
        if (!p || !p->lambda) return nullptr;
        for (auto& c : p->captures)
            if (c.second->name == n) return c.second;
        Var* from = nullptr;
        for (auto it = p->outer.rbegin(); it != p->outer.rend() && !from; ++it)
            if ((*it)->name == n) from = *it;
        if (!from) from = captureUp(p->parent, n, at);
        if (!from) return nullptr;
        Var* in = new Var;
        in->name = n;
        in->pos = at;
        in->type = from->type;
        p->captures.push_back({from, in});
        return in;
    }

    // Is v the copy that a fn written inline has of a variable around it?
    bool isCopy(Var* v)
    {
        for (Fn* f = cur; f && f->lambda; f = f->parent)
            for (auto& c : f->captures)
                if (c.second == v) return true;
        return false;
    }

    // Changing such a copy would quietly leave the variable outside as
    // it was, so it is an error, with the ways to do it instead.
    [[noreturn]] void copyChanged(Pos at, const std::string& n, Type t)
    {
        std::string ty = t ? t->name : "int";
        fail(at, "this fn has its own copy of '" + n + "', so changing it here would not change the '" +
                 n + "' outside; keep it behind a pointer, which every fn shares ('var " + n + " = new(" + ty + ")'), or make it a global");
    }

    // Find a variable: a local, then a global. at: where it is used.
    Var* lookup(const std::string& n, Pos at, bool qualified = false)
    {
        if (!qualified)
            if (Var* v = findVar(n)) return v;
        if (!qualified && cur && cur->lambda)
        {
            // A variable from around a fn written inline: it gets a copy.
            for (auto& c : cur->captures)
                if (c.second->name == n) return c.second;
            for (auto it = cur->outer.rbegin(); it != cur->outer.rend(); ++it)
            {
                if ((*it)->name != n) continue;
                Var* in = new Var;
                in->name = n;
                in->pos = at;
                in->type = (*it)->type;
                cur->captures.push_back({*it, in});
                vis.push_back(in);
                return in;
            }
            // A fn inside a fn: the one around it takes a copy first.
            if (Var* up = captureUp(cur->parent, n, at))
            {
                Var* in = new Var;
                in->name = n;
                in->pos = at;
                in->type = up->type;
                cur->captures.push_back({up, in});
                vis.push_back(in);
                return in;
            }
        }
        Var* g = globals.get(n);
        if (!g || hidden(n)) return nullptr;
        // Globals are set up in order, so a starting value can only use
        // the globals above it.
        if (cur == &initFn && g->order >= initOrder)
        {
            fail(at, "global '" + n + "' is set up later (line " + lineOf(g->pos) +
                     "); move it above this one");
        }
        if (g->state == 1 && g->decl->texpr)
        {
            // Used while its own starting value is checked: the written
            // type is enough.
            if (!g->type) g->type = resolve(g->decl->texpr);
            return g;
        }
        checkGlobal(g);
        return g;
    }

    // ---- types ----

    // (A, B): a hidden struct with fields "0", "1", ... One type for each
    // list of value types, so the same values give the same type.
    std::map<std::vector<Type>, Type> tuples;

    Type tupleOf(const std::vector<Type>& ts)
    {
        Type& t = tuples[ts];
        if (t) return t;
        StructDecl* s = new StructDecl;
        s->tuple = true;
        s->name = "(";
        int off = 0;
        for (size_t k = 0; k < ts.size(); k++)
        {
            if (ts[k]->kind == K_STRUCT) layout(ts[k]->st);
            Field* f = new Field;
            f->name = std::to_string(k);
            f->type = ts[k];
            f->off = off;
            off += 8 * slots(ts[k]);
            s->fields.push_back(f);
            s->name += (k ? ", " : "") + ts[k]->name;
        }
        s->name += ")";
        s->state = 2;
        t = new TypeInfo(K_STRUCT, s->name, off / 8);
        t->st = s;
        s->type = t;
        return t;
    }

    // fn(A, B) -> R: one type for each signature.
    std::map<std::pair<std::vector<Type>, Type>, Type> fnTypes;

    Type fnType(const std::vector<Type>& ps, Type ret)
    {
        Type& t = fnTypes[{ps, ret}];
        if (t) return t;
        std::string name = "fn(";
        for (size_t k = 0; k < ps.size(); k++) name += (k ? ", " : "") + ps[k]->name;
        name += ")";
        if (ret != TY_VOID) name += " -> " + ret->name;
        t = new TypeInfo(K_FN, name, 1);
        t->params = ps;
        t->ret = ret;
        return t;
    }

    // map[K]V: one type for each key and value type.
    std::map<std::pair<Type, Type>, Type> maps;

    Type mapOf(Type k, Type v, Pos pos)
    {
        if (!isInt(k) && k->kind != K_ENUM && k != TY_BOOL && k != TY_STR)
            fail(pos, "map keys must be ints, strings, enums or bools, not " + k->name);
        Type& t = maps[{k, v}];
        if (t) return t;
        if (v->kind == K_STRUCT) layout(v->st);
        StructDecl* s = new StructDecl;
        s->map = true;
        s->name = "map[" + k->name + "]" + v->name;
        Type lists[] = {listOf(k), listOf(v), listOf(TY_INT)};
        const char* names[] = {"(keys)", "(vals)", "(slots)"};
        for (int j = 0; j < 3; j++)
        {
            Field* f = new Field;
            f->name = names[j];
            f->type = lists[j];
            f->off = 8 * j;
            s->fields.push_back(f);
        }
        s->state = 2;
        t = new TypeInfo(K_STRUCT, s->name, 3);
        t->st = s;
        t->key = k;
        t->elem = v;
        s->type = t;
        return t;
    }

    // The built-in library function for this map's keys: _smolder_map_<what>_int or _str.
    Fn* mapFn(Type mt, const std::string& what)
    {
        Fn* g = fns.get("_smolder_map_" + what + "_" + (mt->key == TY_STR ? "str" : packed(mt->key) ? mt->key->name : "int"));
        cur->calls.push_back(g);
        checkFn(g);
        return g;
    }

    // m.(keys), m.(vals) or m.(slots), already checked.
    static Expr* mapField(Expr* m, int k)
    {
        Expr* f = new Expr;
        f->kind = E_FIELD;
        f->pos = m->pos;
        f->lhs = m;
        f->field = m->type->st->fields[k];
        f->text = f->field->name;
        f->type = f->field->type;
        return f;
    }

    // m[k]: find the entry when reading; see makeEntry for writing.
    Type mapIndex(Expr* e, Type mt)
    {
        if (!addressable(e->lhs))
            fail(e->lhs->pos, "keep the map in a variable before using [ ] on it");
        Type kt = expr(e->rhs, mt->key);
        needValue(e->rhs, kt);
        needType(e->rhs, kt, mt->key, "the key");
        e->kind = E_MAPAT;
        e->num = 0;
        e->fn = mapFn(mt, "find");
        e->args = {mapField(e->lhs, MAP_KEYS), mapField(e->lhs, MAP_SLOTS), e->rhs};
        return mt->elem;
    }

    // m[k] = v, m[k].x += 1, m[k].add(x): the entry is made if missing.
    void makeEntry(Expr* x)
    {
        while (x)
        {
            if (x->kind == E_MAPAT)
            {
                if (x->num == 0)
                {
                    x->num = 1;
                    x->fn = mapFn(x->lhs->type, "put");
                }
                return;
            }
            if (x->kind != E_FIELD && x->kind != E_INDEX) return;
            if (x->kind == E_FIELD && x->lhs->type && x->lhs->type->kind == K_PTR) return;
            x = x->lhs;
        }
    }

    // m.has(k), m.remove(k), m.clear()
    Type mapCall(Expr* e, Type mt)
    {
        const std::string& n = e->lhs->text;
        Expr* m = e->lhs->lhs;
        auto key = [&]() {
            argCount(e, 1);
            Type kt = expr(e->args[0], mt->key);
            needValue(e->args[0], kt);
            needType(e->args[0], kt, mt->key, "the key");
            return e->args[0];
        };
        if (n == "has")
        {
            Expr* k = key();
            Fn* g = mapFn(mt, "has");
            return internalCall(e, g->name, {mapField(m, MAP_KEYS), mapField(m, MAP_SLOTS), k});
        }
        if (!addressable(m)) fail(m->pos, "keep the map in a variable to change it");
        if (n == "remove")
        {
            Expr* k = key();
            e->fn = mapFn(mt, "del");
            e->args = {mapField(m, MAP_KEYS), mapField(m, MAP_SLOTS), k};
            e->listOp = LOP_MAPDEL;
        }
        else if (n == "clear")
        {
            argCount(e, 0);
            e->listOp = LOP_MAPCLEAR;
        }
        else
        {
            fail(e->lhs->pos, mt->name + " has no method '" + n + "' (maps have has, remove, clear and len)");
        }
        e->self = m;
        return TY_VOID;
    }

    // In a copy of a generic function: T -> the type it stands for.
    const std::map<std::string, Type>* binds = nullptr;

    Type resolve(TypeExpr* te, bool allowPtr = false)
    {
        if (!te) return TY_NONE;
        if (binds && te->qual.empty() && !te->list && !te->count && !te->fn && !te->key)
        {
            auto it = binds->find(te->name);
            if (it != binds->end()) return te->ptr ? ptrTo(it->second) : it->second;
        }
        
        if (te->key) return mapOf(resolve(te->key), resolve(te->elem), te->pos);
        if (te->fn && te->cfn) return cfnOf(te);
        if (te->fn)
        {
            std::vector<Type> ps;
            for (TypeExpr* x : te->params) ps.push_back(resolve(x));
            return fnType(ps, te->ret ? resolve(te->ret) : TY_VOID);
        }
        if (!te->tuple.empty())
        {
            std::vector<Type> ts;
            for (TypeExpr* x : te->tuple) ts.push_back(resolve(x));
            return tupleOf(ts);
        }
        if (te->list) return listOf(resolve(te->elem));
        if (te->count)
        {
            Val v = eval(te->count);
            if (v.type != TY_INT || v.num <= 0)
                fail(te->count->pos, "an array size must be a positive int known while compiling");
            Type el = resolve(te->elem);
            if (el->kind == K_STRUCT) layout(el->st);
            if (v.num * el->slots > (1 << 17))
                fail(te->count->pos, "this array is too big (over 1 MB); use a list, []" + el->name);
            return arrayOf(el, v.num);
        }
        Type t;
        const std::string& n = te->name;
        if (Type nt = numType(n)) t = nt;
        else if (n == "bool") t = TY_BOOL;
        else if (n == "str") t = TY_STR;
        else if (n == "float") fail(te->pos, "the decimal type is called f64 (or f32)");
        else
        {
            if (n == "u64") fail(te->pos, "u64 is not supported yet; use int (64 bits, signed)");
            int f = file;
            if (!te->qual.empty())
            {
                auto im = imports.find({file, te->qual});
                if (im == imports.end()) fail(te->pos, "unknown import '" + te->qual + "'");
                f = im->second;
                notPrivate(n, te->pos);
            }
            InFile in(file, f);
            t = types.get(n);
            if (!t) t = ctypeNamed(n);
            if (!t)
            {
                std::vector<std::string> all = types.names();
                for (const std::string& c : ctypes.names()) all.push_back(c);
                for (const char* b : {"int", "f64", "f32", "str", "bool", "u8", "i8", "u16", "i16", "u32", "i32"}) all.push_back(b);
                // Names from other languages get the Smolder one.
                static const std::map<std::string, std::string> other = {
                    {"float", "f64"}, {"double", "f64"}, {"number", "f64"}, {"string", "str"}, {"String", "str"},
                    {"boolean", "bool"}, {"integer", "int"}, {"long", "int"}, {"char", "u8"}, {"byte", "u8"}};
                for (auto& [k, v] : other) all.push_back(k);
                std::string h = hint(n, all);
                for (auto& [k, v] : other)
                    if (h == "; did you mean '" + k + "'?") h = "; did you mean '" + v + "'?";
                if (other.count(n)) h = "; Smolder calls it '" + other.at(n) + "'";
                fail(te->pos, "unknown type '" + (te->qual.empty() ? n : te->qual + "." + n) + "'" + h);
            }
        }
        (void)allowPtr;
        if (!te->ptr) return t;
        return ptrTo(t);
    }

    // The C types that are not also Smolder types.
    static int cKind(const std::string& n)
    {
        static const struct { const char* name; int ck; } names[] = {
            {"u8", CK_U8}, {"i8", CK_I8}, {"u16", CK_U16}, {"i16", CK_I16},
            {"u32", CK_U32}, {"i32", CK_I32}, {"i64", CK_I64}, {"u64", CK_U64},
            {"f32", CK_F32},
        };
        for (auto& x : names)
            if (n == x.name) return x.ck;
        return CK_NONE;
    }

    // A type in an extern function or extern struct: the Smolder type
    // the value has, and its C type in *ck (CK_NONE for an extern
    // struct). str is allowed where withStr is set.
    Type resolveC(TypeExpr* te, int* ck, bool withStr)
    {
        *ck = CK_NONE;
        if (te->qual.empty() && !te->list && !te->count && !te->ptr)
        {
            int k = cKind(te->name);
            if (k != CK_NONE)
            {
                *ck = k;
                return k == CK_F32 ? TY_F64 : TY_INT;
            }
        }
        Type t = resolve(te);
        if (t == TY_INT) *ck = CK_I64;
        else if (t == TY_F64) *ck = CK_F64;
        else if (t == TY_BOOL) *ck = CK_BOOL;
        else if (t == TY_STR && withStr) *ck = CK_STR;
        else if (t->kind == K_PTR) *ck = CK_I64;  // ^T: C gets the address
        else if (t->kind == K_CFN) *ck = CK_I64;  // a C function's address
        else if (t->kind == K_STRUCT && t->st->cLayout) layout(t->st);
        else if (t->kind == K_FN)
        {
            fail(te->pos, "a function that C calls has a C type: write it 'extern fn(...)', like "
                          "'extern fn(i32, f32) -> i32'");
        }
        else
        {
            fail(te->pos, "'" + typeName(t) + "' cannot be passed to C; use i8 to i64, "
                          "u8 to u64, f32, f64, bool, " + (withStr ? "str " : "") +
                          "or an extern struct");
        }
        return t;
    }

    // A C type's name in an extern fn type's name.
    static std::string cName(Type t, int ck)
    {
        if (t->kind == K_PTR || t->kind == K_STRUCT || t->kind == K_CFN) return t->name;
        switch (ck)
        {
        case CK_U8: return "u8";
        case CK_I8: return "i8";
        case CK_U16: return "u16";
        case CK_I16: return "i16";
        case CK_U32: return "u32";
        case CK_I32: return "i32";
        case CK_U64: return "u64";
        case CK_F32: return "f32";
        case CK_F64: return "f64";
        case CK_BOOL: return "bool";
        case CK_STR: return "str";
        default: return "i64";
        }
    }

    // extern fn(A, B) -> R: one type for each C signature.
    std::map<std::pair<std::vector<std::pair<Type, int>>, std::pair<Type, int>>, Type> cfnTypes;

    Type cfnOf(TypeExpr* te)
    {
        std::vector<std::pair<Type, int>> ps;
        for (TypeExpr* x : te->params)
        {
            int ck;
            Type t = resolveC(x, &ck, true);
            ps.push_back({t, ck});
        }
        int retCk = CK_NONE;
        Type ret = te->ret ? resolveC(te->ret, &retCk, true) : TY_VOID;
        Type& t = cfnTypes[{ps, {ret, retCk}}];
        if (t) return t;
        std::string name = "extern fn(";
        for (size_t k = 0; k < ps.size(); k++) name += (k ? ", " : "") + cName(ps[k].first, ps[k].second);
        name += ")";
        if (ret != TY_VOID) name += " -> " + cName(ret, retCk);
        t = new TypeInfo(K_CFN, name, 1);
        for (auto& [pt, ck] : ps)
        {
            t->params.push_back(pt);
            t->cks.push_back(ck);
        }
        t->ret = ret;
        t->retCk = retCk;
        return t;
    }

    // A Smolder function f where C wants a function of type ct: C will
    // call it through a small piece of code that turns C's values into
    // Smolder ones and back (see the code generators' callbacks).
    void callback(Expr* e, Type ft, Type ct)
    {
        if (e->kind != E_FNREF)
        {
            fail(e->pos, "C needs a function it can call directly: give its name here, or write it "
                         "here with fn(...) { }, not a fn value kept in a variable or field");
        }
        Fn* g = e->fn;
        if (!g->captures.empty())
        {
            fail(e->pos, "a fn that C calls cannot use the variables around it ('" + g->captures[0].first->name +
                         "'); keep what it needs in globals");
        }
        // A result C does not want is dropped (but not a struct, which
        // would need room made for it).
        bool same = ft->params.size() == ct->params.size() &&
                    (ct->ret == TY_VOID ? !isBlock(ft->ret) : ft->ret == ct->ret);
        for (size_t k = 0; same && k < ct->params.size(); k++)
            if (ft->params[k] != ct->params[k]) same = false;
        if (!same)
        {
            // What the Smolder function must look like.
            std::string want = "fn(";
            for (size_t k = 0; k < ct->params.size(); k++) want += (k ? ", " : "") + ct->params[k]->name;
            want += ")";
            if (ct->ret != TY_VOID) want += " -> " + ct->ret->name;
            fail(e->pos, "C calls this as " + ct->name + ", so the function must be " + want +
                         " (C's numbers are Smolder ints, f32 and f64 are f64), but '" + g->name + "' is " + ft->name);
        }
        for (size_t k = 0; k < ct->params.size(); k++)
            if (ct->params[k]->kind == K_STRUCT)
                fail(e->pos, "a function that C calls cannot take a struct by value yet; take a pointer to it (^" +
                             ct->params[k]->name + ")");
        if (ct->ret->kind == K_STRUCT || ct->ret == TY_STR)
            fail(e->pos, "a function that C calls cannot give back a " +
                         std::string(ct->ret == TY_STR ? "str" : "struct") + " yet");
        e->kind = E_CALLBACK;
        e->type = ct;
    }

    // An extern struct: fields where C puts them.
    void layoutC(StructDecl* s)
    {
        int off = 0, align = 1;
        for (Field* f : s->fields)
        {
            int ck;
            Type t = resolveC(f->texpr ? f->texpr : nullptr, &ck, false);
            int size = ck != CK_NONE ? cSize(ck) : t->st->cBytes;
            int al = ck != CK_NONE ? size : t->st->cAlign;
            off = (off + al - 1) / al * al;
            f->type = t;
            f->ck = ck;
            f->off = off;
            off += size;
            align = std::max(align, al);
            if (f->init)
            {
                Val v = eval(f->init, t);
                if (v.type != t)
                {
                    fail(f->init->pos, "field '" + f->name + "' is " + typeName(t) +
                                       ", but the default is " + typeName(v.type));
                }
                f->hasDef = true;
                f->num = v.num;
            }
        }
        s->cBytes = (off + align - 1) / align * align;
        s->cAlign = align;
        s->type->slots = (s->cBytes + 7) / 8;
    }

    // Work out field types, defaults and offsets.
    void layout(StructDecl* s)
    {
        if (s->state == 2) return;
        InFile in(file, s->pos.file);
        if (s->state == 1) fail(s->pos, "struct '" + s->name + "' contains itself");
        s->state = 1;
        for (size_t k = 0; k < s->fields.size(); k++)
            for (size_t j = 0; j < k; j++)
                if (s->fields[j]->name == s->fields[k]->name)
                    fail(s->fields[k]->pos, "field '" + s->fields[k]->name + "' is already in '" + s->name + "'");
        if (s->cLayout)
        {
            for (Field* f : s->fields)
                if (!f->texpr) fail(f->pos, "a field of an extern struct needs a type, like 'x: f32'");
            layoutC(s);
            s->state = 2;
            return;
        }
        if (EnumDecl* en = s->tagged)
        {
            // The tag, then each member's values from the same place.
            int size = 8;
            for (auto& d : en->data)
            {
                int off = 8;
                for (Field* f : d)
                {
                    f->type = resolve(f->texpr);
                    if (f->type->kind == K_STRUCT) layout(f->type->st);
                    f->off = off;
                    off += 8 * slots(f->type);
                }
                size = std::max(size, off);
            }
            s->type->slots = size / 8;
            s->state = 2;
            return;
        }
        int off = 0;
        for (size_t k = 0; k < s->fields.size(); k++)
        {
            Field* f = s->fields[k];
            for (size_t j = 0; j < k; j++)
                if (s->fields[j]->name == f->name)
                    fail(f->pos, "field '" + f->name + "' is already in '" + s->name + "'");

            Type t = resolve(f->texpr);
            if (f->init && f->init->kind == E_STRUCTLIT)
            {
                Type lt = literalType(f->init);
                if (t && t != lt)
                    fail(f->init->pos, "field '" + f->name + "' is " + typeName(t) +
                                       ", but the default is " + typeName(lt));
                t = lt;
                layout(t->st);
                defaults(f->init, t, 0, f->subs);
                f->hasDef = true;
            }
            else if (f->init)
            {
                if (f->init->kind == E_LIST)
                    fail(f->init->pos, "a list field starts empty; add to it after making the struct");
                Val v = eval(f->init, t);
                if (t && v.type != t)
                {
                    fail(f->init->pos, "field '" + f->name + "' is " + typeName(t) +
                                       ", but the default is " + typeName(v.type));
                }
                t = v.type;
                f->hasDef = true;
                f->num = v.num;
                f->text = v.text;
            }
            if (t->kind == K_STRUCT) layout(t->st);
            f->type = t;
            f->off = off;
            off += 8 * slots(t);
        }
        s->type->slots = off / 8;
        s->state = 2;
    }

    static Field* findField(Type t, const std::string& n)
    {
        if (!t || t->kind != K_STRUCT) return nullptr;
        for (Field* f : t->st->fields)
            if (f->name == n) return f;
        return nullptr;
    }

    // Parameter and return types, and methods attached to their type.
    void signature(Fn* f)
    {
        InFile in(file, f->pos.file);
        if (!f->tparams.empty() && f->binds.empty())
        {
            // A generic function: only its copies are checked.
            if (!f->ownerName.empty()) fail(f->pos, "methods cannot have <T> types yet");
            return;
        }
        auto oldBinds = binds;
        binds = f->binds.empty() ? nullptr : &f->binds;
        struct Restore
        {
            const std::map<std::string, Type>*& b;
            const std::map<std::string, Type>* old;
            ~Restore() { b = old; }
        } restore{binds, oldBinds};
        if (!f->ownerName.empty())
        {
            TypeExpr te;
            te.name = f->ownerName;
            te.pos = f->pos;
            f->owner = resolve(&te);  // a struct, an enum, or a built-in type like str
            std::string n = f->name.substr(f->ownerName.size() + 1);
            if (f->owner->methods.count(n))
            {
                fail(f->pos, "'" + f->name + "' is already declared on line " +
                             lineOf(f->owner->methods[n]->pos));
            }
            if (findField(f->owner, n))
                fail(f->pos, "'" + f->ownerName + "' already has a field named '" + n + "'");
            f->owner->methods[n] = f;
        }
        for (size_t k = 0; k < f->params.size(); k++)
        {
            Var* p = f->params[k];
            bool self = f->owner && k == 0;
            if (f->ext)
            {
                p->type = resolveC(p->texpr, &p->ck, true);
                continue;
            }
            p->type = resolve(p->texpr, self);
            // A method's self pointer is checked for nil when it is called.
            if (self && p->type->kind == K_PTR) p->sure = true;
        }
        if (f->ext)
        {
            // Nothing more to check: the body is in the DLL.
            f->ret = f->retExpr ? resolveC(f->retExpr, &f->retCk, true) : TY_VOID;
            f->retWritten = f->ret;
            f->state = 2;
            return;
        }
        f->retWritten = resolve(f->retExpr);
    }

    // ---- constants ----

    struct Val
    {
        Type type;
        int64_t num;
        std::string text;
    };

    void evalConst(Const* c)
    {
        if (c->state == 2) return;
        InFile in(file, c->pos.file);
        if (c->state == 1) fail(c->pos, "constant '" + c->name + "' depends on itself");
        c->state = 1;
        Val v = eval(c->init);
        c->type = v.type;
        c->num = v.num;
        c->text = v.text;
        c->state = 2;
    }

    int64_t member(Type t, const std::string& n, Pos p)
    {
        EnumDecl* en = t->en;
        for (size_t k = 0; k < en->items.size(); k++)
            if (en->items[k] == n) return (int64_t)k;
        fail(p, en->name + " has no member '" + n + "'");
    }

    // If e names a type (and not a variable or constant), return it.
    Type typeNamed(Expr* e)
    {
        if (e->kind == E_FIELD)  // math.State
        {
            int f = importOf(e->lhs);
            if (f < 0) return TY_NONE;
            InFile in(file, f);
            Type t = types.get(e->text);
            if (t) notPrivate(e->text, e->pos);
            return t;
        }
        if (e->kind != E_NAME || findVar(e->text) || consts.count(e->text)) return TY_NONE;
        return types.get(e->text);
    }

    // Work out a value while compiling. want: the type expected, if known.
    Val eval(Expr* e, Type want = TY_NONE)
    {
        switch (e->kind)
        {
        case E_INT:
            if (isFloat(want)) return {want, numBits(want, (double)e->num), ""};
            if (isSmall(want))
            {
                if (!fits(want, e->num))
                    fail(e->pos, std::to_string(e->num) + " does not fit in " + want->name);
                return {want, e->num, ""};
            }
            return {TY_INT, e->num, ""};
        case E_FLOAT:
            if (want == TY_F32) return {TY_F32, numBits(TY_F32, bitsF64(e->num)), ""};
            return {TY_F64, e->num, ""};
        case E_BOOL: return {TY_BOOL, e->num, ""};
        case E_STR: return {TY_STR, 0, e->text};
        case E_ENUMVAL: return {e->type, e->num, ""};
        case E_NAME:
        {
            Const* c;
            {
                InFile in(file, e->scope >= 0 ? e->scope : file);
                c = consts.get(e->text);
            }
            if (!c)
            {
                fail(e->pos, "only values known while compiling are allowed here; '" +
                             e->text + "' is not a constant");
            }
            evalConst(c);
            Val v = {c->type, c->num, c->text};
            if (c->type == TY_INT && isSmall(want))
            {
                if (!fits(want, v.num))
                    fail(e->pos, "'" + c->name + "' (" + std::to_string(v.num) + ") does not fit in " + want->name);
                v.type = want;
            }
            if (c->type == TY_F64 && want == TY_F32) v = {TY_F32, numBits(TY_F32, bitsF64(v.num)), ""};
            return isFloat(want) && c->type == TY_INT ? asFloat(v, want) : v;
        }
        case E_FIELD:
        {
            int f = importOf(e->lhs);
            if (f >= 0)  // math.MAX
            {
                notPrivate(e->text, e->pos);
                e->kind = E_NAME;
                e->scope = f;
                return eval(e, want);
            }
            Type t = typeNamed(e->lhs);
            if (t && t->kind == K_ENUM) return {t, member(t, e->text, e->pos), ""};
            fail(e->pos, "only values known while compiling are allowed here");
        }
        case E_DOTNAME:
            if (!want || want->kind != K_ENUM) fail(e->pos, unknownEnum(e));
            return {want, member(want, e->text, e->pos), ""};
        case E_NIL:
            if (!want || want->kind != K_PTR)
                fail(e->pos, "nil needs a pointer type here, like 'next: ^Node = nil'");
            return {want, 0, ""};
        case E_UNARY:
        {
            Val v = eval(e->lhs, isNum(want) ? want : TY_NONE);
            unaryType(e, v.type);
            if (isFloat(v.type))
            {
                v.num = f64Bits(-bitsF64(v.num));
            }
            else if (e->op == T_MINUS)
            {
                v.num = (int64_t)(0 - (u64)v.num);
                if (!fits(v.type, v.num))
                    fail(e->pos, std::to_string(v.num) + " does not fit in " + v.type->name);
            }
            else if (e->op == T_TILDE)
            {
                v.num = wrap(v.type, ~v.num);
            }
            else
            {
                v.num = !v.num;
            }
            return v;
        }
        case E_BINARY:
        {
            Val l = eval(e->lhs, isNum(want) ? want : TY_NONE);
            Val r = eval(e->rhs, l.type);
            // everything here is a constant, so ints join floats freely
            if (isFloat(l.type) && isInt(r.type)) r = asFloat(r, l.type);
            if (isFloat(r.type) && isInt(l.type)) l = asFloat(l, r.type);
            Type t = binaryType(e, l.type, r.type);
            if (isFloat(l.type))
            {
                int64_t n = evalF64(e->op, bitsF64(l.num), bitsF64(r.num));
                if (t == TY_F32) n = numBits(TY_F32, bitsF64(n));
                return {t, n, ""};
            }
            int64_t a = l.num, b = r.num;
            int64_t n = 0;
            switch (e->op)
            {
            case T_PLUS: n = (int64_t)((u64)a + (u64)b); break;
            case T_MINUS: n = (int64_t)((u64)a - (u64)b); break;
            case T_STAR: n = (int64_t)((u64)a * (u64)b); break;
            case T_SLASH:
            case T_PERCENT:
                if (b == 0) fail(e->pos, "division by zero");
                if (a == INT64_MIN && b == -1) n = e->op == T_SLASH ? a : 0;
                else n = e->op == T_SLASH ? a / b : a % b;
                break;
            case T_EQ: n = a == b; break;
            case T_NE: n = a != b; break;
            case T_LT: n = a < b; break;
            case T_LE: n = a <= b; break;
            case T_GT: n = a > b; break;
            case T_GE: n = a >= b; break;
            case T_AND: n = a && b; break;
            case T_OR: n = a || b; break;
            case T_AMP: n = a & b; break;
            case T_PIPE: n = a | b; break;
            case T_TILDE: n = a ^ b; break;
            case T_SHL: n = (int64_t)((u64)a << (b & 63)); break;
            case T_SHR: n = a >> (b & 63); break;
            default: break;
            }
            if (isSmall(t)) n = wrap(t, n);
            return {t, n, ""};
        }
        default:
            fail(e->pos, "only values known while compiling are allowed here");
        }
    }

    // The bits of d as an f64, rounded to an f32 first if t is f32.
    static int64_t numBits(Type t, double d)
    {
        if (t == TY_F32) return f64Bits((double)(float)d);
        return f64Bits(d);
    }

    // An int constant as the float type ft.
    static Val asFloat(Val v, Type ft)
    {
        if (isInt(v.type)) return {ft, numBits(ft, (double)v.num), ""};
        return v;
    }

    // An f64 known while compiling: 2.5, -0.5, SPEED.
    static bool f64Const(Expr* e)
    {
        if (e->type != TY_F64) return false;
        switch (e->kind)
        {
        case E_FLOAT: return true;
        case E_NAME: return e->con != nullptr;
        case E_UNARY: return f64Const(e->lhs) || intConst(e->lhs);
        case E_BINARY:
            return (f64Const(e->lhs) || intConst(e->lhs)) && (f64Const(e->rhs) || intConst(e->rhs));
        default: return false;
        }
    }

    // Can e (of type from, known while compiling) become a 'to'? Whole
    // numbers join any number type; f64 numbers join f32.
    static bool adapts(Expr* e, Type from, Type to)
    {
        if (from == to || !isNum(to)) return false;
        if (from == TY_INT) return intConst(e);
        if (from == TY_F64 && to == TY_F32) return f64Const(e);
        return false;
    }

    // Make the constant e a value of type 'to' (see adapts).
    void constTo(Expr* e, Type to)
    {
        Val v = eval(e);
        if (isFloat(to))
        {
            double d = v.type == TY_INT ? (double)v.num : bitsF64(v.num);
            e->kind = E_FLOAT;
            e->num = numBits(to, d);
        }
        else
        {
            if (!fits(to, v.num)) fail(e->pos, std::to_string(v.num) + " does not fit in " + to->name);
            e->kind = E_INT;
            e->num = v.num;
        }
        e->lhs = e->rhs = nullptr;
        e->con = nullptr;
        e->type = to;
    }

    // Two sides of an operator: a constant on one side takes the type of
    // the other (x + 1 with x a u8, 2 * speed with speed an f64).
    void join(Expr* x, Type& a, Expr* y, Type& b)
    {
        if (a == b) return;
        if (adapts(x, a, b))
        {
            constTo(x, b);
            a = b;
        }
        else if (adapts(y, b, a))
        {
            constTo(y, a);
            b = a;
        }
    }

    // A whole number known while compiling: 2, -3, WIDTH, WIDTH - 1.
    // (Checked expressions only.)
    static bool intConst(Expr* e)
    {
        if (e->type != TY_INT) return false;
        switch (e->kind)
        {
        case E_INT: return true;
        case E_NAME: return e->con != nullptr;
        case E_UNARY: return intConst(e->lhs);
        case E_BINARY: return intConst(e->lhs) && intConst(e->rhs);
        default: return false;
        }
    }

    // Where an f64 is expected, a whole number known while compiling
    // becomes one: it is worked out as an int (7 / 2 is 3), then made
    // an f64.
    void constToF64(Expr* e) { constTo(e, TY_F64); }

    // The result of an f64 operation: the bits of an f64, or 0/1.
    static int64_t evalF64(Tok op, double a, double b)
    {
        switch (op)
        {
        case T_PLUS: return f64Bits(a + b);
        case T_MINUS: return f64Bits(a - b);
        case T_STAR: return f64Bits(a * b);
        case T_SLASH: return f64Bits(a / b);
        case T_EQ: return a == b;
        case T_NE: return a != b;
        case T_LT: return a < b;
        case T_LE: return a <= b;
        case T_GT: return a > b;
        default: return a >= b;
        }
    }

    static std::string unknownEnum(Expr* e)
    {
        return "cannot tell which enum '." + e->text +
               "' belongs to here; write the enum's name too, like MyEnum." + e->text;
    }

    // ---- operator types ----

    Type unaryType(Expr* e, Type v)
    {
        if (e->op == T_MINUS)
        {
            if (!isNum(v)) fail(e->pos, "'-' needs a number, got " + typeName(v));
            return v;
        }
        if (e->op == T_TILDE)
        {
            if (!isInt(v)) fail(e->pos, "'~' needs an int, got " + typeName(v));
            return v;
        }
        if (v != TY_BOOL) fail(e->pos, "'!' needs a bool, got " + typeName(v));
        return TY_BOOL;
    }

    Type binaryType(Expr* e, Type l, Type r)
    {
        std::string op = show(e->op);
        std::string got = ", got " + typeName(l) + " and " + typeName(r);
        // Numbers must be the same type: no silent int <-> f64 changes.
        bool nums = l == r && isNum(l);
        bool ints = l == r && isInt(l);
        std::string hint = "";
        if (isNum(l) && isNum(r) && l != r)
            hint = "; change one with " + r->name + "(x) or " + l->name + "(x)";
        switch (e->op)
        {
        case T_SHL: case T_SHR:
            // The count may be any int type.
            if (!isInt(l) || !isInt(r)) fail(e->pos, op + " needs two ints" + got);
            return l;
        case T_PERCENT:
            if (!ints) fail(e->pos, op + " needs two ints of the same type" + got + hint);
            return l;
        case T_AMP: case T_PIPE: case T_TILDE:
            if (l == TY_BOOL && r == TY_BOOL)
                fail(e->pos, op + " is for the bits of ints; for bools use " +
                     (e->op == T_AMP ? "&&" : e->op == T_PIPE ? "||" : "!="));
            if (!ints) fail(e->pos, op + " needs two ints of the same type" + got + hint);
            return l;
        case T_PLUS: case T_MINUS: case T_STAR: case T_SLASH:
            if (!nums) fail(e->pos, op + " needs two numbers of the same type" + got + hint);
            return l;
        case T_LT: case T_LE: case T_GT: case T_GE:
            if (!nums) fail(e->pos, op + " needs two numbers of the same type" + got + hint);
            return TY_BOOL;
        case T_EQ: case T_NE:
            if (l != r || l == TY_VOID) fail(e->pos, op + " needs two values of the same type" + got + hint);
            if (l->kind == K_STRUCT) fail(e->pos, "comparing structs is not supported yet");
            if (l->kind == K_LIST || l->kind == K_ARRAY)
                fail(e->pos, "comparing lists and arrays is not supported yet");
            return TY_BOOL;
        case T_AND: case T_OR:
            if (l != TY_BOOL || r != TY_BOOL) fail(e->pos, op + " needs two bools" + got);
            return TY_BOOL;
        default:
            fail(e->pos, "unknown operator");
        }
    }

    // ---- functions ----

    void checkFn(Fn* f)
    {
        if (f->state != 0) return;
        InFile in(file, f->pos.file);

        // Checking can jump into another function to learn its return
        // type, so save the state of the one we are in.
        Fn* oldCur = cur;
        std::vector<Var*> oldVis = vis;
        int oldLoops = loops;
        auto oldRets = rets;

        cur = f;
        vis.clear();
        loops = 0;
        rets.clear();
        f->state = 1;
        auto oldBinds = binds;
        binds = f->binds.empty() ? nullptr : &f->binds;

        for (Var* p : f->params) declare(p);

        // The last value in a function is its result. main only returns
        // a value (the exit code) when it says '-> int'.
        // An if/else at the end gives a value from each branch.
        bool tailOk = f->name != "main" || f->retWritten != TY_NONE;
        block(f->body, tailOk);
        if (!f->prelude) checked.push_back(f);

        Type t = f->retWritten;
        if (t == TY_NONE) t = rets.empty() ? TY_VOID : rets[0].second;
        for (auto& r : rets)
        {
            if (r.second == t) continue;
            fail(r.first, "'" + f->name + "' returns " + typeName(t) +
                          ", but this gives " + typeName(r.second));
        }
        if (t != TY_VOID && !ends(f->body))
        {
            fail(f->pos, "'" + f->name + "' returns " + typeName(t) +
                         ", so it must end with a return or a value");
        }

        f->ret = t;
        f->state = 2;
        binds = oldBinds;
        cur = oldCur;
        vis = oldVis;
        loops = oldLoops;
        rets = oldRets;
    }

    // True if a block always returns or ends with a value.
    static bool ends(const std::vector<Stmt*>& b)
    {
        if (b.empty()) return false;
        Stmt* s = b.back();
        if (s->kind == S_RETURN || s->tail) return true;
        if (s->kind == S_IF && !s->els.empty()) return ends(s->body) && ends(s->els);
        if (s->kind == S_MATCH)
        {
            for (Arm& a : s->arms)
                if (!ends(a.body)) return false;
            return true;  // a match always covers every case
        }
        return false;
    }

    Var* findVar(const std::string& n)
    {
        for (auto it = vis.rbegin(); it != vis.rend(); ++it)
            if ((*it)->name == n) return *it;
        return nullptr;
    }

    void declare(Var* v)
    {
        const std::string& n = v->name;
        if (Var* old = findVar(n))
            fail(v->pos, "'" + n + "' is already declared on line " + lineOf(old->pos));
        // The built-in library's locals never clash with a program's names.
        if (inPrelude())
        {
            vis.push_back(v);
            return;
        }
        if (consts.count(n)) fail(v->pos, "'" + n + "' is already the name of a constant");
        if (types.count(n)) fail(v->pos, "'" + n + "' is already the name of a type");
        // A local may reuse a built-in name like 'frame' or 'random'.
        if (fns.count(n) && !fns[n]->prelude)
            fail(v->pos, "'" + n + "' is already the name of a function");
        if (imports.count({file, n})) fail(v->pos, "'" + n + "' is already the name of an import");
        if (globals.count(n) && !globals[n]->prelude)
        {
            fail(v->pos, "'" + n + "' is already a global variable (line " +
                         lineOf(globals[n]->pos) + ")");
        }
        vis.push_back(v);
    }

    // ---- statements ----

    void block(std::vector<Stmt*>& list, bool tailOk = false)
    {
        size_t mark = vis.size();
        for (size_t k = 0; k < list.size(); k++)
            stmt(list[k], tailOk && k + 1 == list.size());
        vis.resize(mark);
    }

    void cond(Expr* e)
    {
        Type t = expr(e);
        if (t != TY_BOOL) fail(e->pos, "condition must be a bool, got " + typeName(t));
    }

    void needValue(Expr* e, Type t)
    {
        if (t == TY_VOID) fail(e->pos, "this call gives no value");
        if (isTuple(t))
        {
            std::string names = "a, b";
            for (size_t k = 2; k < t->st->fields.size(); k++) names += ", " + std::string(1, (char)('a' + k));
            fail(e->pos, "this gives " + std::to_string(t->st->fields.size()) +
                         " values; take them with 'var " + names + " = ...'");
        }
    }

    void needType(Expr* e, Type got, Type want, const std::string& what)
    {
        if (got != want)
            fail(e->pos, what + " is " + typeName(want) + ", but the value is " + typeName(got));
    }

    // Can this be assigned to, or have its address taken?
    static bool addressable(Expr* e)
    {
        if (e->kind == E_NAME) return e->var != nullptr;
        if (e->kind == E_DEREF || e->kind == E_MAPAT) return true;
        if (e->kind == E_FIELD) return e->lhs->type->kind == K_PTR || addressable(e->lhs);
        if (e->kind == E_INDEX)
        {
            if (e->lhs->type == TY_STR) return false;  // strings cannot be changed
            return e->lhs->type->kind == K_LIST || addressable(e->lhs);
        }
        return false;
    }

    void stmt(Stmt* s, bool last)
    {
        switch (s->kind)
        {
        case S_EXPR:
        {
            Expr* e = s->e;
            if (e->kind == E_CALL)
            {
                e->type = call(e, true);
                if (last && e->type != TY_VOID)
                {
                    s->tail = true;
                    rets.push_back({e->pos, e->type});
                }
                break;
            }
            expr(e, last ? cur->retWritten : TY_NONE);
            if (!last) fail(e->pos, "this value is not used");
            s->tail = true;
            rets.push_back({e->pos, e->type});
            break;
        }
        case S_VAR:
        {
            Var* v = s->var;
            if (s->unpack)
            {
                // The hidden variable of var a, b = ...
                Type et = expr(s->e);
                if (et == TY_VOID) fail(s->e->pos, "this call gives no value");
                size_t n = isTuple(et) ? et->st->fields.size() : 1;
                if (n != (size_t)s->unpack)
                {
                    fail(s->e->pos, "this gives " + std::to_string(n) + (n == 1 ? " value" : " values") +
                                    ", but there are " + std::to_string(s->unpack) + " names");
                }
                v->type = et;
                declare(v);
                break;
            }
            Type t = resolve(s->texpr);
            if (s->e)
            {
                Type et = expr(s->e, t);
                needValue(s->e, et);
                if (t) needType(s->e, et, t, "'" + v->name + "'");
                t = et;
            }
            else if (t == TY_NONE)
            {
                fail(s->pos, "'" + v->name + "' needs a type or a value, like 'var " +
                             v->name + " = 0'");
            }
            v->type = t;
            declare(v);
            break;
        }
        case S_ASSIGN:
        {
            Expr* target = s->e2;
            if (target->kind == E_NAME)
            {
                const std::string& n = target->text;
                Var* v = lookup(n, target->pos);
                if (!v)
                {
                    if (consts.count(n)) fail(target->pos, "'" + n + "' is a constant and cannot be changed");
                    if (fns.count(n)) fail(target->pos, "'" + n + "' is a function and cannot be changed");
                    fail(target->pos, "unknown name '" + n + "'" + hint(n, valueNames()));
                }
                if (v->isConst) fail(target->pos, "'" + n + "' is a const and cannot be changed");
                if (!v->mut) fail(target->pos, "loop variable '" + n + "' cannot be changed");
                if (isCopy(v)) copyChanged(target->pos, n, v->type);
                target->var = v;
                target->type = v->type;
            }
            else if (target->kind == E_DEREF)
            {
                expr(target);
            }
            else if (target->kind == E_FIELD || target->kind == E_INDEX)
            {
                expr(target);
                // p.x = ... on a struct a fn has only a copy of.
                Expr* root = target;
                while (root->kind == E_FIELD && root->lhs && root->lhs->type && root->lhs->type->kind == K_STRUCT)
                    root = root->lhs;
                if (root != target && root->kind == E_NAME && root->var && isCopy(root->var))
                    copyChanged(target->pos, root->text, root->var->type);
                makeEntry(target);  // m[k] = v makes the entry
                bool global = target->kind == E_NAME && target->var;  // math.score
                if (target->kind == E_INDEX && target->lhs->type == TY_STR)
                    fail(target->pos, "strings cannot be changed; make a new one, like a + b");
                if (!global && ((target->kind != E_FIELD && target->kind != E_INDEX &&
                                 target->kind != E_MAPAT) || !addressable(target)))
                    fail(target->pos, "only variables, their fields and list items can be assigned to");
            }
            else
            {
                fail(target->pos, "only variables and their fields can be assigned to");
            }
            Type et = expr(s->e, target->type);
            needType(s->e, et, target->type, "'" + target->text + "'");
            break;
        }
        case S_IF:
        {
            // Last in a function, with an else: each branch's last value
            // is the function's result.
            bool tail = last && !s->els.empty();
            cond(s->e);
            block(s->body, tail);
            block(s->els, tail);
            break;
        }
        case S_WHILE:
            cond(s->e);
            loops++;
            labels.push_back(s->label);
            block(s->body);
            labels.pop_back();
            loops--;
            break;
        case S_FOR:
        {
            if (s->each)
            {
                forEach(s);
                break;
            }
            Type a = expr(s->e);
            Type b = expr(s->e2);
            if (a != TY_INT) fail(s->e->pos, "range start must be an int, got " + typeName(a));
            if (b != TY_INT) fail(s->e2->pos, "range end must be an int, got " + typeName(b));
            size_t mark = vis.size();
            s->var->type = TY_INT;
            s->var->mut = false;
            declare(s->var);
            loops++;
            labels.push_back(s->label);
            block(s->body);
            labels.pop_back();
            loops--;
            vis.resize(mark);
            break;
        }
        case S_MATCH:
            match(s, last);
            break;
        case S_DEFER:
            noJumps(s->body, false);
            block(s->body);
            break;
        case S_RETURN:
        {
            Type t = TY_VOID;
            if (s->e)
            {
                t = expr(s->e, cur->retWritten);
                if (t == TY_VOID) needValue(s->e, t);  // several values are fine here
            }
            rets.push_back({s->e ? s->e->pos : s->pos, t});
            break;
        }
        case S_BREAK:
        case S_CONTINUE:
        {
            const char* w = s->kind == S_BREAK ? "'break'" : "'continue'";
            if (!loops) fail(s->pos, std::string(w) + " is only allowed inside a loop");
            bool found = s->label.empty();
            for (auto& l : labels) found = found || l == s->label;
            if (!found) fail(s->pos, "no loop around here is called '" + s->label + "'");
            break;
        }
        }
    }

    // for x in list: x is the element itself, so changing x changes it.
    void forEach(Stmt* s)
    {
        Type ct = expr(s->e);
        if (isMap(ct))
        {
            forMap(s);
            return;
        }
        if (ct->kind != K_LIST && ct->kind != K_ARRAY)
            fail(s->e->pos, "a for loop goes over a range, a list or an array, not " + typeName(ct));
        size_t mark = vis.size();
        s->var->type = ct->elem;
        s->var->ref = true;
        declare(s->var);
        if (s->var2)
        {
            s->var2->type = TY_INT;
            s->var2->mut = false;
            declare(s->var2);
        }
        loops++;
        labels.push_back(s->label);
        block(s->body);
        labels.pop_back();
        loops--;
        vis.resize(mark);
    }

    // for k, v in m: becomes a loop over the entries,
    //     for (i) in 0..m.len { var k = m.(keys)[(i)]  var v = m.(vals)[(i)]  ... }
    // k and v are copies, in the order the keys were added.
    void forMap(Stmt* s)
    {
        Expr* m = s->e;
        if (!addressable(m)) fail(m->pos, "keep the map in a variable to loop over it");
        Var* at = new Var;
        at->name = "(entry " + std::to_string(++entryCount) + ")";
        at->pos = s->pos;
        auto item = [&](Var* v, int k) {
            Expr* i = new Expr;
            i->kind = E_NAME;
            i->pos = v->pos;
            i->text = at->name;
            Expr* x = new Expr;
            x->kind = E_INDEX;
            x->pos = v->pos;
            x->lhs = mapField(m, k);
            x->rhs = i;
            Stmt* d = new Stmt;
            d->kind = S_VAR;
            d->pos = v->pos;
            d->var = v;
            d->e = x;
            return d;
        };
        std::vector<Stmt*> head = {item(s->var, MAP_KEYS)};
        if (s->var2) head.push_back(item(s->var2, MAP_VALS));
        s->body.insert(s->body.begin(), head.begin(), head.end());
        Expr* zero = new Expr;
        zero->kind = E_INT;
        zero->pos = s->pos;
        Expr* len = new Expr;
        len->kind = E_LEN;
        len->pos = s->pos;
        len->lhs = mapField(m, MAP_KEYS);
        len->type = TY_INT;
        s->var = at;
        s->var2 = nullptr;
        s->each = false;
        s->e = zero;
        s->e2 = len;
        stmt(s, false);  // now a range loop
    }
    int entryCount = 0;
    std::vector<std::string> labels;  // names of the loops we are in ("" if none)

    // A deferred statement runs on the way out of a block, so it cannot
    // jump out itself (a break inside a loop of its own is fine).
    static void noJumps(const std::vector<Stmt*>& list, bool inLoop)
    {
        for (Stmt* s : list)
        {
            bool jump = s->kind == S_RETURN ||
                        (!inLoop && (s->kind == S_BREAK || s->kind == S_CONTINUE));
            if (jump) fail(s->pos, "a deferred statement cannot return, break or continue");
            bool loop = s->kind == S_WHILE || s->kind == S_FOR;
            noJumps(s->body, inLoop || loop);
            noJumps(s->els, inLoop);
            for (Arm& a : s->arms) noJumps(a.body, inLoop);
        }
    }

    // match as a value: checked like a match statement, then made into
    // if x == a || x == b { 1 } else if ... { } else { }
    Type matchValue(Expr* e, Type want)
    {
        Expr* x = e->lhs;
        Type t = expr(x);
        if (!isInt(t) && t != TY_BOOL && t != TY_STR && t->kind != K_ENUM)
            fail(x->pos, "match works on enums, ints, bools and strings, not " + typeName(t));
        if (hasCall(x)) fail(x->pos, "put this value in a variable first; a match used as a value looks at it once per arm");
        std::set<int64_t> seen;
        std::set<std::string> seenText;
        bool other = false;
        for (size_t k = 0; k < e->pats.size(); k++)
        {
            if (e->pats[k].empty())
            {
                if (k + 1 != e->pats.size()) fail(e->args[k]->pos, "'else' must be the last arm of a match");
                other = true;
            }
            for (Expr* p : e->pats[k])
            {
                Val v = eval(p, t);
                if (v.type != t)
                    fail(p->pos, "this case is " + typeName(v.type) + ", but the match is on " + typeName(t));
                bool dup = t == TY_STR ? !seenText.insert(v.text).second : !seen.insert(v.num).second;
                if (dup) fail(p->pos, "this case is already covered");
            }
        }
        if (!other)
        {
            size_t all = t == TY_BOOL ? 2 : t->kind == K_ENUM ? t->en->items.size() : 0;
            if (all == 0) fail(e->pos, "a match on " + typeName(t) + " needs an 'else =>' arm");
            if (seen.size() < all) fail(e->pos, "this match misses some cases (add them, or an 'else =>' arm)");
        }
        // Build the if chain from the last arm back. The last arm needs no
        // test: every other case is covered before it.
        Expr* chain = e->args.back();
        for (size_t k = e->args.size() - 1; k-- > 0;)
        {
            Expr* test = nullptr;
            for (Expr* p : e->pats[k])
            {
                Expr* eq = binaryOf(T_EQ, x, p, p->pos);
                test = test ? binaryOf(T_OR, test, eq, p->pos) : eq;
            }
            Expr* i = new Expr;
            i->kind = E_IF;
            i->pos = e->args[k]->pos;
            i->lhs = test;
            i->rhs = e->args[k];
            i->args = {chain};
            chain = i;
        }
        *e = *chain;
        return expr(e, want);
    }

    static Expr* binaryOf(Tok op, Expr* l, Expr* r, Pos p)
    {
        Expr* e = new Expr;
        e->kind = E_BINARY;
        e->pos = p;
        e->op = op;
        e->lhs = l;
        e->rhs = r;
        return e;
    }

    static bool hasCall(Expr* e)
    {
        if (!e) return false;
        if (e->kind == E_CALL || e->kind == E_LIST || e->kind == E_INTERP || e->kind == E_MAPAT) return true;
        if (hasCall(e->lhs) || hasCall(e->rhs)) return true;
        for (Expr* a : e->args)
            if (hasCall(a)) return true;
        return false;
    }

    void match(Stmt* s, bool last = false)
    {
        Type t = expr(s->e);
        if (isTagged(t))
        {
            matchTagged(s, t);
            t = expr(s->e);
        }
        if (!isInt(t) && t != TY_BOOL && t != TY_STR && t->kind != K_ENUM)
            fail(s->e->pos, "match works on enums, ints, bools and strings, not " + typeName(t));

        std::map<int64_t, Pos> seen;
        std::map<std::string, Pos> seenText;
        bool other = false;
        for (size_t k = 0; k < s->arms.size(); k++)
        {
            Arm& arm = s->arms[k];
            if (arm.other)
            {
                if (k + 1 != s->arms.size()) fail(arm.pos, "'else' must be the last arm of a match");
                other = true;
            }
            for (Expr* p : arm.pats)
            {
                Val v = eval(p, t);
                if (v.type != t)
                    fail(p->pos, "this case is " + typeName(v.type) + ", but the match is on " + typeName(t));
                if (t == TY_STR)
                {
                    auto it = seenText.find(v.text);
                    if (it != seenText.end())
                        fail(p->pos, "this case is already covered on line " + lineOf(it->second));
                    seenText[v.text] = p->pos;
                    arm.texts.push_back(v.text);
                    continue;
                }
                auto it = seen.find(v.num);
                if (it != seen.end())
                    fail(p->pos, "this case is already covered on line " + lineOf(it->second));
                seen[v.num] = p->pos;
                arm.vals.push_back(v.num);
            }
            block(arm.body, last);  // last in a function: each arm gives the result
        }
        if (other) return;

        // Without 'else', every case must be covered.
        if (isInt(t) || t == TY_STR)
            fail(s->pos, "a match on " + typeName(t) + " needs an 'else =>' arm");
        std::string missing;
        if (t == TY_BOOL)
        {
            if (!seen.count(1)) missing += "true";
            if (!seen.count(0)) missing += missing.empty() ? "false" : ", false";
        }
        else
        {
            EnumDecl* en = t->en;
            for (size_t k = 0; k < en->items.size(); k++)
            {
                if (seen.count((int64_t)k)) continue;
                if (!missing.empty()) missing += ", ";
                missing += "." + en->items[k];
            }
        }
        if (!missing.empty())
            fail(s->pos, "this match misses " + missing + " (add them, or an 'else =>' arm)");
    }

    // ---- expressions ----

    // want: the type expected here, if known (lets '.Name' find its
    // enum). interpOk: a string with {values} is allowed here.
    Type expr(Expr* e, Type want = TY_NONE, bool interpOk = false)
    {
        Type t = TY_NONE;
        switch (e->kind)
        {
        case E_INT: t = TY_INT; break;
        case E_FLOAT: t = TY_F64; break;
        case E_BOOL: t = TY_BOOL; break;
        case E_STR: t = TY_STR; break;
        case E_ENUMVAL: t = e->type; break;
        case E_FNREF: t = e->type; break;  // already checked
        case E_CALLBACK: case E_RETYPE: return e->type;
        case E_MAPAT: t = e->type; break;
        case E_MATCH: return matchValue(e, want);
        case E_ADDR:
        {
            Expr* x = e->lhs;
            Type xt = expr(x);
            if (x->kind == E_MAPAT) fail(e->pos, "a map's values can move as it grows, so '&' cannot point at one");
            if (!addressable(x)) fail(e->pos, "'&' needs a variable, a field or a list item");
            bool listItem = x->kind == E_INDEX && x->lhs->type->kind == K_LIST;
            if (packed(xt) && xt->kind == K_INT && !xt->unsig && !listItem)
                fail(e->pos, "'&' of an i8 works on list items only; use an int");
            if (xt == TY_F32 && !listItem)
                fail(e->pos, "'&' of an f32 works on list items only (a ^f32 points at 4 bytes, as in C); use an f64");
            if (x->kind == E_NAME && x->var) x->var->addrTaken = true;
            t = ptrTo(xt);
            break;
        }
        case E_INTERP:
            (void)interpOk;
            for (Expr* part : e->args)
            {
                needValue(part, expr(part));
                printed(part->type, part->pos);
            }
            t = TY_STR;
            break;
        case E_INDEX: t = index(e); break;
        case E_LIST: t = listLit(e, want); break;
        case E_LEN: t = TY_INT; break;
        case E_NAME: t = name(e); break;
        case E_CALL:
            if (e->lhs->kind == E_DOTNAME && isTagged(want))
                return makeVariant(e, want, e->lhs->text, e->lhs->pos);  // .Circle(2.0)
            t = call(e, false);
            break;
        case E_FIELD: t = field(e); break;
        case E_DOTNAME:
            if (isTagged(want)) return makeVariant(e, want, e->text, e->pos);  // .Empty
            if (!want || want->kind != K_ENUM) fail(e->pos, unknownEnum(e));
            e->kind = E_ENUMVAL;
            e->num = member(want, e->text, e->pos);
            t = want;
            break;
        case E_STRUCTLIT: t = structLit(e); break;
        case E_NIL:
            // nil takes the pointer type the place expects (or the C
            // function type: no function).
            if (!want || (want->kind != K_PTR && want->kind != K_CFN))
                fail(e->pos, "nil needs a pointer type here, like 'var p: ^Node = nil'");
            e->kind = E_INT;
            e->num = 0;
            t = want;
            break;
        case E_DEREF:
        {
            Type pt = expr(e->lhs);
            if (pt->kind != K_PTR) fail(e->pos, "'^' needs a pointer, got " + typeName(pt));
            t = pt->elem;
            break;
        }
        case E_UNARY: t = unaryType(e, expr(e->lhs)); break;
        case E_TUPLE:
        {
            // return a, b: the values become a struct literal of their tuple.
            bool fit = isTuple(want) && want->st->fields.size() == e->args.size();
            std::vector<Type> ts;
            for (size_t k = 0; k < e->args.size(); k++)
            {
                Type at = expr(e->args[k], fit ? want->st->fields[k]->type : TY_NONE);
                needValue(e->args[k], at);
                ts.push_back(at);
            }
            t = tupleOf(ts);
            e->kind = E_STRUCTLIT;
            e->fields = t->st->fields;
            break;
        }
        case E_IF:
        {
            Type c = expr(e->lhs);
            if (c != TY_BOOL) fail(e->lhs->pos, "the condition of 'if' must be a bool, got " + typeName(c));
            Expr* x = e->rhs;
            Expr* y = e->args[0];
            Type a = x->kind == E_DOTNAME || x->kind == E_NIL ? TY_NONE : expr(x, want);
            Type b = expr(y, want ? want : a);
            if (!a) a = expr(x, want ? want : b);
            needValue(x, a);
            needValue(y, b);
            // if c { 1 } else { 2.5 }: the whole number becomes an f64.
            join(x, a, y, b);
            if (a != b)
                fail(e->pos, "both branches of this 'if' must give the same type, got " +
                             typeName(a) + " and " + typeName(b));
            t = a;
            break;
        }
        case E_BINARY:
        {
            // The left side's type helps the right side: s == .Walk
            Type l, r;
            if (e->op == T_PLUS && e->lhs->kind != E_DOTNAME)
            {
                l = expr(e->lhs);
                if (l == TY_STR)
                {
                    // a + b on strings is "{a}{b}"
                    r = expr(e->rhs);
                    if (r != TY_STR)
                        fail(e->pos, "'+' joins two strings, got str and " + typeName(r) +
                                     "; use \"{a}{b}\" for other values");
                    Expr* x = e->lhs;
                    Expr* y = e->rhs;
                    e->kind = E_INTERP;
                    // One string made of all the parts: a + "{b}" + c is
                    // "{a}{b}{c}", not strings inside strings.
                    e->args.clear();
                    for (Expr* side : {x, y})
                    {
                        if (side->kind == E_INTERP) e->args.insert(e->args.end(), side->args.begin(), side->args.end());
                        else e->args.push_back(side);
                    }
                    e->lhs = e->rhs = nullptr;
                    t = TY_STR;
                    break;
                }
                r = expr(e->rhs, l);
                join(e->lhs, l, e->rhs, r);
            }
            else if (e->lhs->kind == E_DOTNAME || e->lhs->kind == E_NIL)
            {
                r = expr(e->rhs);
                l = expr(e->lhs, r);
            }
            else
            {
                l = expr(e->lhs);
                r = expr(e->rhs, l);
                // 2 * x, x * (WIDTH - 1): a constant whole number next to
                // an f64 becomes an f64 (and next to a u8, a u8).
                if (e->op != T_SHL && e->op != T_SHR) join(e->lhs, l, e->rhs, r);
            }
            bool order = e->op == T_LT || e->op == T_LE || e->op == T_GT || e->op == T_GE;
            if (order && l == TY_STR && r == TY_STR)
            {
                // a < b on strings: _smolder_str_cmp(a, b) < 0
                Expr* c = new Expr;
                c->pos = e->pos;
                internalCall(c, "_smolder_str_cmp", {e->lhs, e->rhs});
                Expr* zero = new Expr;
                zero->kind = E_INT;
                zero->pos = e->pos;
                zero->type = TY_INT;
                e->lhs = c;
                e->rhs = zero;
                l = r = TY_INT;
            }
            t = binaryType(e, l, r);
            break;
        }
        }
        e->type = t;
        if (want && adapts(e, t, want))
        {
            constTo(e, want);
            t = want;
        }
        if (want && want->kind == K_CFN && t && t->kind == K_FN)
        {
            callback(e, t, want);  // a Smolder function handed to C
            t = want;
        }
        return t;
    }

    Type name(Expr* e)
    {
        if (e->fn && e->fn->lambda) return fnValue(e, e->fn);
        const std::string& n = e->text;
        InFile in(file, e->scope >= 0 ? e->scope : file);
        if (Var* v = lookup(n, e->pos, e->scope >= 0))
        {
            e->var = v;
            return v->type;
        }
        if (Const* c = consts.get(n))
        {
            evalConst(c);
            e->con = c;
            return c->type;
        }
        if (e->scope >= 0 && !fns.count(n) && !types.count(n))
            fail(e->pos, "'" + fileName(e->scope) + "' has no '" + n + "'");
        if (types.count(n)) fail(e->pos, "'" + n + "' is a type, not a value");
        if (builtin(n)) fail(e->pos, "'" + n + "' is built in; call it with ()");
        if (Fn* g = fns.get(n); g && !hidden(n)) return fnValue(e, g);
        if (n == "console") fail(e->pos, "unknown name 'console'; to show something, use print(...)");
        fail(e->pos, "unknown name '" + n + "'" + hint(n, valueNames()));
    }

    // A function used as a value: var f = add
    Type fnValue(Expr* e, Fn* g)
    {
        if (g->ext) fail(e->pos, "extern functions cannot be used as values yet; wrap it in a function");
        if (g->owner) fail(e->pos, "methods cannot be used as values yet; wrap it in a function");
        if (!g->tparams.empty() && g->binds.empty())
            fail(e->pos, "'" + g->name + "' works for any type (it has <...>), so it cannot be a value; wrap it in a fn");
        if (g->lambda && g->state == 0)
        {
            g->outer = vis;  // it may use these
            g->parent = cur;
            checkFn(g);
        }
        Type ret = g->retWritten;
        if (!ret)
        {
            checkFn(g);
            if (g->state == 1)
            {
                fail(e->pos, "'" + g->name + "' is still being checked, so its return type must be "
                             "written, like '" + g->name + " :: fn(...) -> int'");
            }
            ret = g->ret;
        }
        std::vector<Type> ps;
        for (Var* p : g->params) ps.push_back(p->type);
        e->kind = E_FNREF;
        e->fn = g;
        cur->calls.push_back(g);
        return fnType(ps, ret);
    }

    // ---- enums with values ----

    // Shape.Circle(2.0) or .Empty: a struct literal of the tag and values.
    Type makeVariant(Expr* e, Type t, const std::string& name, Pos at)
    {
        EnumDecl* en = t->st->tagged;
        int64_t k = member(en->type, name, at);
        std::vector<Field*>& d = en->data[(size_t)k];
        if (e->args.size() != d.size())
        {
            fail(at, "." + name + " takes " + count(d.size()) + ", got " + std::to_string(e->args.size()));
        }
        Expr* tag = new Expr;
        tag->kind = E_ENUMVAL;
        tag->pos = at;
        tag->num = k;
        tag->type = en->type;
        std::vector<Expr*> args = {tag};
        e->fields = {t->st->fields[0]};
        for (size_t j = 0; j < d.size(); j++)
        {
            Type vt = expr(e->args[j], d[j]->type);
            needValue(e->args[j], vt);
            needType(e->args[j], vt, d[j]->type, "'" + d[j]->name.substr(d[j]->name.find('.') + 1) + "'");
            args.push_back(e->args[j]);
            e->fields.push_back(d[j]);
        }
        e->kind = E_STRUCTLIT;
        e->args = args;
        e->lhs = nullptr;
        e->type = t;
        return t;
    }

    // match on an enum with values: the match looks at the tag, and an
    // arm like .Circle(r) starts with 'var r = x.Circle.radius'.
    void matchTagged(Stmt* s, Type t)
    {
        Expr* x = s->e;
        if (hasCall(x)) fail(x->pos, "put this value in a variable first, then match on it");
        EnumDecl* en = t->st->tagged;
        auto fieldOf = [&](const std::string& n, Pos at) {
            Expr* f = new Expr;
            f->kind = E_FIELD;
            f->pos = at;
            f->lhs = x;
            f->text = n;
            return f;
        };
        for (Arm& arm : s->arms)
        {
            for (Expr*& p : arm.pats)
            {
                if (p->kind != E_CALL || p->lhs->kind != E_DOTNAME) continue;
                std::string name = p->lhs->text;
                if (arm.pats.size() > 1) fail(p->pos, "an arm that takes out values can have only one case");
                int64_t k = member(en->type, name, p->pos);
                std::vector<Field*>& d = en->data[(size_t)k];
                if (p->args.size() != d.size())
                    fail(p->pos, "." + name + " has " + std::to_string(d.size()) + " values, but " +
                                 std::to_string(p->args.size()) + " names are given");
                std::vector<Stmt*> head;
                for (size_t j = 0; j < d.size(); j++)
                {
                    Expr* n = p->args[j];
                    if (n->kind != E_NAME) fail(n->pos, "write a name here, to take out the value");
                    if (n->text == "_") continue;
                    Stmt* v = new Stmt;
                    v->kind = S_VAR;
                    v->pos = n->pos;
                    v->var = new Var;
                    v->var->name = n->text;
                    v->var->pos = n->pos;
                    v->e = fieldOf(d[j]->name, n->pos);
                    head.push_back(v);
                }
                arm.body.insert(arm.body.begin(), head.begin(), head.end());
                p = p->lhs;  // just .Circle
            }
        }
        s->e = fieldOf("(tag)", x->pos);
    }

    // ---- generic functions ----

    // Match a parameter's written type against an argument's type, and
    // note what each T stands for.
    void bind(TypeExpr* te, Type t, std::map<std::string, Type>& b, Pos at)
    {
        if (!te || !t) return;
        if (te->generic)
        {
            if (te->ptr)  // ^T
            {
                if (t->kind != K_PTR) return;
                t = t->elem;
            }
            auto it = b.find(te->name);
            if (it == b.end()) b[te->name] = t;
            else if (it->second != t)
                fail(at, te->name + " is " + it->second->name + " here, but this is " + t->name);
            return;
        }
        if (te->list && t->kind == K_LIST) bind(te->elem, t->elem, b, at);
        if (te->count && t->kind == K_ARRAY) bind(te->elem, t->elem, b, at);
        if (te->key && isMap(t))
        {
            bind(te->key, t->key, b, at);
            bind(te->elem, t->elem, b, at);
        }
        if (te->fn && t->kind == K_FN && te->params.size() == t->params.size())
        {
            for (size_t k = 0; k < te->params.size(); k++) bind(te->params[k], t->params[k], b, at);
            if (te->ret) bind(te->ret, t->ret, b, at);
        }
    }

    // The copy of generic function g for the types of e's arguments.
    Fn* copyFor(Fn* g, Expr* e, size_t first)
    {
        size_t nArgs = g->params.size() - first;
        if (e->args.size() != nArgs)
            fail(e->pos, "'" + g->name + "' takes " + count(nArgs) + ", got " + std::to_string(e->args.size()));
        std::map<std::string, Type> b;
        for (size_t k = 0; k < e->args.size(); k++)
        {
            Var* p = g->params[first + k];
            Type t = expr(e->args[k]);
            needValue(e->args[k], t);
            bind(p->texpr, t, b, e->args[k]->pos);
        }
        std::vector<Type> key;
        std::string name = g->name + "[";
        for (const std::string& n : g->tparams)
        {
            if (!b.count(n)) fail(e->pos, "cannot tell what " + n + " is in this call to '" + g->name + "'; use it in a parameter");
            name += (key.empty() ? "" : ", ") + b[n]->name;
            key.push_back(b[n]);
        }
        Fn*& c = g->copies[key];
        if (c) return c;
        c = copyFn(g, b);
        c->name = name + "]";
        signature(c);
        return c;
    }

    Fn* copyFn(Fn* g, const std::map<std::string, Type>& b)
    {
        Fn* c = new Fn(*g);
        c->tparams.clear();
        c->copies.clear();
        c->binds = b;
        c->state = 0;
        c->label = -1;
        c->calls.clear();
        c->outer.clear();
        c->captures.clear();
        c->params.clear();
        for (Var* p : g->params) c->params.push_back(new Var(*p));
        c->body = copyList(g->body, b);
        m.fns.push_back(c);
        return c;
    }

    Expr* copyExpr(Expr* e, const std::map<std::string, Type>& b)
    {
        if (!e) return nullptr;
        Expr* c = new Expr(*e);
        c->lhs = copyExpr(e->lhs, b);
        c->rhs = copyExpr(e->rhs, b);
        for (Expr*& x : c->args) x = copyExpr(x, b);
        for (auto& ps : c->pats)
            for (Expr*& x : ps) x = copyExpr(x, b);
        if (e->fn && e->fn->lambda)
        {
            // A fn written inside: a copy of its own, with the same T.
            Fn* f = copyFn(e->fn, b);
            signature(f);
            c->fn = f;
        }
        return c;
    }

    std::vector<Stmt*> copyList(const std::vector<Stmt*>& list, const std::map<std::string, Type>& b)
    {
        std::vector<Stmt*> out;
        for (Stmt* s : list) out.push_back(copyStmt(s, b));
        return out;
    }

    Stmt* copyStmt(Stmt* s, const std::map<std::string, Type>& b)
    {
        Stmt* c = new Stmt(*s);
        c->e = copyExpr(s->e, b);
        c->e2 = copyExpr(s->e2, b);
        if (s->var) c->var = new Var(*s->var);
        if (s->var2) c->var2 = new Var(*s->var2);
        c->body = copyList(s->body, b);
        c->els = copyList(s->els, b);
        for (Arm& a : c->arms)
        {
            for (Expr*& x : a.pats) x = copyExpr(x, b);
            a.body = copyList(a.body, b);
        }
        return c;
    }

    // Call a function value (a variable, field or list item of type fn(...)).
    Type callValue(Expr* e, Type ft)
    {
        e->fn = nullptr;
        e->lhs->type = ft;
        if (e->args.size() != ft->params.size())
            fail(e->pos, "this " + ft->name + " takes " + count(ft->params.size()) + ", got " +
                         std::to_string(e->args.size()));
        for (size_t k = 0; k < e->args.size(); k++)
        {
            Type t = expr(e->args[k], ft->params[k]);
            needValue(e->args[k], t);
            needType(e->args[k], t, ft->params[k], "argument " + std::to_string(k + 1));
        }
        return ft->ret;
    }

    // T(x) for a C function type T: the address x (an int, say from
    // GetProcAddress), as a function that can be called.
    Type retype(Expr* e, Type ct, const std::string& name)
    {
        if (e->args.size() != 1) fail(e->pos, name + "(...) takes one value: the function's address");
        Expr* x = e->args[0];
        Type t = expr(x, ct);
        needValue(x, t);
        if (t != TY_INT && t->kind != K_CFN)
            fail(x->pos, name + "(...) takes a C function's address (an int), got " + typeName(t));
        e->kind = E_RETYPE;
        e->lhs = x;
        e->args.clear();
        e->fn = nullptr;
        e->type = ct;
        return ct;
    }

    // a.b: a field, an enum member like State.Idle, or a name from an
    // import like math.MAX.
    Type field(Expr* e)
    {
        int f = importOf(e->lhs);
        if (f >= 0)
        {
            notPrivate(e->text, e->pos);
            e->kind = E_NAME;
            e->scope = f;
            return name(e);
        }
        if (Type t = typeNamed(e->lhs))
        {
            if (isTagged(t)) return makeVariant(e, t, e->text, e->pos);  // Shape.Empty
            if (t->kind == K_ENUM)
            {
                e->kind = E_ENUMVAL;
                e->num = member(t, e->text, e->pos);
                return t;
            }
            if (t->methods.count(e->text))
                fail(e->pos, "'" + t->name + "." + e->text + "' is a function; call it with ()");
            fail(e->pos, "'" + t->name + "' is a type; make a value with " + t->name + "{...}");
        }
        Type bt = expr(e->lhs);
        if (e->text == "len" &&
            (bt->kind == K_LIST || bt->kind == K_ARRAY || bt->kind == K_STR))
        {
            e->kind = E_LEN;
            return TY_INT;
        }
        if (e->text == "len" && isMap(bt))
        {
            e->kind = E_LEN;  // the length of its keys list
            e->lhs = mapField(e->lhs, MAP_KEYS);
            return TY_INT;
        }
        if (isMap(bt) && e->text[0] != '(')  // (keys) and friends are made by the compiler
            fail(e->pos, bt->name + " has no field '" + e->text + "'; use m[key]");
        Type st = bt->kind == K_PTR ? bt->elem : bt;
        if (Field* f = findField(st, e->text))
        {
            e->field = f;
            return f->type;
        }
        if (st->methods.count(e->text))
            fail(e->pos, "'" + e->text + "' is a method; call it with ()");
        if (e->text == "length" || e->text == "size" || e->text == "count" || e->text == "Length")
            if (bt->kind == K_LIST || bt == TY_STR || isMap(bt) || bt->kind == K_ARRAY)
                fail(e->pos, typeName(bt) + " has no field '" + e->text + "'; the length is '.len'");
        if (st->kind != K_STRUCT) fail(e->pos, typeName(bt) + " has no fields");
        std::vector<std::string> all = fieldNames(st);
        fail(e->pos, st->name + " has no field '" + e->text + "'" + hint(e->text, all));
    }

    Type index(Expr* e)
    {
        Type bt = expr(e->lhs);
        if (isMap(bt)) return mapIndex(e, bt);
        if (bt == TY_STR)  // s[i]: the number of the character at i
        {
            Type it = expr(e->rhs);
            if (it != TY_INT) fail(e->rhs->pos, "an index must be an int, got " + typeName(it));
            return TY_INT;
        }
        if (bt->kind != K_LIST && bt->kind != K_ARRAY)
            fail(e->pos, typeName(bt) + " cannot be indexed with [ ]");
        Type it = expr(e->rhs);
        if (it != TY_INT) fail(e->rhs->pos, "an index must be an int, got " + typeName(it));
        if (bt->kind == K_ARRAY && e->rhs->kind == E_INT &&
            (e->rhs->num < 0 || e->rhs->num >= bt->count))
        {
            fail(e->rhs->pos, "index " + std::to_string(e->rhs->num) + " is outside " +
                              bt->name + " (0 to " + std::to_string(bt->count - 1) + ")");
        }
        return bt->elem;
    }

    // [a, b, c]: a list, or an array when one is expected.
    Type listLit(Expr* e, Type want)
    {
        Type el = TY_NONE;
        size_t first = 0;
        if (want && (want->kind == K_LIST || want->kind == K_ARRAY))
        {
            el = want->elem;
        }
        else
        {
            if (e->args.empty()) fail(e->pos, "an empty list needs a type, like 'var a: []int'");
            el = expr(e->args[0]);
            needValue(e->args[0], el);
            first = 1;
        }
        for (size_t k = first; k < e->args.size(); k++)
        {
            Type t = expr(e->args[k], el);
            needValue(e->args[k], t);
            needType(e->args[k], t, el, "this list holds " + typeName(el) + ", so each item");
        }
        if (want && want->kind == K_ARRAY)
        {
            if ((int64_t)e->args.size() != want->count)
            {
                fail(e->pos, want->name + " needs " + std::to_string(want->count) +
                             " values, got " + std::to_string(e->args.size()));
            }
            return want;
        }
        return listOf(el);
    }

    // Make e a call of a built-in library function, with arguments that
    // are already checked.
    Type internalCall(Expr* e, const std::string& name, const std::vector<Expr*>& args)
    {
        Fn* g = fns.get(name);
        if (!g) fail(e->pos, "internal error: no " + name);
        Expr* c = new Expr;
        c->kind = E_NAME;
        c->pos = e->pos;
        c->text = name;
        e->kind = E_CALL;
        e->lhs = c;
        e->args = args;
        e->self = nullptr;
        e->listOp = 0;
        e->fn = g;
        cur->calls.push_back(g);
        checkFn(g);
        e->type = g->ret;
        return g->ret;
    }

    // list.add(x) and the other list methods.
    Type listCall(Expr* e, Type lt)
    {
        const std::string& n = e->lhs->text;
        Type el = lt->elem;
        auto item = [&](Expr* x) {
            Type t = expr(x, el);
            needValue(x, t);
            needType(x, t, el, "this list holds " + typeName(el) + ", so the item");
        };
        auto at = [&](Expr* x) { intArg(x, "the index"); };
        Type ret = TY_VOID;
        if (n == "add")
        {
            argCount(e, 1);
            item(e->args[0]);
            e->listOp = LOP_ADD;
        }
        else if (n == "insert")
        {
            argCount(e, 2);
            at(e->args[0]);
            item(e->args[1]);
            e->listOp = LOP_INSERT;
        }
        else if (n == "remove")
        {
            argCount(e, 1);
            at(e->args[0]);
            e->listOp = LOP_REMOVE;
        }
        else if (n == "pop")
        {
            argCount(e, 0);
            e->listOp = LOP_POP;
            ret = el;
        }
        else if (n == "clear")
        {
            argCount(e, 0);
            e->listOp = LOP_CLEAR;
        }
        else if (n == "sort_by")
        {
            // list.sort_by(less) is sort_by(list, less), from the library.
            Expr* name = new Expr;
            name->kind = E_NAME;
            name->pos = e->lhs->pos;
            name->text = "sort_by";
            Expr* list = e->lhs->lhs;
            e->lhs = name;
            e->args.insert(e->args.begin(), list);
            return call(e, true);
        }
        else if (n == "sort")
        {
            // Small ints are kept as ints, so they share that sort; f32
            // items take 4 bytes, so they have their own.
            argCount(e, 0);
            std::string w = packed(el) || el == TY_F32 ? el->name : isInt(el) ? "int" : isFloat(el) ? "f64" : el == TY_STR ? "str" : "";
            const char* which = w.empty() ? nullptr : w.c_str();
            if (!which) fail(e->lhs->pos, "sort works on lists of numbers and strings, not " + lt->name);
            return internalCall(e, std::string("_smolder_sort_") + which, {e->lhs->lhs});
        }
        else
        {
            static const std::map<std::string, std::string> other = {
                {"push", "add"}, {"append", "add"}, {"push_back", "add"}, {"delete", "remove"}, {"splice", "remove"},
                {"length", "len"}, {"size", "len"}, {"count", "len"}, {"empty", "clear"}};
            std::string h = other.count(n) ? "; use '" + other.at(n) + "'" : "";
            fail(e->lhs->pos, lt->name + " has no method '" + n +
                              "' (lists have add, insert, remove, pop, clear, sort and len)" + h);
        }
        e->self = e->lhs->lhs;
        return ret;
    }

    // A struct literal used as a field default: each value it sets,
    // worked out now, at its offset (literals inside it are followed).
    void defaults(Expr* e, Type st, int base, std::vector<Field::Sub>& out)
    {
        for (size_t k = 0; k < e->args.size(); k++)
        {
            Field* g = findField(st, e->names[k]);
            if (!g) fail(e->namePos[k], st->name + " has no field '" + e->names[k] + "'" + hint(e->names[k], fieldNames(st)));
            Expr* x = e->args[k];
            if (x->kind == E_STRUCTLIT)
            {
                Type lt = literalType(x);
                if (lt != g->type)
                    fail(x->pos, "'" + g->name + "' is " + typeName(g->type) + ", but this is " + typeName(lt));
                natural(lt, base + g->off, out);  // what g's own default set, undone
                defaults(x, lt, base + g->off, out);
                continue;
            }
            if (g->type->kind == K_LIST || g->type->kind == K_ARRAY || isMap(g->type))
                fail(x->pos, "a list field starts empty; add to it after making the struct");
            Val v = eval(x, g->type);
            if (v.type != g->type)
                fail(x->pos, "'" + g->name + "' is " + typeName(g->type) + ", but this is " + typeName(v.type));
            Field::Sub s;
            s.off = base + g->off;
            s.value.type = g->type;
            s.value.hasDef = true;
            s.value.num = v.num;
            s.value.text = v.text;
            out.push_back(s);
        }
    }

    // Set every plain field of a struct st at base to st's own defaults
    // (for a literal written over a field whose default was another one).
    void natural(Type st, int base, std::vector<Field::Sub>& out)
    {
        if (st->st->cLayout) return;
        for (Field* h : st->st->fields)
        {
            Type ht = h->type;
            if (ht->kind == K_STRUCT)
            {
                natural(ht, base + h->off, out);
                for (Field::Sub& s : h->subs)
                {
                    Field::Sub c = s;
                    c.off += base + h->off;
                    out.push_back(c);
                }
            }
            else if (ht->kind != K_LIST && ht->kind != K_ARRAY && !isMap(ht))
            {
                Field::Sub c;
                c.off = base + h->off;
                c.value.type = ht;
                c.value.hasDef = h->hasDef;
                c.value.num = h->num;
                c.value.text = h->text;
                out.push_back(c);
            }
        }
    }

    // The struct a literal names.
    Type literalType(Expr* e)
    {
        Type st;
        {
            int f = file;
            if (!e->qual.empty())
            {
                auto im = imports.find({file, e->qual});
                if (im == imports.end()) fail(e->pos, "unknown import '" + e->qual + "'");
                f = im->second;
                notPrivate(e->text, e->pos);
            }
            InFile in(file, f);
            st = types.get(e->text);
        }
        if (!st || st->kind != K_STRUCT) fail(e->pos, "unknown struct '" + e->text + "'");
        return st;
    }

    Type structLit(Expr* e)
    {
        Type st;
        {
            int f = file;
            if (!e->qual.empty())
            {
                auto im = imports.find({file, e->qual});
                if (im == imports.end()) fail(e->pos, "unknown import '" + e->qual + "'");
                f = im->second;
                notPrivate(e->text, e->pos);
            }
            InFile in(file, f);
            st = types.get(e->text);
        }
        if (!st || st->kind != K_STRUCT) fail(e->pos, "unknown struct '" + e->text + "'");
        e->fields.clear();
        for (size_t k = 0; k < e->args.size(); k++)
        {
            Field* f = findField(st, e->names[k]);
            if (!f) fail(e->namePos[k], st->name + " has no field '" + e->names[k] + "'" + hint(e->names[k], fieldNames(st)));
            for (Field* g : e->fields)
                if (g == f) fail(e->namePos[k], "field '" + f->name + "' is given twice");
            Type vt = expr(e->args[k], f->type);
            needValue(e->args[k], vt);
            needType(e->args[k], vt, f->type, "'" + f->name + "'");
            e->fields.push_back(f);
        }
        return st;
    }

    static std::string count(size_t n)
    {
        return std::to_string(n) + (n == 1 ? " argument" : " arguments");
    }

    // ---- built-in functions ----

    // A value of type t is printed: printing an f64 inside it needs
    // the f64 writer from the built-in library.
    void printed(Type t, Pos at = Pos{})
    {
        if (!t) return;
        (void)at;
        if (isFloat(t)) writesF64 = true;
        if (t->kind == K_LIST || t->kind == K_ARRAY) printed(t->elem, at);
        if (t->kind == K_STRUCT)
            for (Field* f : t->st->fields) printed(f->type, at);
    }

    void argCount(Expr* e, size_t n)
    {
        if (e->args.size() != n)
        {
            fail(e->pos, "'" + e->lhs->text + "' takes " + count(n) + ", got " +
                         std::to_string(e->args.size()));
        }
    }

    void strArg(Expr* x, const std::string& what)
    {
        Type t = expr(x, TY_STR, true);
        if (t != TY_STR) fail(x->pos, what + " must be a str, got " + typeName(t));
    }

    void intArg(Expr* x, const std::string& what)
    {
        Type t = expr(x, TY_INT);
        if (t != TY_INT) fail(x->pos, what + " must be an int, got " + typeName(t));
    }

    // A string known while compiling, like the "red" in color("red").
    std::string constStr(Expr* x, const std::string& msg)
    {
        if (x->kind != E_STR && !(x->kind == E_NAME && consts.count(x->text))) fail(x->pos, msg);
        Val v = eval(x);
        if (v.type != TY_STR) fail(x->pos, msg);
        return v.text;
    }

    // Terminal color number (30-37, 90-97), 0 for reset, -1 if unknown.
    static int colorCode(const std::string& s)
    {
        static const char* names[] = {
            "black", "red", "green", "yellow", "blue", "magenta", "cyan", "white"
        };
        if (s == "reset") return 0;
        if (s == "gray" || s == "grey") return 90;
        for (int k = 0; k < 8; k++)
        {
            if (s == names[k]) return 30 + k;
            if (s == std::string("bright_") + names[k]) return 90 + k;
        }
        return -1;
    }

    // Windows key code for a key name, -1 if unknown.
    static int keyCode(const std::string& s)
    {
        if (s.size() == 1 && isalpha((unsigned char)s[0])) return toupper((unsigned char)s[0]);
        if (s.size() == 1 && isDigit(s[0])) return s[0];
        static const struct { const char* name; int vk; } keys[] = {
            {"left", 0x25}, {"up", 0x26}, {"right", 0x27}, {"down", 0x28},
            {"space", 0x20}, {"enter", 0x0D}, {"escape", 0x1B}, {"tab", 0x09},
            {"backspace", 0x08}, {"shift", 0x10}, {"ctrl", 0x11}, {"alt", 0x12},
        };
        for (auto& k : keys)
            if (s == k.name) return k.vk;
        if (s.size() >= 2 && s.size() <= 3 && s[0] == 'f' && isDigit(s[1]) &&
            (s.size() == 2 || isDigit(s[2])))
        {
            int n = atoi(s.c_str() + 1);
            if (n >= 1 && n <= 12) return 0x6F + n;
        }
        return -1;
    }

    Type builtinCall(Expr* e)
    {
        const std::string& n = e->lhs->text;

        if (n == "print" || n == "write")
        {
            argCount(e, 1);
            needValue(e->args[0], expr(e->args[0], TY_NONE, true));
            printed(e->args[0]->type, e->args[0]->pos);
            return TY_VOID;
        }

        if (n == "draw")
        {
            argCount(e, 3);
            intArg(e->args[0], "x");
            intArg(e->args[1], "y");
            needValue(e->args[2], expr(e->args[2], TY_NONE, true));
            printed(e->args[2]->type, e->args[2]->pos);
            e->fn = fns["cursor"];  // draw moves the cursor, then writes
            cur->calls.push_back(e->fn);
            return TY_VOID;
        }

        if (n == "color" || n == "background")
        {
            argCount(e, 1);
            std::string name = constStr(e->args[0],
                n + " takes a color name in quotes, like " + n + "(\"red\")");
            int code = colorCode(name);
            if (code < 0)
            {
                fail(e->args[0]->pos, "unknown color '" + name + "'; use black, red, green, "
                     "yellow, blue, magenta, cyan, white, gray, bright_red (or another "
                     "bright_ color), or reset");
            }
            if (code > 0 && n == "background") code += 10;
            e->text = "\x1b[" + std::to_string(code) + "m";
            return TY_VOID;
        }

        if (n == "key_down" || n == "key_pressed")
        {
            argCount(e, 1);
            std::string name = constStr(e->args[0],
                n + " takes a key name in quotes, like " + n + "(\"left\")");
            int vk = keyCode(name);
            if (vk < 0)
            {
                fail(e->args[0]->pos, "unknown key '" + name + "'; use a letter or digit, "
                     "left, right, up, down, space, enter, escape, tab, backspace, shift, "
                     "ctrl, alt, or f1 to f12");
            }
            Expr* k = new Expr;
            k->kind = E_INT;
            k->pos = e->args[0]->pos;
            k->num = vk;
            k->type = TY_INT;
            e->args[0] = k;
            e->lhs->text = n == "key_down" ? "_smolder_key" : "_smolder_key_pressed";
            return TY_BOOL;
        }

        if (Type to = numType(n))
        {
            // int(x), f64(x), u8(x), ...: change a number's type. Ints
            // are cut to size (u8(300) is 44), floats cut toward zero.
            argCount(e, 1);
            Type t = expr(e->args[0]);
            if (t && t->kind == K_CFN && to == TY_INT) return to;  // int(f): a C function's address
            if (!isNum(t))
                fail(e->args[0]->pos, n + "() takes a number, got " + typeName(t));
            if (adapts(e->args[0], t, to))
            {
                // u8(200) is simply a u8; u8(300) is an error, not 44.
                constTo(e->args[0], to);
            }
            return to;
        }
        if (n == "read_file" || n == "file_exists" || n == "delete_file")
        {
            argCount(e, 1);
            strArg(e->args[0], "the file name");
            return n == "read_file" ? TY_STR : TY_BOOL;
        }
        if (n == "write_file" || n == "append_file")
        {
            argCount(e, 2);
            strArg(e->args[0], "the file name");
            strArg(e->args[1], "the text");
            return TY_BOOL;
        }
        if (n == "char")
        {
            argCount(e, 1);
            intArg(e->args[0], "the character number");
            return TY_STR;
        }
        if (n == "sqrt" || n == "floor" || n == "ceil")
        {
            argCount(e, 1);
            Type t = expr(e->args[0], TY_F64);
            if (t != TY_F64)
            {
                fail(e->args[0]->pos, n + "() takes an f64, got " + typeName(t) +
                                      (t == TY_INT ? "; write f64(x)" : ""));
            }
            return TY_F64;
        }
        if (n == "min" || n == "max" || n == "clamp")
        {
            // Two ints or two f64s (three for clamp). A whole number
            // written in the code joins the f64s if there are any.
            argCount(e, n == "clamp" ? 3 : 2);
            std::vector<Type> ts;
            for (Expr* x : e->args) ts.push_back(expr(x));
            // The type of the first value that is not a plain constant.
            Type main = ts[0];
            for (size_t k = 0; k < ts.size(); k++)
                if (!intConst(e->args[k]) && !f64Const(e->args[k])) main = ts[k];
            for (size_t k = 0; k < ts.size(); k++)
            {
                if (adapts(e->args[k], ts[k], main))
                {
                    constTo(e->args[k], main);
                    ts[k] = main;
                }
                else if (ts[k] == TY_INT && main == TY_F64 && intConst(e->args[k]))
                {
                    constToF64(e->args[k]);
                    ts[k] = TY_F64;
                }
                if (!isNum(ts[k]) || ts[k] != main)
                {
                    fail(e->args[k]->pos, n + "() takes numbers of one type, got " +
                                          typeName(ts[k]) + " and " + typeName(main));
                }
            }
            return main;
        }
        if (n == "abs")
        {
            argCount(e, 1);
            Type t = expr(e->args[0]);
            if (!isNum(t)) fail(e->args[0]->pos, "abs() takes a number, got " + typeName(t));
            return t;
        }
        if (n == "free")
        {
            argCount(e, 1);
            Type t = expr(e->args[0]);
            if (t->kind != K_LIST && t->kind != K_PTR)
                fail(e->args[0]->pos, "free takes a list or a pointer, got " + typeName(t));
            return TY_VOID;
        }
        if (n == "new")
        {
            // new(T): a T with its defaults; new(T{...}): that value.
            argCount(e, 1);
            Expr* x = e->args[0];
            Type t = TY_NONE;
            if (x->kind == E_STRUCTLIT)
            {
                t = expr(x);
            }
            else if (x->kind == E_NAME || x->kind == E_FIELD)
            {
                t = typeNamed(x);
                const std::string& tn = x->text;
                if (!t && x->kind == E_NAME && !findVar(tn) && !consts.count(tn))
                {
                    if (Type nt = numType(tn)) t = nt;
                    else if (tn == "bool") t = TY_BOOL;
                    else if (tn == "str") t = TY_STR;
                }
            }
            if (!t) fail(x->pos, "new takes a type or a struct value, like new(Node) or new(Node{x = 1})");
            if (t->kind == K_STRUCT) layout(t->st);
            x->type = t;
            return ptrTo(t);
        }

        if (n == "_smolder_spawn")
        {
            // _smolder_spawn(f): f is a fn() to run on a new thread.
            argCount(e, 1);
            Type t = expr(e->args[0]);
            if (t->kind != K_FN || !t->params.empty())
                fail(e->args[0]->pos, "thread takes a fn with no parameters, like fn() { work() }");
            return TY_INT;
        }
        const Intrinsic* in = intrinsic(n);
        argCount(e, (size_t)in->params);
        if (n == "_smolder_bits_of")
        {
            if (expr(e->args[0], TY_F64) != TY_F64) fail(e->args[0]->pos, "_smolder_bits_of takes an f64");
            return in->ret;
        }
        for (Expr* x : e->args) intArg(x, "the argument of '" + n + "'");
        return in->ret;
    }

    // discard: the result is not used (the call is a statement).
    Type call(Expr* e, bool discard)
    {
        Expr* c = e->lhs;
        Fn* g = nullptr;
        size_t first = 0;  // first parameter that takes an argument

        if (c->kind == E_NAME)
        {
            const std::string& n = c->text;
            if (builtin(n) && !hidden(n)) return builtinCall(e);
            if (Var* v = lookup(n, c->pos))
            {
                if (v->type && (v->type->kind == K_FN || v->type->kind == K_CFN))
                {
                    expr(c);
                    return callValue(e, v->type);
                }
                fail(c->pos, "'" + n + "' is not a function");
            }
            if (consts.count(n)) fail(c->pos, "'" + n + "' is not a function");
            if (Type ct = ctypeNamed(n)) return retype(e, ct, n);
            if (types.count(n))
                fail(c->pos, "'" + n + "' is a type; make a value with " + n + "{...}");
            g = fns.get(n);
            if (!g || hidden(n)) fail(c->pos, "unknown function '" + n + "'" + hint(n, valueNames()));
        }
        else if (c->kind == E_FIELD)
        {
            int f = importOf(c->lhs);
            if (f >= 0)
            {
                // math.name(...): a function from an import.
                notPrivate(c->text, c->pos);
                Type ct;
                {
                    InFile in(file, f);
                    ct = ctypeNamed(c->text);
                }
                if (ct) return retype(e, ct, c->lhs->text + "." + c->text);  // gl.GenBuffers(address)
                InFile in(file, f);
                g = fns.get(c->text);
                if (!g || g->prelude)
                    fail(c->pos, "'" + fileName(f) + "' has no function '" + c->text + "'");
            }
            else if (Type t = typeNamed(c->lhs); t && isTagged(t) && !t->methods.count(c->text))
            {
                return makeVariant(e, t, c->text, c->pos);  // Shape.Circle(2.0)
            }
            else if (Type t = typeNamed(c->lhs))
            {
                // Type.name(...): a function declared on the type.
                auto it = t->methods.find(c->text);
                if (it == t->methods.end()) fail(c->pos, t->name + " has no function '" + c->text + "'");
                g = it->second;
            }
            else
            {
                // value.name(...): a method; the value becomes 'self'.
                Expr* b = c->lhs;
                Type bt = expr(b);
                if (bt->kind == K_LIST)
                {
                    makeEntry(b);  // m[k].add(x) makes m[k] if missing
                    return listCall(e, bt);
                }
                if (isMap(bt)) return mapCall(e, bt);
                if (bt == TY_STR && c->text == "slice")
                {
                    argCount(e, 2);
                    intArg(e->args[0], "the start");
                    intArg(e->args[1], "the end");
                    e->listOp = LOP_SLICE;
                    e->self = b;
                    return TY_STR;
                }
                Type ot = bt->kind == K_PTR ? bt->elem : bt;
                if (Field* fd = findField(ot, c->text); fd && (fd->type->kind == K_FN || fd->type->kind == K_CFN))
                {
                    // player.on_hit(5): a function kept in a field
                    c->field = fd;
                    c->type = fd->type;
                    return callValue(e, fd->type);
                }
                auto it = ot->methods.find(c->text);
                if (it == ot->methods.end())
                {
                    if (findField(ot, c->text)) fail(c->pos, "'" + c->text + "' is a field, not a method");
                    fail(c->pos, typeName(ot) + " has no method '" + c->text + "'" + hint(c->text, methodNames(ot)));
                }
                g = it->second;
                Type pt = g->params.empty() ? TY_NONE : g->params[0]->type;
                if (pt != ot && (ot->kind != K_STRUCT || pt != ptrTo(ot)))
                {
                    fail(c->pos, "'" + g->name + "' has no self parameter; call it as " +
                                 g->name + "(...)");
                }
                bool wantPtr = pt->kind == K_PTR, havePtr = bt->kind == K_PTR;
                if (wantPtr && !havePtr) makeEntry(b);
                if (wantPtr && !havePtr && !addressable(b))
                    fail(b->pos, "'" + g->name + "' can change its value, so call it on a variable");
                e->self = b;
                e->selfMode = (wantPtr ? 1 : 0) | (havePtr ? 2 : 0);
                first = 1;
            }
        }
        else
        {
            // handlers[i](x), make_adder()(x): any value of type fn(...)
            Type t = expr(c);
            if (t->kind != K_FN && t->kind != K_CFN) fail(c->pos, typeName(t) + " is not a function, so it cannot be called");
            return callValue(e, t);
        }

        if (!g->tparams.empty() && g->binds.empty()) g = copyFor(g, e, first);
        e->fn = g;
        cur->calls.push_back(g);
        size_t nArgs = g->params.size() - first;
        if (e->args.size() != nArgs)
            fail(e->pos, "'" + g->name + "' takes " + count(nArgs) + ", got " + std::to_string(e->args.size()));
        for (size_t k = 0; k < e->args.size(); k++)
        {
            Var* p = g->params[first + k];
            Type t = expr(e->args[k], p->type);
            needValue(e->args[k], t);
            needType(e->args[k], t, p->type, "'" + p->name + "' of '" + g->name + "'");
        }

        if (g->retWritten != TY_NONE) return g->retWritten;
        checkFn(g);
        if (g->state == 1)
        {
            // g is still being checked: it calls itself, directly or not.
            if (discard) return TY_VOID;
            fail(e->pos, "'" + g->name + "' calls itself, so its return type must be written, "
                         "like '" + g->name + " :: fn(...) -> int'");
        }
        return g->ret;
    }
};

// ---------------------------------------------------------------
// Byte buffer
// ---------------------------------------------------------------

struct Buf
{
    std::vector<u8> d;

    size_t size() const { return d.size(); }
    void b(u8 x) { d.push_back(x); }
    void w(u16 x) { b((u8)x); b((u8)(x >> 8)); }
    void dw(u32 x) { w((u16)x); w((u16)(x >> 16)); }
    void qw(u64 x) { dw((u32)x); dw((u32)(x >> 32)); }
    void bytes(std::initializer_list<u8> xs) { for (u8 x : xs) b(x); }
    void str(const std::string& s) { d.insert(d.end(), s.begin(), s.end()); }
    void zeros(size_t n) { d.resize(d.size() + n); }
    void align(size_t a) { while (d.size() % a) b(0); }

    void set32(size_t at, u32 x)
    {
        for (int i = 0; i < 4; i++) d[at + i] = (u8)(x >> (8 * i));
    }
    void set64(size_t at, u64 x)
    {
        for (int i = 0; i < 8; i++) d[at + i] = (u8)(x >> (8 * i));
    }
};

static u32 alignUp(u32 x, u32 a) { return (x + a - 1) / a * a; }

// ---------------------------------------------------------------
// Program: code, data, imports, and the spots to patch later
// ---------------------------------------------------------------

// A 32-bit RIP-relative offset in the code that points at data, an
// import, or a global variable. It is filled in once the final
// addresses are known.
struct Fix
{
    enum Kind { Data, Import, Bss };
    Kind kind;
    size_t at;      // where the 4 bytes are in the code
    size_t target;  // data offset, import index, or global offset
    int tail;       // bytes of the instruction after the 4 bytes
};

struct Import
{
    int dll;
    std::string name;
};

struct Program
{
    Buf code;
    Buf data;
    std::vector<Fix> fixes;
    std::vector<std::string> dlls;
    std::vector<Import> funcs;

    // Get the index of an imported function, adding it if new.
    int import(const std::string& dll, const std::string& name)
    {
        int k = -1;
        for (int i = 0; i < (int)dlls.size(); i++)
            if (dlls[i] == dll) k = i;
        if (k < 0)
        {
            k = (int)dlls.size();
            dlls.push_back(dll);
        }
        for (int i = 0; i < (int)funcs.size(); i++)
            if (funcs[i].dll == k && funcs[i].name == name) return i;
        funcs.push_back({k, name});
        return (int)funcs.size() - 1;
    }

    // Put bytes in the data section and return their offset.
    size_t addData(const std::string& s, size_t align = 1)
    {
        data.align(align);
        size_t at = data.size();
        data.str(s);
        return at;
    }

    // Global variables live in a section that starts as zeros and
    // takes no space in the .exe file.
    u32 bss = 0;

    u32 addBss(u32 size, u32 align = 8)
    {
        bss = (bss + align - 1) / align * align;
        u32 at = bss;
        bss += size;
        return at;
    }
};

// ---------------------------------------------------------------
// x86-64 encoder
// ---------------------------------------------------------------
//
// Always picks the shortest form: 8-bit offsets and immediates when
// they fit, 32-bit otherwise.

enum Reg { RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI,
           R8, R9, R10, R11, R12, R13, R14, R15,
           GLOBAL = 16 };  // not a register: a base meaning "global variables"

// Condition codes for jcc and setcc. cc ^ 1 is the opposite test.
enum Cond
{
    CC_B = 0x2, CC_AE = 0x3, CC_E = 0x4, CC_NE = 0x5, CC_BE = 0x6, CC_A = 0x7,
    CC_NS = 0x9, CC_P = 0xA, CC_NP = 0xB, CC_L = 0xC, CC_GE = 0xD, CC_LE = 0xE, CC_G = 0xF
};

// Two-operand instructions in the "r/m, reg" form.
enum Op2
{
    OP_ADD = 0x01, OP_OR = 0x09, OP_AND = 0x21, OP_SUB = 0x29,
    OP_XOR = 0x31, OP_CMP = 0x39, OP_TEST = 0x85, OP_MOV = 0x89
};

// The same instructions in the "reg, r/m" form, used with memory.
enum OpMem
{
    OM_ADD = 0x03, OM_OR = 0x0B, OM_AND = 0x23, OM_SUB = 0x2B, OM_XOR = 0x33, OM_CMP = 0x3B
};

// The /digit of instructions with an immediate (opcode 0x81 / 0x83).
enum OpImm { IM_ADD = 0, IM_OR = 1, IM_AND = 4, IM_SUB = 5, IM_XOR = 6, IM_CMP = 7 };

static bool fits8(int64_t x) { return x >= -128 && x <= 127; }

struct Asm
{
    Program& p;
    Buf& c;

    // Labels are code positions; jumps to them are patched in finish().
    std::vector<long long> labels;
    struct Jump { size_t at; int label; };
    std::vector<Jump> jumps;

    bool rip = false;  // the last memory operand was a global

    Asm(Program& prog) : p(prog), c(prog.code) {}

    int label()
    {
        labels.push_back(-1);
        return (int)labels.size() - 1;
    }

    void bind(int l) { labels[l] = (long long)c.size(); }

    void rel32(int l)
    {
        jumps.push_back({c.size(), l});
        c.dw(0);
    }

    void finish()
    {
        for (Jump& j : jumps)
            c.set32(j.at, (u32)(labels[j.label] - (long long)(j.at + 4)));
    }

    // REX prefix. w: 64-bit operand; r: reg field; b: rm field.
    void rex(int w, int r, int b)
    {
        c.b((u8)(0x40 | (w << 3) | (((r >> 3) & 1) << 2) | ((b >> 3) & 1)));
    }

    // ModRM for two registers.
    void modrm(int r, int m)
    {
        c.b((u8)(0xC0 | ((r & 7) << 3) | (m & 7)));
    }

    // ModRM for [base + disp]. With base GLOBAL it is [rip + disp32]
    // pointing at offset disp of the global variables.
    void mem(int r, int base, int disp)
    {
        rip = base == GLOBAL;
        if (rip)
        {
            c.b((u8)(((r & 7) << 3) | 5));
            p.fixes.push_back({Fix::Bss, c.size(), (size_t)disp, 0});
            c.dw(0);
            return;
        }
        bool small = fits8(disp);
        c.b((u8)((small ? 0x40 : 0x80) | ((r & 7) << 3) | (base & 7)));
        if ((base & 7) == RSP) c.b(0x24);  // SIB byte needed for rsp/r12
        if (small) c.b((u8)disp);
        else c.dw((u32)disp);
    }

    // ModRM for [rip + disp32], with the disp32 patched to point at data.
    void ripData(int r, size_t off)
    {
        c.b((u8)(((r & 7) << 3) | 5));
        p.fixes.push_back({Fix::Data, c.size(), off, 0});
        c.dw(0);
    }

    // An 8-bit immediate if it fits, else 32-bit. op8 is the opcode
    // for the 8-bit form, op32 for the 32-bit form.
    void immOp(u8 op8, u8 op32, int32_t x, bool& small)
    {
        small = fits8(x);
        c.b(small ? op8 : op32);
    }

    void immVal(int32_t x, bool small)
    {
        if (small) c.b((u8)x);
        else c.dw((u32)x);
    }

    // ---- control flow ----

    void call(int l) { c.b(0xE8); rel32(l); }
    void jmp(int l) { c.b(0xE9); rel32(l); }
    void jcc(int cc, int l) { c.b(0x0F); c.b((u8)(0x80 + cc)); rel32(l); }
    void ret() { c.b(0xC3); }
    void leave() { c.b(0xC9); }  // mov rsp, rbp; pop rbp

    // call [rip + import slot]
    void callImport(const std::string& dll, const std::string& name)
    {
        int i = p.import(dll, name);
        c.bytes({0xFF, 0x15});
        p.fixes.push_back({Fix::Import, c.size(), (size_t)i, 0});
        c.dw(0);
    }

    // ---- registers ----

    void op(int code, int dst, int src)
    {
        rex(1, src, dst);
        c.b((u8)code);
        modrm(src, dst);
    }

    void mov(int dst, int src) { op(OP_MOV, dst, src); }
    void test(int r) { op(OP_TEST, r, r); }

    // xor r32, r32 (sets r to zero)
    void zero(int r)
    {
        if (r >= 8) c.b(0x45);
        c.b(0x31);
        modrm(r, r);
    }

    // add/sub/and/xor/cmp r, imm
    void imm(int digit, int r, int32_t x)
    {
        bool small;
        rex(1, 0, r);
        immOp(0x83, 0x81, x, small);
        modrm(digit, r);
        immVal(x, small);
    }

    void movImm(int r, int64_t x)
    {
        if (x == 0)
        {
            zero(r);
        }
        else if (x > 0 && x <= (int64_t)UINT32_MAX)
        {
            // mov r32, imm32 clears the upper half
            if (r >= 8) c.b(0x41);
            c.b((u8)(0xB8 + (r & 7)));
            c.dw((u32)x);
        }
        else if (x >= INT32_MIN && x <= INT32_MAX)
        {
            rex(1, 0, r);  // mov r64, simm32
            c.b(0xC7);
            modrm(0, r);
            c.dw((u32)x);
        }
        else
        {
            rex(1, 0, r);  // mov r64, imm64
            c.b((u8)(0xB8 + (r & 7)));
            c.qw((u64)x);
        }
    }

    void imul(int dst, int src)
    {
        rex(1, dst, src);
        c.bytes({0x0F, 0xAF});
        modrm(dst, src);
    }

    // dst = src * imm
    void imulImm(int dst, int src, int32_t x)
    {
        bool small;
        rex(1, dst, src);
        immOp(0x6B, 0x69, x, small);
        modrm(dst, src);
        immVal(x, small);
    }

    // neg (3), div (6), idiv (7): opcode 0xF7 with a /digit.
    void f7(int digit, int r)
    {
        rex(1, 0, r);
        c.b(0xF7);
        modrm(digit, r);
    }

    void cqo() { c.bytes({0x48, 0x99}); }  // sign-extend rax into rdx

    // rax = its low 'bits' bits, sign-extended or zero-extended.
    void extend(int bits, bool unsig)
    {
        if (bits == 32)
        {
            if (unsig) c.bytes({0x89, 0xC0});              // mov eax, eax
            else c.bytes({0x48, 0x63, 0xC0});              // movsxd rax, eax
        }
        else
        {
            u8 op = (u8)((unsig ? 0xB6 : 0xBE) + (bits == 16));
            c.bytes({0x48, 0x0F, op, 0xC0});               // movzx/movsx rax, al/ax
        }
    }

    // xmm[x] = xmm[x] rounded to an f32 (and back to an f64)
    void roundF32(int x)
    {
        u8 m = (u8)(0xC0 | (x << 3) | x);
        c.bytes({0xF2, 0x0F, 0x5A, m});  // cvtsd2ss
        c.bytes({0xF3, 0x0F, 0x5A, m});  // cvtss2sd
    }

    // shl (4) or sar (7) r by cl
    void shiftCl(int digit, int r)
    {
        rex(1, 0, r);
        c.b(0xD3);
        modrm(digit, r);
    }

    // shl (4) or sar (7) r by n
    void shiftImm(int digit, int r, int n)
    {
        rex(1, 0, r);
        c.b(0xC1);
        modrm(digit, r);
        c.b((u8)(n & 63));
    }

    // al = condition; then rax = al
    void setcc(int cc)
    {
        c.bytes({0x0F, (u8)(0x90 + cc), 0xC0});
        c.bytes({0x0F, 0xB6, 0xC0});  // movzx eax, al
    }

    void push(int r)
    {
        if (r >= 8) c.b(0x41);
        c.b((u8)(0x50 + (r & 7)));
    }

    void pop(int r)
    {
        if (r >= 8) c.b(0x41);
        c.b((u8)(0x58 + (r & 7)));
    }

    // sub rsp, imm32. Returns where the imm32 is, to fill in later.
    // Remove n bytes of code at 'at' (in the function being made),
    // moving labels, jumps and fixes after it.
    void cut(size_t at, size_t n)
    {
        c.d.erase(c.d.begin() + at, c.d.begin() + at + n);
        for (long long& l : labels)
            if (l > (long long)at) l -= (long long)n;
        for (Jump& j : jumps)
            if (j.at > at) j.at -= n;
        for (Fix& x : p.fixes)
            if (x.at > at) x.at -= n;
    }

    // Fill in a 'sub rsp, imm32' made by subRsp32 (imm at 'at'), now
    // that the frame size is known: no instruction at all for 0 bytes,
    // the 4-byte form up to 127, else the imm32.
    void setFrame(size_t at, int bytes)
    {
        if (bytes == 0)
        {
            cut(at - 3, 7);
        }
        else if (bytes <= 127)
        {
            c.d[at - 2] = 0x83;
            c.d[at] = (u8)bytes;
            cut(at + 1, 3);
        }
        else
        {
            c.set32(at, (u32)bytes);
        }
    }

    size_t subRsp32()
    {
        c.bytes({0x48, 0x81, 0xEC});
        size_t at = c.size();
        c.dw(0);
        return at;
    }

    void pushImm(int32_t x)
    {
        bool small;
        immOp(0x6A, 0x68, x, small);
        immVal(x, small);
    }

    // ---- memory ----

    void load(int r, int base, int disp)
    {
        rex(1, r, base);
        c.b(0x8B);
        mem(r, base, disp);
    }

    void store(int base, int disp, int r)
    {
        rex(1, r, base);
        c.b(0x89);
        mem(r, base, disp);
    }

    void lea(int r, int base, int disp)
    {
        rex(1, r, base);
        c.b(0x8D);
        mem(r, base, disp);
    }

    // mov qword [base + disp], simm32
    void storeImm(int base, int disp, int32_t x)
    {
        rex(1, 0, base);
        c.b(0xC7);
        mem(0, base, disp);
        c.dw((u32)x);
        if (rip) p.fixes.back().tail = 4;
    }

    // add/sub/cmp qword [base + disp], imm
    void memImm(int digit, int base, int disp, int32_t x)
    {
        bool small;
        rex(1, 0, base);
        immOp(0x83, 0x81, x, small);
        mem(digit, base, disp);
        immVal(x, small);
        if (rip) p.fixes.back().tail = small ? 1 : 4;
    }

    // movzx r, byte [base + disp]
    void load8(int r, int base, int disp)
    {
        rex(0, r, base);
        c.bytes({0x0F, 0xB6});
        mem(r, base, disp);
    }

    // ---- C values ----

    // rax = the C value of kind ck at [base + disp], as Smolder sees it
    // (an int, a bool, or the bits of an f64).
    void loadC(int base, int disp, int ck)
    {
        bool hi = base >= 8 && base != GLOBAL;
        switch (ck)
        {
        case CK_U8: case CK_BOOL: load8(RAX, base, disp); break;
        case CK_I8: rex(1, 0, base); c.bytes({0x0F, 0xBE}); mem(0, base, disp); break;
        case CK_U16: if (hi) c.b(0x41); c.bytes({0x0F, 0xB7}); mem(0, base, disp); break;
        case CK_I16: rex(1, 0, base); c.bytes({0x0F, 0xBF}); mem(0, base, disp); break;
        case CK_U32: if (hi) c.b(0x41); c.b(0x8B); mem(0, base, disp); break;
        case CK_I32: rex(1, 0, base); c.b(0x63); mem(0, base, disp); break;  // movsxd
        case CK_F32:
            c.b(0xF3);
            if (hi) c.b(0x41);
            c.bytes({0x0F, 0x10});      // movss xmm0, [m]
            mem(0, base, disp);
            f32ToF64();
            break;
        default: load(RAX, base, disp); break;
        }
    }

    // Store rax at [base + disp] as a C value of kind ck.
    void storeC(int base, int disp, int ck)
    {
        bool hi = base >= 8 && base != GLOBAL;
        switch (ck)
        {
        case CK_U8: case CK_I8: case CK_BOOL: store8(base, disp, RAX); break;
        case CK_U16: case CK_I16: c.b(0x66); if (hi) c.b(0x41); c.b(0x89); mem(0, base, disp); break;
        case CK_U32: case CK_I32: if (hi) c.b(0x41); c.b(0x89); mem(0, base, disp); break;
        case CK_F32:
            toXmm(0, RAX);
            c.bytes({0xF2, 0x0F, 0x5A, 0xC0});  // cvtsd2ss xmm0, xmm0
            c.b(0xF3);
            if (hi) c.b(0x41);
            c.bytes({0x0F, 0x11});              // movss [m], xmm0
            mem(0, base, disp);
            break;
        default: store(base, disp, RAX); break;
        }
    }

    // xmm0 (a float) -> rax (an f64's bits)
    void f32ToF64()
    {
        c.bytes({0xF3, 0x0F, 0x5A, 0xC0});  // cvtss2sd xmm0, xmm0
        fromXmm(RAX, 0);
    }

    // rax (an f64's bits) -> eax (a float's bits)
    void f64ToF32()
    {
        toXmm(0, RAX);
        c.bytes({0xF2, 0x0F, 0x5A, 0xC0});  // cvtsd2ss xmm0, xmm0
        c.bytes({0x66, 0x0F, 0x7E, 0xC0});  // movd eax, xmm0
    }

    // A C function's result, in rax or xmm0, made a Smolder value in rax.
    void cResult(int ck)
    {
        switch (ck)
        {
        case CK_U8: case CK_BOOL: c.bytes({0x0F, 0xB6, 0xC0}); break;   // movzx eax, al
        case CK_I8: c.bytes({0x48, 0x0F, 0xBE, 0xC0}); break;           // movsx rax, al
        case CK_U16: c.bytes({0x0F, 0xB7, 0xC0}); break;
        case CK_I16: c.bytes({0x48, 0x0F, 0xBF, 0xC0}); break;
        case CK_U32: c.bytes({0x89, 0xC0}); break;                      // mov eax, eax
        case CK_I32: c.bytes({0x48, 0x63, 0xC0}); break;                // movsxd rax, eax
        case CK_F32: f32ToF64(); break;
        case CK_F64: fromXmm(RAX, 0); break;
        default: break;
        }
    }

    // Copy rcx bytes from [rsi] to [rdi].
    void repMovsb() { c.bytes({0xF3, 0xA4}); }

    // ---- f64 (SSE2) ----

    // movq xmm, r64 / movq r64, xmm
    void toXmm(int x, int r) { c.b(0x66); rex(1, x, r); c.bytes({0x0F, 0x6E}); modrm(x, r); }
    void fromXmm(int r, int x) { c.b(0x66); rex(1, x, r); c.bytes({0x0F, 0x7E}); modrm(x, r); }

    // addsd 0x58, mulsd 0x59, subsd 0x5C, divsd 0x5E, sqrtsd 0x51
    void sd(u8 op, int d, int s)
    {
        c.b(0xF2);
        xrex(d, s);
        c.bytes({0x0F, op});
        modrm(d, s);
    }

    void ucomisd(int x, int y)
    {
        c.b(0x66);
        xrex(x, y);
        c.bytes({0x0F, 0x2E});
        modrm(x, y);
    }

    // xmm d = xmm s, all of it (movapd), so d does not wait for its old value.
    void movx(int d, int s)
    {
        if (d == s) return;
        c.b(0x66);
        xrex(d, s);
        c.bytes({0x0F, 0x28});
        modrm(d, s);
    }

    // A REX prefix for xmm8..xmm15 (or r8..r15 as b), when one is needed.
    void xrex(int r, int b)
    {
        int bits = (((r >> 3) & 1) << 2) | (b != GLOBAL ? (b >> 3) & 1 : 0);
        if (bits) c.b((u8)(0x40 | bits));
    }

    // All 128 bits of xmm x to or from [base + disp] (movdqu), to keep
    // the registers Windows expects a function to leave as they were.
    void saveXmm(int x, int base, int disp)
    {
        c.b(0xF3);
        xrex(x, base);
        c.bytes({0x0F, 0x7F});
        mem(x, base, disp);
    }
    void loadXmm(int x, int base, int disp)
    {
        c.b(0xF3);
        xrex(x, base);
        c.bytes({0x0F, 0x6F});
        mem(x, base, disp);
    }

    // F2 0F op with a memory operand: movsd load 0x10 / store 0x11,
    // addsd 0x58, mulsd 0x59, subsd 0x5C, divsd 0x5E.
    void sseMem(u8 op, int x, int base, int disp)
    {
        c.b(0xF2);
        xrex(x, base);
        c.bytes({0x0F, op});
        mem(x, base, disp);
    }

    // The same with a constant in the data section.
    void sseData(u8 op, int x, size_t off)
    {
        c.b(0xF2);
        xrex(x, 0);
        c.bytes({0x0F, op});
        ripData(x, off);
    }


    // movsd xmm, [base + disp]
    void movsdLoad(int x, int base, int disp)
    {
        c.b(0xF2);
        if (base >= 8 && base != GLOBAL) c.b(0x41);
        c.bytes({0x0F, 0x10});
        mem(x, base, disp);
    }

    // f64 from int, and int from f64 (cut toward zero).
    void cvtsi2sd(int x, int r) { c.b(0xF2); rex(1, x, r); c.bytes({0x0F, 0x2A}); modrm(x, r); }
    void cvttsd2si(int r, int x) { c.b(0xF2); rex(1, r, x); c.bytes({0x0F, 0x2C}); modrm(r, x); }

    // roundsd: mode 9 = down (floor), 10 = up (ceil)
    void roundsd(int d, int s, u8 mode) { c.bytes({0x66, 0x0F, 0x3A, 0x0B}); modrm(d, s); c.b(mode); }

    // btr (6) / btc (7) r64, bit: clear or flip one bit.
    void bitOp(int digit, int r, u8 bit) { rex(1, 0, r); c.bytes({0x0F, 0xBA}); modrm(digit, r); c.b(bit); }

    // Copy rcx 8-byte slots from [rsi] to [rdi].
    void repMovsq() { c.bytes({0xF3, 0x48, 0xA5}); }

    // Store rax to rcx 8-byte slots at [rdi].
    void repStosq() { c.bytes({0xF3, 0x48, 0xAB}); }

    void std_() { c.b(0xFD); }  // copy backwards
    void cld() { c.b(0xFC); }   // copy forwards again

    // rax = the CPU's tick counter (rdtsc, then edx:eax into rax).
    // Changes rdx.
    void ticks()
    {
        c.bytes({0x0F, 0x31});              // rdtsc
        c.bytes({0x48, 0xC1, 0xE2, 0x20});  // shl rdx, 32
        op(OP_OR, RAX, RDX);
    }

    // add qword [base + disp], r
    void addMem(int base, int disp, int r)
    {
        rex(1, r, base);
        c.b(0x01);
        mem(r, base, disp);
    }

    // add/sub/cmp r, qword [base + disp]
    void opMem(int code, int r, int base, int disp)
    {
        rex(1, r, base);
        c.b((u8)code);
        mem(r, base, disp);
    }

    void imulMem(int r, int base, int disp)
    {
        rex(1, r, base);
        c.bytes({0x0F, 0xAF});
        mem(r, base, disp);
    }

    // push qword [base + disp]
    void pushMem(int base, int disp)
    {
        if (base >= 8 && base != GLOBAL) c.b(0x41);
        c.b(0xFF);
        mem(6, base, disp);
    }

    // mov byte [base + disp], imm8
    void storeImm8(int base, int disp, u8 x)
    {
        if (base >= 8 && base != GLOBAL) c.b(0x41);
        c.b(0xC6);
        mem(0, base, disp);
        c.b(x);
        if (rip) p.fixes.back().tail = 1;
    }

    // mov byte [base + disp], low byte of r
    void store8(int base, int disp, int r)
    {
        rex(0, r, base);
        c.b(0x88);
        mem(r, base, disp);
    }

    // mov qword [rsp + off], imm32 (sign-extended)
    void storeRspImm(u8 off, u32 x)
    {
        c.bytes({0x48, 0xC7, 0x44, 0x24, off});
        c.dw(x);
    }

    // lea r, [rip + data]
    void leaData(int r, size_t off)
    {
        rex(1, r, 0);
        c.b(0x8D);
        ripData(r, off);
    }

    // r = the address of code label l (a function)
    void leaLabel(int r, int l)
    {
        rex(1, r, 0);
        c.b(0x8D);
        c.b((u8)(((r & 7) << 3) | 5));  // [rip + rel32]
        rel32(l);
    }

    // call r
    void callReg(int r)
    {
        if (r >= 8) c.b(0x41);
        c.b(0xFF);
        c.b((u8)(0xD0 | (r & 7)));
    }
};

// ---------------------------------------------------------------
// Built-in library
// ---------------------------------------------------------------
//
// Compiled with every program. Only the functions a program uses end
// up in its .exe. Names starting with _smolder are hidden from programs.
// The _smolder_ functions it calls are written in machine code below.

static const char* preludeSrc = R"SMOLDER(
var _smolder_frame_last = 0
var _smolder_frame_ms = 0
var _smolder_frame_count = 0
var _smolder_frame_base = 0
var _smolder_frame_n = 0
var _smolder_seed = 0

// Wait for the next frame, at fps frames per second. Returns false
// once Escape is pressed, so 'while frame(60) { ... }' is a game loop.
// Frame n is due at base + n * 1000 / fps, so small delays do not add up.
frame :: fn(fps: int) -> bool {
    _smolder_flush()
    var now = _smolder_time_ms()
    if fps > 0 && _smolder_frame_count > 0 {
        _smolder_frame_n += 1
        var due = _smolder_frame_base + _smolder_frame_n * 1000 / fps
        if due > now {
            _smolder_sleep(due - now)
            now = _smolder_time_ms()
        } else if now - due > 100 {
            // Far behind (the program was busy): start counting again.
            _smolder_frame_base = now
            _smolder_frame_n = 0
        }
    } else {
        _smolder_frame_base = now
        _smolder_frame_n = 0
    }
    if _smolder_frame_count > 0 {
        _smolder_frame_ms = now - _smolder_frame_last
    }
    _smolder_frame_last = now
    _smolder_frame_count += 1
    !_smolder_key(27)
}

// How long the last frame took, in milliseconds.
frame_ms :: fn() { _smolder_frame_ms }

// How many frames have started.
frame_count :: fn() { _smolder_frame_count }

// Milliseconds since the program started.
time_ms :: fn() { _smolder_time_ms() }

// Wait ms milliseconds.
sleep :: fn(ms: int) {
    _smolder_flush()
    if ms > 0 {
        _smolder_sleep(ms)
    }
}

// A random int from lo to hi, both included.
random :: fn(lo: int, hi: int) -> int {
    if _smolder_seed == 0 {
        _smolder_seed = _smolder_time_seed() + 1
    }
    _smolder_seed = _smolder_seed * 6364136223846793005 + 1442695040888963407
    var x = _smolder_seed / 4294967296
    if x < 0 {
        x = -x
    }
    if hi <= lo {
        return lo
    }
    lo + x % (hi - lo + 1)
}

// Clear the screen and move the cursor to the top left.
clear :: fn() { write("\e[2J\e[H") }

// Move the cursor. (0, 0) is the top left.
cursor :: fn(x: int, y: int) { write("\e[{y + 1};{x + 1}H") }

hide_cursor :: fn() { write("\e[?25l") }
show_cursor :: fn() { write("\e[?25h") }

PI :: 3.141592653589793

// Seconds the last frame took, for moving things at a steady speed:
// x += speed * delta_time()
delta_time :: fn() -> f64 { f64(_smolder_frame_ms) / 1000.0 }

// A random f64 from 0 up to (not including) 1.
random_f64 :: fn() -> f64 { f64(random(0, 999999999)) / 1000000000.0 }

// Rounded to the nearest whole number; halves go away from zero.
round :: fn(x: f64) -> f64 {
    if x < 0.0 {
        return -floor(-x + 0.5)
    }
    floor(x + 0.5)
}

// Sine of x, in radians: x is brought into -PI/2..PI/2, then a
// polynomial does the rest (accurate to about 1e-10).
sin :: fn(x: f64) -> f64 {
    x = x - floor(x / (2.0 * PI) + 0.5) * 2.0 * PI
    if x > PI / 2.0 {
        x = PI - x
    } else if x < -PI / 2.0 {
        x = -PI - x
    }
    var x2 = x * x
    x * (1.0 - x2 / 6.0 * (1.0 - x2 / 20.0 * (1.0 - x2 / 42.0 * (1.0 - x2 / 72.0 *
        (1.0 - x2 / 110.0 * (1.0 - x2 / 156.0 * (1.0 - x2 / 210.0)))))))
}

cos :: fn(x: f64) -> f64 { sin(x + PI / 2.0) }

// e to the power x: x = k * ln 2 + r with r small, so e^x is 2^k times
// a short series for e^r (accurate to about 1e-15), worked out from the
// highest term down so it needs no division.
exp :: fn(x: f64) -> f64 {
    if x != x {
        return x
    }
    if x > 709.8 {
        return 1.0 / 0.0
    }
    if x < -745.2 {
        return 0.0
    }
    let k = floor(x * 1.4426950408889634 + 0.5)
    let r = (x - k * 0.6931471803691238) - k * 1.9082149292705877e-10
    var p = 1.6059043836821613e-10
    p = p * r + 2.08767569878681e-09
    p = p * r + 2.505210838544172e-08
    p = p * r + 2.755731922398589e-07
    p = p * r + 2.7557319223985893e-06
    p = p * r + 2.48015873015873e-05
    p = p * r + 0.0001984126984126984
    p = p * r + 0.001388888888888889
    p = p * r + 0.008333333333333333
    p = p * r + 0.041666666666666664
    p = p * r + 0.16666666666666666
    p = p * r + 0.5
    p = p * r + 1.0
    p = p * r + 1.0
    let n = int(k)
    if n > 1023 {
        return p * _smolder_f64_bits((n + 1022) << 52) * 2.0
    }
    if n < -1022 {
        return p * _smolder_f64_bits((n + 1223) << 52) * _smolder_f64_bits(823 << 52)
    }
    p * _smolder_f64_bits((n + 1023) << 52)
}

// The natural log of x: x = m * 2^e with m near 1, then a short series
// in (m - 1) / (m + 1).
log :: fn(x: f64) -> f64 {
    if x != x || x < 0.0 {
        return 0.0 / 0.0
    }
    if x == 0.0 {
        return -1.0 / 0.0
    }
    if x > 1.7976931348623157e308 {
        return x
    }
    // x = m * 2^e with m in [1, 2), read from x's bits. A number too
    // small for that (subnormal) is scaled up first.
    var y = x
    var e = 0
    if y < 2.2250738585072014e-308 {
        y *= 18446744073709551616.0
        e = -64
    }
    let bits = _smolder_bits_of(y)
    e += ((bits >> 52) & 2047) - 1023
    var m = _smolder_f64_bits((bits & 4503599627370495) | (1023 << 52))
    if m > 1.4142135623730951 {
        m *= 0.5
        e += 1
    }
    let s = (m - 1.0) / (m + 1.0)
    let s2 = s * s
    var term = s
    var sum = 0.0
    for n in 0..14 {
        sum += term / f64(2 * n + 1)
        term *= s2
    }
    f64(e) * 0.6931471805599453 + 2.0 * sum
}

tanh :: fn(x: f64) -> f64 {
    if x > 20.0 {
        return 1.0
    }
    if x < -20.0 {
        return -1.0
    }
    if abs(x) < 0.001 {
        return x - x * x * x / 3.0
    }
    let e = exp(2.0 * x)
    (e - 1.0) / (e + 1.0)
}

// a to the power b. A whole b works for any a, by squaring.
pow :: fn(a: f64, b: f64) -> f64 {
    if b == floor(b) && abs(b) < 1000000000.0 {
        var out = 1.0
        var base = a
        var m = int(abs(b))
        while m > 0 {
            if m & 1 != 0 {
                out *= base
            }
            base *= base
            m = m >> 1
        }
        if b < 0.0 {
            return 1.0 / out
        }
        return out
    }
    if a < 0.0 {
        return 0.0 / 0.0
    }
    if a == 0.0 {
        if b > 0.0 {
            return 0.0
        }
        return 1.0 / 0.0
    }
    exp(b * log(a))
}

// ---- strings ----

// Where sub first appears in the string at or after start, or -1.
str.find_from :: fn(self: str, sub: str, start: int) -> int {
    var i = start
    if i < 0 {
        i = 0
    }
    while i + sub.len <= self.len {
        if self.slice(i, i + sub.len) == sub {
            return i
        }
        i += 1
    }
    -1
}

// Where sub first appears, or -1.
str.find :: fn(self: str, sub: str) -> int { self.find_from(sub, 0) }

str.contains :: fn(self: str, sub: str) -> bool { self.find_from(sub, 0) >= 0 }

str.starts_with :: fn(self: str, start: str) -> bool {
    start.len <= self.len && self.slice(0, start.len) == start
}

str.ends_with :: fn(self: str, end: str) -> bool {
    end.len <= self.len && self.slice(self.len - end.len, self.len) == end
}

// The parts between each sep: "a,b".split(",") is ["a", "b"].
str.split :: fn(self: str, sep: str) -> []str {
    var parts: []str
    if sep.len == 0 {
        parts.add(self)
        return parts
    }
    var start = 0
    var i = self.find_from(sep, 0)
    while i >= 0 {
        parts.add(self.slice(start, i))
        start = i + sep.len
        i = self.find_from(sep, start)
    }
    parts.add(self.slice(start, self.len))
    parts
}

_smolder_space :: fn(c: int) -> bool { c == ' ' || c == '\t' || c == '\n' || c == '\r' }

// Without spaces, tabs and new lines at the start and end.
str.trim :: fn(self: str) -> str {
    var a = 0
    var b = self.len
    while a < b && _smolder_space(self[a]) {
        a += 1
    }
    while b > a && _smolder_space(self[b - 1]) {
        b -= 1
    }
    self.slice(a, b)
}

// The lines of a text, without their line endings.
str.lines :: fn(self: str) -> []str {
    var out = self.split("\n")
    for line in out {
        if line.ends_with("\r") {
            line = line.slice(0, line.len - 1)
        }
    }
    if out.len > 0 && out[out.len - 1].len == 0 {
        out.pop()  // the text ended with a new line
    }
    out
}

_smolder_digit :: fn(c: int) -> bool { c >= '0' && c <= '9' }

// The whole number in the text, and whether there is one that fits in
// an int. It counts down from 0, because the smallest int has no
// positive twin.
_smolder_parse_int :: fn(self: str) -> (int, bool) {
    var s = self.trim()
    var i = 0
    if s.len > 0 && (s[0] == '-' || s[0] == '+') {
        i = 1
    }
    if i >= s.len {
        return 0, false
    }
    let least = -9223372036854775807 - 1
    var n = 0
    while i < s.len {
        if !_smolder_digit(s[i]) {
            return 0, false
        }
        let d = s[i] - '0'
        if n < (least + d) / 10 {
            return 0, false  // too big for an int
        }
        n = n * 10 - d
        i += 1
    }
    if s[0] == '-' {
        return n, true
    }
    if n == least {
        return 0, false
    }
    return -n, true
}

// Is it a whole number that fits in an int, like "42" or "-7"? Spaces
// around are fine.
str.is_int :: fn(self: str) -> bool {
    let n, ok = _smolder_parse_int(self)
    ok
}

// The whole number in the text, or 0 if it is not one (or is too big:
// is_int tells you which).
str.to_int :: fn(self: str) -> int {
    let n, ok = _smolder_parse_int(self)
    n
}

// The whole number and whether the text was one: "abc" gives 0, false
// and "0" gives 0, true. let n, ok = s.try_int()
str.try_int :: fn(self: str) -> (int, bool) {
    let n, ok = _smolder_parse_int(self)
    return n, ok
}

// The same for decimal numbers. let x, ok = s.try_f64()
str.try_f64 :: fn(self: str) -> (f64, bool) {
    return self.to_f64(), self.is_f64()
}

// Is it a number, like "2.5", "-3" or "1e6"?
str.is_f64 :: fn(self: str) -> bool {
    var s = self.trim()
    var i = 0
    if s.len > 0 && (s[0] == '-' || s[0] == '+') {
        i = 1
    }
    var digits = 0
    while i < s.len && _smolder_digit(s[i]) {
        i += 1
        digits += 1
    }
    if i < s.len && s[i] == '.' {
        i += 1
        while i < s.len && _smolder_digit(s[i]) {
            i += 1
            digits += 1
        }
    }
    if digits == 0 {
        return false
    }
    if i < s.len && (s[i] == 'e' || s[i] == 'E') {
        i += 1
        if i < s.len && (s[i] == '-' || s[i] == '+') {
            i += 1
        }
        if i >= s.len || !_smolder_digit(s[i]) {
            return false
        }
        while i < s.len && _smolder_digit(s[i]) {
            i += 1
        }
    }
    i == s.len
}

// The number in the text, or 0.0 if it is not one.
str.to_f64 :: fn(self: str) -> f64 {
    if !self.is_f64() {
        return 0.0
    }
    var s = self.trim()
    var i = 0
    var sign = 1.0
    if s[0] == '-' || s[0] == '+' {
        if s[0] == '-' {
            sign = -1.0
        }
        i = 1
    }
    var x = 0.0
    while i < s.len && _smolder_digit(s[i]) {
        x = x * 10.0 + f64(s[i] - '0')
        i += 1
    }
    if i < s.len && s[i] == '.' {
        i += 1
        var scale = 0.1
        while i < s.len && _smolder_digit(s[i]) {
            x += f64(s[i] - '0') * scale
            scale /= 10.0
            i += 1
        }
    }
    if i < s.len {
        var e = s.slice(i + 1, s.len).to_int()
        while e > 0 {
            x *= 10.0
            e -= 1
        }
        while e < 0 {
            x /= 10.0
            e += 1
        }
    }
    sign * x
}

// ---- typed input ----

var _smolder_input: str
var _smolder_input_done = false
var _smolder_input_eof = false   // the input has run out (it may still hold a line)

// Read one line the user types (without its line ending). A last line
// with no line ending still counts. After the last line it gives "",
// and input_ended() becomes true.
read_line :: fn() -> str {
    var line = ""
    while true {
        var i = _smolder_input.find("\n")
        if i >= 0 {
            line = line + _smolder_input.slice(0, i)
            _smolder_input = _smolder_input.slice(i + 1, _smolder_input.len)
            break
        }
        line = line + _smolder_input
        _smolder_input = ""
        if !_smolder_input_eof {
            _smolder_input = _smolder_read_chunk()
        }
        if _smolder_input.len == 0 {
            _smolder_input_eof = true
            if line.len == 0 {
                _smolder_input_done = true
            }
            break
        }
    }
    if line.ends_with("\r") {
        line = line.slice(0, line.len - 1)
    }
    line
}

input_ended :: fn() -> bool { _smolder_input_done && _smolder_input.len == 0 }

// ---- profiling (smolder run --profile) ----

var _smolder_p_tsc = 0
var _smolder_p_qpc = 0

_smolder_prof_begin :: fn() {
    _smolder_p_qpc = _smolder_time_seed()
    _smolder_p_tsc = _smolder_tsc()
}

// Write name.profile: CPU ticks and real time for the whole run, then
// one line per function: file|line|name|calls|self ticks|total ticks.
_smolder_prof_end :: fn() {
    var ticks = _smolder_tsc() - _smolder_p_tsc
    var qpc = _smolder_time_seed() - _smolder_p_qpc
    var values: []int
    for k in 0.._smolder_prof_n() {
        values.add(_smolder_prof_value(k, 0))
        values.add(_smolder_prof_value(k, 1))
        values.add(_smolder_prof_value(k, 2))
    }
    var micros = qpc * 1000000 / _smolder_qpc_freq()
    var text = "smolder profile 1\nticks {ticks}\nmicros {micros}\n"
    var names = _smolder_prof_names().split("\n")
    for k in 0.._smolder_prof_n() {
        text = text + "{names[k]}|{values[3 * k]}|{values[3 * k + 1]}|{values[3 * k + 2]}\n"
    }
    write_file(_smolder_prof_path(), text)
}

// Write an f64 with up to 6 decimals and no trailing zeros. Very big
// and very small numbers get an exponent: 1.5e20.
_smolder_write_float :: fn(x: f64) {
    if x != x {
        write("nan")
        return
    }
    if x < 0.0 {
        write("-")
        x = -x
    }
    if x != 0.0 && x == x * 2.0 {
        write("inf")
        return
    }
    var e = 0
    if x != 0.0 && (x >= 1.0e15 || x < 0.0001) {
        while x >= 10.0 {
            x = x / 10.0
            e += 1
        }
        while x < 1.0 {
            x = x * 10.0
            e -= 1
        }
    }
    var whole = int(x)
    var frac = int((x - f64(whole)) * 1000000.0 + 0.5)
    if frac >= 1000000 {
        whole += 1
        frac -= 1000000
    }
    if e != 0 && whole == 10 {
        whole = 1  // 9.9999999e-5 rounds to 1e-4, not 10e-5
        e += 1
    }
    write(whole)
    if frac > 0 {
        var places = 6
        while frac % 10 == 0 {
            frac = frac / 10
            places -= 1
        }
        var digits = 1
        var t = frac
        while t >= 10 {
            t = t / 10
            digits += 1
        }
        write(".")
        while digits < places {
            write("0")
            digits += 1
        }
        write(frac)
    }
    if e != 0 {
        write("e{e}")
    }
}

// a < b for strings: below 0 if a comes first, 0 if equal, above 0 if
// b comes first. Bytes are compared, so "B" comes before "a".
_smolder_str_cmp :: fn(a: str, b: str) -> int {
    var n = min(a.len, b.len)
    for i in 0..n {
        var d = a[i] - b[i]
        if d != 0 {
            return d
        }
    }
    a.len - b.len
}

// list.sort_by(less): sort with your own order; less(a, b) is true when
// a goes before b. Merge sort, so equal items keep their order.
sort_by :: fn<T>(list: []T, less: fn(T, T) -> bool) {
    var n = list.len
    if n < 2 {
        return
    }
    var tmp: []T
    for x in list {
        tmp.add(x)
    }
    var width = 1
    while width < n {
        var lo = 0
        while lo < n {
            var mid = min(lo + width, n)
            var hi = min(lo + 2 * width, n)
            var i = lo
            var j = mid
            var k = lo
            while k < hi {
                if i < mid && (j >= hi || !less(list[j], list[i])) {
                    tmp[k] = list[i]
                    i += 1
                } else {
                    tmp[k] = list[j]
                    j += 1
                }
                k += 1
            }
            lo = hi
        }
        for k in 0..n {
            list[k] = tmp[k]
        }
        width = width * 2
    }
    free(tmp)
}

// ---- freeing strings made at run time ----
//
// Each runtime keeps 7 words: the table of string blocks (start, end),
// how many, room for how many, bytes made since the last run, the limit,
// 1 once a thread has started (then nothing is freed), and the heap the
// strings come from. A block is freed when no word on the stack, in the
// program's globals or in a block of the main heap points into it.
// Strings hold no pointers, so their own heap is never looked through.

_smolder_heap_walk :: extern "KERNEL32.dll" "HeapWalk" fn(heap: i64, entry: i64) -> i32
_smolder_heap_of :: extern "KERNEL32.dll" "GetProcessHeap" fn() -> i64
_smolder_heap_free :: extern "KERNEL32.dll" "HeapFree" fn(heap: i64, flags: u32, p: i64) -> i32
_smolder_heap_lock :: extern "KERNEL32.dll" "HeapLock" fn(heap: i64) -> i32
_smolder_heap_unlock :: extern "KERNEL32.dll" "HeapUnlock" fn(heap: i64) -> i32
_smolder_next_thread :: extern "ntdll.dll" "NtGetNextThread" fn(process: i64, thread: i64, access: u32, attrs: u32, flags: u32, next: i64) -> i32
_smolder_id_of_thread :: extern "KERNEL32.dll" "GetThreadId" fn(h: i64) -> u32
_smolder_suspend :: extern "KERNEL32.dll" "SuspendThread" fn(h: i64) -> u32
_smolder_resume :: extern "KERNEL32.dll" "ResumeThread" fn(h: i64) -> u32
_smolder_get_context :: extern "KERNEL32.dll" "GetThreadContext" fn(h: i64, ctx: i64) -> i32
_smolder_close_handle :: extern "KERNEL32.dll" "CloseHandle" fn(h: i64) -> i32
_smolder_thread_id :: extern "KERNEL32.dll" "GetCurrentThreadId" fn() -> u32
_smolder_thread_info :: extern "ntdll.dll" "NtQueryInformationThread" fn(h: i64, kind: i32, info: i64, size: u32, got: i64) -> i32

// A new string block: maybe free the old ones first, then note it.
_smolder_gc_note :: fn(st: int, low: int, start: int, size: int) {
    if _smolder_peek(st + 40) != 0 {
        return
    }
    if _smolder_peek(st + 32) == 0 {
        _smolder_poke(st + 32, 8388608)
    }
    if _smolder_peek(st + 24) > _smolder_peek(st + 32) {
        _smolder_gc_run(st, low)
    }
    let n = _smolder_peek(st + 8)
    if n == _smolder_peek(st + 16) {
        var room = n * 2
        if room < 256 {
            room = 256
        }
        let t = _smolder_alloc(room * 16)
        let old = _smolder_peek(st)
        var k = 0
        while k < n * 2 {
            _smolder_poke(t + k * 8, _smolder_peek(old + k * 8))
            k += 1
        }
        if old != 0 {
            _smolder_free(old)
        }
        _smolder_poke(st, t)
        _smolder_poke(st + 16, room)
    }
    let t = _smolder_peek(st)
    _smolder_poke(t + n * 16, start)
    _smolder_poke(t + n * 16 + 8, start + size)
    _smolder_poke(st + 8, n + 1)
    _smolder_poke(st + 24, _smolder_peek(st + 24) + size)
}

// The last block whose start is at or before w, or -1.
_smolder_gc_find :: fn(t: int, n: int, w: int) -> int {
    var lo = 0
    var hi = n - 1
    var at = -1
    while lo <= hi {
        let mid = (lo + hi) >> 1
        if _smolder_peek(t + mid * 16) <= w {
            at = mid
            lo = mid + 1
        } else {
            hi = mid - 1
        }
    }
    at
}

// Mark every block that a word in [from, to) points into. Gives the
// bytes looked at.
_smolder_gc_scan :: fn(t: int, n: int, lo: int, hi: int, from: int, to: int) -> int {
    var a = (from + 7) & -8
    let mark = 1 << 62
    while a + 8 <= to {
        let w = _smolder_peek(a)
        if w >= lo && w <= hi {
            let k = _smolder_gc_find(t, n, w)
            if k >= 0 {
                let e = _smolder_peek(t + k * 16 + 8)
                if w <= (e & (mark - 1)) {
                    _smolder_poke(t + k * 16 + 8, e | mark)
                }
            }
        }
        a += 8
    }
    to - from
}

// Sort the table by start: a radix sort, 11 bits at a time from bit 3
// (blocks start at a multiple of 8), skipping digits all blocks share.
_smolder_gc_sort :: fn(t: int, n: int) {
    let tmp = _smolder_alloc(n * 16 + 16)
    let counts = _smolder_alloc(2048 * 8)
    var from = t
    var to = tmp
    var shift = 3
    while shift < 48 {
        var k = 0
        while k < 2048 {
            _smolder_poke(counts + k * 8, 0)
            k += 1
        }
        k = 0
        while k < n {
            let d = (_smolder_peek(from + k * 16) >> shift) & 2047
            _smolder_poke(counts + d * 8, _smolder_peek(counts + d * 8) + 1)
            k += 1
        }
        let first = (_smolder_peek(from) >> shift) & 2047
        if _smolder_peek(counts + first * 8) != n {
            var sum = 0
            k = 0
            while k < 2048 {
                let c = _smolder_peek(counts + k * 8)
                _smolder_poke(counts + k * 8, sum)
                sum += c
                k += 1
            }
            k = 0
            while k < n {
                let s = _smolder_peek(from + k * 16)
                let d = (s >> shift) & 2047
                let at = _smolder_peek(counts + d * 8)
                _smolder_poke(counts + d * 8, at + 1)
                _smolder_poke(to + at * 16, s)
                _smolder_poke(to + at * 16 + 8, _smolder_peek(from + k * 16 + 8))
                k += 1
            }
            let x = from
            from = to
            to = x
        }
        shift += 11
    }
    if from != t {
        var k = 0
        while k < n * 2 {
            _smolder_poke(t + k * 8, _smolder_peek(from + k * 8))
            k += 1
        }
    }
    _smolder_free(counts)
    _smolder_free(tmp)
}

// The program's other threads: each is paused, and its registers (from
// its saved context) and its stack are looked through like this
// thread's. Gives a block listing the paused threads' handles (count
// first), for _smolder_gc_go to start again.
_smolder_gc_stop :: fn(t: int, n: int, lo: int, hi: int) -> int {
    let u32s = 0xFFFFFFFF
    let ctx = _smolder_alloc(1232 + 16)          // CONTEXT, 16-aligned
    let info = _smolder_alloc(48)                // THREAD_BASIC_INFORMATION
    let next = _smolder_alloc(8)
    var room = 64
    var held = _smolder_alloc(8 + room * 8)
    let me = _smolder_thread_id() & u32s
    // Each thread of this program in turn: -1 is this process.
    var h = 0
    while _smolder_next_thread(-1, h, 0x0002 | 0x0008 | 0x0040, 0, 0, next) == 0 {
        if h != 0 && !_smolder_gc_holds(held, h) {
            _smolder_close_handle(h)
        }
        h = _smolder_peek(next)
        if (_smolder_id_of_thread(h) & u32s) == me || _smolder_suspend(h) == u32s {
            continue
        }
        let count = _smolder_peek(held)
        if count == room {
            let bigger = _smolder_alloc(8 + room * 16)
            var k = 0
            while k <= room {
                _smolder_poke(bigger + k * 8, _smolder_peek(held + k * 8))
                k += 1
            }
            _smolder_free(held)
            held = bigger
            room = room * 2
        }
        _smolder_poke(held + 8 + count * 8, h)
        _smolder_poke(held, count + 1)
        let c = (ctx + 15) & -16
        _smolder_poke(c + 0x30, 0x10000B)        // CONTEXT_FULL and the xmm registers
        if _smolder_get_context(h, c) != 0 {
            _smolder_gc_scan(t, n, lo, hi, c, c + 1232)
            let sp = _smolder_peek(c + 0x98)
            if _smolder_thread_info(h, 0, info, 48, 0) == 0 {
                let teb = _smolder_peek(info + 8)
                _smolder_gc_scan(t, n, lo, hi, sp, _smolder_peek(teb + 8))
            }
        }
    }
    if h != 0 && !_smolder_gc_holds(held, h) {
        _smolder_close_handle(h)
    }
    _smolder_free(next)
    _smolder_free(info)
    _smolder_free(ctx)
    held
}

// Is h one of the paused threads?
_smolder_gc_holds :: fn(held: int, h: int) -> bool {
    let count = _smolder_peek(held)
    var k = 0
    while k < count {
        if _smolder_peek(held + 8 + k * 8) == h {
            return true
        }
        k += 1
    }
    false
}

_smolder_gc_go :: fn(held: int) {
    let count = _smolder_peek(held)
    var k = 0
    while k < count {
        let h = _smolder_peek(held + 8 + k * 8)
        _smolder_resume(h)
        _smolder_close_handle(h)
        k += 1
    }
    _smolder_free(held)
}

// Free every block nothing points into. low is the stack pointer of the
// code that made the string, after it put its registers on the stack.
_smolder_gc_run :: fn(st: int, low: int) {
    let t = _smolder_peek(st)
    let n = _smolder_peek(st + 8)
    let mark = 1 << 62
    _smolder_gc_sort(t, n)
    let lo = _smolder_peek(t)
    var hi = 0
    var k = 0
    while k < n {
        let e = _smolder_peek(t + k * 16 + 8)
        if e > hi {
            hi = e
        }
        k += 1
    }
    let u32s = 0xFFFFFFFF
    // The stack, up to its base in the thread's block.
    let teb = _smolder_teb()
    var seen = _smolder_gc_scan(t, n, lo, hi, low, _smolder_peek(teb + 8))
    // The program's writable sections: its globals.
    let base = _smolder_peek(_smolder_peek(teb + 0x60) + 0x10)
    let pe = base + (_smolder_peek(base + 0x3C) & u32s)
    let count = _smolder_peek(pe + 6) & 0xFFFF
    let sec = pe + 24 + (_smolder_peek(pe + 20) & 0xFFFF)
    k = 0
    while k < count {
        let s = sec + k * 40
        if (_smolder_peek(s + 36) & 0x80000000) != 0 {
            let at = base + (_smolder_peek(s + 12) & u32s)
            seen += _smolder_gc_scan(t, n, lo, hi, at, at + (_smolder_peek(s + 8) & u32s))
        }
        k += 1
    }
    // Other threads are paused while the heap is looked through. The
    // heaps are locked first, so none is paused half way through taking
    // memory.
    let heap = _smolder_heap_of()
    _smolder_heap_lock(heap)
    _smolder_heap_lock(_smolder_peek(st + 48))
    let held = _smolder_gc_stop(t, n, lo, hi)
    // Every block in use in the main heap, but the table.
    let ent = _smolder_alloc(48)
    while _smolder_heap_walk(heap, ent) != 0 {
        let word = _smolder_peek(ent + 8)
        let data = _smolder_peek(ent)
        if ((word >> 48) & 4) != 0 && data != t && data != ent && data != held {
            seen += _smolder_gc_scan(t, n, lo, hi, data, data + (word & u32s))
        }
    }
    _smolder_free(ent)
    // Free the unmarked blocks; keep the rest, unmarked again.
    var kept = 0
    var live = 0
    k = 0
    while k < n {
        let s = _smolder_peek(t + k * 16)
        let e = _smolder_peek(t + k * 16 + 8)
        if (e & mark) != 0 {
            _smolder_poke(t + kept * 16, s)
            _smolder_poke(t + kept * 16 + 8, e & (mark - 1))
            live += (e & (mark - 1)) - s
            kept += 1
        } else {
            _smolder_heap_free(_smolder_peek(st + 48), 0, s)
        }
        k += 1
    }
    _smolder_poke(st + 8, kept)
    _smolder_poke(st + 24, 0)
    var limit = 8388608
    if live * 2 > limit {
        limit = live * 2
    }
    if seen / 2 > limit {
        limit = seen / 2
    }
    _smolder_poke(st + 32, limit)
    _smolder_gc_go(held)
    _smolder_heap_unlock(_smolder_peek(st + 48))
    _smolder_heap_unlock(heap)
}

// ---- threads ----

_smolder_wait_one :: extern "KERNEL32.dll" "WaitForSingleObject" fn(h: i64, ms: u32) -> u32
_smolder_close :: extern "KERNEL32.dll" "CloseHandle" fn(h: i64) -> i32
_smolder_cpu_count :: extern "KERNEL32.dll" "GetActiveProcessorCount" fn(group: u16) -> u32
_smolder_lock_take :: extern "KERNEL32.dll" "AcquireSRWLockExclusive" fn(lock: i64)
_smolder_lock_give :: extern "KERNEL32.dll" "ReleaseSRWLockExclusive" fn(lock: i64)

// A thread: started with thread(fn() { ... }), finished with wait.
Thread :: struct {
    handle = 0
}

// Run f on a new thread, at the same time as the rest of the program.
thread :: fn(f: fn()) -> Thread {
    Thread{ handle = _smolder_spawn(f) }
}

// Wait until the thread has finished.
Thread.wait :: fn(self: ^Thread) {
    if self.handle != 0 {
        _smolder_wait_one(self.handle, 0xFFFFFFFF)
        _smolder_close(self.handle)
        self.handle = 0
    }
}

// How many threads this computer can run at once.
cores :: fn() -> int { _smolder_cpu_count(0xFFFF) }

// Lets one thread at a time into a part of the code:
//     var l = new_lock()
//     l.lock()   ...   l.unlock()
// Copies of a Lock are the same lock.
Lock :: struct {
    at = 0
}

new_lock :: fn() -> Lock {
    Lock{ at = _smolder_alloc(8) }  // the memory starts as zero, as Windows wants
}

Lock.lock :: fn(self: Lock) { _smolder_lock_take(self.at) }
Lock.unlock :: fn(self: Lock) { _smolder_lock_give(self.at) }

_smolder_new_event :: extern "KERNEL32.dll" "CreateEventA" fn(attrs: i64, manual: i32, start: i32, name: i64) -> i64
_smolder_set_event :: extern "KERNEL32.dll" "SetEvent" fn(h: i64) -> i32

// parallel_for's helpers: one thread per core but one, started the
// first time and then kept, each waiting for its 'go' event.
var _smolder_pool_go: []int
var _smolder_pool_done: []int
var _smolder_pool_body: fn(int)
var _smolder_pool_count = 0
var _smolder_pool_parts = 0
var _smolder_pool_busy = false

_smolder_pool_start :: fn() {
    var n = cores() - 1
    for k in 0..n {
        _smolder_pool_go.add(_smolder_new_event(0, 0, 0, 0))
        _smolder_pool_done.add(_smolder_new_event(0, 0, 0, 0))
    }
    for k in 0..n {
        thread(fn() {
            while true {
                _smolder_wait_one(_smolder_pool_go[k], 0xFFFFFFFF)
                _smolder_pool_part(k + 1)
                _smolder_set_event(_smolder_pool_done[k])
            }
        })
    }
}

// Run part 'part' of the current parallel_for.
_smolder_pool_part :: fn(part: int) {
    var lo = _smolder_pool_count * part / _smolder_pool_parts
    var hi = _smolder_pool_count * (part + 1) / _smolder_pool_parts
    var body = _smolder_pool_body
    for i in lo..hi {
        body(i)
    }
}

// body(i) for every i from 0 up to count, split over all the cores.
// Returns when all are done. The helper threads are started once and
// kept, so calling this every frame costs almost nothing. A parallel_for
// inside another (or two at once) runs its loop on one thread.
parallel_for :: fn(count: int, body: fn(int)) {
    if _smolder_pool_go.len == 0 && !_smolder_pool_busy {
        _smolder_pool_start()
    }
    var parts = min(_smolder_pool_go.len + 1, count)
    if parts <= 1 || _smolder_pool_busy {
        for i in 0..count {
            body(i)
        }
        return
    }
    _smolder_pool_busy = true
    _smolder_pool_body = body
    _smolder_pool_count = count
    _smolder_pool_parts = parts
    for k in 0..parts - 1 {
        _smolder_set_event(_smolder_pool_go[k])
    }
    _smolder_pool_part(0)
    for k in 0..parts - 1 {
        _smolder_wait_one(_smolder_pool_done[k], 0xFFFFFFFF)
    }
    _smolder_pool_busy = false
}

// The words typed after the program's name, like ["level2", "fast"]
// for 'game.exe level2 fast'. "Quoted words" can hold spaces.
args :: fn() -> []str {
    var line = _smolder_cmdline()
    var out: []str
    var i = 0
    var first = true
    while i < line.len {
        while i < line.len && (line[i] == 32 || line[i] == 9) {
            i += 1
        }
        if i >= line.len {
            break
        }
        var word = ""
        while i < line.len && line[i] != 32 && line[i] != 9 {
            var start = i
            if line[i] == 34 {
                i += 1
                start = i
                while i < line.len && line[i] != 34 {
                    i += 1
                }
                word = word + line.slice(start, i)
                if i < line.len {
                    i += 1
                }
            } else {
                while i < line.len && line[i] != 32 && line[i] != 9 && line[i] != 34 {
                    i += 1
                }
                word = word + line.slice(start, i)
            }
        }
        if first {
            first = false  // the program's own name
        } else {
            out.add(word)
        }
    }
    out
}

_smolder_find_first :: extern "KERNEL32.dll" "FindFirstFileW" fn(pattern: i64, data: i64) -> i64
_smolder_find_next :: extern "KERNEL32.dll" "FindNextFileW" fn(h: i64, data: i64) -> i32
_smolder_find_close :: extern "KERNEL32.dll" "FindClose" fn(h: i64) -> i32
_smolder_make_dir :: extern "KERNEL32.dll" "CreateDirectoryW" fn(path: i64, security: i64) -> i32
_smolder_remove_dir :: extern "KERNEL32.dll" "RemoveDirectoryW" fn(path: i64) -> i32
_smolder_attrs :: extern "KERNEL32.dll" "GetFileAttributesW" fn(path: i64) -> u32
_smolder_open :: extern "KERNEL32.dll" "CreateFileW" fn(path: i64, access: u32, share: u32, security: i64, how: u32, flags: u32, model: i64) -> i64
_smolder_to_wide :: extern "KERNEL32.dll" "MultiByteToWideChar" fn(cp: i32, flags: i32, text: str, n: i32, out: i64, room: i32) -> i32
_smolder_from_wide :: extern "KERNEL32.dll" "WideCharToMultiByte" fn(cp: i32, flags: i32, text: i64, n: i32, out: i64, room: i32, a: i64, b: i64) -> i32

// A path as Windows' wide text (UTF-16, a 0 at the end), so names with
// any letters work. Free it with _smolder_free.
_smolder_wide :: fn(path: str) -> i64 {
    var n = _smolder_to_wide(65001, 0, path, -1, 0, 0)
    var w = _smolder_alloc(n * 2 + 2)
    _smolder_to_wide(65001, 0, path, -1, w, n)
    w
}

// Wide text from Windows back to a str.
_smolder_narrow :: fn(w: i64) -> str {
    var n = _smolder_from_wide(65001, 0, w, -1, 0, 0, 0, 0)
    var out = _smolder_alloc(n + 1)
    _smolder_from_wide(65001, 0, w, -1, out, n, 0, 0)
    var s = "{_smolder_cstr(out)}"
    _smolder_free(out)
    s
}

// A folder path without a slash at the end; "" is the current folder.
_smolder_folder :: fn(path: str) -> str {
    var p = path
    while p.len > 1 && (p[p.len - 1] == 92 || p[p.len - 1] == 47) {
        p = p.slice(0, p.len - 1)
    }
    if p == "" {
        p = "."
    }
    p
}

_smolder_attrs_of :: fn(path: str) -> int {
    var w = _smolder_wide(path)
    var a = int(_smolder_attrs(w))
    _smolder_free(w)
    a
}

// The names in a folder (files and folders, without . and ..), sorted.
list_dir :: fn(path: str) -> []str {
    var out: []str
    var data = _smolder_alloc(592)  // WIN32_FIND_DATAW; the name is at 44
    var w = _smolder_wide(_smolder_folder(path) + "\\*")
    var h = _smolder_find_first(w, data)
    _smolder_free(w)
    if h != -1 {
        while true {
            var name = _smolder_narrow(data + 44)
            if name != "." && name != ".." {
                out.add(name)
            }
            if _smolder_find_next(h, data) == 0 {
                break
            }
        }
        _smolder_find_close(h)
    }
    _smolder_free(data)
    out.sort()
    out
}

// True if path is a folder.
is_dir :: fn(path: str) -> bool {
    var a = _smolder_attrs_of(_smolder_folder(path))
    a != 0xFFFFFFFF && a & 16 != 0
}

// True if path is a file (not a folder).
is_file :: fn(path: str) -> bool {
    var a = _smolder_attrs_of(path)
    a != 0xFFFFFFFF && a & 16 == 0
}

// read_file, and whether the file could be read at all: ("", false)
// for a file that is missing (or locked, or a folder), and ("", true)
// for one that is just empty.
try_read_file :: fn(path: str) -> (str, bool) {
    var w = _smolder_wide(path)
    var h = _smolder_open(w, 0x80000000, 7, 0, 3, 0, 0)  // read, open existing
    _smolder_free(w)
    if h == -1 {
        return "", false  // a folder can't be opened this way either
    }
    _smolder_close(h)
    return read_file(path), true
}

// Make a folder, and any folders above it that are missing. True if
// it worked (false if it is already there).
make_dir :: fn(path: str) -> bool {
    var p = _smolder_folder(path)
    var cut = p.len - 1
    while cut > 0 && p[cut] != 92 && p[cut] != 47 {
        cut -= 1
    }
    if cut > 0 && !is_dir(p.slice(0, cut)) {
        make_dir(p.slice(0, cut))
    }
    var w = _smolder_wide(p)
    var ok = _smolder_make_dir(w, 0) != 0
    _smolder_free(w)
    ok
}

// Remove an empty folder; true if it worked.
remove_dir :: fn(path: str) -> bool {
    var w = _smolder_wide(_smolder_folder(path))
    var ok = _smolder_remove_dir(w) != 0
    _smolder_free(w)
    ok
}

_smolder_log2 :: fn(n: int) -> int {
    var k = 0
    var v = n
    while v > 1 {
        v = v >> 1
        k += 1
    }
    k
}
)SMOLDER";

// list.sort(): written once with T for the item type, and made for
// int, f64 and str. Quicksort (middle of three), heapsort if it goes
// too deep (so never slow), and insertion sort for short stretches.
static const char* sortSrc = R"SMOLDER(
_smolder_sort_T :: fn(list: []T) {
    _smolder_qsort_T(list, 0, list.len - 1, 2 * _smolder_log2(list.len + 1))
}

_smolder_qsort_T :: fn(list: []T, first: int, last: int, depth: int) {
    var lo = first
    var hi = last
    var d = depth
    while hi - lo > 16 {
        if d == 0 {
            _smolder_heapsort_T(list, lo, hi)
            return
        }
        d -= 1
        var mid = lo + (hi - lo) / 2
        if list[mid] < list[lo] {
            list[mid], list[lo] = list[lo], list[mid]
        }
        if list[hi] < list[lo] {
            list[hi], list[lo] = list[lo], list[hi]
        }
        if list[hi] < list[mid] {
            list[hi], list[mid] = list[mid], list[hi]
        }
        var pivot = list[mid]
        var i = lo
        var j = hi
        while i <= j {
            while list[i] < pivot {
                i += 1
            }
            while pivot < list[j] {
                j -= 1
            }
            if i <= j {
                list[i], list[j] = list[j], list[i]
                i += 1
                j -= 1
            }
        }
        // Sort the smaller side by calling, the larger by looping.
        if j - lo < hi - i {
            _smolder_qsort_T(list, lo, j, d)
            lo = i
        } else {
            _smolder_qsort_T(list, i, hi, d)
            hi = j
        }
    }
    var k = lo + 1
    while k <= hi {
        var x = list[k]
        var m = k - 1
        while m >= lo && x < list[m] {
            list[m + 1] = list[m]
            m -= 1
        }
        list[m + 1] = x
        k += 1
    }
}

_smolder_heapsort_T :: fn(list: []T, lo: int, hi: int) {
    var n = hi - lo + 1
    var start = n / 2 - 1
    while start >= 0 {
        _smolder_sift_T(list, lo, start, n)
        start -= 1
    }
    var end = n - 1
    while end > 0 {
        list[lo], list[lo + end] = list[lo + end], list[lo]
        _smolder_sift_T(list, lo, 0, end)
        end -= 1
    }
}

_smolder_sift_T :: fn(list: []T, lo: int, root: int, n: int) {
    var r = root
    while true {
        var child = 2 * r + 1
        if child >= n {
            return
        }
        if child + 1 < n && list[lo + child] < list[lo + child + 1] {
            child += 1
        }
        if !(list[lo + r] < list[lo + child]) {
            return
        }
        list[lo + r], list[lo + child] = list[lo + child], list[lo + r]
        r = child
    }
}
)SMOLDER";

// Maps: the hash table for keys of type KEY (int or str). Values are
// kept by the compiled code, in the same order as the keys. slots has
// a power-of-two size; a slot holds an entry's index + 1, or 0 if it is
// empty, and a key goes in the first free slot from its hash on.
static const char* mapSrc = R"SMOLDER(
_smolder_map_find_KEY :: fn(keys: []KEY, slots: []int, key: KEY) -> int {
    if slots.len == 0 {
        return -1
    }
    var mask = slots.len - 1
    var i = _smolder_hash_KEY(key) & mask
    while true {
        var s = slots[i]
        if s == 0 {
            return -1
        }
        if keys[s - 1] == key {
            return s - 1
        }
        i = (i + 1) & mask
    }
    return -1
}

_smolder_map_has_KEY :: fn(keys: []KEY, slots: []int, key: KEY) -> bool {
    _smolder_map_find_KEY(keys, slots, key) >= 0
}

// The index of key's entry, added at the end if it is new.
_smolder_map_put_KEY :: fn(keys: []KEY, slots: []int, key: KEY) -> int {
    var found = _smolder_map_find_KEY(keys, slots, key)
    if found >= 0 {
        return found
    }
    keys.add(key)
    var n = keys.len
    if n * 4 > slots.len * 3 {
        // Over 3/4 full: twice the slots, and every key placed again.
        var size = 8
        while size * 3 < n * 4 {
            size = size * 2
        }
        slots.clear()
        for j in 0..size * 2 {
            slots.add(0)
        }
        for e in 0..n {
            _smolder_map_place_KEY(keys, slots, e)
        }
    } else {
        _smolder_map_place_KEY(keys, slots, n - 1)
    }
    n - 1
}

_smolder_map_place_KEY :: fn(keys: []KEY, slots: []int, e: int) {
    var mask = slots.len - 1
    var i = _smolder_hash_KEY(keys[e]) & mask
    while slots[i] != 0 {
        i = (i + 1) & mask
    }
    slots[i] = e + 1
}

// Take key out. The last entry moves into its place (the compiled code
// moves the value the same way). Returns the index, or -1 if missing.
_smolder_map_del_KEY :: fn(keys: []KEY, slots: []int, key: KEY) -> int {
    if slots.len == 0 {
        return -1
    }
    var mask = slots.len - 1
    var i = _smolder_hash_KEY(key) & mask
    while slots[i] != 0 && keys[slots[i] - 1] != key {
        i = (i + 1) & mask
    }
    if slots[i] == 0 {
        return -1
    }
    var e = slots[i] - 1
    // Empty the slot, then place the keys after it again, so no search
    // stops early at the gap.
    slots[i] = 0
    var j = (i + 1) & mask
    while slots[j] != 0 {
        var s = slots[j]
        slots[j] = 0
        var h = _smolder_hash_KEY(keys[s - 1]) & mask
        while slots[h] != 0 {
            h = (h + 1) & mask
        }
        slots[h] = s
        j = (j + 1) & mask
    }
    var last = keys.len - 1
    if e != last {
        var k = _smolder_hash_KEY(keys[last]) & mask
        while slots[k] != last + 1 {
            k = (k + 1) & mask
        }
        slots[k] = e + 1
        keys[e] = keys[last]
    }
    keys.pop()
    e
}
)SMOLDER";

static const char* hashSrc = R"SMOLDER(
// Mix the bits so that keys like 1, 2, 3 spread over the table.
_smolder_hash_int :: fn(k: int) -> int {
    var h = k * 0x9E3779B97F4A7C15
    h ~ (h >> 32)
}

_smolder_hash_u8 :: fn(k: u8) -> int { _smolder_hash_int(int(k)) }
_smolder_hash_i8 :: fn(k: i8) -> int { _smolder_hash_int(int(k)) }
_smolder_hash_bool :: fn(k: bool) -> int { if k { 1 } else { 2 } }

// FNV-1a.
_smolder_hash_str :: fn(s: str) -> int {
    var h = 0xCBF29CE484222325
    for i in 0..s.len {
        h = (h ~ s[i]) * 0x100000001B3
    }
    h ~ (h >> 32)
}
)SMOLDER";

// The built-in library, with the sort functions for each item type.
// --gc-test: free strings after every few made, to test the freeing.
static bool gcTest = false;

static std::string preludeText()
{
    std::string out = preludeSrc;
    if (gcTest)
        for (size_t at = 0; (at = out.find("8388608", at)) != std::string::npos;) out.replace(at, 7, "1024");
    out += hashSrc;
    for (const char* t : {"int", "str", "u8", "i8", "bool"})
    {
        std::string s = mapSrc;
        for (size_t at = 0; (at = s.find("KEY", at)) != std::string::npos; at += strlen(t))
            s.replace(at, 3, t);
        out += s;
    }
    for (const char* t : {"int", "f64", "f32", "str", "u8", "i8"})
    {
        std::string s = sortSrc;
        for (size_t at = 0; (at = s.find("_T", at)) != std::string::npos; at += 2)
            s.replace(at, 2, std::string("_") + t), at += strlen(t) - 1;
        for (size_t at = 0; (at = s.find("[]T", at)) != std::string::npos; at += 2)
            s.replace(at, 3, std::string("[]") + t);
        out += s;
    }
    return out;
}

// ---------------------------------------------------------------
// Code generator
// ---------------------------------------------------------------
//
// A simple stack machine with some easy shortcuts:
// - An expression leaves its value in rax. A str leaves its pointer
//   in rax and its length in rdx. A struct or array leaves its address
//   in rax. A list is a pointer to its header {data, length, capacity}.
// - Smolder functions get their arguments pushed on the stack, left to
//   right, and find them at [rbp + 16 ...]. Locals are at [rbp - ...].
//   Globals are at [rip + ...] in their own section. A function that
//   returns a struct or array also gets the address to put it in,
//   pushed last.
// - Smolder code never calls Windows directly. Only the runtime helpers
//   do, and they align rsp to 16 themselves, so Smolder functions do
//   not need to keep it aligned.
// - Runtime helpers take arguments in rcx, rdx, r8, r9.
// - Output goes to a buffer, written out when print ends a line, when
//   a frame starts, and at exit. While a "{...}" string is being made,
//   output goes into that string instead.
// - Memory for lists comes from the Windows heap. Strings made at run
//   time come from 64 KB blocks of a heap of their own, freed by the
//   library's _smolder_gc_note once nothing points into them.
// - Only functions reachable from main (and from global variables'
//   starting values) are generated.
// - Each function keeps its most used simple variables (ints, bools,
//   f64s, lists, self pointers) in rbx, r12-r15, which Windows and the
//   runtime helpers never change. It saves them on entry and puts them
//   back on return, so they survive calls too.

// Registers for variables, best first.
static const int VAR_REGS[] = {RBX, R12, R13, R14, R15};

// Where a value lives: base is RBP (a local), GLOBAL, or a register.
struct Loc
{
    int base = RBP;
    int d = 0;
    bool operator==(const Loc& o) const { return base == o.base && d == o.d; }
};

static const int OUT_SIZE = 32768;  // output buffer bytes

// Runtime error kinds for rtPanic.
enum { PANIC_INDEX, PANIC_EMPTY, PANIC_DIV, PANIC_MEMORY, PANIC_TEXT, PANIC_SLICE, PANIC_NIL,
       PANIC_NOFN };

struct Gen
{
    Program& p;
    Asm a;
    Module& m;

    std::map<std::string, Fn*> fns;      // built-in library functions by name
    Fn* mainFn = nullptr;
    std::map<std::string, size_t> strs;  // string literal -> data offset
    std::map<Type, int> enumWriters;    // enum -> label of its print helper
    std::map<std::tuple<int, int, int>, size_t> locs;  // error location texts
    std::vector<Fn*> reach;              // functions to generate

    // Runtime helper labels.
    int rtWrite = -1, rtDirect = -1, rtFlush = -1, rtInt = -1, rtExit = -1;
    int rtTime = -1, rtSeed = -1, rtSleep = -1, rtKey = -1, rtPressed = -1;
    int rtAlloc = -1, rtRealloc = -1, rtFree = -1;
    int rtListNew = -1, rtListMake = -1, rtListAdd = -1, rtListInsert = -1;
    int rtListRemove = -1, rtListPop = -1, rtListFree = -1;
    int rtCrash = -1;   // set when the program has a crash handler
    int rtOverflow = -1;  // the first look at a crash
    u32 imageSpan = 0;    // rtOverflow's offset in the image, then the image's size
    u32 guard = 0;       // its stack guarantee, in bytes
    int rtPanic = -1, rtBuildAdd = -1, rtBuildEnd = -1, rtArena = -1, rtBuildStart = -1;
    int rtStrEq = -1, rtReadChunk = -1;
    int rtWide = -1;  // a file name as Windows' wide text
    int rtCstr = -1, rtReadFile = -1, rtWriteFile = -1, rtAppendFile = -1;
    int rtFileExists = -1, rtDeleteFile = -1;
    int initLabel = -1;  // sets up global variables

    // Global offsets of runtime state.
    u32 outBuf = 0, outLen = 0, toErr = 0;
    u32 freq = 0, t0 = 0, timer = 0, keys = 0;
    u32 savedCp = 0, conMode = 0, heap = 0;
    u32 sink = 0, buildPtr = 0, buildLen = 0, buildCap = 0;
    u32 arenaPtr = 0, arenaEnd = 0;
    u32 gcState = 0;   // the string table's 7 words (see _smolder_gc_note)
    Fn* gcFn = nullptr;
    // The "{...}" string made last and its room (lastP, lastN, lastCap),
    // and the one the string being made goes on from (baseP...): see
    // rtBuildStart.
    u32 lastP = 0, lastN = 0, lastCap = 0, baseP = 0, baseN = 0, baseCap = 0;

    // Profiling (--profile): each timed function or DLL function has
    // four counters in the globals: calls, self ticks, total ticks,
    // and how many of its calls are running (for recursion).
    // profCur points at the 'ticks spent in calls' slot of the
    // function running now, so each function can tell its caller.
    bool profiling = false;
    std::string profPath;           // where the profile is written
    std::map<Fn*, int> profIndex;
    std::vector<Fn*> profFns;
    u32 profBase = 0, profCur = 0, profRoot = 0;

    static bool timed(Fn* f) { return f->name.rfind("_smolder", 0) != 0; }

    // Counter k's field (0 calls, 1 self, 2 total), as a global offset.
    int profSlot(Fn* f, int field) { return (int)profBase + 32 * profIndex[f] + 8 * field; }

    // At the end of a timed piece of code: rax = its start tick, and
    // child = the frame slot holding ticks spent in what it called (or
    // -1 for none). Adds to the counters and to the caller's 'calls'
    // ticks. Changes rax, rcx, rdx.
    void profClose(Fn* f, int start, int child)
    {
        a.ticks();
        a.opMem(OM_SUB, RAX, RBP, start);         // rax = ticks taken
        // The total only counts the outermost call of a recursive function.
        int inner = a.label();
        a.memImm(IM_SUB, GLOBAL, profSlot(f, 3), 1);
        a.jcc(CC_NE, inner);
        a.addMem(GLOBAL, profSlot(f, 2), RAX);
        a.bind(inner);
        a.mov(RCX, RAX);
        if (child != -1) a.opMem(OM_SUB, RCX, RBP, child);
        a.addMem(GLOBAL, profSlot(f, 1), RCX);
        a.memImm(IM_ADD, GLOBAL, profSlot(f, 0), 1);
        a.load(RCX, GLOBAL, (int)profCur);
        a.addMem(RCX, 0, RAX);                    // the caller's 'calls' ticks
    }

    // Features used, found while generating.
    bool usedTime = false, usedSleep = false, usedKeys = false, usedCmdline = false;
    int rtCmdline = -1;
    bool usedConsole = false, usedUtf8 = false, usedInt = false;
    bool usedLists = false, usedPanic = false, usedBuild = false, usedHeap = false;
    bool usedStrEq = false, usedRead = false, usedFiles = false, usedCstr = false;
    bool hasSetup = false;  // some globals need code to set them up

    // State for the function being generated.
    int retLabel = -1;
    int frame = 0;      // bytes of locals so far
    int retSave = 0;   // frame slot that holds a return value while defers run
    struct Loop { int cont, brk; size_t depth; std::string label; };
    std::vector<Loop> loops;
    std::vector<std::vector<Stmt*>> defers;  // deferred statements, per open block

    Gen(Program& prog, Module& mod) : p(prog), a(prog), m(mod) {}

    size_t str(const std::string& s)
    {
        auto it = strs.find(s);
        if (it != strs.end()) return it->second;
        for (char ch : s)
            if ((u8)ch >= 0x80) usedUtf8 = true;
        size_t at = p.addData(s);
        strs[s] = at;
        return at;
    }

    // "file.smd:3:9: error: " for a runtime error, as an 8-byte length
    // followed by the text.
    size_t loc(Pos pos)
    {
        auto key = std::make_tuple(pos.file, pos.line, pos.col);
        auto it = locs.find(key);
        if (it != locs.end()) return it->second;
        std::string text = "error: ";
        if (pos.line > 0)
        {
            text = fileName(pos.file) + ":" + std::to_string(pos.line) + ":" +
                   std::to_string(pos.col) + ": " + text;
        }
        std::string data(8, '\0');
        for (int k = 0; k < 8; k++) data[k] = (char)((u64)text.size() >> (8 * k));
        size_t at = p.addData(data + text, 8);
        locs[key] = at;
        return at;
    }

    // Find every function reachable from main and the global setup.
    void findReachable(Fn* init)
    {
        std::vector<Fn*> todo = {mainFn};
        for (Fn* f : init->calls) todo.push_back(f);
        if (profiling)
        {
            todo.push_back(fns["_smolder_prof_begin"]);
            todo.push_back(fns["_smolder_prof_end"]);
        }
        std::map<Fn*, bool> seen;
        while (!todo.empty())
        {
            Fn* f = todo.back();
            todo.pop_back();
            if (seen[f]) continue;
            seen[f] = true;
            for (Fn* g : f->calls) todo.push_back(g);
        }
        for (Fn* f : m.fns)
            if (seen[f]) reach.push_back(f);
    }

    // Set up counters for every timed function (and DLL function).
    void profSetup()
    {
        for (Fn* f : reach)
        {
            if (!timed(f)) continue;
            profIndex[f] = (int)profFns.size();
            profFns.push_back(f);
        }
        profBase = p.addBss(32 * (u32)std::max<size_t>(1, profFns.size()));
        profCur = p.addBss(8);
        profRoot = p.addBss(8);
    }

    // file|line|name for each counter, one per line.
    std::string profNames()
    {
        std::string text;
        for (Fn* f : profFns)
        {
            std::string name = f->name;
            if (f->ext) name += " (" + f->dll + ")";
            text += fileName(f->pos.file) + "|" + std::to_string(f->pos.line) + "|" + name + "\n";
        }
        return text;
    }

    // Returns the code offset of the entry point.
    u32 run(Fn* init, Fn* main)
    {
        mainFn = main;
        for (Fn* f : m.fns)
            if (f->prelude && f->ownerName.empty()) fns[f->name] = f;  // the library's
        findReachable(init);
        for (Fn* f : reach)
            if (f->prelude && f->name == "thread") threads = true;
        if (profiling) profSetup();
        for (Fn* f : reach) f->label = a.label();
        for (int* l : {&rtWrite, &rtDirect, &rtFlush, &rtInt, &rtExit,
                       &rtTime, &rtSeed, &rtSleep, &rtKey, &rtPressed,
                       &rtAlloc, &rtRealloc, &rtFree, &rtListNew, &rtListMake,
                       &rtListAdd, &rtListInsert, &rtListRemove, &rtListPop,
                       &rtListFree, &rtPanic, &rtBuildAdd, &rtBuildEnd,
                       &rtArena, &rtBuildStart, &rtStrEq, &rtReadChunk, &rtCstr, &rtReadFile,
                       &rtWriteFile, &rtAppendFile, &rtFileExists, &rtDeleteFile,
                       &rtCmdline, &rtSpawn, &rtThreadStart, &rtGlock, &rtGunlock,
                       &initLabel})
            *l = a.label();

        outLen = p.addBss(8);
        toErr = p.addBss(8);
        sink = p.addBss(8);
        outBuf = p.addBss(OUT_SIZE, 16);
        for (Stmt* s : m.globals)
            s->var->addr = (int)p.addBss(8 * slots(s->var->type));

        for (Fn* f : reach) findGlobals(f->body);
        for (Stmt* s : m.globals)
            if (!s->var->prelude) findGlobals(s->e);  // the program's own globals' starting values
        for (Fn* f : reach)
            if (!f->ext) fn(f);
        globalSetup();
        for (auto& [k, label] : callbacks) callbackFn(k.first, k.second, label);

        // Helpers, each only if something uses it.
        if (usedRead)
        {
            readFn();
            usedBuild = true;  // it uses the string blocks
        }
        if (usedFiles || usedCstr)
        {
            cstrFn();
            usedBuild = true;
        }
        if (usedFiles)
        {
            wideFn();
            fileFns();
            usedBuild = true;
        }
        if (usedBuild) gcFns();
        if (usedLists) listFns();
        if (usedBuild) buildFns();
        if (usedLists || usedBuild || usedHeap) heapFns();
        if (usedStrEq) strEqFn();
        // A function that can call itself can run out of stack: catch
        // that (and other crashes) and say so in plain words.
        if (anyRecursion() || usedLists || usedHeap || threads) crashFn();
        if (usedPanic) panicFn();
        writeFn();
        directFn();
        flushFn();
        if (usedInt) intFn();
        for (auto& [t, label] : enumWriters) enumWriter(t, label);
        if (usedTime) timeFns();
        if (usedCmdline) cmdlineFn();
        if (threads) threadFns();
        if (usedSleep) sleepFn();
        if (usedKeys) keyFns();

        // The entry point comes last: by now we know what it must set up.
        u32 entry = (u32)p.code.size();
        start();
        exitFn();
        a.finish();
        return entry;
    }

    // The library's string freer and what it calls, made only when
    // strings are made at run time.
    void gcFns()
    {
        gcState = p.addBss(56);
        gcFn = fns["_smolder_gc_note"];
        std::set<Fn*> have(reach.begin(), reach.end());
        std::vector<Fn*> todo = {gcFn}, more;
        while (!todo.empty())
        {
            Fn* f = todo.back();
            todo.pop_back();
            if (have.count(f)) continue;
            have.insert(f);
            more.push_back(f);
            for (Fn* g : f->calls) todo.push_back(g);
        }
        for (Fn* f : more) f->label = a.label();
        for (Fn* f : more)
            if (!f->ext) fn(f);
    }

    // ---- entry and exit ----

    void start()
    {
        a.imm(IM_SUB, RSP, 40);  // shadow space; keeps rsp aligned
        if (usedUtf8 || usedConsole)
        {
            // Show UTF-8 text correctly; the old code page comes back at exit.
            savedCp = p.addBss(8);
            a.callImport("KERNEL32.dll", "GetConsoleOutputCP");
            a.store(GLOBAL, (int)savedCp, RAX);
            a.movImm(RCX, 65001);
            a.callImport("KERNEL32.dll", "SetConsoleOutputCP");
        }
        if (usedConsole)
        {
            // Turn on terminal codes (colors, cursor moves) in the console.
            conMode = p.addBss(16);  // the mode, then the handle
            a.movImm(RCX, 0xFFFFFFF5);
            a.callImport("KERNEL32.dll", "GetStdHandle");
            a.store(GLOBAL, (int)conMode + 8, RAX);
            a.mov(RCX, RAX);
            a.lea(RDX, GLOBAL, (int)conMode);
            a.callImport("KERNEL32.dll", "GetConsoleMode");
            a.load(RCX, GLOBAL, (int)conMode + 8);
            a.load(RDX, GLOBAL, (int)conMode);
            a.imm(IM_OR, RDX, 5);  // processed output + virtual terminal
            a.callImport("KERNEL32.dll", "SetConsoleMode");
        }
        if (rtCrash >= 0)
        {
            // Keep 64 KB of stack back, so the handler can still run
            // when the stack has run out.
            a.storeImm(GLOBAL, (int)guard, 65536);
            a.lea(RCX, GLOBAL, (int)guard);
            a.callImport("KERNEL32.dll", "SetThreadStackGuarantee");
            a.leaLabel(RCX, rtCrash);
            a.callImport("KERNEL32.dll", "SetUnhandledExceptionFilter");
            // The image's base and size, for telling our own code apart:
            // GetModuleHandle(0) is the base; the size is in its header.
            a.zero(RCX);
            a.callImport("KERNEL32.dll", "GetModuleHandleA");
            a.leaLabel(RDX, rtOverflow);
            a.op(OP_SUB, RDX, RAX);
            a.store(GLOBAL, (int)imageSpan, RDX);
            a.movImm(R11, 0xFFFFFFFF);
            a.load(RCX, RAX, 0x3C);               // e_lfanew
            a.op(OP_AND, RCX, R11);
            a.op(OP_ADD, RCX, RAX);
            a.load(RDX, RCX, 0x50);               // SizeOfImage
            a.op(OP_AND, RDX, R11);
            a.store(GLOBAL, (int)imageSpan + 8, RDX);
            a.movImm(RCX, 1);
            a.leaLabel(RDX, rtOverflow);
            a.callImport("KERNEL32.dll", "AddVectoredExceptionHandler");
        }
        Fn* mf = mainFn;
        if (profiling)
        {
            a.lea(RAX, GLOBAL, (int)profRoot);
            a.store(GLOBAL, (int)profCur, RAX);
            a.call(fns["_smolder_prof_begin"]->label);
        }
        if (hasSetup) a.call(initLabel);
        a.call(mf->label);
        if (mf->ret == TY_INT) a.mov(RCX, RAX);
        else a.zero(RCX);
        a.call(rtExit);
    }

    // exit(rcx = code): put the console back, write out the buffer, stop.
    void exitFn()
    {
        a.bind(rtExit);
        a.push(RCX);  // the exit code; exit never returns, so no frame
        if (profiling) a.call(fns["_smolder_prof_end"]->label);
        if (usedConsole) writeText("\x1b[0m\x1b[?25h");  // reset colors, show cursor
        a.call(rtFlush);
        a.pop(RBX);
        a.imm(IM_AND, RSP, -16);
        a.imm(IM_SUB, RSP, 32);
        if (savedCp)
        {
            a.load(RCX, GLOBAL, (int)savedCp);
            a.callImport("KERNEL32.dll", "SetConsoleOutputCP");
        }
        a.mov(RCX, RBX);
        a.callImport("KERNEL32.dll", "ExitProcess");
    }

    // Start a runtime helper that calls Windows: rbp frame with
    // 'locals' bytes, then rsp aligned with shadow space and room
    // for a 5th argument.
    void frameStart(int locals)
    {
        a.push(RBP);
        a.mov(RBP, RSP);
        if (locals) a.imm(IM_SUB, RSP, locals);
        a.imm(IM_AND, RSP, -16);
        a.imm(IM_SUB, RSP, 48);
    }

    // Does this global need code to set it up? Globals start as zeros.
    bool needsSetup(Stmt* s)
    {
        // A global of the built-in library that the program never uses
        // (like parallel_for's lists) costs nothing.
        if (s->var->prelude && !usedGlobals.count(s->var)) return false;
        int32_t x;
        if (s->e) return !(isImm(s->e, &x) && x == 0);
        return needsInit(s->var->type);
    }

    // The globals the reached functions use.
    std::set<Var*> usedGlobals;

    void findGlobals(Expr* e)
    {
        if (!e) return;
        if (e->kind == E_NAME && e->var && e->var->global) usedGlobals.insert(e->var);
        findGlobals(e->lhs);
        findGlobals(e->rhs);
        findGlobals(e->self);
        for (Expr* x : e->args) findGlobals(x);
    }

    void findGlobals(const std::vector<Stmt*>& list)
    {
        for (Stmt* s : list)
        {
            findGlobals(s->e);
            findGlobals(s->e2);
            if (s->var && s->var->global) usedGlobals.insert(s->var);
            findGlobals(s->body);
            findGlobals(s->els);
            for (Arm& a : s->arms) findGlobals(a.body);
        }
    }

    // Global variables get their starting values here, before main.
    void globalSetup()
    {
        for (Stmt* s : m.globals) hasSetup = hasSetup || needsSetup(s);
        if (!hasSetup) return;
        a.bind(initLabel);
        a.push(RBP);
        a.mov(RBP, RSP);
        size_t frameAt = a.subRsp32();
        frame = 0;
        for (Stmt* s : m.globals)
        {
            if (!needsSetup(s)) continue;
            Var* v = s->var;
            if (s->e) setAt(Loc{GLOBAL, v->addr}, v->type, s->e);
            else initValue(v->type, GLOBAL, v->addr);
        }
        a.leave();
        a.ret();
        a.setFrame(frameAt, frame);
    }

    // ---- output ----

    // write(rcx = text, rdx = length): copy into the buffer, writing
    // it out first if it is full.
    void writeFn()
    {
        int fits = a.label();
        a.bind(rtWrite);
        if (usedBuild)
        {
            // Making a "{...}" string: the text goes into it instead.
            int out = a.label();
            a.memImm(IM_CMP, GLOBAL, (int)sink, 0);
            a.jcc(CC_E, out);
            a.jmp(rtBuildAdd);
            a.bind(out);
        }
        a.load(RAX, GLOBAL, (int)outLen);
        a.op(OP_ADD, RAX, RDX);
        a.imm(IM_CMP, RAX, OUT_SIZE);
        a.jcc(CC_LE, fits);

        a.push(RCX);
        a.push(RDX);
        a.call(rtFlush);
        a.pop(RDX);
        a.pop(RCX);
        a.imm(IM_CMP, RDX, OUT_SIZE);
        a.jcc(CC_LE, fits);
        a.jmp(rtDirect);  // too big for the buffer

        a.bind(fits);
        a.load(RAX, GLOBAL, (int)outLen);
        a.lea(RDI, GLOBAL, (int)outBuf);
        a.op(OP_ADD, RDI, RAX);
        a.op(OP_ADD, RAX, RDX);
        a.store(GLOBAL, (int)outLen, RAX);
        a.mov(RSI, RCX);
        a.mov(RCX, RDX);
        a.repMovsb();
        a.ret();
    }

    // Write rcx = text, rdx = length straight to stdout (or to stderr
    // after a runtime error).
    void directFn()
    {
        a.bind(rtDirect);
        frameStart(16);
        a.store(RBP, -8, RCX);
        a.store(RBP, -16, RDX);
        a.movImm(RCX, 0xFFFFFFF5);  // STD_OUTPUT_HANDLE (-11 as a DWORD)
        if (usedPanic || rtCrash >= 0) a.opMem(OM_SUB, RCX, GLOBAL, (int)toErr);  // -12: stderr
        a.callImport("KERNEL32.dll", "GetStdHandle");
        a.mov(RCX, RAX);             // handle
        a.load(RDX, RBP, -8);        // text
        a.load(R8, RBP, -16);        // length
        a.lea(R9, RBP, -16);         // bytes written (reuses the slot)
        a.storeRspImm(32, 0);      // no OVERLAPPED
        a.callImport("KERNEL32.dll", "WriteFile");
        a.leave();
        a.ret();
    }

    void flushFn()
    {
        int done = a.label();
        a.bind(rtFlush);
        a.load(RDX, GLOBAL, (int)outLen);
        a.test(RDX);
        a.jcc(CC_E, done);
        a.storeImm(GLOBAL, (int)outLen, 0);
        a.lea(RCX, GLOBAL, (int)outBuf);
        a.jmp(rtDirect);
        a.bind(done);
        a.ret();
    }

    // write_int(rcx = value): digits are built backwards in a buffer
    // just below rbp.
    void intFn()
    {
        int pos = a.label(), loop = a.label(), done = a.label();
        a.bind(rtInt);
        a.push(RBP);
        a.mov(RBP, RSP);
        a.imm(IM_SUB, RSP, 32);

        a.mov(RAX, RCX);
        a.mov(R8, RBP);            // r8 = end of the buffer
        a.test(RAX);
        a.jcc(CC_NS, pos);
        a.f7(3, RAX);              // neg rax (then treated as unsigned)
        a.bind(pos);
        a.movImm(R10, 10);

        a.bind(loop);
        a.zero(RDX);
        a.f7(6, R10);              // div r10: rax = quotient, rdx = digit
        a.imm(IM_ADD, RDX, '0');
        a.imm(IM_SUB, R8, 1);
        a.store8(R8, 0, RDX);
        a.test(RAX);
        a.jcc(CC_NE, loop);

        a.test(RCX);               // add '-' for negative numbers
        a.jcc(CC_NS, done);
        a.imm(IM_SUB, R8, 1);
        a.movImm(RAX, '-');
        a.store8(R8, 0, RAX);
        a.bind(done);

        a.mov(RCX, R8);            // text
        a.mov(RDX, RBP);
        a.op(OP_SUB, RDX, R8);     // length
        a.call(rtWrite);
        a.leave();
        a.ret();
    }

    // Print an enum member's name: rcx = value. One helper per enum.
    void enumWriter(Type t, int label)
    {
        a.bind(label);
        const std::vector<std::string>& items = t->en->items;
        for (size_t k = 0; k < items.size(); k++)
        {
            int next = a.label();
            a.imm(IM_CMP, RCX, (int32_t)k);
            a.jcc(CC_NE, next);
            a.leaData(RCX, str(items[k]));
            a.movImm(RDX, (int64_t)items[k].size());
            a.jmp(rtWrite);
            a.bind(next);
        }
        a.leaData(RCX, str("?"));
        a.movImm(RDX, 1);
        a.jmp(rtWrite);
    }

    // ---- runtime errors ----

    // panic(rcx = kind, rdx = a, r8 = b, r9 = location): write
    // "file:line:col: error: ..." to stderr and exit with code 1.
    void panicFn()
    {
        usedInt = true;
        a.bind(rtPanic);
        a.imm(IM_AND, RSP, -16);
        a.imm(IM_SUB, RSP, 64);
        a.store(RSP, 32, RCX);
        a.store(RSP, 40, RDX);
        a.store(RSP, 48, R8);
        a.store(RSP, 56, R9);
        a.call(rtFlush);                     // normal output first
        a.storeImm(GLOBAL, (int)toErr, 1);  // the rest goes to stderr
        a.storeImm(GLOBAL, (int)sink, 0);

        a.load(R9, RSP, 56);                  // the location
        a.load(RDX, R9, 0);
        a.lea(RCX, R9, 8);
        a.call(rtWrite);

        int done = a.label();
        struct Msg { int kind; const char* before; const char* middle; const char* after; };
        static const Msg msgs[] = {
            {PANIC_INDEX, "index ", " is outside the list (length ", ")"},
            {PANIC_EMPTY, "pop() on an empty list", nullptr, nullptr},
            {PANIC_DIV, "division by zero", nullptr, nullptr},
            {PANIC_MEMORY, "out of memory", nullptr, nullptr},
            {PANIC_TEXT, "index ", " is outside the string (length ", ")"},
            {PANIC_SLICE, "slice from ", " to ", " is outside the string"},
            {PANIC_NIL, "the pointer is nil", nullptr, nullptr},
            {PANIC_NOFN, "this function value was never set", nullptr, nullptr},
        };
        for (const Msg& msg : msgs)
        {
            int next = a.label();
            a.load(RAX, RSP, 32);
            a.imm(IM_CMP, RAX, msg.kind);
            a.jcc(CC_NE, next);
            writeText(msg.before);
            if (msg.middle)
            {
                a.load(RCX, RSP, 40);
                a.call(rtInt);
                writeText(msg.middle);
                a.load(RCX, RSP, 48);
                a.call(rtInt);
                writeText(msg.after);
            }
            a.jmp(done);
            a.bind(next);
        }
        a.bind(done);
        writeText("\n");
        a.movImm(RCX, 1);
        a.jmp(rtExit);
    }

    // True if some function can end up calling itself, directly or
    // through others: a walk of the call graph that looks for a loop.
    bool anyRecursion()
    {
        std::map<Fn*, int> state;  // 1: on the current path, 2: done
        std::function<bool(Fn*)> walk = [&](Fn* f)
        {
            int& s = state[f];
            if (s == 1) return true;
            if (s == 2) return false;
            s = 1;
            for (Fn* g : f->calls)
                if (walk(g)) return true;
            s = 2;
            return false;
        };
        return walk(mainFn);
    }

    // Windows calls this with rcx = the crash's details when the
    // program crashes. Say what happened, then stop with exit code 1.
    void crashFn()
    {
        rtCrash = a.label();
        rtOverflow = a.label();
        guard = p.addBss(8);
        imageSpan = p.addBss(16);

        // Windows asks this one first, before it looks for anyone else.
        // It takes stack overflows, and bad memory use inside this .exe's
        // own code. Anything else is left alone: a DLL (a graphics driver,
        // say) may cause and catch its own on purpose.
        int mine = a.label(), notOurs = a.label();
        a.bind(rtOverflow);
        a.load(R8, RCX, 0);                   // the exception record
        a.load(RAX, R8, 0);
        a.movImm(RDX, 0xFFFFFFFF);
        a.op(OP_AND, RAX, RDX);
        a.movImm(RDX, 0xC00000FD);
        a.op(OP_CMP, RAX, RDX);
        a.jcc(CC_E, mine);
        a.movImm(RDX, 0xC0000005);
        a.op(OP_CMP, RAX, RDX);
        a.jcc(CC_NE, notOurs);
        // Where it happened, as an offset into this .exe's image.
        a.load(R9, R8, 16);                   // the faulting address
        a.leaLabel(RAX, rtOverflow);
        a.load(RDX, GLOBAL, (int)imageSpan);  // code start .. end, set at start
        a.op(OP_SUB, RAX, RDX);               // rax = the image base
        a.op(OP_SUB, R9, RAX);
        a.load(RDX, GLOBAL, (int)imageSpan + 8);
        a.op(OP_CMP, R9, RDX);
        a.jcc(CC_B, mine);                    // inside the image: ours
        a.bind(notOurs);
        a.zero(RAX);                          // not ours: keep looking
        a.ret();
        a.bind(mine);

        a.bind(rtCrash);
        a.load(RAX, RCX, 0);                  // the exception record
        a.load(RAX, RAX, 0);                  // its code, in the low half
        a.movImm(RDX, 0xFFFFFFFF);
        a.op(OP_AND, RAX, RDX);
        a.imm(IM_AND, RSP, -16);
        a.imm(IM_SUB, RSP, 48);
        a.store(RSP, 32, RAX);
        a.call(rtFlush);
        a.storeImm(GLOBAL, (int)toErr, 1);
        a.storeImm(GLOBAL, (int)sink, 0);
        writeText("error: ");

        struct Msg { int64_t code; const char* text; };
        static const Msg msgs[] = {
            {0xC00000FD, "stack overflow: too many calls inside each other (a function that never stops calling itself?)"},
            {0xC0000005, "the program used memory it does not own"},
            {0xC0000094, "division by zero"},
            {0xC0000095, "a number got too big"},
        };
        int done = a.label();
        for (const Msg& msg : msgs)
        {
            int next = a.label();
            a.load(RAX, RSP, 32);
            a.movImm(RDX, msg.code);
            a.op(OP_CMP, RAX, RDX);
            a.jcc(CC_NE, next);
            writeText(msg.text);
            a.jmp(done);
            a.bind(next);
        }
        writeText("the program crashed");
        a.bind(done);
        writeText("\n");
        a.movImm(RCX, 1);
        a.jmp(rtExit);
    }

    // Jump to a runtime error. a in rdx, b in r8 are already set.
    void panic(int kind, Pos pos)
    {
        usedPanic = true;
        a.movImm(RCX, kind);
        a.leaData(R9, loc(pos));
        a.call(rtPanic);
    }

    // Stop with an error if the pointer in rax is nil.
    void nilCheck(Pos pos)
    {
        int ok = a.label();
        a.test(RAX);
        a.jcc(CC_NE, ok);
        panic(PANIC_NIL, pos);
        a.bind(ok);
    }

    // rax = the pointer e, checked unless it can never be nil.
    void ptrValue(Expr* e)
    {
        expr(e);
        if (!(e->kind == E_NAME && e->var && e->var->sure)) nilCheck(e->pos);
    }

    // ---- memory ----

    // alloc(rcx = bytes) -> rax: zeroed memory from the Windows heap.
    // realloc(rcx = old, rdx = bytes) -> rax. free(rcx).
    void heapFns()
    {
        usedPanic = true;
        heap = p.addBss(8);
        int ok = a.label(), have = a.label();
        a.bind(rtAlloc);
        frameStart(16);
        a.store(RBP, -8, RCX);
        a.load(RAX, GLOBAL, (int)heap);
        a.test(RAX);
        a.jcc(CC_NE, have);
        a.callImport("KERNEL32.dll", "GetProcessHeap");
        a.store(GLOBAL, (int)heap, RAX);
        a.bind(have);
        a.mov(RCX, RAX);
        a.movImm(RDX, 8);  // HEAP_ZERO_MEMORY
        a.load(R8, RBP, -8);
        a.callImport("KERNEL32.dll", "HeapAlloc");
        a.test(RAX);
        a.jcc(CC_NE, ok);
        panic(PANIC_MEMORY, Pos{0, 0});
        a.bind(ok);
        a.leave();
        a.ret();

        int fresh = a.label(), ok2 = a.label();
        a.bind(rtRealloc);
        a.test(RCX);
        a.jcc(CC_E, fresh);
        frameStart(16);
        a.store(RBP, -8, RCX);
        a.store(RBP, -16, RDX);
        a.load(RCX, GLOBAL, (int)heap);
        a.movImm(RDX, 8);  // HEAP_ZERO_MEMORY: new bytes are zero
        a.load(R8, RBP, -8);
        a.load(R9, RBP, -16);
        a.callImport("KERNEL32.dll", "HeapReAlloc");
        a.test(RAX);
        a.jcc(CC_NE, ok2);
        panic(PANIC_MEMORY, Pos{0, 0});
        a.bind(ok2);
        a.leave();
        a.ret();
        a.bind(fresh);
        a.mov(RCX, RDX);
        a.jmp(rtAlloc);

        int none = a.label();
        a.bind(rtFree);
        a.test(RCX);
        a.jcc(CC_E, none);
        frameStart(0);
        a.mov(R8, RCX);
        a.load(RCX, GLOBAL, (int)heap);
        a.zero(RDX);
        a.callImport("KERNEL32.dll", "HeapFree");
        a.leave();
        a.bind(none);
        a.ret();
    }

    // List helpers. A list header is {data, length, capacity};
    // element sizes are in bytes.
    void listFns()
    {
        usedPanic = true;

        // new() -> rax: an empty list.
        a.bind(rtListNew);
        a.movImm(RCX, 24);
        a.jmp(rtAlloc);

        // make(rcx = count, rdx = element size) -> rax: a list with
        // room for count elements, all zero, length count.
        int empty = a.label();
        a.bind(rtListMake);
        frameStart(32);
        a.store(RBP, -8, RCX);
        a.store(RBP, -16, RDX);
        a.call(rtListNew);
        a.store(RBP, -24, RAX);
        a.load(RCX, RBP, -8);
        a.test(RCX);
        a.jcc(CC_E, empty);
        a.imulMem(RCX, RBP, -16);
        a.call(rtAlloc);
        a.load(RCX, RBP, -24);
        a.store(RCX, 0, RAX);
        a.load(RAX, RBP, -8);
        a.store(RCX, 8, RAX);
        a.store(RCX, 16, RAX);
        a.bind(empty);
        a.load(RAX, RBP, -24);
        a.leave();
        a.ret();

        // add(rcx = list, rdx = element size) -> rax: the address of a
        // new zero element at the end. Grows the list when it is full.
        int room = a.label(), big = a.label();
        a.bind(rtListAdd);
        frameStart(16);
        a.store(RBP, -8, RCX);
        a.store(RBP, -16, RDX);
        a.load(RAX, RCX, 8);
        a.opMem(OM_CMP, RAX, RCX, 16);
        a.jcc(CC_L, room);
        a.load(RAX, RCX, 16);       // capacity * 2, at least 4
        a.op(OP_ADD, RAX, RAX);
        a.imm(IM_CMP, RAX, 4);
        a.jcc(CC_GE, big);
        a.movImm(RAX, 4);
        a.bind(big);
        a.store(RCX, 16, RAX);
        a.imulMem(RAX, RBP, -16);
        a.mov(RDX, RAX);
        a.load(RCX, RCX, 0);
        a.call(rtRealloc);
        a.load(RCX, RBP, -8);
        a.store(RCX, 0, RAX);
        a.bind(room);
        a.load(RCX, RBP, -8);
        a.load(RAX, RCX, 8);
        a.imulMem(RAX, RBP, -16);
        a.opMem(OM_ADD, RAX, RCX, 0);
        a.memImm(IM_ADD, RCX, 8, 1);
        a.leave();
        a.ret();

        // insert(rcx = list, rdx = size, r8 = index, r9 = location) ->
        // rax: the address of a new element at index; later ones move up.
        int inRange = a.label();
        a.bind(rtListInsert);
        frameStart(32);
        a.store(RBP, -8, RCX);
        a.store(RBP, -16, RDX);
        a.store(RBP, -24, R8);
        a.load(RAX, RCX, 8);
        a.op(OP_CMP, R8, RAX);
        a.jcc(CC_BE, inRange);     // 0 <= index <= length
        a.mov(RDX, R8);
        a.mov(R8, RAX);
        a.movImm(RCX, PANIC_INDEX);
        a.call(rtPanic);
        a.bind(inRange);
        a.call(rtListAdd);
        // Move elements index .. length-2 up by one element, from the end.
        a.load(RCX, RBP, -8);
        a.load(RAX, RCX, 8);
        a.imm(IM_SUB, RAX, 1);
        a.opMem(OM_SUB, RAX, RBP, -24);
        a.imulMem(RAX, RBP, -16);  // bytes to move
        a.load(RSI, RBP, -24);
        a.imulMem(RSI, RBP, -16);
        a.opMem(OM_ADD, RSI, RCX, 0);  // rsi = address of element index
        a.push(RSI);
        a.mov(RCX, RAX);
        a.op(OP_ADD, RSI, RCX);
        a.imm(IM_SUB, RSI, 1);          // last byte to move
        a.mov(RDI, RSI);
        a.opMem(OM_ADD, RDI, RBP, -16);
        a.std_();
        a.repMovsb();
        a.cld();
        a.pop(RAX);
        a.leave();
        a.ret();

        // remove(rcx = list, rdx = size, r8 = index, r9 = location):
        // later elements move down by one.
        int ok = a.label();
        a.bind(rtListRemove);
        a.load(RAX, RCX, 8);
        a.op(OP_CMP, R8, RAX);
        a.jcc(CC_B, ok);            // 0 <= index < length
        a.mov(RDX, R8);
        a.mov(R8, RAX);
        a.movImm(RCX, PANIC_INDEX);
        a.call(rtPanic);
        a.bind(ok);
        a.imm(IM_SUB, RAX, 1);
        a.store(RCX, 8, RAX);       // one shorter
        a.op(OP_SUB, RAX, R8);
        a.imul(RAX, RDX);           // bytes to move
        a.imul(R8, RDX);
        a.load(RDI, RCX, 0);
        a.op(OP_ADD, RDI, R8);      // rdi = element index
        a.mov(RSI, RDI);
        a.op(OP_ADD, RSI, RDX);     // rsi = the one after it
        a.mov(RCX, RAX);
        a.repMovsb();
        a.ret();

        // pop(rcx = list, rdx = size, r9 = location) -> rax: the address
        // of the last element, which is no longer in the list.
        int has = a.label();
        a.bind(rtListPop);
        a.load(RAX, RCX, 8);
        a.test(RAX);
        a.jcc(CC_NE, has);
        a.movImm(RCX, PANIC_EMPTY);
        a.call(rtPanic);
        a.bind(has);
        a.imm(IM_SUB, RAX, 1);
        a.store(RCX, 8, RAX);
        a.imul(RAX, RDX);
        a.opMem(OM_ADD, RAX, RCX, 0);
        a.ret();

        // free(rcx = list): give back its memory; it becomes empty.
        a.bind(rtListFree);
        a.push(RCX);
        a.load(RCX, RCX, 0);
        a.call(rtFree);
        a.pop(RCX);
        a.storeImm(RCX, 0, 0);
        a.storeImm(RCX, 8, 0);
        a.storeImm(RCX, 16, 0);
        a.ret();
    }

    // Making "{...}" strings: build_add(rcx = text, rdx = length) adds
    // to a growing buffer; build_end -> rax, rdx: the finished string,
    // copied to a string block. arena(rcx = bytes) -> rax.
    void buildFns()
    {
        buildLenSlot();

        int room = a.label(), use = a.label(), min = a.label();
        a.bind(rtBuildAdd);
        frameStart(16);
        a.store(RBP, -8, RCX);
        a.store(RBP, -16, RDX);
        a.load(RAX, GLOBAL, (int)buildLen);
        a.op(OP_ADD, RAX, RDX);
        a.opMem(OM_CMP, RAX, GLOBAL, (int)buildCap);
        a.jcc(CC_LE, room);
        a.load(R8, GLOBAL, (int)buildCap);  // max(needed, capacity * 2, 64)
        a.op(OP_ADD, R8, R8);
        a.op(OP_CMP, RAX, R8);
        a.jcc(CC_LE, use);
        a.mov(R8, RAX);
        a.bind(use);
        a.imm(IM_CMP, R8, 64);
        a.jcc(CC_GE, min);
        a.movImm(R8, 64);
        a.bind(min);
        a.store(GLOBAL, (int)buildCap, R8);
        a.load(RCX, GLOBAL, (int)buildPtr);
        a.mov(RDX, R8);
        a.call(rtRealloc);
        a.store(GLOBAL, (int)buildPtr, RAX);
        a.bind(room);
        a.load(RDI, GLOBAL, (int)buildPtr);
        a.opMem(OM_ADD, RDI, GLOBAL, (int)buildLen);
        a.load(RSI, RBP, -8);
        a.load(RCX, RBP, -16);
        a.load(RAX, GLOBAL, (int)buildLen);
        a.op(OP_ADD, RAX, RCX);
        a.store(GLOBAL, (int)buildLen, RAX);
        a.repMovsb();
        a.leave();
        a.ret();

        // build_start(rcx, rdx = the string it starts with): if that is
        // the string made last, the new one takes it over and goes on in
        // the room after it, so a loop of s = s + "x" is not a copy of
        // the whole string each time. Only one string can take it.
        int plain = a.label();
        a.bind(rtBuildStart);
        a.test(RCX);
        a.jcc(CC_E, plain);
        a.opMem(OM_CMP, RCX, GLOBAL, (int)lastP);
        a.jcc(CC_NE, plain);
        a.opMem(OM_CMP, RDX, GLOBAL, (int)lastN);
        a.jcc(CC_NE, plain);
        a.store(GLOBAL, (int)baseP, RCX);
        a.store(GLOBAL, (int)baseN, RDX);
        a.load(RAX, GLOBAL, (int)lastCap);
        a.store(GLOBAL, (int)baseCap, RAX);
        a.storeImm(GLOBAL, (int)lastP, 0);
        a.ret();
        a.bind(plain);
        a.jmp(rtBuildAdd);

        int onBase = a.label(), grow = a.label(), made = a.label();
        a.bind(rtBuildEnd);
        a.storeImm(GLOBAL, (int)sink, 0);
        frameStart(16);
        a.load(RAX, GLOBAL, (int)baseP);
        a.test(RAX);
        a.jcc(CC_NE, onBase);
        a.load(RCX, GLOBAL, (int)buildLen);
        a.call(rtArena);
        a.mov(RDI, RAX);
        a.load(RSI, GLOBAL, (int)buildPtr);
        a.load(RCX, GLOBAL, (int)buildLen);
        a.repMovsb();
        a.load(RDX, GLOBAL, (int)buildLen);
        a.store(GLOBAL, (int)lastP, RAX);       // no room after it
        a.store(GLOBAL, (int)lastN, RDX);
        a.store(GLOBAL, (int)lastCap, RDX);
        a.leave();
        a.ret();

        a.bind(onBase);                          // going on from baseP
        a.load(RCX, GLOBAL, (int)baseN);
        a.opMem(OM_ADD, RCX, GLOBAL, (int)buildLen);
        a.store(RBP, -8, RCX);                  // the new length
        a.opMem(OM_CMP, RCX, GLOBAL, (int)baseCap);
        a.jcc(CC_A, grow);
        a.load(RDI, GLOBAL, (int)baseP);        // it fits in the room
        a.opMem(OM_ADD, RDI, GLOBAL, (int)baseN);
        a.load(RSI, GLOBAL, (int)buildPtr);
        a.load(RCX, GLOBAL, (int)buildLen);
        a.repMovsb();
        a.load(RAX, GLOBAL, (int)baseCap);
        a.store(GLOBAL, (int)lastCap, RAX);
        a.load(RAX, GLOBAL, (int)baseP);
        a.jmp(made);
        a.bind(grow);                            // twice the room, somewhere new
        a.op(OP_ADD, RCX, RCX);
        a.store(RBP, -16, RCX);
        a.call(rtArena);
        a.load(RCX, RBP, -16);
        a.store(GLOBAL, (int)lastCap, RCX);
        a.mov(RDI, RAX);
        a.load(RSI, GLOBAL, (int)baseP);
        a.load(RCX, GLOBAL, (int)baseN);
        a.repMovsb();
        a.load(RSI, GLOBAL, (int)buildPtr);
        a.load(RCX, GLOBAL, (int)buildLen);
        a.repMovsb();
        a.bind(made);
        a.store(GLOBAL, (int)lastP, RAX);
        a.load(RDX, RBP, -8);
        a.store(GLOBAL, (int)lastN, RDX);
        a.storeImm(GLOBAL, (int)baseP, 0);
        a.leave();
        a.ret();

        // arena(rcx = bytes) -> rax: take from the current 64 KB block,
        // or start a new one.
        int fits = a.label(), big = a.label();
        a.bind(rtArena);
        a.load(RAX, GLOBAL, (int)arenaPtr);
        a.mov(RDX, RAX);
        a.op(OP_ADD, RDX, RCX);
        a.imm(IM_ADD, RDX, 7);
        a.imm(IM_AND, RDX, -8);
        a.opMem(OM_CMP, RDX, GLOBAL, (int)arenaEnd);
        a.jcc(CC_BE, fits);
        // A new block: with threads, one at a time, since the blocks and
        // their table are shared (making strings holds this lock already).
        lockOut();
        frameStart(16);
        a.store(RBP, -8, RCX);
        a.mov(RAX, RCX);
        a.imm(IM_ADD, RAX, 8);
        int chunk = gcTest ? 256 : 65536;
        a.imm(IM_CMP, RAX, chunk);
        a.jcc(CC_GE, big);
        a.movImm(RAX, chunk);
        a.bind(big);
        a.store(RBP, -16, RAX);
        if (gcFn)
        {
            // From the strings' own heap, made the first time.
            int have = a.label(), ok = a.label();
            a.load(RCX, GLOBAL, (int)gcState + 48);
            a.test(RCX);
            a.jcc(CC_NE, have);
            a.zero(RCX);
            a.zero(RDX);
            a.zero(R8);
            a.callImport("KERNEL32.dll", "HeapCreate");
            a.store(GLOBAL, (int)gcState + 48, RAX);
            a.mov(RCX, RAX);
            a.bind(have);
            a.zero(RDX);
            a.load(R8, RBP, -16);
            a.callImport("KERNEL32.dll", "HeapAlloc");
            a.test(RAX);
            a.jcc(CC_NE, ok);
            panic(PANIC_MEMORY, Pos{0, 0});
            a.bind(ok);
        }
        else
        {
            a.mov(RCX, RAX);
            a.call(rtAlloc);
        }
        if (gcFn)
        {
            // Note the new block, with every register on the stack, so
            // the strings they point to are seen.
            static const int all[] = {RAX, RCX, RDX, RBX, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15};
            for (int r : all) a.push(r);
            a.mov(RCX, RSP);
            a.lea(RDX, GLOBAL, (int)gcState);
            a.push(RDX);
            a.push(RCX);
            a.push(RAX);
            a.load(RCX, RBP, -16);
            a.push(RCX);
            a.call(gcFn->label);
            a.imm(IM_ADD, RSP, 32);
            for (int k = 13; k >= 0; k--) a.pop(all[k]);
        }
        a.load(RCX, RBP, -16);
        a.op(OP_ADD, RCX, RAX);
        a.store(GLOBAL, (int)arenaEnd, RCX);
        a.mov(RDX, RAX);
        a.opMem(OM_ADD, RDX, RBP, -8);
        a.imm(IM_ADD, RDX, 7);
        a.imm(IM_AND, RDX, -8);
        a.store(GLOBAL, (int)arenaPtr, RDX);
        a.leave();
        unlockOut();
        a.ret();
        a.bind(fits);
        a.store(GLOBAL, (int)arenaPtr, RDX);
        a.ret();
    }

    // ---- strings ----

    // str_eq(rcx, rdx = a, r8, r9 = b) -> rax: 1 if the same bytes.
    void strEqFn()
    {
        int done = a.label();
        a.bind(rtStrEq);
        a.zero(RAX);
        a.op(OP_CMP, RDX, R9);
        a.jcc(CC_NE, done);
        a.mov(RSI, RCX);
        a.mov(RDI, R8);
        a.mov(RCX, RDX);
        a.c.bytes({0xF3, 0xA6});  // repe cmpsb (equal lengths leave ZF set if 0)
        a.c.bytes({0x0F, 0x94, 0xC0});  // sete al
        a.bind(done);
        a.ret();
    }

    // read_chunk() -> rax, rdx: the next piece of standard input (up
    // to 4 KB, often one typed line), copied to a string block;
    // empty at the end of input.
    void readFn()
    {
        u32 buf = p.addBss(4096, 16);
        a.bind(rtReadChunk);
        frameStart(16);
        a.call(rtFlush);                   // show any prompt first
        a.movImm(RCX, 0xFFFFFFF6);         // STD_INPUT_HANDLE (-10)
        a.callImport("KERNEL32.dll", "GetStdHandle");
        a.mov(RCX, RAX);
        a.lea(RDX, GLOBAL, (int)buf);
        a.movImm(R8, 4096);
        a.lea(R9, RBP, -8);
        a.storeImm(RBP, -8, 0);
        a.storeRspImm(32, 0);
        a.callImport("KERNEL32.dll", "ReadFile");
        a.load(RCX, RBP, -8);               // bytes read (0 at the end)
        a.call(rtArena);
        a.mov(RDI, RAX);
        a.lea(RSI, GLOBAL, (int)buf);
        a.load(RCX, RBP, -8);
        a.repMovsb();
        a.load(RDX, RBP, -8);
        a.leave();
        a.ret();
    }

    // ---- files ----

    // cstr(rcx = text, rdx = length) -> rax: a copy with a 0 byte at
    // the end, as Windows wants file names.
    void cstrFn()
    {
        a.bind(rtCstr);
        frameStart(16);
        a.store(RBP, -8, RCX);
        a.store(RBP, -16, RDX);
        a.lea(RCX, RDX, 1);
        a.call(rtArena);
        a.mov(RDI, RAX);
        a.load(RSI, RBP, -8);
        a.load(RCX, RBP, -16);
        a.repMovsb();
        a.storeImm8(RDI, 0, 0);
        a.leave();
        a.ret();
    }

    // wide(rcx = text, rdx = length) -> rax: the UTF-8 text as UTF-16
    // with a 0 at the end, so file names with any letters work.
    void wideFn()
    {
        rtWide = a.label();
        a.bind(rtWide);
        frameStart(32);
        a.imm(IM_SUB, RSP, 16);                 // room for 6 arguments
        a.store(RBP, -8, RCX);
        a.store(RBP, -16, RDX);
        a.lea(RCX, RDX, 1);
        a.op(OP_ADD, RCX, RCX);                 // 2 bytes a letter, and the 0
        a.call(rtArena);
        a.store(RBP, -24, RAX);
        a.movImm(RCX, 65001);                   // from UTF-8
        a.zero(RDX);
        a.load(R8, RBP, -8);
        a.load(R9, RBP, -16);
        a.load(RAX, RBP, -24);
        a.store(RSP, 32, RAX);
        a.load(RAX, RBP, -16);
        a.store(RSP, 40, RAX);
        a.callImport("KERNEL32.dll", "MultiByteToWideChar");
        a.op(OP_ADD, RAX, RAX);                 // letters made -> bytes
        a.load(RCX, RBP, -24);
        a.op(OP_ADD, RCX, RAX);
        a.storeImm8(RCX, 0, 0);
        a.storeImm8(RCX, 1, 0);
        a.load(RAX, RBP, -24);
        a.leave();
        a.ret();
    }

    void fileFns()
    {
        // read_file(rcx, rdx = name) -> rax, rdx: the whole file, or "".
        int failRead = a.label();
        a.bind(rtReadFile);
        frameStart(48);
        a.imm(IM_SUB, RSP, 16);                 // room for 7 arguments
        a.call(rtWide);
        a.mov(RCX, RAX);
        a.movImm(RDX, 0x80000000);             // GENERIC_READ
        a.movImm(R8, 1);                       // others may read too
        a.zero(R9);
        a.storeRspImm(32, 3);                 // OPEN_EXISTING
        a.storeRspImm(40, 0x80);              // FILE_ATTRIBUTE_NORMAL
        a.storeRspImm(48, 0);
        a.callImport("KERNEL32.dll", "CreateFileW");
        a.imm(IM_CMP, RAX, -1);
        a.jcc(CC_E, failRead);
        a.store(RBP, -8, RAX);                  // handle
        a.mov(RCX, RAX);
        a.lea(RDX, RBP, -16);
        a.callImport("KERNEL32.dll", "GetFileSizeEx");
        a.load(RCX, RBP, -16);
        a.call(rtArena);
        a.store(RBP, -24, RAX);                 // where the text goes
        a.storeImm(RBP, -32, 0);                // bytes read so far
        // ReadFile takes at most 4 GB at a time: read a GB at a time.
        int more = a.label(), readAll = a.label(), small = a.label();
        a.bind(more);
        a.load(R8, RBP, -16);
        a.opMem(OM_SUB, R8, RBP, -32);
        a.test(R8);
        a.jcc(CC_E, readAll);
        a.movImm(RAX, 1 << 30);
        a.op(OP_CMP, R8, RAX);
        a.jcc(CC_BE, small);
        a.mov(R8, RAX);
        a.bind(small);
        a.load(RCX, RBP, -8);
        a.load(RDX, RBP, -24);
        a.opMem(OM_ADD, RDX, RBP, -32);
        a.storeImm(RBP, -40, 0);
        a.lea(R9, RBP, -40);                    // bytes this time
        a.storeRspImm(32, 0);
        a.callImport("KERNEL32.dll", "ReadFile");
        a.test(RAX);
        a.jcc(CC_E, readAll);
        a.load(RAX, RBP, -40);
        a.test(RAX);
        a.jcc(CC_E, readAll);                   // the file got shorter
        a.addMem(RBP, -32, RAX);
        a.jmp(more);
        a.bind(readAll);
        a.load(RCX, RBP, -8);
        a.callImport("KERNEL32.dll", "CloseHandle");
        a.load(RAX, RBP, -24);
        a.load(RDX, RBP, -32);
        a.leave();
        a.ret();
        a.bind(failRead);
        a.zero(RAX);
        a.zero(RDX);
        a.leave();
        a.ret();

        // write_file / append_file(rcx, rdx = name, r8, r9 = text) -> rax:
        // 1 if it worked. append_file adds to the end; write_file
        // replaces the file.
        int body = a.label(), app = a.label(), go = a.label(), failWrite = a.label();
        a.bind(rtAppendFile);
        a.movImm(R10, 1);
        a.jmp(body);
        a.bind(rtWriteFile);
        a.zero(R10);
        a.bind(body);
        frameStart(64);
        a.imm(IM_SUB, RSP, 16);
        a.store(RBP, -8, R8);
        a.store(RBP, -16, R9);
        a.store(RBP, -24, R10);
        a.call(rtWide);
        a.mov(RCX, RAX);
        a.load(RAX, RBP, -24);
        a.test(RAX);
        a.jcc(CC_NE, app);
        a.movImm(RDX, 0x40000000);             // GENERIC_WRITE
        a.movImm(RAX, 2);                      // CREATE_ALWAYS
        a.jmp(go);
        a.bind(app);
        a.movImm(RDX, 4);                      // FILE_APPEND_DATA
        a.movImm(RAX, 4);                      // OPEN_ALWAYS
        a.bind(go);
        a.store(RSP, 32, RAX);
        a.movImm(R8, 1);
        a.zero(R9);
        a.storeRspImm(40, 0x80);
        a.storeRspImm(48, 0);
        a.callImport("KERNEL32.dll", "CreateFileW");
        a.imm(IM_CMP, RAX, -1);
        a.jcc(CC_E, failWrite);
        a.store(RBP, -32, RAX);                 // handle
        a.storeImm(RBP, -56, 0);                // bytes written so far
        a.storeImm(RBP, -48, 1);                // it worked, so far
        // WriteFile takes at most 4 GB at a time: write a GB at a time.
        int more2 = a.label(), allDone = a.label(), part = a.label(), stuck = a.label();
        a.bind(more2);
        a.load(R8, RBP, -16);
        a.opMem(OM_SUB, R8, RBP, -56);
        a.test(R8);
        a.jcc(CC_E, allDone);
        a.movImm(RAX, 1 << 30);
        a.op(OP_CMP, R8, RAX);
        a.jcc(CC_BE, part);
        a.mov(R8, RAX);
        a.bind(part);
        a.load(RCX, RBP, -32);
        a.load(RDX, RBP, -8);
        a.opMem(OM_ADD, RDX, RBP, -56);
        a.storeImm(RBP, -40, 0);
        a.lea(R9, RBP, -40);
        a.storeRspImm(32, 0);
        a.callImport("KERNEL32.dll", "WriteFile");
        a.test(RAX);
        a.jcc(CC_E, stuck);
        a.load(RAX, RBP, -40);
        a.test(RAX);
        a.jcc(CC_E, stuck);
        a.addMem(RBP, -56, RAX);
        a.jmp(more2);
        a.bind(stuck);
        a.storeImm(RBP, -48, 0);
        a.bind(allDone);
        a.load(RCX, RBP, -32);
        a.callImport("KERNEL32.dll", "CloseHandle");
        a.load(RAX, RBP, -48);                  // it worked if every byte went
        a.leave();
        a.ret();
        a.bind(failWrite);
        a.zero(RAX);
        a.leave();
        a.ret();

        // file_exists / delete_file(rcx, rdx = name) -> rax.
        a.bind(rtFileExists);
        frameStart(0);
        a.call(rtWide);
        a.mov(RCX, RAX);
        a.callImport("KERNEL32.dll", "GetFileAttributesW");
        a.c.bytes({0x83, 0xF8, 0xFF});          // cmp eax, -1 (not found)
        a.setcc(CC_NE);
        a.leave();
        a.ret();

        a.bind(rtDeleteFile);
        frameStart(0);
        a.call(rtWide);
        a.mov(RCX, RAX);
        a.callImport("KERNEL32.dll", "DeleteFileW");
        a.test(RAX);
        a.setcc(CC_NE);
        a.leave();
        a.ret();
    }

    // Compare the strings a and b (evaluated in that order): rax = 1
    // if they are equal.
    void strEqual(Expr* x, Expr* y)
    {
        usedStrEq = true;
        expr(x);
        Loc k = keepValue();
        expr(y);
        a.mov(R8, RAX);
        a.mov(R9, RDX);
        a.load(RCX, RBP, k.d);
        a.load(RDX, RBP, k.d + 8);
        a.call(rtStrEq);
    }

    // ---- time, keys ----

    // rax = milliseconds since the first call; rtSeed: rax = raw counter.
    u32 freqSlot()
    {
        if (!freq)
        {
            freq = p.addBss(8);
            t0 = p.addBss(8);
        }
        return freq;
    }

    void timeFns()
    {
        freqSlot();
        int ready = a.label();
        a.bind(rtTime);
        frameStart(0);
        a.load(RAX, GLOBAL, (int)freq);
        a.test(RAX);
        a.jcc(CC_NE, ready);
        a.lea(RCX, GLOBAL, (int)freq);
        a.callImport("KERNEL32.dll", "QueryPerformanceFrequency");
        a.lea(RCX, GLOBAL, (int)t0);
        a.callImport("KERNEL32.dll", "QueryPerformanceCounter");
        a.bind(ready);
        a.lea(RCX, RSP, 40);
        a.callImport("KERNEL32.dll", "QueryPerformanceCounter");
        a.load(RAX, RSP, 40);
        a.opMem(OM_SUB, RAX, GLOBAL, (int)t0);
        a.imulImm(RAX, RAX, 1000);
        a.cqo();
        a.load(RCX, GLOBAL, (int)freq);
        a.f7(7, RCX);  // idiv: ticks * 1000 / ticks per second
        a.leave();
        a.ret();

        a.bind(rtSeed);
        frameStart(0);
        a.lea(RCX, RSP, 40);
        a.callImport("KERNEL32.dll", "QueryPerformanceCounter");
        a.load(RAX, RSP, 40);
        a.leave();
        a.ret();
    }

    // ---- threads ----
    //
    // thread(f) starts f on a new thread (rtSpawn: rcx = f's record,
    // rax = the thread's handle). The output buffer and the string area
    // are shared, so in a program with threads, print and building a
    // "{...}" string hold rtGlock, a lock the same thread may take again
    // inside itself. rtGlock and rtGunlock change no registers.

    bool threads = false;
    int rtSpawn = -1, rtThreadStart = -1, rtGlock = -1, rtGunlock = -1;
    u32 glockOwner = 0, glockCount = 0;

    void lockOut() { if (threads) a.call(rtGlock); }
    void unlockOut() { if (threads) a.call(rtGunlock); }

    void threadFns()
    {
        glockOwner = p.addBss(8);
        glockCount = p.addBss(8);

        // CreateThread(0, 0, rtThreadStart, record, 0, 0)
        a.bind(rtSpawn);
        frameStart(0);
        a.mov(R9, RCX);
        a.leaLabel(R8, rtThreadStart);
        a.zero(RDX);
        a.zero(RCX);
        a.storeImm(RSP, 32, 0);
        a.storeImm(RSP, 40, 0);
        a.callImport("KERNEL32.dll", "CreateThread");
        a.leave();
        a.ret();

        // Windows starts a thread here with rcx = the fn's record. Keep
        // what Windows expects kept (rdi, rsi, xmm6, xmm7), then call
        // the fn as a fn value is called: its record pushed first.
        a.bind(rtThreadStart);
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RDI);
        a.push(RSI);
        a.imm(IM_SUB, RSP, 48);
        a.c.bytes({0xF3, 0x0F, 0x7F, 0x75, 0xD0});  // movdqu [rbp-48], xmm6
        a.c.bytes({0xF3, 0x0F, 0x7F, 0x7D, 0xC0});  // movdqu [rbp-64], xmm7
        a.imm(IM_AND, RSP, -16);
        a.push(RCX);
        a.load(RAX, RCX, 0);
        a.callReg(RAX);
        a.c.bytes({0xF3, 0x0F, 0x6F, 0x75, 0xD0});  // movdqu xmm6, [rbp-48]
        a.c.bytes({0xF3, 0x0F, 0x6F, 0x7D, 0xC0});  // movdqu xmm7, [rbp-64]
        a.load(RDI, RBP, -8);
        a.load(RSI, RBP, -16);
        a.zero(RAX);
        a.leave();
        a.ret();

        // The lock: owner = the thread id holding it (0 if free), count =
        // how many times it took it.
        int mine = a.label(), spin = a.label(), got = a.label();
        a.bind(rtGlock);
        a.push(RAX);
        a.push(RCX);
        a.c.bytes({0x65, 0x8B, 0x0C, 0x25, 0x48, 0x00, 0x00, 0x00});  // mov ecx, gs:[0x48] (thread id)
        a.c.b(0x39);                                                   // cmp [owner], ecx
        a.mem(RCX, GLOBAL, (int)glockOwner);
        a.jcc(CC_E, mine);
        a.bind(spin);
        a.zero(RAX);
        a.c.bytes({0xF0, 0x0F, 0xB1});                                 // lock cmpxchg [owner], ecx
        a.mem(RCX, GLOBAL, (int)glockOwner);
        a.jcc(CC_E, got);
        a.c.bytes({0xF3, 0x90});                                       // pause
        a.jmp(spin);
        a.bind(got);
        a.storeImm(GLOBAL, (int)glockCount, 1);
        a.pop(RCX);
        a.pop(RAX);
        a.ret();
        a.bind(mine);
        a.memImm(IM_ADD, GLOBAL, (int)glockCount, 1);
        a.pop(RCX);
        a.pop(RAX);
        a.ret();

        int still = a.label();
        a.bind(rtGunlock);
        a.memImm(IM_SUB, GLOBAL, (int)glockCount, 1);
        a.jcc(CC_NE, still);
        a.storeImm(GLOBAL, (int)glockOwner, 0);
        a.bind(still);
        a.ret();
    }

    // rax, rdx = the command line, as Windows gives it (program name first).
    void cmdlineFn()
    {
        a.bind(rtCmdline);
        frameStart(0);
        a.callImport("KERNEL32.dll", "GetCommandLineA");
        int loop = a.label(), end = a.label();
        a.mov(RCX, RAX);
        a.bind(loop);
        a.load8(RDX, RCX, 0);
        a.test(RDX);
        a.jcc(CC_E, end);
        a.imm(IM_ADD, RCX, 1);
        a.jmp(loop);
        a.bind(end);
        a.mov(RDX, RCX);
        a.op(OP_SUB, RDX, RAX);  // the length
        a.leave();
        a.ret();
    }

    // sleep(rcx = ms). The first call asks Windows for a 1 ms timer,
    // so frames are timed closely.
    void sleepFn()
    {
        timer = p.addBss(8);
        int ready = a.label();
        a.bind(rtSleep);
        frameStart(16);
        a.store(RBP, -8, RCX);
        a.load(RAX, GLOBAL, (int)timer);
        a.test(RAX);
        a.jcc(CC_NE, ready);
        a.storeImm(GLOBAL, (int)timer, 1);
        a.movImm(RCX, 1);
        a.callImport("winmm.dll", "timeBeginPeriod");
        a.bind(ready);
        a.load(RCX, RBP, -8);
        a.callImport("KERNEL32.dll", "Sleep");
        a.leave();
        a.ret();
    }

    // key(rcx = key code): rax = 1 if it is down.
    // pressed(rcx): rax = 1 if it is down now but was not last time.
    void keyFns()
    {
        keys = p.addBss(256);
        a.bind(rtKey);
        frameStart(0);
        a.callImport("USER32.dll", "GetAsyncKeyState");
        a.imm(IM_AND, RAX, 0x8000);
        a.setcc(CC_NE);
        a.leave();
        a.ret();

        int done = a.label();
        a.bind(rtPressed);
        frameStart(16);
        a.imm(IM_AND, RCX, 255);
        a.store(RBP, -8, RCX);
        a.call(rtKey);
        a.load(RCX, RBP, -8);
        a.lea(RDX, GLOBAL, (int)keys);
        a.op(OP_ADD, RDX, RCX);      // rdx = this key's 'was down' byte
        a.load8(R8, RDX, 0);
        a.store8(RDX, 0, RAX);
        a.test(R8);
        a.jcc(CC_E, done);
        a.zero(RAX);                 // it was already down
        a.bind(done);
        a.leave();
        a.ret();
    }

    // ---- functions ----

    // Give a local a place in the stack frame.
    int alloc(int bytes)
    {
        frame += bytes;
        return -frame;
    }

    Loc local(int bytes) { return Loc{RBP, alloc(bytes)}; }

    static bool returnsBlock(Fn* f) { return isBlock(f->ret); }

    // ---- choosing registers ----

    std::map<Var*, long> uses;   // how often each variable is used
    std::map<Var*, bool> noReg; // variables that must stay in memory

    static long deeper(long w) { return w < 100000 ? w * 8 : w; }

    void countExpr(Expr* e, long w)
    {
        if (!e) return;
        if (e->kind == E_NAME && e->var) uses[e->var] += w;
        countExpr(e->lhs, w);
        countExpr(e->rhs, w);
        for (Expr* x : e->args) countExpr(x, w);
        if (e->self) countExpr(e->self, w);
    }

    void countBlock(const std::vector<Stmt*>& list, long w)
    {
        for (Stmt* s : list) countStmt(s, w);
    }

    void countStmt(Stmt* s, long w)
    {
        countExpr(s->e, w);
        countExpr(s->e2, w);
        switch (s->kind)
        {
        case S_VAR:
            uses[s->var] += w;
            break;
        case S_WHILE:
            countExpr(s->e, deeper(w));
            countBlock(s->body, deeper(w));
            break;
        case S_FOR:
            if (s->each)
            {
                noReg[s->var] = true;  // for-each loops keep their own slots
                if (s->var2) noReg[s->var2] = true;
            }
            else
            {
                uses[s->var] += 2 * deeper(w);  // add and compare each pass
            }
            countBlock(s->body, deeper(w));
            break;
        case S_MATCH:
            for (Arm& arm : s->arms) countBlock(arm.body, w);
            break;
        default:
            countBlock(s->body, w);
            countBlock(s->els, w);
            break;
        }
    }

    // Give the most used simple variables of f a register each.
    std::vector<int> chooseRegs(Fn* f)
    {
        uses.clear();
        noReg.clear();
        for (Var* p : f->params) uses[p] += 1;
        countBlock(f->body, 1);
        std::vector<std::pair<long, Var*>> order;
        for (auto& [v, n] : uses)
        {
            if (v->global || v->ref || noReg[v] || v->addrTaken || !isScalar(v->type)) continue;
            order.push_back({n, v});
        }
        std::stable_sort(order.begin(), order.end(),
                         [](auto& x, auto& y) { return x.first > y.first; });
        std::vector<int> used;
        xused.clear();
        for (auto& [n, v] : order)
        {
            if (n < 2) break;
            if (isFloat(v->type))
            {
                // Decimals go in xmm8..xmm15, which Windows keeps across
                // calls (and which nothing else here uses).
                if (xused.size() < 8)
                {
                    v->xreg = 8 + (int)xused.size();
                    xused.push_back(v->xreg);
                }
                continue;
            }
            if (used.size() == 5) continue;
            v->reg = VAR_REGS[used.size()];
            used.push_back(v->reg);
        }
        return used;
    }
    std::vector<int> xused;  // the xmm registers the current function uses

    // If e is a decimal variable in an xmm register, say which.
    static bool xregOf(Expr* e, int* x)
    {
        if (e->kind != E_NAME || !e->var || e->var->xreg < 0) return false;
        *x = e->var->xreg;
        return true;
    }

    // Set xmm register x (a decimal variable) to e.
    void assignX(int x, Expr* e)
    {
        if (noFexpr)
        {
            expr(e);
            a.toXmm(x, RAX);
            return;
        }
        fexpr(e, 2);
        a.movx(x, 2);
    }

    void fn(Fn* f)
    {
        a.bind(f->label);
        a.push(RBP);
        a.mov(RBP, RSP);
        size_t frameAt = a.subRsp32();  // size patched below

        // The last argument was pushed last, so it is nearest to rbp.
        int off = returnsBlock(f) ? 24 : 16;
        for (auto it = f->params.rbegin(); it != f->params.rend(); ++it)
        {
            (*it)->addr = off;
            off += 8 * slots((*it)->type);
        }

        frame = 0;
        retSave = 0;

        // Save the registers this function uses, then load parameters
        // that live in registers.
        std::vector<int> regs = chooseRegs(f);
        std::vector<int> xregs = xused;
        std::vector<int> saved, xsaved;
        for (int r : regs)
        {
            saved.push_back(alloc(8));
            a.store(RBP, saved.back(), r);
        }
        for (int x : xregs)
        {
            xsaved.push_back(alloc(16));
            a.saveXmm(x, RBP, xsaved.back());
        }
        for (Var* p : f->params)
        {
            if (p->reg >= 0) a.load(p->reg, RBP, p->addr);
            if (p->xreg >= 0) a.sseMem(0x10, p->xreg, RBP, p->addr);
        }

        // A fn written inline: copy the variables it uses out of its
        // record, which the caller pushed above the arguments.
        int recOff = returnsBlock(f) ? 24 : 16;
        for (Var* p : f->params) recOff += 8 * slots(p->type);
        for (auto& c : f->captures)
        {
            Var* in = c.second;
            Type t = in->type;
            if (in->reg < 0 && in->xreg < 0) in->addr = alloc(8 * slots(t));
        }
        int coff = 8;
        for (auto& c : f->captures)
        {
            Var* in = c.second;
            Type t = in->type;
            a.load(RCX, RBP, recOff);
            loadAt(RCX, coff, t);
            if (in->reg >= 0) a.mov(in->reg, RAX);
            else if (in->xreg >= 0) a.toXmm(in->xreg, RAX);
            else storeAt(RBP, in->addr, t);
            coff += 8 * slots(t);
        }

        // Profiling: note the start tick and become the running function.
        bool timing = profiling && profIndex.count(f);
        int profStart = 0, profChild = 0, profSaved = 0;
        if (timing)
        {
            profStart = alloc(8);
            profChild = alloc(8);
            profSaved = alloc(8);
            a.storeImm(RBP, profChild, 0);
            a.load(RAX, GLOBAL, (int)profCur);
            a.store(RBP, profSaved, RAX);
            a.lea(RAX, RBP, profChild);
            a.store(GLOBAL, (int)profCur, RAX);
            a.memImm(IM_ADD, GLOBAL, profSlot(f, 3), 1);
            a.ticks();
            a.store(RBP, profStart, RAX);
        }

        loops.clear();
        defers.clear();
        retLabel = a.label();

        defers.push_back({});
        for (size_t k = 0; k < f->body.size(); k++)
        {
            Stmt* s = f->body[k];
            // A return at the very end needs no jump.
            if (k + 1 == f->body.size() && s->kind == S_RETURN && !anyDefers())
            {
                if (s->e) expr(s->e);
            }
            else
            {
                stmt(s);
            }
        }
        if (!defers.back().empty() && !leaves(f->body))
        {
            // Run the function's own defers, keeping its result.
            saveResult();
            runDefers(defers.back());
            loadResult();
        }
        defers.pop_back();

        a.bind(retLabel);
        if (returnsBlock(f))
        {
            // Copy the result to where the caller wants it.
            a.load(RCX, RBP, 16);
            copy(RCX, 0, RAX, 0, slots(f->ret));
            a.load(RAX, RBP, 16);
        }
        if (timing)
        {
            // Keep the result while the counters are updated.
            a.push(RAX);
            a.push(RDX);
            a.load(RAX, RBP, profSaved);
            a.store(GLOBAL, (int)profCur, RAX);   // the caller runs again
            profClose(f, profStart, profChild);
            a.pop(RDX);
            a.pop(RAX);
        }
        for (size_t k = 0; k < regs.size(); k++) a.load(regs[k], RBP, saved[k]);
        for (size_t k = 0; k < xregs.size(); k++) a.loadXmm(xregs[k], RBP, xsaved[k]);
        a.leave();
        a.ret();
        a.setFrame(frameAt, frame);
    }

    // If e is a variable in a register, say which.
    static bool regOf(Expr* e, int* r)
    {
        if (e->kind != E_NAME || !e->var || e->var->reg < 0) return false;
        *r = e->var->reg;
        return true;
    }

    // Set a register variable to e.
    void assignReg(int reg, Type t, Expr* e)
    {
        int32_t x;
        int r2;
        if (!noFexpr && isFloat(t) && farith(e) && !hasCall(e->rhs))
        {
            fexpr(e, 2);
            a.fromXmm(reg, 2);
            return;
        }
        if (isImm(e, &x))
        {
            a.movImm(reg, x);
            return;
        }
        // x = x + y and x = x - y change the register in place.
        if (t == TY_INT && e->kind == E_BINARY && (e->op == T_PLUS || e->op == T_MINUS) &&
            regOf(e->lhs, &r2) && r2 == reg)
            {
            bool add = e->op == T_PLUS;
            Loc l;
            if (isImm(e->rhs, &x))
            {
                a.imm(add ? IM_ADD : IM_SUB, reg, x);
                return;
            }
            if (regOf(e->rhs, &r2))
            {
                a.op(add ? OP_ADD : OP_SUB, reg, r2);
                return;
            }
            if (isMem(e->rhs, &l))
            {
                a.opMem(add ? OM_ADD : OM_SUB, reg, l.base, l.d);
                return;
            }
        }
        expr(e);
        a.mov(reg, RAX);
    }

    // ---- defer ----

    bool anyDefers()
    {
        for (auto& d : defers)
            if (!d.empty()) return true;
        return false;
    }

    void saveResult()
    {
        if (!retSave) retSave = alloc(16);
        a.store(RBP, retSave, RAX);
        a.store(RBP, retSave + 8, RDX);
    }

    void loadResult()
    {
        a.load(RAX, RBP, retSave);
        a.load(RDX, RBP, retSave + 8);
    }

    // Deferred statements run last first.
    void runDefers(const std::vector<Stmt*>& list)
    {
        for (auto it = list.rbegin(); it != list.rend(); ++it) block((*it)->body);
    }

    // Run the defers of every open block from the innermost down to
    // block number 'depth'.
    void unwind(size_t depth)
    {
        for (size_t k = defers.size(); k > depth; k--)
        {
            std::vector<Stmt*> list = defers[k - 1];  // a copy: block() changes defers
            runDefers(list);
        }
    }

    // ---- memory layout ----

    // Copy n 8-byte slots from [src + so] to [dst + d].
    // Uses r11, or rsi, rdi and rcx for long copies.
    void copy(int dst, int d, int src, int so, int n)
    {
        if (n <= 6)
        {
            for (int k = 0; k < n; k++)
            {
                a.load(R11, src, so + 8 * k);
                a.store(dst, d + 8 * k, R11);
            }
            return;
        }
        a.lea(RDI, dst, d);
        a.lea(RSI, src, so);
        a.movImm(RCX, n);
        a.repMovsq();
    }

    // Load a value of type t from [base + off] into rax (and rdx).
    // For a struct or array, rax gets its address.
    void loadAt(int base, int off, Type t)
    {
        if (isBlock(t))
        {
            a.lea(RAX, base, off);
        }
        else if (t->kind == K_STR)
        {
            a.load(RDX, base, off + 8);
            a.load(RAX, base, off);
        }
        else
        {
            a.load(RAX, base, off);
        }
    }

    // Store the value in rax (and rdx) to [base + off].
    void storeAt(int base, int off, Type t)
    {
        if (isBlock(t))
        {
            copy(base, off, RAX, 0, slots(t));
        }
        else
        {
            a.store(base, off, RAX);
            if (t->kind == K_STR) a.store(base, off + 8, RDX);
        }
    }

    // A list item: like loadAt and storeAt, but 1-byte items for
    // bool, u8 and i8 (see packed).
    void loadItem(int base, int off, Type t)
    {
        if (t == TY_F32)
        {
            a.loadC(base, off, CK_F32);
            return;
        }
        if (!packed(t))
        {
            loadAt(base, off, t);
            return;
        }
        a.load8(RAX, base, off);
        if (!t->unsig && t->kind == K_INT) a.extend(8, false);  // i8: keep the sign
    }

    void storeItem(int base, int off, Type t)
    {
        if (t == TY_F32) a.storeC(base, off, CK_F32);
        else if (packed(t)) a.store8(base, off, RAX);
        else storeAt(base, off, t);
    }

    // rax = the address of the item a for loop is on. For a list it is
    // worked out again from the list and the index, as the list may have
    // grown (and moved its items) since the last time.
    void refAddr(Var* v)
    {
        if (!v->listAt)
        {
            a.load(RAX, RBP, v->addr);
            return;
        }
        a.load(RAX, RBP, v->listIdx);
        if (v->itemBytes != 1) a.imulImm(RAX, RAX, v->itemBytes);
        a.load(R11, RBP, v->listAt);
        a.opMem(OM_ADD, RAX, R11, 0);
    }

    // Is this place a packed list item (or the item a for loop is on)?
    static bool packedPlace(Expr* e)
    {
        if (!narrow(e->type)) return false;
        if (e->kind == E_INDEX) return e->lhs->type->kind == K_LIST;
        if (e->kind == E_DEREF) return true;
        if (e->kind == E_MAPAT) return true;
        if (e->kind == E_NAME) return e->var && e->var->ref && e->var->packed;
        return false;
    }

    // Does a value of this type start as something other than zeros?
    static bool needsInit(Type t)
    {
        if (t->kind == K_LIST) return true;
        if (t->kind == K_ARRAY) return needsInit(t->elem);
        if (t->kind != K_STRUCT) return false;
        for (Field* f : t->st->fields)
        {
            if (needsInit(f->type)) return true;
            if (f->hasDef && (f->num != 0 || !f->text.empty() || !f->subs.empty())) return true;
        }
        return false;
    }

    // In init code, base RCX means "the address on top of the stack":
    // it is loaded into rcx right before each use.
    int atBase(int base)
    {
        if (base == RCX) a.load(RCX, RSP, 0);
        return base;
    }

    void storeConst(int base, int d, int64_t v)
    {
        if (v >= INT32_MIN && v <= INT32_MAX)
        {
            a.storeImm(atBase(base), d, (int32_t)v);
        }
        else
        {
            a.movImm(RAX, v);
            a.store(atBase(base), d, RAX);
        }
    }

    // Fill n slots at [base + d] with zeros.
    void zeroFill(int base, int d, int n)
    {
        if (n <= 6)
        {
            for (int k = 0; k < n; k++) a.storeImm(atBase(base), d + 8 * k, 0);
            return;
        }
        a.lea(RDI, atBase(base), d);
        a.movImm(RCX, n);
        a.zero(RAX);
        a.repStosq();
    }

    // Write the starting value of a t (zeros, defaults, empty lists)
    // at [base + d].
    void initValue(Type t, int base, int d)
    {
        switch (t->kind)
        {
        case K_STRUCT:
            if (t->st->cLayout)
            {
                // An extern struct: zeros, then the defaults at C sizes.
                zeroFill(base, d, slots(t));
                for (Field* f : t->st->fields)
                {
                    if (!f->ck)
                    {
                        if (needsInit(f->type)) initValue(f->type, base, d + f->off);
                    }
                    else if (f->hasDef && f->num != 0)
                    {
                        a.movImm(RAX, f->num);
                        a.storeC(atBase(base), d + f->off, f->ck);
                    }
                }
                break;
            }
            for (Field* f : t->st->fields) initField(f, base, d + f->off);
            break;
        case K_ARRAY:
        {
            Type el = t->elem;
            if (!needsInit(el))
            {
                zeroFill(base, d, slots(t));
                break;
            }
            // Loop over the elements with their address on the stack.
            int loop = a.label();
            a.lea(RAX, atBase(base), d);
            a.pushImm((int32_t)t->count);
            a.push(RAX);
            a.bind(loop);
            initValue(el, RCX, 0);
            a.memImm(IM_ADD, RSP, 0, 8 * slots(el));
            a.memImm(IM_SUB, RSP, 8, 1);
            a.jcc(CC_NE, loop);
            a.imm(IM_ADD, RSP, 16);
            break;
        }
        case K_LIST:
            a.call(rtListNew);
            usedLists = true;
            a.store(atBase(base), d, RAX);
            break;
        default:
            zeroFill(base, d, slots(t));
            break;
        }
    }

    // Give a field its default value.
    void initField(Field* f, int base, int d)
    {
        Type t = f->type;
        if (t->kind == K_STR && f->hasDef && !f->text.empty())
        {
            a.leaData(RAX, str(f->text));
            a.store(atBase(base), d, RAX);
            a.storeImm(atBase(base), d + 8, (int32_t)f->text.size());
        }
        else if (isScalar(t) && t->kind != K_LIST)
        {
            storeConst(base, d, f->hasDef ? f->num : 0);
        }
        else
        {
            initValue(t, base, d);
            for (Field::Sub& s : f->subs) initField(&s.value, base, d + s.off);
        }
    }

    // If e lives at a fixed place (a local or global variable, a field
    // of one, or an array element with a fixed index), say where.
    static bool locOf(Expr* e, Loc* l)
    {
        // self.x where self is a pointer held in a register: [reg + x]
        if (e->kind == E_FIELD && e->lhs->kind == E_NAME && e->lhs->var &&
            e->lhs->var->reg >= 0 && e->lhs->var->sure && e->lhs->type->kind == K_PTR)
        {
            *l = Loc{e->lhs->var->reg, e->field->off};
            return true;
        }
        if (e->kind == E_NAME && e->var && !e->var->ref && e->var->reg < 0 && e->var->xreg < 0)
        {
            *l = Loc{e->var->global ? GLOBAL : RBP, e->var->addr};
            return true;
        }
        if (e->kind == E_FIELD && e->lhs->type->kind != K_PTR && locOf(e->lhs, l))
        {
            l->d += e->field->off;
            return true;
        }
        int32_t i;
        if (e->kind == E_INDEX && e->lhs->type->kind == K_ARRAY && isImm(e->rhs, &i) &&
            i >= 0 && i < e->lhs->type->count && locOf(e->lhs, l))
        {
            l->d += i * 8 * slots(e->type);
            return true;
        }
        return false;
    }

    // rax = the address of e: a variable, a field, or a list or array
    // element. May use rcx, rdx and the stack.
    void addrOf(Expr* e)
    {
        Loc l;
        if (locOf(e, &l))
        {
            a.lea(RAX, l.base, l.d);
            return;
        }
        switch (e->kind)
        {
        case E_NAME:  // for x in list: x holds the element's address
            refAddr(e->var);
            break;
        case E_FIELD:
            if (e->lhs->type->kind == K_PTR) ptrValue(e->lhs);
            else addrOf(e->lhs);
            if (e->field->off) a.lea(RAX, RAX, e->field->off);
            break;
        case E_INDEX:
            indexAddr(e);
            break;
        case E_DEREF:
            ptrValue(e->lhs);
            break;
        case E_MAPAT:
            mapAt(e);
            break;
        default:
            expr(e);  // a struct or array value: rax is its address
            break;
        }
    }

    // rax = list number k (MAP_KEYS, ...) of the map m.
    void mapList(Expr* m, int k)
    {
        addrOf(m);
        a.load(RAX, RAX, 8 * k);
    }

    // m[k]: rax = the address of the value. Reading a missing key gives
    // the address of a zero value; writing (e->num 1) adds the entry.
    void mapAt(Expr* e)
    {
        Type vt = e->type;
        int n = slots(vt), esz = itemSize(vt);
        callFn(e->fn, nullptr, e->args);  // rax = the entry's index, or -1
        Loc idx = local(8);
        a.store(RBP, idx.d, RAX);
        int have = a.label(), done = a.label();
        if (e->num == 0)
        {
            a.test(RAX);
            a.jcc(CC_NS, have);
            Loc z = local(8 * n);
            initValue(vt, RBP, z.d);
            a.lea(RAX, RBP, z.d);
            a.jmp(done);
        }
        else
        {
            // A new key was added at the end of the keys: add its value.
            usedLists = true;
            mapList(e->lhs, MAP_VALS);
            a.mov(RCX, RAX);
            a.load(RAX, RBP, idx.d);
            a.opMem(OM_CMP, RAX, RCX, 8);
            a.jcc(CC_L, have);
            a.movImm(RDX, esz);
            a.call(rtListAdd);  // rax = the new value's place
            if (packed(vt))
            {
                a.zero(RCX);
                a.store8(RAX, 0, RCX);
            }
            else if (vt == TY_F32)
            {
                a.mov(RCX, RAX);
                a.zero(RAX);
                a.storeC(RCX, 0, CK_U32);  // 4 bytes of zero
                a.mov(RAX, RCX);
            }
            else if (!needsInit(vt))
            {
                for (int k = 0; k < n; k++) a.storeImm(RAX, 8 * k, 0);
            }
            else
            {
                Loc at = local(8), z = local(esz);
                a.store(RBP, at.d, RAX);
                initValue(vt, RBP, z.d);
                a.load(RCX, RBP, at.d);
                for (int k = 0; k < n; k++)
                {
                    a.load(RAX, RBP, z.d + 8 * k);
                    a.store(RCX, 8 * k, RAX);
                }
            }
        }
        a.bind(have);
        mapList(e->lhs, MAP_VALS);
        a.load(RCX, RAX, 0);  // the values' data
        a.load(RAX, RBP, idx.d);
        if (esz != 1) a.imulImm(RAX, RAX, esz);
        a.op(OP_ADD, RAX, RCX);
        a.bind(done);
    }

    // rax = the address of element e->rhs of list or array e->lhs,
    // after checking the index.
    void indexAddr(Expr* e)
    {
        Type bt = e->lhs->type;
        int esz = bt->kind == K_LIST ? itemSize(e->type) : 8 * slots(e->type);
        int32_t iv;
        int ir;
        bool imm = isImm(e->rhs, &iv);
        bool inReg = regOf(e->rhs, &ir);
        // A list in a register or a plain variable can be read after the
        // index without disturbing rcx.
        Loc ll;
        int lr;
        bool plain = bt->kind == K_LIST && (regOf(e->lhs, &lr) || locOf(e->lhs, &ll));
        if (!imm && !inReg)
        {
            expr(e->rhs);
            if (plain) a.mov(RCX, RAX);
            else a.push(RAX);
        }
        if (bt->kind == K_ARRAY) addrOf(e->lhs);
        else expr(e->lhs);
        if (imm) a.movImm(RCX, iv);
        else if (inReg) a.mov(RCX, ir);
        else if (!plain) a.pop(RCX);
        if (bt->kind == K_LIST)
        {
            a.load(RDX, RAX, 8);
            a.load(RAX, RAX, 0);
        }
        else
        {
            a.movImm(RDX, bt->count);
        }
        int ok = a.label();
        a.op(OP_CMP, RCX, RDX);
        a.jcc(CC_B, ok);  // unsigned: also catches negative indexes
        a.mov(R8, RDX);
        a.mov(RDX, RCX);
        panic(PANIC_INDEX, e->pos);
        a.bind(ok);
        if (esz != 1) a.imulImm(RCX, RCX, esz);
        a.op(OP_ADD, RAX, RCX);
    }

    // s[i]: rax = the byte at index i of a string, after a check.
    void textAt(Expr* e)
    {
        int32_t iv;
        int ir;
        bool imm = isImm(e->rhs, &iv);
        bool inReg = regOf(e->rhs, &ir);
        if (!imm && !inReg)
        {
            expr(e->rhs);
            a.push(RAX);
        }
        expr(e->lhs);  // rax = text, rdx = length
        if (imm) a.movImm(RCX, iv);
        else if (inReg) a.mov(RCX, ir);
        else a.pop(RCX);
        int ok = a.label();
        a.op(OP_CMP, RCX, RDX);
        a.jcc(CC_B, ok);
        a.mov(R8, RDX);
        a.mov(RDX, RCX);
        panic(PANIC_TEXT, e->pos);
        a.bind(ok);
        a.op(OP_ADD, RAX, RCX);
        a.load8(RAX, RAX, 0);
    }

    // Set the value at l to e.
    void setAt(Loc l, Type t, Expr* e)
    {
        int32_t x;
        if (isScalar(t) && t->kind != K_LIST && isImm(e, &x))
        {
            a.storeImm(l.base, l.d, x);
            return;
        }
        if (isFloat(t) && !noFexpr)
        {
            fexpr(e, 2);
            a.sseMem(0x11, 2, l.base, l.d);  // movsd [place], xmm2
            return;
        }
        // x = x + 1 and x = x - 1 change the value in place.
        Loc l2;
        if (t == TY_INT && e->kind == E_BINARY && (e->op == T_PLUS || e->op == T_MINUS) &&
            locOf(e->lhs, &l2) && l2 == l && isImm(e->rhs, &x))
            {
            a.memImm(e->op == T_PLUS ? IM_ADD : IM_SUB, l.base, l.d, x);
            return;
        }
        expr(e);
        storeAt(l.base, l.d, t);
    }

    // ---- simple operands ----

    // A number that fits right inside an instruction.
    static bool isImm(Expr* e, int32_t* v = nullptr)
    {
        int64_t x;
        if (e->kind == E_INT || e->kind == E_BOOL || e->kind == E_ENUMVAL)
        {
            x = e->num;
        }
        else if (e->kind == E_NAME && e->con && e->con->type != TY_STR)
        {
            x = e->con->num;
        }
        else if (e->kind == E_UNARY && e->op == T_MINUS && e->lhs->kind == E_INT)
        {
            x = -e->lhs->num;
        }
        else
        {
            return false;
        }
        if (x < INT32_MIN || x > INT32_MAX) return false;
        if (v) *v = (int32_t)x;
        return true;
    }

    // A one-register value at a fixed place.
    static bool isMem(Expr* e, Loc* l)
    {
        return isScalar(e->type) && !cField(e) && locOf(e, l);
    }

    // A field of an extern struct with a C type (u8, f32, ...): it must
    // be read and written with its own size.
    static bool cField(Expr* e)
    {
        return e->kind == E_FIELD && e->field && e->field->ck != CK_NONE;
    }

    static bool hasCall(Expr* e)
    {
        if (!e) return false;
        if (e->kind == E_CALL || e->kind == E_LIST || e->kind == E_INTERP || e->kind == E_MAPAT) return true;
        if (hasCall(e->lhs) || hasCall(e->rhs)) return true;
        for (Expr* x : e->args)
            if (hasCall(x)) return true;
        return false;
    }

    enum { IN_REG, IN_IMM, IN_MEM };

    // Where the right side of a binary operator is: in rcx, in the
    // instruction, or in memory.
    struct Operand
    {
        int kind = IN_REG;
        int r = RCX;  // IN_REG: which register
        int32_t v = 0;
        Loc l;
    };

    // Put l in rax and get r ready as an operand.
    Operand operands(Expr* l, Expr* r)
    {
        Operand o;
        Loc tmp;
        int rr;
        if (isImm(r, &o.v))
        {
            expr(l);
            o.kind = IN_IMM;
        }
        else if (regOf(r, &o.r))
        {
            expr(l);  // a register variable cannot change while l runs
            o.kind = IN_REG;
        }
        else if (isMem(r, &o.l))
        {
            expr(l);
            o.kind = IN_MEM;
        }
        else if ((isImm(l) || isMem(l, &tmp) || regOf(l, &rr)) && !hasCall(r))
        {
            // l is a number or a variable and r calls nothing that
            // could change it, so r can go first.
            expr(r);
            a.mov(RCX, RAX);
            expr(l);
        }
        else
        {
            expr(l);
            a.push(RAX);
            expr(r);
            a.mov(RCX, RAX);
            a.pop(RAX);
        }
        return o;
    }

    void loadOperand(int r, Operand o)
    {
        if (o.kind == IN_REG && r != o.r) a.mov(r, o.r);
        if (o.kind == IN_IMM) a.movImm(r, o.v);
        if (o.kind == IN_MEM) a.load(r, o.l.base, o.l.d);
    }

    // rax = rax <op> operand, or set flags for a comparison.
    // t: the type of both sides.
    // ---- decimals in xmm registers ----
    //
    // fexpr works out a decimal straight into xmm2..xmm7, taking numbers
    // and variables from memory or constants, so a + b * c does not go
    // through rax at each step. The rest of the code generator only uses
    // xmm0 and xmm1, so values in xmm2 and up stay safe, except across a
    // call: a value is only kept in a register while what follows calls
    // nothing.

    std::map<int64_t, size_t> fconsts;

    size_t fconst(int64_t bits)
    {
        auto it = fconsts.find(bits);
        if (it != fconsts.end()) return it->second;
        size_t at = p.addData(std::string((const char*)&bits, 8));
        fconsts[bits] = at;
        return at;
    }

    static u8 sseOp(Tok op)
    {
        switch (op)
        {
        case T_PLUS: return 0x58;
        case T_STAR: return 0x59;
        case T_MINUS: return 0x5C;
        default: return 0x5E;  // T_SLASH
        }
    }

    static bool farith(Expr* e)
    {
        return e->kind == E_BINARY && isFloat(e->type) &&
               (e->op == T_PLUS || e->op == T_MINUS || e->op == T_STAR || e->op == T_SLASH);
    }

    void fexpr(Expr* e, int x)
    {
        Loc l;
        int r;
        if (e->kind == E_FLOAT)
        {
            a.sseData(0x10, x, fconst(e->num));
        }
        else if (regOf(e, &r))
        {
            a.toXmm(x, r);
        }
        else if (xregOf(e, &r))
        {
            a.movx(x, r);
        }
        else if (isMem(e, &l))
        {
            a.sseMem(0x10, x, l.base, l.d);
        }
        else if (f64Item(e))
        {
            itemAddr(e, x);
            a.sseMem(0x10, x, RAX, 0);
        }
        else if (farith(e) && x < 7 && !hasCall(e->rhs))
        {
            fexpr(e->lhs, x);
            Expr* y = e->rhs;
            u8 op = sseOp(e->op);
            if (y->kind == E_FLOAT) a.sseData(op, x, fconst(y->num));
            else if (xregOf(y, &r)) a.sd(op, x, r);
            else if (isMem(y, &l)) a.sseMem(op, x, l.base, l.d);
            else if (f64Item(y))
            {
                itemAddr(y, x + 1);
                a.sseMem(op, x, RAX, 0);
            }
            else
            {
                fexpr(y, x + 1);
                a.sd(op, x, x + 1);
            }
            if (e->type == TY_F32) a.roundF32(x);
        }
        else if (e->kind == E_UNARY && e->op == T_MINUS && isFloat(e->type))
        {
            fexpr(e->lhs, x);
            a.fromXmm(RAX, x);
            a.bitOp(7, RAX, 63);  // flip the sign bit
            a.toXmm(x, RAX);
        }
        else
        {
            // While xmm2..xmm(x-1) hold values, the rest is worked out the
            // plain way (xmm0 and xmm1 only).
            bool old = noFexpr;
            if (x > 2) noFexpr = true;
            expr(e);
            noFexpr = old;
            a.toXmm(x, RAX);
        }
    }
    bool noFexpr = false;

    // list[i] of a []f64: read straight into an xmm register.
    static bool f64Item(Expr* e)
    {
        return e->kind == E_INDEX && e->lhs->type->kind == K_LIST && e->type == TY_F64 && !hasCall(e->rhs) &&
               !hasCall(e->lhs);
    }

    // rax = the address of the list item e, while xmm2..xmm(x-1) hold
    // values (so the index is worked out the plain way).
    void itemAddr(Expr* e, int x)
    {
        bool old = noFexpr;
        if (x > 2) noFexpr = true;
        indexAddr(e);
        noFexpr = old;
    }

    // Compare two decimals for a jump or setcc, as apply() does: a < b is
    // tested as b > a, so a NaN makes it false.
    void fcompare(Expr* e)
    {
        fexpr(e->lhs, 2);
        fexpr(e->rhs, 3);
        if (e->op == T_LT || e->op == T_LE) a.ucomisd(3, 2);
        else a.ucomisd(2, 3);
    }

    // Cut rax to the size of a small int type (nothing for int).
    void cut(Type t)
    {
        if (isSmall(t)) a.extend(t->bits, t->unsig);
    }

    void apply(Tok op, Operand o, Pos pos, Type t)
    {
        applyOp(op, o, pos, t);
        if (isCompare(op)) return;
        if (t == TY_F32)
        {
            a.toXmm(0, RAX);
            a.roundF32(0);
            a.fromXmm(RAX, 0);
        }
        else if (isSmall(t) && op != T_AMP && op != T_PIPE && op != T_TILDE && op != T_SHR)
        {
            cut(t);  // & | ~ >> of two values in range stay in range
        }
    }

    void applyOp(Tok op, Operand o, Pos pos, Type t)
    {
        if (isFloat(t))
        {
            a.toXmm(0, RAX);
            if (o.kind == IN_REG)
            {
                a.toXmm(1, o.r);
            }
            else if (o.kind == IN_MEM)
            {
                a.movsdLoad(1, o.l.base, o.l.d);
            }
            else
            {
                loadOperand(RCX, o);
                a.toXmm(1, RCX);
            }
            switch (op)
            {
            case T_PLUS: a.sd(0x58, 0, 1); break;
            case T_MINUS: a.sd(0x5C, 0, 1); break;
            case T_STAR: a.sd(0x59, 0, 1); break;
            case T_SLASH: a.sd(0x5E, 0, 1); break;
            // a < b is tested as b > a, so a NaN makes it false.
            case T_LT: case T_LE: a.ucomisd(1, 0); return;
            default: a.ucomisd(0, 1); return;
            }
            a.fromXmm(RAX, 0);
            return;
        }
        switch (op)
        {
        case T_PLUS:
        case T_MINUS:
        case T_EQ: case T_NE: case T_LT: case T_LE: case T_GT: case T_GE:
        {
            bool add = op == T_PLUS, sub = op == T_MINUS;
            if (o.kind == IN_IMM) a.imm(add ? IM_ADD : sub ? IM_SUB : IM_CMP, RAX, o.v);
            else if (o.kind == IN_MEM) a.opMem(add ? OM_ADD : sub ? OM_SUB : OM_CMP, RAX, o.l.base, o.l.d);
            else a.op(add ? OP_ADD : sub ? OP_SUB : OP_CMP, RAX, o.r);
            break;
        }
        case T_STAR:
            if (o.kind == IN_IMM) a.imulImm(RAX, RAX, o.v);
            else if (o.kind == IN_MEM) a.imulMem(RAX, o.l.base, o.l.d);
            else a.imul(RAX, o.r);
            break;
        case T_SLASH:
        case T_PERCENT:
        {
            loadOperand(RCX, o);
            if (o.kind != IN_IMM || o.v == 0)
            {
                int ok = a.label();
                a.test(RCX);
                a.jcc(CC_NE, ok);
                panic(PANIC_DIV, pos);
                a.bind(ok);
            }
            // x / -1 is -x and x % -1 is 0, worked out by hand: idiv would
            // stop the program for the smallest int, whose -x does not fit.
            int done = a.label();
            if (o.kind != IN_IMM || o.v == -1)
            {
                int div = a.label();
                a.imm(IM_CMP, RCX, -1);
                a.jcc(CC_NE, div);
                if (op == T_SLASH) a.f7(3, RAX);  // neg rax
                else a.zero(RAX);
                a.jmp(done);
                a.bind(div);
            }
            a.cqo();
            a.f7(7, RCX);  // idiv rcx
            if (op == T_PERCENT) a.mov(RAX, RDX);
            a.bind(done);
            break;
        }
        case T_AMP: case T_PIPE: case T_TILDE:
        {
            int im = op == T_AMP ? IM_AND : op == T_PIPE ? IM_OR : IM_XOR;
            int om = op == T_AMP ? OM_AND : op == T_PIPE ? OM_OR : OM_XOR;
            int rr = op == T_AMP ? OP_AND : op == T_PIPE ? OP_OR : OP_XOR;
            if (o.kind == IN_IMM) a.imm(im, RAX, o.v);
            else if (o.kind == IN_MEM) a.opMem(om, RAX, o.l.base, o.l.d);
            else a.op(rr, RAX, o.r);
            break;
        }
        case T_SHL: case T_SHR:
        {
            // Only the low 6 bits of the count are used, as x86 does.
            int digit = op == T_SHL ? 4 : 7;  // shl, sar
            if (o.kind == IN_IMM)
            {
                a.shiftImm(digit, RAX, o.v);
            }
            else
            {
                loadOperand(RCX, o);
                a.shiftCl(digit, RAX);
            }
            break;
        }
        default:
            break;
        }
    }

    static int condCode(Tok op)
    {
        switch (op)
        {
        case T_EQ: return CC_E;
        case T_NE: return CC_NE;
        case T_LT: return CC_L;
        case T_LE: return CC_LE;
        case T_GT: return CC_G;
        default: return CC_GE;
        }
    }

    // A comparison of a register variable with a number, a register or
    // memory: compare in place, without copying to rax first.
    bool cmpReg(Expr* e)
    {
        int rl, rr;
        int32_t x;
        Loc l;
        if (!regOf(e->lhs, &rl)) return false;
        if (isImm(e->rhs, &x)) a.imm(IM_CMP, rl, x);
        else if (regOf(e->rhs, &rr)) a.op(OP_CMP, rl, rr);
        else if (isMem(e->rhs, &l)) a.opMem(OM_CMP, rl, l.base, l.d);
        else return false;
        return true;
    }

    // Condition codes after ucomisd, as apply() arranges it.
    static int f64Code(Tok op)
    {
        switch (op)
        {
        case T_EQ: return CC_E;
        case T_NE: return CC_NE;
        case T_LT: case T_GT: return CC_A;
        default: return CC_AE;
        }
    }

    static bool isCompare(Tok op)
    {
        return op == T_EQ || op == T_NE || op == T_LT || op == T_LE ||
               op == T_GT || op == T_GE;
    }

    // Jump to 'to' if e is 'when'. Comparisons, && and || become
    // direct jumps instead of building a bool first.
    void condJump(Expr* e, bool when, int to)
    {
        if (e->kind == E_UNARY && e->op == T_NOT)
        {
            condJump(e->lhs, !when, to);
            return;
        }
        if (e->kind == E_BINARY && (e->op == T_AND || e->op == T_OR))
        {
            bool isAnd = e->op == T_AND;
            if (isAnd != when)
            {
                // (a && b) is false, or (a || b) is true, if either side is.
                condJump(e->lhs, when, to);
                condJump(e->rhs, when, to);
            }
            else
            {
                // Both sides are needed to decide.
                int skip = a.label();
                condJump(e->lhs, !when, skip);
                condJump(e->rhs, when, to);
                a.bind(skip);
            }
            return;
        }
        if (e->kind == E_BINARY && isCompare(e->op) && e->lhs->type == TY_STR)
        {
            expr(e);  // 1 or 0
            a.test(RAX);
            a.jcc(when ? CC_NE : CC_E, to);
            return;
        }
        if (e->kind == E_BINARY && isCompare(e->op))
        {
            Type t = e->lhs->type;
            if (!isFloat(t) && cmpReg(e))
            {
                int cc = condCode(e->op);
                a.jcc(when ? cc : cc ^ 1, to);
                return;
            }
            if (!noFexpr && isFloat(t) && !hasCall(e->rhs)) fcompare(e);
            else apply(e->op, operands(e->lhs, e->rhs), e->pos, t);
            if (!isFloat(t))
            {
                int cc = condCode(e->op);
                a.jcc(when ? cc : cc ^ 1, to);
                return;
            }
            // f64: a NaN sets the parity flag and equals nothing.
            bool jumpIfEqual = (e->op == T_EQ) == when;
            if (e->op == T_EQ || e->op == T_NE)
            {
                if (jumpIfEqual)
                {
                    int skip = a.label();
                    a.jcc(CC_P, skip);
                    a.jcc(CC_E, to);
                    a.bind(skip);
                }
                else
                {
                    a.jcc(CC_P, to);
                    a.jcc(CC_NE, to);
                }
                return;
            }
            int cc = f64Code(e->op);
            a.jcc(when ? cc : cc ^ 1, to);
            return;
        }
        int32_t v;
        if (isImm(e, &v))
        {
            if ((v != 0) == when) a.jmp(to);
            return;
        }
        expr(e);
        a.test(RAX);
        a.jcc(when ? CC_NE : CC_E, to);
    }

    // ---- statements ----

    // A block opens a scope for defers, which run when it ends.
    void block(const std::vector<Stmt*>& list)
    {
        defers.push_back({});
        for (Stmt* s : list) stmt(s);
        if (!leaves(list) && !defers.back().empty())
        {
            // A value the block ends with must outlive its defers.
            bool keep = list.back()->tail;
            std::vector<Stmt*> mine = defers.back();
            if (keep) saveResult();
            runDefers(mine);
            if (keep) loadResult();
        }
        defers.pop_back();
    }

    // True if a block always leaves by return, break or continue.
    static bool leaves(const std::vector<Stmt*>& list)
    {
        if (list.empty()) return false;
        StmtKind k = list.back()->kind;
        return k == S_RETURN || k == S_BREAK || k == S_CONTINUE;
    }

    void stmt(Stmt* s)
    {
        switch (s->kind)
        {
        case S_EXPR:
            expr(s->e);  // a tail value is left in rax for the return
            break;
        case S_VAR:
        {
            Var* v = s->var;
            if (v->xreg >= 0)
            {
                if (s->e) assignX(v->xreg, s->e);
                else
                {
                    a.zero(RAX);
                    a.toXmm(v->xreg, RAX);
                }
                break;
            }
            if (v->reg >= 0)
            {
                if (s->e)
                {
                    assignReg(v->reg, v->type, s->e);
                }
                else if (v->type->kind == K_LIST)
                {
                    usedLists = true;
                    a.call(rtListNew);  // a list starts empty, not as zero
                    a.mov(v->reg, RAX);
                }
                else
                {
                    a.zero(v->reg);
                }
                break;
            }
            v->addr = alloc(8 * slots(v->type));
            if (s->e) setAt(Loc{RBP, v->addr}, v->type, s->e);
            else initValue(v->type, RBP, v->addr);
            break;
        }
        case S_ASSIGN:
            assign(s->e2, s->e);
            break;
        case S_IF:
        {
            int other = a.label();
            condJump(s->e, false, other);
            block(s->body);
            if (s->els.empty())
            {
                a.bind(other);
                break;
            }
            int end = a.label();
            if (!leaves(s->body)) a.jmp(end);
            a.bind(other);
            block(s->els);
            a.bind(end);
            break;
        }
        case S_WHILE:
        {
            // The test is at the bottom, so each pass takes one jump.
            int top = a.label(), test = a.label(), end = a.label();
            a.jmp(test);
            a.bind(top);
            loops.push_back({test, end, defers.size(), s->label});
            block(s->body);
            loops.pop_back();
            a.bind(test);
            condJump(s->e, true, top);
            a.bind(end);
            break;
        }
        case S_FOR:
            if (s->each) forEach(s);
            else forRange(s);
            break;
        case S_MATCH:
            match(s);
            break;
        case S_DEFER:
            defers.back().push_back(s);
            break;
        case S_RETURN:
            if (s->e) expr(s->e);
            if (anyDefers())
            {
                saveResult();
                unwind(0);
                loadResult();
            }
            a.jmp(retLabel);
            break;
        case S_BREAK:
        case S_CONTINUE:
        {
            // break name: the loop with that label, else the innermost.
            Loop l = loops.back();
            for (Loop& x : loops)
                if (!s->label.empty() && x.label == s->label) l = x;
            unwind(l.depth);
            a.jmp(s->kind == S_BREAK ? l.brk : l.cont);
            break;
        }
        }
    }

    void assign(Expr* target, Expr* value)
    {
        int r;
        if (regOf(target, &r))
        {
            assignReg(r, target->type, value);
            return;
        }
        if (xregOf(target, &r))
        {
            assignX(r, value);
            return;
        }
        if (cField(target))
        {
            int ck = target->field->ck;
            Loc l;
            if (locOf(target, &l))
            {
                expr(value);
                a.storeC(l.base, l.d, ck);
                return;
            }
            expr(value);
            Loc keep = local(8);
            a.store(RBP, keep.d, RAX);
            addrOf(target);
            a.mov(RCX, RAX);
            a.load(RAX, RBP, keep.d);
            a.storeC(RCX, 0, ck);
            return;
        }
        Loc l;
        if (locOf(target, &l))
        {
            setAt(l, target->type, value);
            return;
        }
        // list[i] += v (and -= *= /=) of a []f64: find the item once.
        if (f64Item(target) && farith(value) && value->lhs == target && !hasCall(value->rhs))
        {
            // r10 keeps the item's place: only the run time's number
            // printing uses it, and v has no calls.
            indexAddr(target);
            a.mov(R10, RAX);
            fexpr(value->rhs, 2);
            a.sseMem(0x10, 3, R10, 0);
            a.sd(sseOp(value->op), 3, 2);
            a.sseMem(0x11, 3, R10, 0);  // movsd [r10], xmm3
            return;
        }
        // Work out the value, keep it, then find where it goes.
        Type t = target->type;
        int32_t x;
        bool imm = isScalar(t) && t->kind != K_LIST && t != TY_F32 && isImm(value, &x);
        Loc keep;
        if (!imm)
        {
            expr(value);
            keep = local(16);
            a.store(RBP, keep.d, RAX);
            if (t->kind == K_STR) a.store(RBP, keep.d + 8, RDX);
        }
        addrOf(target);
        bool pk = packedPlace(target);
        if (imm && pk)
        {
            a.movImm(RCX, x);
            a.store8(RAX, 0, RCX);
            return;
        }
        if (imm)
        {
            a.storeImm(RAX, 0, x);
            return;
        }
        a.mov(RCX, RAX);
        a.load(RAX, RBP, keep.d);
        if (t->kind == K_STR) a.load(RDX, RBP, keep.d + 8);
        if (pk) storeItem(RCX, 0, t);
        else storeAt(RCX, 0, t);
    }

    void forRange(Stmt* s)
    {
        // The end of the range is worked out once, before the loop.
        Var* v = s->var;
        int reg = v->reg;
        if (reg < 0) v->addr = alloc(8);
        int32_t hi = 0;
        bool hiImm = isImm(s->e2, &hi);
        int endAt = hiImm ? 0 : alloc(8);
        if (reg >= 0) assignReg(reg, TY_INT, s->e);
        else setAt(Loc{RBP, v->addr}, TY_INT, s->e);
        if (!hiImm)
        {
            expr(s->e2);
            a.store(RBP, endAt, RAX);
        }

        int top = a.label(), next = a.label(), test = a.label(), done = a.label();
        a.jmp(test);
        a.bind(top);
        loops.push_back({next, done, defers.size(), s->label});
        block(s->body);
        loops.pop_back();
        a.bind(next);
        if (reg >= 0) a.imm(IM_ADD, reg, 1);
        else a.memImm(IM_ADD, RBP, v->addr, 1);
        a.bind(test);
        int i = reg;
        if (reg < 0)
        {
            a.load(RAX, RBP, v->addr);
            i = RAX;
        }
        if (hiImm) a.imm(IM_CMP, i, hi);
        else a.opMem(OM_CMP, i, RBP, endAt);
        a.jcc(s->incl ? CC_LE : CC_L, top);
        a.bind(done);
    }

    // for x, i in list: x holds the element's address, found again on
    // each pass, so the list can grow inside the loop.
    void forEach(Stmt* s)
    {
        Type ct = s->e->type;
        bool list = ct->kind == K_LIST;
        int esz = list ? itemSize(ct->elem) : 8 * slots(ct->elem);
        Var* v = s->var;
        v->packed = list && narrow(ct->elem);
        v->addr = alloc(8);
        int idx = s->var2 ? (s->var2->addr = alloc(8)) : alloc(8);
        int coll = alloc(8);  // the list header, or the array's address
        if (ct->kind == K_ARRAY) addrOf(s->e);
        else expr(s->e);
        a.store(RBP, coll, RAX);
        a.storeImm(RBP, idx, 0);
        if (list)
        {
            v->listAt = coll;
            v->listIdx = idx;
            v->itemBytes = esz;
        }

        int top = a.label(), next = a.label(), test = a.label(), done = a.label();
        a.jmp(test);
        a.bind(top);
        a.load(RAX, RBP, idx);
        if (esz != 1) a.imulImm(RAX, RAX, esz);
        if (ct->kind == K_LIST)
        {
            a.load(RCX, RBP, coll);
            a.opMem(OM_ADD, RAX, RCX, 0);
        }
        else
        {
            a.opMem(OM_ADD, RAX, RBP, coll);
        }
        a.store(RBP, v->addr, RAX);
        loops.push_back({next, done, defers.size(), s->label});
        block(s->body);
        loops.pop_back();
        a.bind(next);
        a.memImm(IM_ADD, RBP, idx, 1);
        a.bind(test);
        a.load(RAX, RBP, idx);
        if (ct->kind == K_LIST)
        {
            a.load(RCX, RBP, coll);
            a.opMem(OM_CMP, RAX, RCX, 8);
        }
        else
        {
            a.imm(IM_CMP, RAX, (int32_t)ct->count);
        }
        a.jcc(CC_L, top);
        a.bind(done);
    }

    // Compare the value once against every case, then run the arm.
    void match(Stmt* s)
    {
        expr(s->e);
        int end = a.label();
        int other = end;
        std::vector<int> armLabels;
        Loc subject;
        if (s->e->type == TY_STR)
        {
            usedStrEq = true;
            subject = keepValue();
        }
        for (Arm& arm : s->arms)
        {
            int l = a.label();
            armLabels.push_back(l);
            if (arm.other) other = l;
            for (const std::string& text : arm.texts)
            {
                a.load(RCX, RBP, subject.d);
                a.load(RDX, RBP, subject.d + 8);
                a.leaData(R8, str(text));
                a.movImm(R9, (int64_t)text.size());
                a.call(rtStrEq);
                a.test(RAX);
                a.jcc(CC_NE, l);
            }
            for (int64_t v : arm.vals)
            {
                if (v >= INT32_MIN && v <= INT32_MAX)
                {
                    a.imm(IM_CMP, RAX, (int32_t)v);
                }
                else
                {
                    a.movImm(RCX, v);
                    a.op(OP_CMP, RAX, RCX);
                }
                a.jcc(CC_E, l);
            }
        }
        a.jmp(other);
        for (size_t k = 0; k < s->arms.size(); k++)
        {
            a.bind(armLabels[k]);
            block(s->arms[k].body);
            if (k + 1 < s->arms.size() && !leaves(s->arms[k].body)) a.jmp(end);
        }
        a.bind(end);
    }

    // ---- expressions ----

    void strValue(const std::string& s)
    {
        a.leaData(RAX, str(s));
        a.movImm(RDX, (int64_t)s.size());
    }

    void expr(Expr* e)
    {
        int32_t v;
        if (e->kind == E_UNARY && isImm(e, &v))
        {
            a.movImm(RAX, v);
            return;
        }
        switch (e->kind)
        {
        case E_INT:
        case E_FLOAT:
        case E_BOOL:
        case E_ENUMVAL:
            a.movImm(RAX, e->num);
            break;
        case E_STR:
            strValue(e->text);
            break;
        case E_NAME:
            if (e->con)
            {
                if (e->con->type == TY_STR) strValue(e->con->text);
                else a.movImm(RAX, e->con->num);
            }
            else if (e->var->reg >= 0)
            {
                a.mov(RAX, e->var->reg);
            }
            else if (e->var->xreg >= 0)
            {
                a.fromXmm(RAX, e->var->xreg);
            }
            else if (e->var->ref)
            {
                refAddr(e->var);
                if (e->var->packed) loadItem(RAX, 0, e->type);
                else loadAt(RAX, 0, e->type);
            }
            else
            {
                Loc l;
                locOf(e, &l);
                loadAt(l.base, l.d, e->type);
            }
            break;
        case E_FIELD:
        {
            Loc l;
            int ck = e->field->ck;
            if (locOf(e, &l))
            {
                if (ck) a.loadC(l.base, l.d, ck);
                else loadAt(l.base, l.d, e->type);
            }
            else
            {
                // rax = address of the struct, or the pointer
                if (e->lhs->type->kind == K_PTR) ptrValue(e->lhs);
                else expr(e->lhs);
                if (ck) a.loadC(RAX, e->field->off, ck);
                else loadAt(RAX, e->field->off, e->type);
            }
            break;
        }
        case E_INDEX:
        {
            Loc l;
            if (e->lhs->type == TY_STR)
            {
                textAt(e);
            }
            else if (locOf(e, &l))
            {
                loadAt(l.base, l.d, e->type);
            }
            else
            {
                indexAddr(e);
                if (e->lhs->type->kind == K_LIST) loadItem(RAX, 0, e->type);
                else loadAt(RAX, 0, e->type);
            }
            break;
        }
        case E_LEN:
        {
            Type bt = e->lhs->type;
            if (bt->kind == K_ARRAY)
            {
                if (hasCall(e->lhs)) expr(e->lhs);
                a.movImm(RAX, bt->count);
            }
            else
            {
                expr(e->lhs);
                if (bt->kind == K_LIST) a.load(RAX, RAX, 8);
                else a.mov(RAX, RDX);
            }
            break;
        }
        case E_LIST:
            listLit(e);
            break;
        case E_STRUCTLIT:
            structLit(e);
            break;
        case E_INTERP:
            usedBuild = true;
            lockOut();
            writeValue(e, "", true);
            a.call(rtBuildEnd);
            unlockOut();
            break;
        case E_CALL:
            call(e);
            break;
        case E_UNARY:
            expr(e->lhs);
            if (isFloat(e->type)) a.bitOp(7, RAX, 63);  // flip the sign bit
            else if (e->op == T_MINUS) a.f7(3, RAX);       // neg rax
            else if (e->op == T_TILDE) a.f7(2, RAX);       // not rax
            else a.imm(IM_XOR, RAX, 1);                    // flip a bool
            if (e->op != T_NOT) cut(e->type);              // -x of a u8 wraps
            break;
        case E_BINARY:
            binary(e);
            break;
        case E_DEREF:
            ptrValue(e->lhs);
            loadItem(RAX, 0, e->type);  // ^u8 may point into a list of bytes
            break;
        case E_IF:
        {
            int other = a.label(), end = a.label();
            condJump(e->lhs, false, other);
            expr(e->rhs);
            a.jmp(end);
            a.bind(other);
            expr(e->args[0]);
            a.bind(end);
            break;
        }
        case E_FNREF:
            fnRecord(e->fn);
            break;
        case E_CALLBACK:
            a.leaLabel(RAX, callbackLabel(e->fn, e->type));
            break;
        case E_RETYPE:
            expr(e->lhs);  // the same 8 bytes, now a C function
            break;
        case E_ADDR:
            addrOf(e->lhs);
            break;
        case E_MAPAT:
            mapAt(e);
            loadItem(RAX, 0, e->type);
            break;
        case E_DOTNAME:
        case E_NIL:
        case E_TUPLE:
        case E_MATCH:
            break;  // the checker turns these into E_ENUMVAL, E_INT and E_STRUCTLIT
        }
    }

    // Build the struct in a slot of the frame; rax = its address.
    void structLit(Expr* e)
    {
        Loc at = local(8 * slots(e->type));
        if (e->type->st->cLayout)
        {
            // Zeros and defaults first, then the given fields.
            initValue(e->type, RBP, at.d);
            for (size_t k = 0; k < e->args.size(); k++)
            {
                Field* f = e->fields[k];
                if (f->ck)
                {
                    expr(e->args[k]);
                    a.storeC(RBP, at.d + f->off, f->ck);
                }
                else
                {
                    setAt(Loc{RBP, at.d + f->off}, f->type, e->args[k]);
                }
            }
            a.lea(RAX, RBP, at.d);
            return;
        }
        for (Field* f : e->type->st->fields)
        {
            bool given = false;
            for (Field* g : e->fields) given = given || g == f;
            if (!given) initField(f, RBP, at.d + f->off);
        }
        for (size_t k = 0; k < e->args.size(); k++)
        {
            Field* f = e->fields[k];
            setAt(Loc{RBP, at.d + f->off}, f->type, e->args[k]);
        }
        a.lea(RAX, RBP, at.d);
    }

    // [a, b, c]: an array in the frame, or a new list.
    void listLit(Expr* e)
    {
        Type t = e->type;
        Type el = t->elem;
        int esz = 8 * slots(el);
        if (t->kind == K_ARRAY)
        {
            Loc at = local(8 * slots(t));
            for (size_t k = 0; k < e->args.size(); k++)
                setAt(Loc{RBP, at.d + (int)k * esz}, el, e->args[k]);
            a.lea(RAX, RBP, at.d);
            return;
        }
        usedLists = true;
        esz = itemSize(el);
        Loc h = local(8);
        a.movImm(RCX, (int64_t)e->args.size());
        a.movImm(RDX, esz);
        a.call(rtListMake);
        a.store(RBP, h.d, RAX);
        for (size_t k = 0; k < e->args.size(); k++)
        {
            expr(e->args[k]);
            a.load(RCX, RBP, h.d);
            a.load(RCX, RCX, 0);
            storeItem(RCX, (int)k * esz, el);
        }
        a.load(RAX, RBP, h.d);
    }

    void binary(Expr* e)
    {
        Tok op = e->op;

        if ((op == T_EQ || op == T_NE) && e->lhs->type == TY_STR)
        {
            strEqual(e->lhs, e->rhs);
            if (op == T_NE) a.imm(IM_XOR, RAX, 1);
            return;
        }

        // && and || skip the right side when the left decides it.
        // rax is already 0 (for &&) or 1 (for ||) when they skip.
        if (op == T_AND || op == T_OR)
        {
            int end = a.label();
            expr(e->lhs);
            a.test(RAX);
            a.jcc(op == T_AND ? CC_E : CC_NE, end);
            expr(e->rhs);
            a.bind(end);
            return;
        }

        Type t = e->lhs->type;
        if (!noFexpr && farith(e) && !hasCall(e->rhs))
        {
            fexpr(e, 2);
            a.fromXmm(RAX, 2);
            return;
        }
        if (!noFexpr && isFloat(t) && isCompare(op) && !hasCall(e->rhs)) fcompare(e);
        else apply(op, operands(e->lhs, e->rhs), e->pos, t);
        if (!isCompare(op)) return;
        if (!isFloat(t))
        {
            a.setcc(condCode(op));
        }
        else if (op == T_EQ || op == T_NE)
        {
            // equal and not NaN / not equal or NaN
            a.c.bytes({0x0F, (u8)(0x90 + (op == T_EQ ? CC_E : CC_NE)), 0xC0});   // setcc al
            a.c.bytes({0x0F, (u8)(0x90 + (op == T_EQ ? CC_NP : CC_P)), 0xC1});   // setcc cl
            a.c.bytes({(u8)(op == T_EQ ? 0x20 : 0x08), 0xC8});                    // and/or al, cl
            a.c.bytes({0x0F, 0xB6, 0xC0});                                        // movzx eax, al
        }
        else
        {
            a.setcc(f64Code(op));
        }
    }

    // ---- calls ----

    // Push the value in rax (and rdx) as an argument. A struct or
    // array is pushed last slot first, so its first slot ends up lowest.
    int pushRax(Type t)
    {
        if (isBlock(t))
        {
            for (int k = slots(t) - 1; k >= 0; k--) a.pushMem(RAX, 8 * k);
            return slots(t);
        }
        if (t->kind == K_STR) a.push(RDX);  // length above pointer
        a.push(RAX);
        return slots(t);
    }

    // Push an argument; returns how many slots it took.
    int pushValue(Expr* x)
    {
        int32_t v;
        Loc l;
        int r;
        if (isImm(x, &v))
        {
            a.pushImm(v);
            return 1;
        }
        if (regOf(x, &r))
        {
            a.push(r);
            return 1;
        }
        if (!cField(x) && locOf(x, &l))
        {
            for (int k = slots(x->type) - 1; k >= 0; k--) a.pushMem(l.base, l.d + 8 * k);
            return slots(x->type);
        }
        expr(x);
        return pushRax(x->type);
    }

    // Push the value before '.' as the method's self.
    int pushSelf(Expr* e)
    {
        Expr* b = e->self;
        bool wantPtr = e->selfMode & 1, havePtr = e->selfMode & 2;
        if (wantPtr && !havePtr)
        {
            addrOf(b);
            a.push(RAX);
            return 1;
        }
        if (!wantPtr && havePtr)
        {
            ptrValue(b);  // rax = pointer; push what it points to
            return pushRax(b->type->elem);
        }
        if (havePtr)
        {
            ptrValue(b);  // self is never nil inside the method
            a.push(RAX);
            return 1;
        }
        return pushValue(b);
    }

    // new(T) or new(T{...}): rax = the address of a new value on the heap.
    void newValue(Expr* x)
    {
        Type t = x->type;
        usedHeap = true;
        Loc h = local(8);
        if (x->kind == E_STRUCTLIT)
        {
            expr(x);  // rax = the value, built in the frame
            a.store(RBP, h.d, RAX);
        }
        a.movImm(RCX, 8 * std::max(1, slots(t)));
        a.call(rtAlloc);  // zeroed memory
        if (x->kind == E_STRUCTLIT)
        {
            a.load(RCX, RBP, h.d);
            a.store(RBP, h.d, RAX);
            copy(RAX, 0, RCX, 0, slots(t));
        }
        else
        {
            a.store(RBP, h.d, RAX);
            if (needsInit(t))
            {
                a.push(RAX);
                a.push(RAX);  // keeps the stack aligned
                initValue(t, RCX, 0);
                a.imm(IM_ADD, RSP, 16);
            }
        }
        a.load(RAX, RBP, h.d);
    }

    // Call a Smolder function with these arguments already checked.
    // A C struct of 1, 2, 4 or 8 bytes goes in a register; others go
    // by the address of a copy.
    static bool cInReg(Type t)
    {
        int n = t->st->cBytes;
        return n == 1 || n == 2 || n == 4 || n == 8;
    }

    // Call a function in a DLL, the Windows x64 way: the first four
    // arguments in rcx, rdx, r8, r9 (or xmm0-3 for f32 and f64), the
    // rest on the stack above 32 bytes of shadow space, rsp aligned to
    // 16. Each argument is worked out first and kept in the frame.
    // What a C call needs to know: each parameter's Smolder type and C
    // type, and the result's.
    struct CSig
    {
        std::vector<Type> types;
        std::vector<int> cks;
        Type ret = TY_VOID;
        int retCk = CK_NONE;
    };

    static CSig sigOf(Fn* g)
    {
        CSig s;
        for (Var* p : g->params)
        {
            s.types.push_back(p->type);
            s.cks.push_back(p->ck);
        }
        s.ret = g->ret;
        s.retCk = g->retCk;
        return s;
    }

    static CSig sigOf(Type ct)
    {
        CSig s;
        s.types = ct->params;
        s.cks = ct->cks;
        s.ret = ct->ret;
        s.retCk = ct->retCk;
        return s;
    }

    void callExtern(Fn* g, const std::vector<Expr*>& args)
    {
        callC(sigOf(g), args, g, 0);
    }

    // f(x) for f an extern fn value: the address is worked out first and
    // checked, then the call goes as a DLL call does.
    void callCValue(Expr* e)
    {
        expr(e->lhs);
        int ok = a.label();
        a.test(RAX);
        a.jcc(CC_NE, ok);
        panic(PANIC_NOFN, e->pos);
        a.bind(ok);
        int at = alloc(8);
        a.store(RBP, at, RAX);
        callC(sigOf(e->lhs->type), e->args, nullptr, at);
    }

    // g: a DLL function, or nullptr to call the address in frame slot fp.
    void callC(const CSig& sig, const std::vector<Expr*>& args, Fn* g, int fp)
    {
        static const int intRegs[] = {RCX, RDX, R8, R9};
        std::vector<int> words;     // frame slots; -1: the result's address
        std::vector<bool> floats;
        bool blockRet = isBlock(sig.ret);
        Loc retAt;
        if (blockRet)
        {
            retAt = local(8 * slots(sig.ret));
            if (!cInReg(sig.ret))
            {
                words.push_back(-1);
                floats.push_back(false);
            }
        }
        for (size_t k = 0; k < args.size(); k++)
        {
            Type pt = sig.types[k];
            int ck = sig.cks[k];
            Expr* x = args[k];
            expr(x);
            if (ck == CK_STR)
            {
                usedCstr = true;
                a.mov(RCX, RAX);         // rdx already holds the length
                a.call(rtCstr);
            }
            else if (ck == CK_NONE)
            {
                // An extern struct: rax is its address.
                if (cInReg(pt))
                {
                    a.load(RAX, RAX, 0);
                }
                else
                {
                    Loc copyAt = local(8 * slots(pt));
                    copy(RBP, copyAt.d, RAX, 0, slots(pt));
                    a.lea(RAX, RBP, copyAt.d);
                }
            }
            else if (ck == CK_F32)
            {
                a.f64ToF32();
            }
            int w = alloc(8);
            a.store(RBP, w, RAX);
            words.push_back(w);
            floats.push_back(cFloat(ck));
        }

        bool timing = g && profiling && profIndex.count(g);
        int profStart = timing ? alloc(8) : 0;
        if (timing)
        {
            a.memImm(IM_ADD, GLOBAL, profSlot(g, 3), 1);
            a.ticks();
            a.store(RBP, profStart, RAX);
        }
        int saved = alloc(8);
        a.store(RBP, saved, RSP);
        a.imm(IM_AND, RSP, -16);
        int onStack = std::max(0, (int)words.size() - 4);
        a.imm(IM_SUB, RSP, (32 + 8 * onStack + 15) / 16 * 16);
        for (size_t i = 0; i < words.size(); i++)
        {
            if (words[i] == -1)
            {
                a.lea(RCX, RBP, retAt.d);
            }
            else if (i >= 4)
            {
                a.load(RAX, RBP, words[i]);
                a.store(RSP, 32 + 8 * ((int)i - 4), RAX);
            }
            else if (floats[i])
            {
                a.load(RAX, RBP, words[i]);
                a.toXmm((int)i, RAX);
            }
            else
            {
                a.load(intRegs[i], RBP, words[i]);
            }
        }
        if (g)
        {
            a.callImport(g->dll, g->sym);
        }
        else
        {
            a.load(RAX, RBP, fp);
            a.callReg(RAX);
        }
        a.load(RSP, RBP, saved);
        if (timing)
        {
            Loc result = local(8);
            a.store(RBP, result.d, RAX);
            profClose(g, profStart, -1);
            a.load(RAX, RBP, result.d);
        }

        if (blockRet)
        {
            if (cInReg(sig.ret)) a.store(RBP, retAt.d, RAX);
            a.lea(RAX, RBP, retAt.d);
        }
        else if (sig.retCk == CK_STR)
        {
            // const char*: count up to the 0 byte for the length.
            int loop = a.label(), done = a.label();
            a.mov(RDX, RAX);
            a.test(RAX);
            a.jcc(CC_E, done);
            a.bind(loop);
            a.c.b(0x80);
            a.mem(7, RDX, 0);
            a.c.b(0);                    // cmp byte [rdx], 0
            a.jcc(CC_E, done);
            a.imm(IM_ADD, RDX, 1);
            a.jmp(loop);
            a.bind(done);
            a.op(OP_SUB, RDX, RAX);
        }
        else
        {
            a.cResult(sig.retCk);
        }
    }

    // ---- callbacks: C calling a Smolder function ----
    //
    // A Smolder function handed to C (E_CALLBACK) is the address of a
    // small entry made for it: it takes the arguments the Windows x64
    // way, makes them Smolder values, pushes them as a Smolder call
    // does, calls the function, and gives its result back as C expects.
    // Windows expects rbx, rbp, rdi, rsi, r12-r15 and xmm6-xmm15 kept;
    // Smolder functions keep all but rdi, rsi, xmm6 and xmm7 themselves.

    std::map<std::pair<Fn*, Type>, int> callbacks;

    int callbackLabel(Fn* g, Type ct)
    {
        auto it = callbacks.find({g, ct});
        if (it != callbacks.end()) return it->second;
        int l = a.label();
        callbacks[{g, ct}] = l;
        return l;
    }

    void callbackFn(Fn* g, Type ct, int label)
    {
        static const int intRegs[] = {RCX, RDX, R8, R9};
        a.bind(label);
        a.push(RBP);
        a.mov(RBP, RSP);
        a.push(RDI);
        a.push(RSI);
        a.imm(IM_SUB, RSP, 48);
        a.saveXmm(6, RBP, -48);
        a.saveXmm(7, RBP, -64);
        // The first four arguments go to their home slots above the
        // return address, so every argument is at [rbp + 16 + 8 * k].
        size_t n = ct->params.size();
        for (size_t k = 0; k < n && k < 4; k++)
        {
            if (cFloat(ct->cks[k])) a.sseMem(0x11, (int)k, RBP, 16 + 8 * (int)k);  // movsd
            else a.store(RBP, 16 + 8 * (int)k, intRegs[k]);
        }
        a.imm(IM_AND, RSP, -16);
        for (size_t k = 0; k < n; k++)
        {
            int ck = ct->cks[k];
            a.load(RAX, RBP, 16 + 8 * (int)k);
            if (ck == CK_STR)
            {
                // const char*: count up to the 0 byte for the length.
                int loop = a.label(), done = a.label();
                a.mov(RDX, RAX);
                a.test(RAX);
                a.jcc(CC_E, done);
                a.bind(loop);
                a.c.b(0x80);
                a.mem(7, RDX, 0);
                a.c.b(0);                    // cmp byte [rdx], 0
                a.jcc(CC_E, done);
                a.imm(IM_ADD, RDX, 1);
                a.jmp(loop);
                a.bind(done);
                a.op(OP_SUB, RDX, RAX);
                a.push(RDX);
                a.push(RAX);
                continue;
            }
            if (ck == CK_F32)
            {
                a.toXmm(0, RAX);
                a.f32ToF64();
            }
            else if (ck != CK_F64)
            {
                a.cResult(ck);  // cut to the C type, as a C result is
            }
            a.push(RAX);
        }
        a.call(g->label);
        if (ct->retCk == CK_F64) a.toXmm(0, RAX);
        else if (ct->retCk == CK_F32) a.f64ToF32();  // also leaves it in xmm0
        a.loadXmm(6, RBP, -48);
        a.loadXmm(7, RBP, -64);
        a.load(RDI, RBP, -8);
        a.load(RSI, RBP, -16);
        a.leave();
        a.ret();
    }

    void callFn(Fn* g, Expr* selfCall, const std::vector<Expr*>& args)
    {
        if (g->ext)
        {
            callExtern(g, args);
            return;
        }
        bool sret = returnsBlock(g);
        int retAt = sret ? alloc(8 * slots(g->ret)) : 0;
        int pushed = 0;
        if (selfCall) pushed += pushSelf(selfCall);
        for (size_t k = 0; k < args.size(); k++)
        {
            Expr* x = args[k];
            if (k == 0 && !selfCall && !g->params.empty() && g->params[0]->sure)
            {
                ptrValue(x);  // Type.method(p): self is never nil
                a.push(RAX);
                pushed++;
            }
            else
            {
                pushed += pushValue(x);
            }
        }
        if (sret)
        {
            a.lea(RAX, RBP, retAt);
            a.push(RAX);
            pushed++;
        }
        a.call(g->label);
        if (pushed) a.imm(IM_ADD, RSP, 8 * pushed);
    }

    // A function value is the address of its record: {code, copies of the
    // variables it uses}. A plain function's record is one global slot,
    // so the same function always gives the same value.
    std::map<Fn*, u32> fnRecords;

    void fnRecord(Fn* g)
    {
        if (g->captures.empty())
        {
            if (!fnRecords.count(g)) fnRecords[g] = p.addBss(8);
            u32 at = fnRecords[g];
            a.leaLabel(RCX, g->label);
            a.store(GLOBAL, (int)at, RCX);
            a.lea(RAX, GLOBAL, (int)at);
            return;
        }
        int size = 8;
        for (auto& c : g->captures) size += 8 * slots(c.first->type);
        usedHeap = true;
        a.movImm(RCX, size);
        a.call(rtAlloc);
        Loc rec = local(8);
        a.store(RBP, rec.d, RAX);
        a.leaLabel(RCX, g->label);
        a.store(RAX, 0, RCX);
        int off = 8;
        for (auto& c : g->captures)
        {
            Expr name;
            name.kind = E_NAME;
            name.var = c.first;
            name.type = c.first->type;
            expr(&name);
            a.load(RCX, RBP, rec.d);
            storeAt(RCX, off, c.first->type);
            off += 8 * slots(c.first->type);
        }
        a.load(RAX, RBP, rec.d);
    }

    // Call a function value: the callee is worked out first. Its record
    // is pushed before the arguments, where only a fn that uses copies
    // looks for it; then the arguments go as for a direct call.
    void callValue(Expr* e)
    {
        Type ft = e->lhs->type;
        expr(e->lhs);
        int ok = a.label();
        a.test(RAX);
        a.jcc(CC_NE, ok);
        panic(PANIC_NOFN, e->pos);
        a.bind(ok);
        int slot = alloc(8);
        a.store(RBP, slot, RAX);
        bool sret = isBlock(ft->ret);
        int retAt = sret ? alloc(8 * slots(ft->ret)) : 0;
        a.push(RAX);
        int pushed = 1;
        for (Expr* x : e->args) pushed += pushValue(x);
        if (sret)
        {
            a.lea(RAX, RBP, retAt);
            a.push(RAX);
            pushed++;
        }
        a.load(RAX, RBP, slot);
        a.load(RAX, RAX, 0);
        a.callReg(RAX);
        a.imm(IM_ADD, RSP, 8 * pushed);
    }

    void call(Expr* e)
    {
        if (e->listOp)
        {
            listCall(e);
            return;
        }
        if (!e->fn && e->lhs->type && e->lhs->type->kind == K_FN)
        {
            callValue(e);
            return;
        }
        if (!e->fn && e->lhs->type && e->lhs->type->kind == K_CFN)
        {
            callCValue(e);
            return;
        }
        if (e->lhs->kind == E_NAME && Checker::builtin(e->lhs->text))
        {
            builtin(e);
            return;
        }
        callFn(e->fn, e->self ? e : nullptr, e->args);
        if (e->fn->prelude && (e->fn->name == "clear" || e->fn->name == "cursor" ||
            e->fn->name == "hide_cursor" || e->fn->name == "show_cursor"))
            usedConsole = true;
    }

    // Keep the value in rax (and rdx) in a frame slot for a moment.
    Loc keepValue()
    {
        Loc k = local(16);
        a.store(RBP, k.d, RAX);
        a.store(RBP, k.d + 8, RDX);
        return k;
    }

    // list.add(x) and the other list methods. The list is e->self.
    // s.slice(a, b): the part from a up to (not including) b. No copy
    // is made: the result points into the same text.
    void slice(Expr* e)
    {
        expr(e->self);
        Loc text = keepValue();
        expr(e->args[0]);
        Loc from = local(8);
        a.store(RBP, from.d, RAX);
        expr(e->args[1]);
        a.mov(R8, RAX);              // b
        a.load(RCX, RBP, from.d);    // a
        int bad = a.label(), ok = a.label();
        a.op(OP_CMP, RCX, R8);
        a.jcc(CC_A, bad);            // a > b (or a < 0, unsigned)
        a.opMem(OM_CMP, R8, RBP, text.d + 8);
        a.jcc(CC_BE, ok);            // b <= length
        a.bind(bad);
        a.mov(RDX, RCX);
        panic(PANIC_SLICE, e->pos);
        a.bind(ok);
        a.load(RAX, RBP, text.d);
        a.op(OP_ADD, RAX, RCX);
        a.mov(RDX, R8);
        a.op(OP_SUB, RDX, RCX);
    }

    void listCall(Expr* e)
    {
        if (e->listOp == LOP_SLICE)
        {
            slice(e);
            return;
        }
        usedLists = true;
        Type el = e->self->type->elem;
        int esz = itemSize(el);
        int32_t x;
        switch (e->listOp)
        {
        case LOP_ADD:
        case LOP_INSERT:
        {
            Expr* item = e->args.back();
            bool imm = isScalar(el) && el->kind != K_LIST && el != TY_F32 && isImm(item, &x);
            Loc val, at;
            if (!imm)
            {
                expr(item);
                val = keepValue();
            }
            if (e->listOp == LOP_INSERT)
            {
                expr(e->args[0]);
                at = local(8);
                a.store(RBP, at.d, RAX);
            }
            expr(e->self);
            a.mov(RCX, RAX);
            a.movImm(RDX, esz);
            if (e->listOp == LOP_INSERT)
            {
                a.load(R8, RBP, at.d);
                a.leaData(R9, loc(e->pos));
                a.call(rtListInsert);
            }
            else
            {
                a.call(rtListAdd);
            }
            // rax = the new element's address
            if (imm && packed(el))
            {
                a.movImm(RCX, x);
                a.store8(RAX, 0, RCX);
                break;
            }
            if (imm)
            {
                a.storeImm(RAX, 0, x);
                break;
            }
            a.mov(RCX, RAX);
            a.load(RAX, RBP, val.d);
            a.load(RDX, RBP, val.d + 8);
            storeItem(RCX, 0, el);
            break;
        }
        case LOP_REMOVE:
        {
            expr(e->args[0]);
            Loc at = local(8);
            a.store(RBP, at.d, RAX);
            expr(e->self);
            a.mov(RCX, RAX);
            a.movImm(RDX, esz);
            a.load(R8, RBP, at.d);
            a.leaData(R9, loc(e->pos));
            a.call(rtListRemove);
            break;
        }
        case LOP_POP:
            expr(e->self);
            a.mov(RCX, RAX);
            a.movImm(RDX, esz);
            a.leaData(R9, loc(e->pos));
            a.call(rtListPop);
            loadItem(RAX, 0, el);
            break;
        case LOP_CLEAR:
            expr(e->self);
            a.storeImm(RAX, 8, 0);
            break;
        case LOP_MAPCLEAR:
            for (int k = 0; k < 3; k++)
            {
                mapList(e->self, k);
                a.storeImm(RAX, 8, 0);
            }
            break;
        case LOP_MAPDEL:
        {
            // The keys and slots are done in the library; here the last
            // value moves into the removed one's place, as the last key did.
            int skip = a.label();
            callFn(e->fn, nullptr, e->args);  // rax = the removed index, or -1
            a.test(RAX);
            a.jcc(CC_NS ^ 1, skip);  // negative: not found
            Loc idx = local(8);
            a.store(RBP, idx.d, RAX);
            mapList(e->self, MAP_VALS);
            a.load(RDX, RAX, 8);
            a.imm(IM_SUB, RDX, 1);
            a.store(RAX, 8, RDX);        // one value fewer
            a.load(R8, RBP, idx.d);
            a.op(OP_CMP, R8, RDX);
            a.jcc(CC_E, skip);           // it was the last one
            a.load(RCX, RAX, 0);         // the values' data
            if (esz != 1)
            {
                a.imulImm(RDX, RDX, esz);
                a.imulImm(R8, R8, esz);
            }
            a.op(OP_ADD, RDX, RCX);      // the last value
            a.op(OP_ADD, R8, RCX);       // the removed one
            if (packed(el))
            {
                a.load8(R9, RDX, 0);
                a.store8(R8, 0, R9);
            }
            else if (el == TY_F32)
            {
                a.loadC(RDX, 0, CK_U32);
                a.storeC(R8, 0, CK_U32);
            }
            for (int k = 0; !narrow(el) && k < slots(el); k++)
            {
                a.load(R9, RDX, 8 * k);
                a.store(R8, 8 * k, R9);
            }
            a.bind(skip);
            break;
        }

        default:
            break;
        }
    }

    void builtin(Expr* e)
    {
        const std::string& n = e->lhs->text;
        if (n == "print")
        {
            lockOut();
            writeValue(e->args[0], "\n");
            a.call(rtFlush);
            unlockOut();
        }
        else if (n == "write")
        {
            lockOut();
            writeValue(e->args[0]);
            unlockOut();
        }
        else if (n == "draw")
        {
            usedConsole = true;
            lockOut();
            callFn(e->fn, nullptr, {e->args[0], e->args[1]});
            writeValue(e->args[2]);
            unlockOut();
        }
        else if (n == "color" || n == "background")
        {
            usedConsole = true;
            writeText(e->text);
        }
        else if (Type to = numType(n))
        {
            expr(e->args[0]);
            Type from = e->args[0]->type;
            if (isInt(to) && isFloat(from))
            {
                a.toXmm(0, RAX);
                a.cvttsd2si(RAX, 0);
                cut(to);
            }
            else if (isFloat(to) && isInt(from))
            {
                a.cvtsi2sd(0, RAX);
                if (to == TY_F32) a.roundF32(0);
                a.fromXmm(RAX, 0);
            }
            else if (to == TY_F32 && from == TY_F64)
            {
                a.toXmm(0, RAX);
                a.roundF32(0);
                a.fromXmm(RAX, 0);
            }
            else if (isSmall(to) && from != to)
            {
                cut(to);  // u8(300) is 44, u8(-1) is 255
            }
        }
        else if (n == "read_file" || n == "file_exists" || n == "delete_file")
        {
            usedFiles = true;
            expr(e->args[0]);
            a.mov(RCX, RAX);
            a.call(n == "read_file" ? rtReadFile : n == "file_exists" ? rtFileExists
                                                                        : rtDeleteFile);
        }
        else if (n == "write_file" || n == "append_file")
        {
            usedFiles = true;
            expr(e->args[0]);
            Loc name = keepValue();
            expr(e->args[1]);
            a.mov(R8, RAX);
            a.mov(R9, RDX);
            a.load(RCX, RBP, name.d);
            a.load(RDX, RBP, name.d + 8);
            a.call(n == "write_file" ? rtWriteFile : rtAppendFile);
        }
        else if (n == "char")
        {
            // A one-character string, in a string block.
            usedBuild = true;
            expr(e->args[0]);
            lockOut();
            a.push(RAX);
            a.movImm(RCX, 1);
            a.call(rtArena);
            a.pop(RCX);
            a.store8(RAX, 0, RCX);
            a.movImm(RDX, 1);
            unlockOut();
        }
        else if (n == "sqrt" || n == "floor" || n == "ceil")
        {
            expr(e->args[0]);
            a.toXmm(0, RAX);
            if (n == "sqrt") a.sd(0x51, 0, 0);
            else a.roundsd(0, 0, n == "floor" ? 9 : 10);
            a.fromXmm(RAX, 0);
        }
        else if (n == "min" || n == "max" || n == "clamp")
        {
            // rax = the first value, rdx = the lower limit, rcx = the upper
            // (for min: rcx = the other value; for max: rdx = the other).
            bool f = isFloat(e->type);
            expr(e->args[0]);
            a.push(RAX);
            if (n == "clamp")
            {
                expr(e->args[1]);
                a.push(RAX);
                expr(e->args[2]);
                a.mov(RCX, RAX);
                a.pop(RDX);
            }
            else
            {
                expr(e->args[1]);
                a.mov(n == "min" ? RCX : RDX, RAX);
            }
            a.pop(RAX);
            if (f)
            {
                a.toXmm(0, RAX);
                if (n != "min")
                {
                    a.toXmm(1, RDX);
                    a.c.bytes({0xF2, 0x0F, 0x5F, 0xC1});    // maxsd xmm0, xmm1
                }
                if (n != "max")
                {
                    a.toXmm(1, RCX);
                    a.c.bytes({0xF2, 0x0F, 0x5D, 0xC1});    // minsd xmm0, xmm1
                }
                a.fromXmm(RAX, 0);
            }
            else
            {
                if (n != "min")
                {
                    a.op(OP_CMP, RAX, RDX);
                    a.c.bytes({0x48, 0x0F, 0x4C, 0xC2});    // cmovl rax, rdx
                }
                if (n != "max")
                {
                    a.op(OP_CMP, RAX, RCX);
                    a.c.bytes({0x48, 0x0F, 0x4F, 0xC1});    // cmovg rax, rcx
                }
            }
        }
        else if (n == "abs")
        {
            expr(e->args[0]);
            if (isFloat(e->args[0]->type))
            {
                a.bitOp(6, RAX, 63);  // clear the sign bit
            }
            else
            {
                int pos = a.label();
                a.test(RAX);
                a.jcc(CC_NS, pos);
                a.f7(3, RAX);
                cut(e->type);  // abs of i8 -128 is -128, as in C
                a.bind(pos);
            }
        }
        else if (n == "free" && e->args[0]->type->kind == K_PTR)
        {
            // Give the memory back, then set the pointer to nil.
            Expr* x = e->args[0];
            usedHeap = true;
            expr(x);
            a.mov(RCX, RAX);
            a.call(rtFree);
            if (Checker::addressable(x))
            {
                static Expr nil0;
                nil0.kind = E_INT;
                nil0.num = 0;
                nil0.type = x->type;
                assign(x, &nil0);
            }
        }
        else if (n == "free")
        {
            usedLists = true;
            expr(e->args[0]);
            a.mov(RCX, RAX);
            a.call(rtListFree);
        }
        else if (n == "new")
        {
            newValue(e->args[0]);
        }
        else if (n == "exit")
        {
            expr(e->args[0]);
            a.mov(RCX, RAX);
            a.call(rtExit);
        }
        else if (n == "_smolder_flush")
        {
            a.call(rtFlush);
        }
        else if (n == "_smolder_time_ms")
        {
            usedTime = true;
            a.call(rtTime);
        }
        else if (n == "_smolder_tsc")
        {
            a.ticks();
        }
        else if (n == "_smolder_qpc_freq")
        {
            usedTime = true;
            a.call(rtTime);  // makes sure the frequency has been read
            a.load(RAX, GLOBAL, (int)freqSlot());
        }
        else if (n == "_smolder_prof_n")
        {
            a.movImm(RAX, (int64_t)profFns.size());
        }
        else if (n == "_smolder_prof_names")
        {
            strValue(profNames());
        }
        else if (n == "_smolder_prof_path")
        {
            strValue(profPath);
        }
        else if (n == "_smolder_prof_value")
        {
            expr(e->args[1]);
            a.push(RAX);
            expr(e->args[0]);
            a.pop(RCX);
            a.imulImm(RAX, RAX, 32);
            a.c.bytes({0x48, 0x8D, 0x04, 0xC8});  // lea rax, [rax + rcx*8]
            a.lea(RDX, GLOBAL, (int)profBase);
            a.op(OP_ADD, RAX, RDX);
            a.load(RAX, RAX, 0);
        }
        else if (n == "_smolder_spawn")
        {
            expr(e->args[0]);
            a.mov(RCX, RAX);
            a.call(rtSpawn);
        }
        else if (n == "_smolder_cmdline")
        {
            usedCmdline = true;
            a.call(rtCmdline);
        }
        else if (n == "_smolder_f64_bits" || n == "_smolder_bits_of")
        {
            expr(e->args[0]);  // an f64 is kept in rax as its bits already
        }
        else if (n == "_smolder_peek")
        {
            expr(e->args[0]);
            a.load(RAX, RAX, 0);
        }
        else if (n == "_smolder_poke")
        {
            expr(e->args[0]);
            a.push(RAX);
            expr(e->args[1]);
            a.pop(RCX);
            a.store(RCX, 0, RAX);
        }
        else if (n == "_smolder_teb")
        {
            a.c.bytes({0x65, 0x48, 0x8B, 0x04, 0x25, 0x30, 0, 0, 0});  // mov rax, gs:[0x30]
        }
        else if (n == "_smolder_alloc" || n == "_smolder_free")
        {
            usedHeap = true;
            expr(e->args[0]);
            a.mov(RCX, RAX);
            a.call(n == "_smolder_alloc" ? rtAlloc : rtFree);
        }
        else if (n == "_smolder_cstr")
        {
            // rax = the address of 0-terminated text; rdx = its length
            expr(e->args[0]);
            int loop = a.label(), end = a.label();
            a.mov(RCX, RAX);
            a.bind(loop);
            a.load8(RDX, RCX, 0);
            a.test(RDX);
            a.jcc(CC_E, end);
            a.imm(IM_ADD, RCX, 1);
            a.jmp(loop);
            a.bind(end);
            a.mov(RDX, RCX);
            a.op(OP_SUB, RDX, RAX);
        }
        else if (n == "_smolder_read_chunk")
        {
            usedRead = true;
            a.call(rtReadChunk);
        }
        else if (n == "_smolder_time_seed")
        {
            usedTime = true;
            a.call(rtSeed);
        }
        else
        {
            // One int argument in rcx.
            expr(e->args[0]);
            a.mov(RCX, RAX);
            if (n == "_smolder_sleep")
            {
                usedSleep = true;
                a.call(rtSleep);
            }
            else
            {
                usedKeys = true;
                a.call(n == "_smolder_key" ? rtKey : rtPressed);
            }
        }
    }

    // ---- writing values ----

    // Write a value (or a string with {values}), then the text 'end'.
    // build: make a "{...}" string instead (the caller ends it).
    void writeValue(Expr* x, const std::string& end = "", bool build = false)
    {
        if (x->kind == E_STR)
        {
            writeText(x->text + end);
            return;
        }
        if (x->kind != E_INTERP)
        {
            expr(x);
            write(x->type);
            writeText(end);
            return;
        }
        // Work out every value first, so output from calls inside the
        // string does not land in the middle of it.
        std::vector<int> at(x->args.size());
        for (size_t k = 0; k < x->args.size(); k++)
        {
            Expr* part = x->args[k];
            if (part->kind == E_STR) continue;
            // A list, map or struct is shared, so a later part could change
            // it: turn it into text now, while it still holds what it held.
            Type pt = part->type;
            if (x->args.size() > 1 && (pt->kind == K_LIST || isMap(pt) || isBlock(pt)))
            {
                Expr* now = new Expr();
                now->kind = E_INTERP;
                now->pos = part->pos;
                now->args = {part};
                now->type = TY_STR;
                part = x->args[k] = now;
            }
            expr(part);
            at[k] = alloc(8 * slots(part->type));
            storeAt(RBP, at[k], part->type);
        }
        if (build)
        {
            a.storeImm(GLOBAL, (int)sink, 1);
            a.storeImm(GLOBAL, (int)buildLenSlot(), 0);
            a.storeImm(GLOBAL, (int)baseP, 0);
        }
        for (size_t k = 0; k < x->args.size(); k++)
        {
            Expr* part = x->args[k];
            bool last = k + 1 == x->args.size();
            if (build && k == 0 && part->kind != E_STR && part->type == TY_STR)
            {
                // It may go on where this string ends (see rtBuildStart).
                loadAt(RBP, at[k], part->type);
                a.mov(RCX, RAX);
                a.call(rtBuildStart);
                if (last) writeText(end);
            }
            else if (part->kind == E_STR)
            {
                writeText(part->text + (last ? end : ""));
            }
            else
            {
                loadAt(RBP, at[k], part->type);
                write(part->type);
                if (last) writeText(end);
            }
        }
    }

    // The global holding the length of the string being made. It is
    // set up when the helpers are generated (after all functions), so
    // its offset is chosen here, the first time it is needed.
    u32 buildLenSlot()
    {
        if (!buildLen)
        {
            buildPtr = p.addBss(8);
            buildLen = p.addBss(8);
            buildCap = p.addBss(8);
            arenaPtr = p.addBss(8);
            arenaEnd = p.addBss(8);
            lastP = p.addBss(8);
            lastN = p.addBss(8);
            lastCap = p.addBss(8);
            baseP = p.addBss(8);
            baseN = p.addBss(8);
            baseCap = p.addBss(8);
        }
        return buildLen;
    }

    void writeText(const std::string& s)
    {
        if (s.empty()) return;
        a.leaData(RCX, str(s));
        a.movImm(RDX, (int64_t)s.size());
        a.call(rtWrite);
    }

    // Write the value in rax (and rdx for a str).
    void write(Type t)
    {
        switch (t->kind)
        {
        case K_INT:
            usedInt = true;
            a.mov(RCX, RAX);
            a.call(rtInt);
            break;
        case K_BOOL:
        {
            int no = a.label(), done = a.label();
            a.test(RAX);
            a.jcc(CC_E, no);
            strValue("true");
            a.jmp(done);
            a.bind(no);
            strValue("false");
            a.bind(done);
            a.mov(RCX, RAX);
            a.call(rtWrite);
            break;
        }
        case K_STR:
            a.mov(RCX, RAX);  // rdx already holds the length
            a.call(rtWrite);
            break;
        case K_ENUM:
        {
            if (!enumWriters.count(t)) enumWriters[t] = a.label();
            a.mov(RCX, RAX);
            a.call(enumWriters[t]);
            break;
        }
        case K_FLOAT:
        {
            // Written by _smolder_write_float, in the built-in library.
            Fn* wf = fns["_smolder_write_float"];
            if (wf->label < 0)
            {
                fprintf(stderr, "internal error: f64 writer not included\n");
                exit(2);
            }
            a.push(RAX);
            a.call(wf->label);
            a.imm(IM_ADD, RSP, 8);
            break;
        }
        case K_STRUCT:
            if (isMap(t)) writeMap(t);
            else if (isTagged(t)) writeTagged(t);
            else writeStruct(t);
            break;
        case K_LIST:
        case K_ARRAY:
            writeSeq(t);
            break;
        case K_FN:
            strValue(t->name);
            a.mov(RCX, RAX);
            a.call(rtWrite);
            break;
        case K_CFN:
        case K_PTR:
        {
            // nil, or ^Node: what it points to is not printed, since
            // pointers can go round in a circle.
            int no = a.label(), done = a.label();
            a.test(RAX);
            a.jcc(CC_E, no);
            strValue(t->name);
            a.jmp(done);
            a.bind(no);
            strValue("nil");
            a.bind(done);
            a.mov(RCX, RAX);
            a.call(rtWrite);
            break;
        }
        default:
            break;
        }
    }

    // Name{a = 1, b = "text"}. The struct's address stays on the stack
    // while its fields are written.
    void writeStruct(Type t)
    {
        a.push(RAX);
        std::string text = t->name + "{";
        const std::vector<Field*>& fields = t->st->fields;
        for (size_t k = 0; k < fields.size(); k++)
        {
            Field* f = fields[k];
            text += (k ? ", " : "") + f->name + " = ";
            if (f->type->kind == K_STR) text += "\"";
            writeText(text);
            a.load(RAX, RSP, 0);
            if (f->ck) a.loadC(RAX, f->off, f->ck);
            else loadAt(RAX, f->off, f->type);
            write(f->type);
            text = f->type->kind == K_STR ? "\"" : "";
        }
        writeText(text + "}");
        a.imm(IM_ADD, RSP, 8);
    }

    // [1, 2, 3]. The list (or array address) and the index stay on the
    // stack while the elements are written.
    void writeSeq(Type t)
    {
        Type el = t->elem;
        int esz = t->kind == K_LIST ? itemSize(el) : 8 * slots(el);
        bool quote = el->kind == K_STR;
        int loop = a.label(), done = a.label(), first = a.label();
        a.push(RAX);      // [rsp + 8]: the list or array
        a.pushImm(0);    // [rsp]: the index
        writeText("[");
        a.bind(loop);
        a.load(RAX, RSP, 0);
        if (t->kind == K_LIST)
        {
            a.load(RCX, RSP, 8);
            a.opMem(OM_CMP, RAX, RCX, 8);
        }
        else
        {
            a.imm(IM_CMP, RAX, (int32_t)t->count);
        }
        a.jcc(CC_GE, done);
        a.test(RAX);
        a.jcc(CC_E, first);
        writeText(", ");
        a.bind(first);
        if (quote) writeText("\"");
        a.load(RAX, RSP, 0);
        if (esz != 1) a.imulImm(RAX, RAX, esz);
        if (t->kind == K_LIST)
        {
            a.load(RCX, RSP, 8);
            a.opMem(OM_ADD, RAX, RCX, 0);
        }
        else
        {
            a.opMem(OM_ADD, RAX, RSP, 8);
        }
        if (t->kind == K_LIST) loadItem(RAX, 0, el);
        else loadAt(RAX, 0, el);
        write(el);
        if (quote) writeText("\"");
        a.memImm(IM_ADD, RSP, 0, 1);
        a.jmp(loop);
        a.bind(done);
        writeText("]");
        a.imm(IM_ADD, RSP, 16);
    }

    // An enum with values, rax = its address: Circle(2.5) or Empty
    void writeTagged(Type t)
    {
        EnumDecl* en = t->st->tagged;
        int done = a.label();
        a.push(RAX);
        a.push(RAX);  // twice, to keep the stack lined up for calls
        for (size_t k = 0; k < en->items.size(); k++)
        {
            int next = a.label();
            a.load(RAX, RSP, 0);
            a.load(RAX, RAX, 0);
            a.imm(IM_CMP, RAX, (int32_t)k);
            a.jcc(CC_NE, next);
            writeText(en->items[k]);
            auto& d = en->data[k];
            for (size_t j = 0; j < d.size(); j++)
            {
                writeText(j ? ", " : "(");
                bool quote = d[j]->type->kind == K_STR;
                if (quote) writeText("\"");
                a.load(RAX, RSP, 0);
                loadAt(RAX, d[j]->off, d[j]->type);
                write(d[j]->type);
                if (quote) writeText("\"");
            }
            if (!d.empty()) writeText(")");
            a.jmp(done);
            a.bind(next);
        }
        a.bind(done);
        a.imm(IM_ADD, RSP, 16);
    }

    // A map, rax = its address: {"Ada": 36, "Linus": 21}
    void writeMap(Type t)
    {
        int loop = a.label(), done = a.label(), first = a.label();
        a.push(RAX);      // [rsp + 8]: the map
        a.pushImm(0);    // [rsp]: the index
        writeText("{");
        a.bind(loop);
        a.load(RAX, RSP, 0);
        a.load(RCX, RSP, 8);
        a.load(RCX, RCX, 8 * MAP_KEYS);
        a.opMem(OM_CMP, RAX, RCX, 8);
        a.jcc(CC_GE, done);
        a.test(RAX);
        a.jcc(CC_E, first);
        writeText(", ");
        a.bind(first);
        // the key, then the value: item [rsp] of list k of the map
        for (int k : {MAP_KEYS, MAP_VALS})
        {
            Type el = k == MAP_KEYS ? t->key : t->elem;
            int esz = itemSize(el);
            bool quote = el->kind == K_STR;
            if (k == MAP_VALS) writeText(": ");
            if (quote) writeText("\"");
            a.load(RAX, RSP, 0);
            if (esz != 1) a.imulImm(RAX, RAX, esz);
            a.load(RCX, RSP, 8);
            a.load(RCX, RCX, 8 * k);
            a.opMem(OM_ADD, RAX, RCX, 0);
            loadItem(RAX, 0, el);
            write(el);
            if (quote) writeText("\"");
        }
        a.memImm(IM_ADD, RSP, 0, 1);
        a.jmp(loop);
        a.bind(done);
        writeText("}");
        a.imm(IM_ADD, RSP, 16);
    }
};

// ---------------------------------------------------------------
// PE writer
// ---------------------------------------------------------------

// Where the import table pieces ended up (offsets in the data section).
struct ImportInfo
{
    u32 dir = 0, dirSize = 0;
    u32 iat = 0, iatSize = 0;
    std::vector<u32> slot;  // IAT slot for each function
};

// Append the import table to the data section. rva is the address
// the data section will be loaded at.
static ImportInfo buildImports(Program& p, u32 rva)
{
    Buf& d = p.data;
    ImportInfo r;
    int nd = (int)p.dlls.size();

    // Group functions by DLL.
    std::vector<std::vector<int>> by(nd);
    for (int i = 0; i < (int)p.funcs.size(); i++)
        by[p.funcs[i].dll].push_back(i);
    r.slot.resize(p.funcs.size());

    // One 20-byte descriptor per DLL, then an empty one.
    d.align(8);
    r.dir = (u32)d.size();
    r.dirSize = 20 * (nd + 1);
    d.zeros(r.dirSize);

    // Lookup tables (read by the loader) and address tables (filled
    // by the loader). Each is a zero-terminated list of 8-byte slots.
    std::vector<u32> ilt(nd), iat(nd);
    for (int k = 0; k < nd; k++)
    {
        ilt[k] = (u32)d.size();
        d.zeros(8 * (by[k].size() + 1));
    }
    r.iat = (u32)d.size();
    for (int k = 0; k < nd; k++)
    {
        iat[k] = (u32)d.size();
        for (size_t j = 0; j < by[k].size(); j++)
            r.slot[by[k][j]] = iat[k] + 8 * (u32)j;
        d.zeros(8 * (by[k].size() + 1));
    }
    r.iatSize = (u32)d.size() - r.iat;

    // Hint/name entries: 2-byte hint, name, zero byte.
    for (int k = 0; k < nd; k++)
    {
        for (size_t j = 0; j < by[k].size(); j++)
        {
            d.align(2);
            u32 at = (u32)d.size();
            d.w(0);
            d.str(p.funcs[by[k][j]].name);
            d.b(0);
            d.set64(ilt[k] + 8 * j, rva + at);
            d.set64(iat[k] + 8 * j, rva + at);
        }
    }

    // DLL names and descriptors.
    for (int k = 0; k < nd; k++)
    {
        u32 name = (u32)d.size();
        d.str(p.dlls[k]);
        d.b(0);
        u32 at = r.dir + 20 * k;
        d.set32(at + 0, rva + ilt[k]);   // OriginalFirstThunk
        d.set32(at + 12, rva + name);    // Name
        d.set32(at + 16, rva + iat[k]);  // FirstThunk
    }
    return r;
}

static void section(Buf& f, const char* name, u32 vsize, u32 rva,
                    u32 rawSize, u32 rawAt, u32 flags)
{
    char n[8] = {};
    memcpy(n, name, strnlen(name, 8));
    for (char ch : n) f.b((u8)ch);
    f.dw(vsize);
    f.dw(rva);
    f.dw(rawSize);
    f.dw(rawAt);
    f.dw(0);  // relocations
    f.dw(0);  // line numbers
    f.w(0);
    f.w(0);
    f.dw(flags);
}

// Lay out the program and return the bytes of the .exe.
// entry is the offset of the first instruction in the code.
// gui: a windows-only program (no console window opens with it).
static std::vector<u8> writePe(Program& p, u32 entry, bool gui)
{
    const u32 falign = 0x200;
    const u32 salign = 0x1000;
    const u64 base = 0x140000000;
    const int nsec = p.bss ? 2 : 1;

    // One section holds the code, then the read-only data and the
    // import table. The loader makes the import table writable while
    // it fills it in. Global variables, if any, get a second section
    // that is zeros in memory and nothing in the file.
    u32 hdrSize = alignUp(0x40 + 4 + 20 + 240 + 40 * nsec, falign);
    u32 textRva = salign;
    p.code.align(16);
    u32 codeSize = (u32)p.code.size();
    u32 dataRva = textRva + codeSize;

    ImportInfo ii = buildImports(p, dataRva);
    u32 size = codeSize + (u32)p.data.size();
    u32 raw = alignUp(size, falign);
    u32 bssRva = textRva + alignUp(size, salign);
    u32 imageSize = bssRva + alignUp(p.bss, salign);

    // Patch RIP-relative offsets. They count from the next instruction.
    for (Fix& x : p.fixes)
    {
        u32 target = dataRva;
        if (x.kind == Fix::Data) target += (u32)x.target;
        else if (x.kind == Fix::Bss) target = bssRva + (u32)x.target;
        else target += ii.slot[x.target];
        u32 next = textRva + (u32)x.at + 4 + x.tail;
        p.code.set32(x.at, target - next);
    }

    Buf f;

    // DOS header: just "MZ" and the offset of the PE header.
    f.w(0x5A4D);
    f.zeros(0x3A);
    f.dw(0x40);

    // PE signature and COFF header.
    f.dw(0x00004550);
    f.w(0x8664);  // x86-64
    f.w(nsec);
    f.dw(0);      // timestamp
    f.dw(0);      // symbol table
    f.dw(0);      // symbol count
    f.w(240);     // optional header size
    f.w(0x0023);  // executable, no relocations, large address aware

    // Optional header (PE32+).
    f.w(0x20B);
    f.b(1);
    f.b(0);
    f.dw(raw);  // size of code
    f.dw(0);    // size of initialized data
    f.dw(alignUp(p.bss, falign));  // size of uninitialized data
    f.dw(textRva + entry);
    f.dw(textRva);
    f.qw(base);
    f.dw(salign);
    f.dw(falign);
    f.w(6); f.w(0);  // OS version
    f.w(0); f.w(0);  // image version
    f.w(6); f.w(0);  // subsystem version
    f.dw(0);
    f.dw(imageSize);
    f.dw(hdrSize);
    f.dw(0);         // checksum
    f.w(gui ? 2 : 3);  // windows or console subsystem
    f.w(0x8100);     // NX compatible, terminal server aware
    f.qw(0x800000);  // stack reserve: 8 MB, room for deep recursion
    f.qw(0x1000);    // stack commit
    f.qw(0x100000);  // heap reserve
    f.qw(0x1000);    // heap commit
    f.dw(0);
    f.dw(16);        // number of data directories

    for (int i = 0; i < 16; i++)
    {
        if (i == 1)
        {
            f.dw(dataRva + ii.dir);
            f.dw(ii.dirSize);
        }
        else if (i == 12)
        {
            f.dw(dataRva + ii.iat);
            f.dw(ii.iatSize);
        }
        else
        {
            f.dw(0);
            f.dw(0);
        }
    }

    section(f, ".text", size, textRva, raw, hdrSize,
            0x60000060);  // code, initialized data, execute, read
    if (p.bss)
    {
        section(f, ".bss", p.bss, bssRva, 0, 0,
                0xC0000080);  // uninitialized data, read, write
    }

    f.zeros(hdrSize - f.size());
    f.d.insert(f.d.end(), p.code.d.begin(), p.code.d.end());
    f.d.insert(f.d.end(), p.data.d.begin(), p.data.d.end());
    f.zeros(raw - size);
    return f.d;
}

// ---------------------------------------------------------------
// Driver
// ---------------------------------------------------------------

static bool readFile(const std::string& path, std::string& out)
{
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    fclose(f);
    return true;
}

// ---------------------------------------------------------------
// Speed build: LLVM IR
// ---------------------------------------------------------------
//
// 'smolder --speed game.smd' writes the checked program as LLVM IR, and
// LLVM's clang (-O2) and lld make the .exe with the small run time
// below. Like the lite build, it needs no C library: only kernel32.
// The lite build is Smolder's own code generator above (Gen); this one
// trades build time for speed. It covers the core of the language so
// far, and says clearly when a program uses something it cannot do yet.

static const char* speedRt = R"RT(
typedef long long i64;
typedef unsigned long long u64;
typedef unsigned short u16;
typedef struct { char* data; i64 len; i64 cap; } List;
__declspec(dllimport) void* __stdcall GetStdHandle(unsigned);
__declspec(dllimport) int __stdcall WriteFile(void*, const void*, unsigned, unsigned*, void*);
__declspec(dllimport) void __stdcall ExitProcess(unsigned);
__declspec(dllimport) int __stdcall SetThreadStackGuarantee(unsigned long*);
__declspec(dllimport) void* __stdcall SetUnhandledExceptionFilter(void*);
__declspec(dllimport) void* __stdcall AddVectoredExceptionHandler(unsigned long, void*);
static u64 strlen_rt(const char* s) { u64 n = 0; while (s[n]) n++; return n; }
__declspec(dllimport) void* __stdcall GetProcessHeap(void);
__declspec(dllimport) void* __stdcall HeapAlloc(void*, unsigned, u64);
__declspec(dllimport) void* __stdcall HeapReAlloc(void*, unsigned, void*, u64);
__declspec(dllimport) int __stdcall HeapFree(void*, unsigned, void*);
int _fltused = 0;

void* memcpy(void* d, const void* s, u64 n) { char* a = d; const char* b = s; while (n--) *a++ = *b++; return d; }
void* memmove(void* d, const void* s, u64 n) {
    char* a = d; const char* b = s;
    if (a < b) while (n--) *a++ = *b++; else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}
// Big fills (a list filled in one pass) use rep stosb, the CPU's own fill.
void* memset(void* d, int c, u64 n) {
    void* r = d;
    if (n < 256) {
        char* a = d;
        while (n--) *a++ = (char)c;
        return r;
    }
    __asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
    return r;
}

static void* heap;
static char out[32768];
static i64 outn;
static void raw(int to_err, const char* p, i64 n) {
    unsigned done;
    WriteFile(GetStdHandle(to_err ? (unsigned)-12 : (unsigned)-11), p, (unsigned)n, &done, 0);
}
void smd_flush(void) { if (outn) raw(0, out, outn); outn = 0; }
void smd_write(const char* p, i64 n) {
    if (outn + n > (i64)sizeof out) { smd_flush(); if (n > (i64)sizeof out) { raw(0, p, n); return; } }
    memcpy(out + outn, p, (u64)n);
    outn += n;
}
static void w(const char* s) { i64 n = 0; while (s[n]) n++; smd_write(s, n); }
static int int_text(i64 v, char* b) {
    char t[24]; int n = 0; u64 u = v < 0 ? (u64)0 - (u64)v : (u64)v;
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    int k = 0;
    if (v < 0) b[k++] = '-';
    while (n) b[k++] = t[--n];
    return k;
}
void smd_print_int(i64 v) { char b[24]; smd_write(b, int_text(v, b)); }
void smd_print_bool(i64 v) { w(v ? "true" : "false"); }
void smd_print_f64(double x) {
    if (x != x) { w("nan"); return; }
    if (x < 0) { w("-"); x = -x; }
    if (x > 1.7976931348623157e308) { w("inf"); return; }
    i64 e = 0;
    if (x != 0 && (x >= 1e15 || x < 0.0001)) {
        while (x >= 10) { x /= 10; e++; }
        while (x < 1) { x *= 10; e--; }
    }
    u64 ip = (u64)x;
    u64 frac = (u64)((x - (double)ip) * 1e6 + 0.5);
    if (frac >= 1000000) { ip++; frac -= 1000000; }
    if (e && ip == 10) { ip = 1; e++; }
    smd_print_int((i64)ip);
    if (frac) {
        char b[8]; int k = 6;
        while (frac % 10 == 0) { frac /= 10; k--; }
        for (int j = k - 1; j >= 0; j--) { b[j] = (char)('0' + frac % 10); frac /= 10; }
        w(".");
        smd_write(b, k);
    }
    if (e) { w("e"); smd_print_int(e); }
}
void smd_line_end(void) { w("\n"); smd_flush(); }

// ---- text built in memory: print lines and "{...}" strings ----
typedef struct { char* p; i64 n; i64 cap; } Buf;
void* smd_alloc(i64 n);
__declspec(dllimport) void __stdcall AcquireSRWLockExclusive(void*);
__declspec(dllimport) void __stdcall ReleaseSRWLockExclusive(void*);
static void* out_lock;
void smd_b_str(Buf* b, const char* p, i64 n);
// The "{...}" string made last, and the room after it. A string made
// starting with that one (s = s + "x") takes it over and goes on in the
// room, so a loop of joins is not a copy of the whole string each time.
// Only one string can take it: last_p is cleared when it is taken.
static char* last_p;
static i64 last_n, last_cap;
void smd_b_start(Buf* b, char* p, i64 n) {
    if (p && p == last_p && n == last_n) {
        b->p = p;
        b->n = n;
        b->cap = last_cap;
        last_p = 0;
        return;
    }
    smd_b_str(b, p, n);
}
void smd_b_keep(Buf* b) {
    last_p = b->p;
    last_n = b->n;
    last_cap = b->cap;
}
// Strings are freed by the library's _smolder_gc_note (see there).
static i64 gc_state[7];
static int threaded;     // set once a thread has started
static void* str_lock;
void smd_panic(i64 kind, i64 a, i64 b, const char* where, i64 wn);
__declspec(dllimport) void* __stdcall HeapCreate(unsigned, u64, u64);
void gc_note(i64 st, i64 low, i64 start, i64 size) __asm__("smd._smolder_gc_note");
// Every register goes in roots first, with the text being copied, so
// what they point to is seen; the stack is looked at from roots up.
__attribute__((noinline)) static void gc_add_slow(void* q, i64 size, const void* keep) {
    u64 roots[32] __attribute__((aligned(16)));
    __asm__ volatile(
        "movq %%rbx, 0(%0)\n movq %%rsi, 8(%0)\n movq %%rdi, 16(%0)\n movq %%rbp, 24(%0)\n"
        "movq %%r12, 32(%0)\n movq %%r13, 40(%0)\n movq %%r14, 48(%0)\n movq %%r15, 56(%0)\n"
        "movdqu %%xmm6, 64(%0)\n movdqu %%xmm7, 80(%0)\n movdqu %%xmm8, 96(%0)\n movdqu %%xmm9, 112(%0)\n"
        "movdqu %%xmm10, 128(%0)\n movdqu %%xmm11, 144(%0)\n movdqu %%xmm12, 160(%0)\n"
        "movdqu %%xmm13, 176(%0)\n movdqu %%xmm14, 192(%0)\n movdqu %%xmm15, 208(%0)\n"
        :: "r"(roots) : "memory");
    roots[28] = (u64)keep;
    roots[29] = (u64)q;
    gc_note((i64)gc_state, (i64)roots, (i64)q, size);
    __asm__ volatile("" :: "r"(roots) : "memory");
}
// Most of the time there is room in the table and no need to free yet.
static inline void gc_add(void* q, i64 size, const void* keep) {
    i64 n = gc_state[1];
    if (n < gc_state[2] && gc_state[3] + size <= gc_state[4]) {
        i64* t = (i64*)gc_state[0];
        t[2 * n] = (i64)q;
        t[2 * n + 1] = (i64)q + size;
        gc_state[1] = n + 1;
        gc_state[3] += size;
        return;
    }
    gc_add_slow(q, size, keep);
}
// A string's room: from 64 KB blocks of the strings' own heap, taken in
// turn; a long string gets a block of its own. A block is freed once no
// string in it is used.
#define CHUNK 65536
// Each thread has its own block to take from, so only a new block
// needs the lock. Before any thread starts, there is just `first`.
typedef struct { char* p; char* end; } Cur;
static Cur first;
static unsigned tls_slot;
__declspec(dllimport) unsigned __stdcall TlsAlloc(void);
__declspec(dllimport) void* __stdcall TlsGetValue(unsigned);
__declspec(dllimport) int __stdcall TlsSetValue(unsigned, void*);
static Cur* cur_of_thread(void) {
    Cur* c;
    if (tls_slot < 64)
        __asm__("movq %%gs:(%1), %0" : "=r"(c) : "r"((u64)0x1480 + 8 * (u64)tls_slot));
    else
        c = (Cur*)TlsGetValue(tls_slot);
    if (!c) {
        c = (Cur*)HeapAlloc(GetProcessHeap(), 8, sizeof(Cur));
        TlsSetValue(tls_slot, c);
    }
    return c;
}
static char* str_take(Cur* c, i64 n, const void* keep);
// A new block: with threads, one at a time, since the table is shared
// and freeing pauses the other threads (see _smolder_gc_stop).
static char* str_alloc(i64 n, const void* keep) {
    n = (n + 15) & ~(i64)15;
    Cur* c = threaded ? cur_of_thread() : &first;
    if (n <= c->end - c->p) {
        char* r = c->p;
        c->p += n;
        return r;
    }
    if (!threaded) return str_take(c, n, keep);
    AcquireSRWLockExclusive(&str_lock);
    char* r = str_take(c, n, keep);
    ReleaseSRWLockExclusive(&str_lock);
    return r;
}
static char* str_take(Cur* c, i64 n, const void* keep) {
    if (!gc_state[6]) gc_state[6] = (i64)HeapCreate(0, 0, 0);
    i64 size = n >= CHUNK / 4 ? n : CHUNK;
    char* q = (char*)HeapAlloc((void*)gc_state[6], 0, (u64)size);
    if (!q) smd_panic(3, 0, 0, "", 0);
    gc_add(q, size, keep);
    if (size == CHUNK) {
        c->p = q + n;
        c->end = q + size;
    }
    return q;
}
void smd_b_str(Buf* b, const char* p, i64 n) {
    if (b->n + n > b->cap) {
        i64 cap = b->cap ? b->cap * 2 : 64;
        while (cap < b->n + n) cap *= 2;
        char* q = str_alloc(cap, p);
        if (b->n) memcpy(q, b->p, (u64)b->n);
        b->p = q;
        b->cap = cap;
    }
    memcpy(b->p + b->n, p, (u64)n);
    b->n += n;
}
void smd_b_int(Buf* b, i64 v) { char t[24]; smd_b_str(b, t, int_text(v, t)); }
void smd_b_bool(Buf* b, i64 v) { smd_b_str(b, v ? "true" : "false", v ? 4 : 5); }
void smd_b_byte(Buf* b, i64 c) { char ch = (char)c; smd_b_str(b, &ch, 1); }
// The same steps as _smolder_write_float in the lite build.
void smd_b_f64(Buf* b, double x) {
    if (x != x) { smd_b_str(b, "nan", 3); return; }
    if (x < 0.0) { smd_b_str(b, "-", 1); x = -x; }
    if (x != 0.0 && x == x * 2.0) { smd_b_str(b, "inf", 3); return; }
    i64 e = 0;
    if (x != 0.0 && (x >= 1.0e15 || x < 0.0001)) {
        while (x >= 10.0) { x = x / 10.0; e++; }
        while (x < 1.0) { x = x * 10.0; e--; }
    }
    i64 whole = (i64)x;
    i64 frac = (i64)((x - (double)whole) * 1000000.0 + 0.5);
    if (frac >= 1000000) { whole++; frac -= 1000000; }
    if (e && whole == 10) { whole = 1; e++; }
    smd_b_int(b, whole);
    if (frac > 0) {
        i64 places = 6;
        while (frac % 10 == 0) { frac /= 10; places--; }
        i64 digits = 1, t = frac;
        while (t >= 10) { t /= 10; digits++; }
        smd_b_str(b, ".", 1);
        while (digits < places) { smd_b_str(b, "0", 1); digits++; }
        smd_b_int(b, frac);
    }
    if (e != 0) { smd_b_str(b, "e", 1); smd_b_int(b, e); }
}
// print: the whole line at once, so lines from threads do not mix.
void smd_b_line(Buf* b, i64 newline) {
    if (newline) smd_b_str(b, "\n", 1);
    AcquireSRWLockExclusive(&out_lock);
    smd_write(b->p, b->n);
    if (newline) smd_flush();
    ReleaseSRWLockExclusive(&out_lock);
}

// ---- lists ----
void smd_panic(i64 kind, i64 a, i64 b, const char* where, i64 wn);
void* smd_list_insert(List* l, i64 i, i64 size, const char* where, i64 wn);
void smd_list_remove(List* l, i64 i, i64 size, const char* where, i64 wn) {
    if ((u64)i >= (u64)l->len) smd_panic(0, i, l->len, where, wn);
    memmove(l->data + i * size, l->data + (i + 1) * size, (u64)((l->len - i - 1) * size));
    l->len--;
}
void smd_list_free(List* l);

// ---- files, input, time, threads ----
__declspec(dllimport) void* __stdcall CreateFileW(const u16*, unsigned, unsigned, void*, unsigned, unsigned, void*);
__declspec(dllimport) int __stdcall MultiByteToWideChar(unsigned, unsigned, const char*, int, u16*, int);
__declspec(dllimport) int __stdcall ReadFile(void*, void*, unsigned, unsigned*, void*);
__declspec(dllimport) int __stdcall CloseHandle(void*);
__declspec(dllimport) unsigned __stdcall GetFileAttributesW(const u16*);
__declspec(dllimport) int __stdcall DeleteFileW(const u16*);
__declspec(dllimport) int __stdcall QueryPerformanceCounter(i64*);
__declspec(dllimport) int __stdcall QueryPerformanceFrequency(i64*);
__declspec(dllimport) void __stdcall Sleep(unsigned);
__declspec(dllimport) char* __stdcall GetCommandLineA(void);
__declspec(dllimport) void* __stdcall CreateThread(void*, u64, void*, void*, unsigned, unsigned*);
__declspec(dllimport) unsigned __stdcall SetFilePointer(void*, long, long*, unsigned);
char* smd_cstr(const char* p, i64 n) {
    char* c = (char*)smd_alloc(n + 1);
    memcpy(c, p, (u64)n);
    return c;
}
void smd_free(void* p);
// A file name as Windows' wide text (UTF-16, a 0 at the end), so names
// with any letters work. Freed by the caller.
static u16* smd_wide(const char* p, i64 n) {
    u16* w = (u16*)smd_alloc(2 * n + 2);
    int got = n ? MultiByteToWideChar(65001, 0, p, (int)n, w, (int)n) : 0;
    w[got] = 0;
    return w;
}
void smd_read_file(Buf* b, const char* name, i64 nn) {
    u16* c = smd_wide(name, nn);
    void* h = CreateFileW(c, 0x80000000, 1, 0, 3, 0x80, 0);
    smd_free(c);
    if (h == (void*)-1) return;
    char t[4096];  // small: the speed build has no stack probes
    unsigned got;
    while (ReadFile(h, t, sizeof t, &got, 0) && got) smd_b_str(b, t, got);
    CloseHandle(h);
}
i64 smd_write_file(const char* name, i64 nn, const char* p, i64 n, i64 append) {
    u16* c = smd_wide(name, nn);
    void* h = CreateFileW(c, 0x40000000, 0, 0, append ? 4 : 2, 0x80, 0);
    smd_free(c);
    if (h == (void*)-1) return 0;
    if (append) SetFilePointer(h, 0, 0, 2);
    // WriteFile takes at most 4 GB at a time: write a GB at a time.
    int ok = 1;
    while (ok && n > 0) {
        unsigned done = 0, part = n > (1 << 30) ? 1 << 30 : (unsigned)n;
        ok = WriteFile(h, p, part, &done, 0) && done;
        p += done;
        n -= done;
    }
    CloseHandle(h);
    return ok;
}
i64 smd_file_exists(const char* name, i64 nn) {
    u16* c = smd_wide(name, nn);
    i64 r = GetFileAttributesW(c) != 0xFFFFFFFF;
    smd_free(c);
    return r;
}
i64 smd_delete_file(const char* name, i64 nn) {
    u16* c = smd_wide(name, nn);
    i64 r = DeleteFileW(c) != 0;
    smd_free(c);
    return r;
}
void smd_read_chunk(Buf* b) {
    char t[4096];
    unsigned got = 0;
    smd_flush();
    if (ReadFile(GetStdHandle((unsigned)-10), t, sizeof t, &got, 0) && got) smd_b_str(b, t, got);
}
static i64 t0, freq;
i64 smd_time_ms(void) {
    i64 now;
    if (!freq) { QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&t0); }
    QueryPerformanceCounter(&now);
    return (now - t0) * 1000 / freq;
}
i64 smd_time_seed(void) { i64 now; QueryPerformanceCounter(&now); return now; }
i64 smd_qpc_freq(void) { i64 f; QueryPerformanceFrequency(&f); return f; }
void smd_sleep(i64 ms) { smd_flush(); Sleep((unsigned)ms); }
void smd_cmdline(Buf* b) { char* c = GetCommandLineA(); i64 n = 0; while (c[n]) n++; smd_b_str(b, c, n); }
void smd_cstr_text(Buf* b, const char* c) { i64 n = 0; while (c[n]) n++; smd_b_str(b, c, n); }
void smd_exit(i64 code) { smd_flush(); ExitProcess((unsigned)code); }
__declspec(dllimport) short __stdcall GetAsyncKeyState(int);
static unsigned char was_down[256];
i64 smd_key(i64 k) { return (GetAsyncKeyState((int)k) & 0x8000) != 0; }
i64 smd_key_pressed(i64 k) {
    int down = (GetAsyncKeyState((int)k) & 0x8000) != 0;
    int pressed = down && !was_down[k & 255];
    was_down[k & 255] = (unsigned char)down;
    return pressed;
}
// A thread runs a fn value: its record starts with the code, which
// takes the record first.
static unsigned __stdcall thread_start(void* rec) {
    void (*code)(void*) = *(void (**)(void*))rec;
    code(rec);
    return 0;
}
i64 smd_spawn(void* rec) {
    if (!threaded) {
        tls_slot = TlsAlloc();
        TlsSetValue(tls_slot, &first);
        threaded = 1;
    }
    return (i64)CreateThread(0, 0, (void*)thread_start, rec, 0, 0); }

i64 smd_str_eq(const char* a, i64 an, const char* b, i64 bn) {
    if (an != bn) return 0;
    for (i64 i = 0; i < an; i++) if (a[i] != b[i]) return 0;
    return 1;
}

void smd_panic(i64 kind, i64 a, i64 b, const char* where, i64 wn) {
    smd_flush();
    char t[160]; int n = 0;
    for (i64 i = 0; i < wn && n < 100; i++) t[n++] = where[i];
    const char* m0 = kind == 0 || kind == 5 ? "index " : kind == 1 ? "pop() on an empty list" :
                     kind == 2 ? "division by zero" : kind == 3 ? "out of memory" :
                     kind == 6 ? "slice from " : kind == 7 ? "this function value was never set" : "the pointer is nil";
    for (int i = 0; m0[i]; i++) t[n++] = m0[i];
    if (kind == 0 || kind == 5 || kind == 6) {
        n += int_text(a, t + n);
        const char* m1 = kind == 0 ? " is outside the list (length " : kind == 5 ? " is outside the string (length " : " to ";
        for (int i = 0; m1[i]; i++) t[n++] = m1[i];
        n += int_text(b, t + n);
        const char* m2 = kind == 6 ? " is outside the string" : ")";
        for (int i = 0; m2[i]; i++) t[n++] = m2[i];
    }
    t[n++] = '\n';
    raw(1, t, n);
    ExitProcess(1);
}

void* smd_alloc(i64 n) {
    void* p = HeapAlloc(heap, 8, (u64)(n ? n : 1));
    if (!p) smd_panic(3, 0, 0, "", 0);
    return p;
}
void smd_free(void* p) { if (p) HeapFree(heap, 0, p); }
List* smd_list_new(void) { return (List*)smd_alloc(sizeof(List)); }
void* smd_list_add(List* l, i64 size) {
    if (l->len == l->cap) {
        i64 cap = l->cap ? l->cap * 2 : 8;
        // No zeroing: every added item is written straight away.
        char* d = l->data ? (char*)HeapReAlloc(heap, 0, l->data, (u64)(cap * size))
                          : (char*)HeapAlloc(heap, 0, (u64)(cap * size));
        if (!d) smd_panic(3, 0, 0, "", 0);
        l->data = d;
        l->cap = cap;
    }
    return l->data + size * l->len++;
}
// Room for n more items, so the next n adds need no new memory.
void smd_list_reserve(List* l, i64 n, i64 size) {
    i64 need = l->len + n;
    if (need <= l->cap) return;
    i64 cap = l->cap ? l->cap : 8;
    while (cap < need) cap *= 2;
    char* d = l->data ? (char*)HeapReAlloc(heap, 0, l->data, (u64)(cap * size))
                      : (char*)HeapAlloc(heap, 0, (u64)(cap * size));
    if (!d) smd_panic(3, 0, 0, "", 0);
    l->data = d;
    l->cap = cap;
}
void* smd_list_pop(List* l, i64 size, const char* where, i64 wn) {
    if (l->len == 0) smd_panic(1, 0, 0, where, wn);
    return l->data + size * --l->len;
}
void* smd_list_insert(List* l, i64 i, i64 size, const char* where, i64 wn) {
    if ((u64)i > (u64)l->len) smd_panic(0, i, l->len, where, wn);
    smd_list_add(l, size);
    memmove(l->data + (i + 1) * size, l->data + i * size, (u64)((l->len - 1 - i) * size));
    return l->data + i * size;
}
void smd_list_free(List* l) {
    if (l->data) HeapFree(heap, 0, l->data);
    l->data = 0;
    l->len = 0;
    l->cap = 0;
}

// Windows calls this when the program crashes: say what happened.
static long __stdcall smd_crash(void** info) {
    unsigned code = **(unsigned**)info;
    const char* m = code == 0xC00000FD ? "stack overflow: too many calls inside each other (a function that never stops calling itself?)"
                  : code == 0xC0000005 ? "the program used memory it does not own"
                  : code == 0xC0000094 ? "division by zero"
                  : code == 0xC0000095 ? "a number got too big"
                  : "the program crashed";
    smd_flush();
    raw(1, "error: ", 7);
    raw(1, m, (i64)strlen_rt(m));
    raw(1, "\n", 1);
    ExitProcess(1);
    return 0;
}

// Windows asks this one first. It takes stack overflows only: by the
// time the last-chance filter would run, a deep enough overflow has left
// no room to run it (and it would quietly exit).
static long __stdcall smd_overflow(void** info) {
    if (**(unsigned**)info == 0xC00000FD) return smd_crash(info);
    return 0;
}

extern i64 smd_main(void);
void smd_start(void) {
    heap = GetProcessHeap();
    unsigned long room = 65536;
    SetThreadStackGuarantee(&room);
    SetUnhandledExceptionFilter(smd_crash);
    AddVectoredExceptionHandler(1, smd_overflow);
    i64 code = smd_main();
    smd_flush();
    ExitProcess((unsigned)code);
}
)RT";

// The speed runtime; with --gc-test its string blocks are tiny, so they
// are freed far more often.
static std::string runtimeText()
{
    std::string rt = speedRt;
    if (gcTest) rt.replace(rt.find("CHUNK 65536"), 11, "CHUNK 256");
    return rt;
}

// What the run time takes from kernel32 (more come from 'extern'
// declarations, and make the list for each build).
static const char* speedKernel32[] = {
    "GetStdHandle", "WriteFile", "ExitProcess", "GetProcessHeap", "HeapCreate", "HeapAlloc", "HeapReAlloc",
    "SetThreadStackGuarantee", "SetUnhandledExceptionFilter", "AddVectoredExceptionHandler",
    "HeapFree", "TlsAlloc", "TlsGetValue", "TlsSetValue", "AcquireSRWLockExclusive", "ReleaseSRWLockExclusive", "CreateFileW", "ReadFile",
    "CloseHandle", "GetFileAttributesW", "DeleteFileW", "MultiByteToWideChar", "QueryPerformanceCounter",
    "QueryPerformanceFrequency", "Sleep", "GetCommandLineA", "CreateThread", "SetFilePointer",
};

struct LLGen
{
    Module& m;
    std::string out;       // types, globals and functions of the .ll file
    std::string body;      // the current function's instructions
    std::string allocas;   // its stack slots, put in its first block
    int tmp = 0, lab = 0, nstr = 0;
    bool term = false;     // the current block has ended
    bool threaded = false; // the program starts threads
    std::set<Expr*> unchecked;  // list indexes already checked before their loop (see hoist)
    // In such a loop, when its lists were found to be different lists:
    // which list each index reads or writes, so LLVM knows a write to one
    // never changes another (", !alias.scope !n, !noalias !m").
    std::map<Expr*, std::string> scopes;
    std::string meta;  // the metadata for those, put at the end
    int nmeta = 1000;
    std::map<Var*, std::string> slots;
    std::set<Var*> packedRefs;
    std::map<std::string, std::string> strs;
    std::map<Var*, std::string> globals;
    std::map<std::string, std::set<std::string>> imports;  // DLL -> functions used
    std::set<std::string> declared;                         // extern functions declared
    std::set<Fn*> valueFns;       // plain functions used as values: they get a wrapper
    std::map<Type, std::string> writers;  // printers of structs, lists, ...
    std::vector<Type> writerTodo;
    std::map<Type, std::string> enumTables;
    Fn* cur = nullptr;
    Fn initDummy;
    struct Loop { std::string cont, brk, label; size_t depth; };
    std::vector<Loop> loops;
    std::vector<std::vector<Stmt*>> defers;
    bool console = false;  // colours or the cursor were changed

    explicit LLGen(Module& mod) : m(mod)
    {
        for (const char* f : speedKernel32) imports["kernel32.dll"].insert(f);
        imports["user32.dll"].insert("GetAsyncKeyState");
    }

    [[noreturn]] void no(Pos p, const std::string& what)
    {
        fail(p, "the speed build cannot do " + what + " yet; build without --speed");
    }

    // ---- small pieces of IR ----

    static std::string ty(Type t)
    {
        if (isFloat(t)) return "double";
        if (t->kind == K_STR) return "{ptr, i64}";
        if (t->kind == K_PTR || t->kind == K_LIST || t->kind == K_FN || isBlock(t)) return "ptr";
        if (t == TY_VOID) return "void";
        return "i64";
    }
    std::string fresh() { return "%t" + std::to_string(++tmp); }
    std::string label() { return "L" + std::to_string(++lab); }
    void ins(const std::string& s)
    {
        if (term)
        {
            body += label() + ":\n";
            term = false;
        }
        body += "  " + s + "\n";
    }
    std::string val(const std::string& rhs)
    {
        std::string r = fresh();
        ins(r + " = " + rhs);
        return r;
    }
    void br(const std::string& l)
    {
        ins("br label %" + l);
        term = true;
    }
    void cbr(const std::string& c, const std::string& a, const std::string& b)
    {
        ins("br i1 " + c + ", label %" + a + ", label %" + b);
        term = true;
    }
    void bind(const std::string& l)
    {
        if (!term) br(l);
        body += l + ":\n";
        term = false;
    }
    std::string slot(const std::string& type)
    {
        std::string r = "%s" + std::to_string(++tmp);
        allocas += "  " + r + " = alloca " + type + ", align 8\n";
        return r;
    }
    std::string blockSlot(Type t) { return slot("[" + std::to_string(std::max(1, t->slots)) + " x i64]"); }
    std::string gep(const std::string& p, int off)
    {
        if (!off) return p;
        return val("getelementptr i8, ptr " + p + ", i64 " + std::to_string(off));
    }
    std::string gepv(const std::string& p, const std::string& off)
    {
        return val("getelementptr i8, ptr " + p + ", i64 " + off);
    }

    // The address of item i in a block of items: data + i * size.
    std::string itemAt(const std::string& data, const std::string& i, int size)
    {
        std::string off = val("mul i64 " + i + ", " + itos(size));
        return gepv(data, off);
    }
    static std::string fbits(int64_t bits)
    {
        char b[32];
        snprintf(b, sizeof b, "0x%016llX", (unsigned long long)bits);
        return b;
    }
    // md: ", !tbaa !102" for a list's header, ", !tbaa !104" for a list's items,
    // so LLVM knows that writing an item never changes the list's length.
    std::string load(Type t, const std::string& a, bool pk = false, const std::string& md = "")
    {
        if (isBlock(t)) return a;
        if (pk && t == TY_F32) return val("fpext float " + val("load float, ptr " + a + md) + " to double");
        if (pk && packed(t))
        {
            std::string b = val("load i8, ptr " + a + md);
            return val(std::string(t->kind == K_INT && !t->unsig ? "sext" : "zext") + " i8 " + b + " to i64");
        }
        return val("load " + ty(t) + ", ptr " + a + md);
    }
    std::string hload(Type t, const std::string& a) { return load(t, a, false, HEAD); }
    static constexpr const char* HEAD = ", !tbaa !102";
    static constexpr const char* ITEM = ", !tbaa !104";
    void copy(const std::string& d, const std::string& s, Type t)
    {
        ins("call void @llvm.memcpy.p0.p0.i64(ptr " + d + ", ptr " + s + ", i64 " +
            std::to_string(8 * t->slots) + ", i1 false)");
    }
    void store(Type t, const std::string& a, const std::string& v, bool pk = false, const std::string& md = "")
    {
        if (isBlock(t))
        {
            copy(a, v, t);
        }
        else if (pk && t == TY_F32)
        {
            ins("store float " + val("fptrunc double " + v + " to float") + ", ptr " + a + md);
        }
        else if (pk && packed(t))
        {
            std::string b = val("trunc i64 " + v + " to i8");
            ins("store i8 " + b + ", ptr " + a + md);
        }
        else
        {
            ins("store " + ty(t) + " " + v + ", ptr " + a + md);
        }
    }
    std::string cut(Type t, const std::string& v)
    {
        if (!isSmall(t)) return v;
        std::string n = "i" + std::to_string(t->bits);
        std::string c = val("trunc i64 " + v + " to " + n);
        return val(std::string(t->unsig ? "zext " : "sext ") + n + " " + c + " to i64");
    }
    std::string zero(Type t)
    {
        if (isFloat(t)) return "0.0";
        if (t->kind == K_STR) return "zeroinitializer";
        if (ty(t) == "ptr") return "null";
        return "0";
    }
    static std::string itos(int64_t n) { return std::to_string(n); }

    // C types, for extern functions and extern struct fields.
    static std::string cty(int ck)
    {
        switch (ck)
        {
        case CK_U8: case CK_I8: case CK_BOOL: return "i8";
        case CK_U16: case CK_I16: return "i16";
        case CK_U32: case CK_I32: return "i32";
        case CK_F32: return "float";
        case CK_F64: return "double";
        case CK_STR: return "ptr";
        default: return "i64";
        }
    }
    // A C value made a Smolder one, and back.
    std::string fromC(int ck, const std::string& v)
    {
        switch (ck)
        {
        case CK_U8: case CK_BOOL: return val("zext i8 " + v + " to i64");
        case CK_I8: return val("sext i8 " + v + " to i64");
        case CK_U16: return val("zext i16 " + v + " to i64");
        case CK_I16: return val("sext i16 " + v + " to i64");
        case CK_U32: return val("zext i32 " + v + " to i64");
        case CK_I32: return val("sext i32 " + v + " to i64");
        case CK_F32: return val("fpext float " + v + " to double");
        default: return v;
        }
    }
    std::string toC(int ck, const std::string& v)
    {
        switch (ck)
        {
        case CK_U8: case CK_I8: case CK_BOOL: return val("trunc i64 " + v + " to i8");
        case CK_U16: case CK_I16: return val("trunc i64 " + v + " to i16");
        case CK_U32: case CK_I32: return val("trunc i64 " + v + " to i32");
        case CK_F32: return val("fptrunc double " + v + " to float");
        default: return v;
        }
    }
    std::string loadC(int ck, const std::string& a) { return fromC(ck, val("load " + cty(ck) + ", ptr " + a)); }
    void storeC(int ck, const std::string& a, const std::string& v) { ins("store " + cty(ck) + " " + toC(ck, v) + ", ptr " + a); }

    // ---- strings ----

    std::string strPtr(const std::string& s)
    {
        auto it = strs.find(s);
        if (it != strs.end()) return it->second;
        std::string name = "@.s" + std::to_string(++nstr);
        std::string esc;
        for (unsigned char ch : s)
        {
            if (ch >= 32 && ch < 127 && ch != '"' && ch != '\\')
            {
                esc += (char)ch;
            }
            else
            {
                char b[4];
                snprintf(b, sizeof b, "\\%02X", ch);
                esc += b;
            }
        }
        out += name + " = private unnamed_addr constant [" + itos((int64_t)s.size()) + " x i8] c\"" + esc + "\"\n";
        strs[s] = name;
        return name;
    }
    std::string makeStr(const std::string& p, const std::string& n)
    {
        std::string a = val("insertvalue {ptr, i64} undef, ptr " + p + ", 0");
        return val("insertvalue {ptr, i64} " + a + ", i64 " + n + ", 1");
    }
    std::string strVal(const std::string& s) { return makeStr(strPtr(s), itos((int64_t)s.size())); }
    std::string sptr(const std::string& v) { return val("extractvalue {ptr, i64} " + v + ", 0"); }
    std::string slen(const std::string& v) { return val("extractvalue {ptr, i64} " + v + ", 1"); }
    std::string where(Pos p)
    {
        std::string t = "error: ";
        if (p.line > 0) t = fileName(p.file) + ":" + itos(p.line) + ":" + itos(p.col) + ": " + t;
        return "ptr " + strPtr(t) + ", i64 " + itos((int64_t)t.size());
    }
    void panic(int kind, const std::string& a, const std::string& b, Pos p)
    {
        ins("call void @smd_panic(i64 " + itos(kind) + ", i64 " + a + ", i64 " + b + ", " + where(p) + ")");
        ins("unreachable");
        term = true;
    }

    // A text buffer on the stack ({data, length, capacity}).
    std::string newBuf()
    {
        std::string b = slot("[3 x i64]");
        ins("store [3 x i64] zeroinitializer, ptr " + b);
        return b;
    }
    std::string bufStr(const std::string& b)
    {
        return makeStr(load(ptrTy(), b), load(TY_INT, gep(b, 8)));
    }
    void putText(const std::string& b, const std::string& s)
    {
        if (s.empty()) return;
        ins("call void @smd_b_str(ptr " + b + ", ptr " + strPtr(s) + ", i64 " + itos((int64_t)s.size()) + ")");
    }

    // ---- functions ----

    // A program's functions carry their file's number, since two files
    // (or a file and the built-in library) may each have a 'grow'.
    static std::string fname(Fn* f)
    {
        std::string in = f->prelude ? "" : itos((int64_t)f->pos.file) + ".";
        return "@\"smd." + in + f->name + "\"";
    }
    static Type ptrTy() { static TypeInfo p(K_PTR, "ptr", 1); return &p; }

    // The parameters of f as IR: [ptr %env,] [ptr %ret,] %p0, ...
    static std::string paramsOf(Fn* f, bool env)
    {
        std::string s;
        if (env) s = "ptr %env";
        if (isBlock(f->ret)) s += std::string(s.empty() ? "" : ", ") + "ptr %ret";
        for (size_t k = 0; k < f->params.size(); k++)
            s += std::string(s.empty() ? "" : ", ") + ty(f->params[k]->type) + " %p" + itos((int64_t)k);
        return s;
    }
    static std::string retOf(Fn* f) { return f->ret == TY_VOID || isBlock(f->ret) ? "void" : ty(f->ret); }

    std::string run(Fn* init, Fn* mainFn)
    {
        std::string head = "target triple = \"x86_64-pc-windows-msvc\"\n\n";
        head += "declare void @llvm.memcpy.p0.p0.i64(ptr, ptr, i64, i1)\n"
                "declare double @llvm.sqrt.f64(double)\ndeclare double @llvm.floor.f64(double)\n"
                "declare double @llvm.ceil.f64(double)\ndeclare double @llvm.fabs.f64(double)\n"
                "declare void @smd_flush()\ndeclare i64 @smd_str_eq(ptr, i64, ptr, i64)\n"
                "declare void @smd_panic(i64, i64, i64, ptr, i64)\ndeclare ptr @smd_alloc(i64)\n"
                "declare void @smd_free(ptr)\ndeclare ptr @smd_list_new()\n"
                "declare ptr @smd_list_add(ptr, i64)\ndeclare void @smd_list_reserve(ptr, i64, i64)\ndeclare ptr @smd_list_pop(ptr, i64, ptr, i64)\n"
                "declare ptr @smd_list_insert(ptr, i64, i64, ptr, i64)\n"
                "declare void @smd_list_remove(ptr, i64, i64, ptr, i64)\ndeclare void @smd_list_free(ptr)\n"
                "declare void @smd_b_str(ptr, ptr, i64)\ndeclare void @smd_b_int(ptr, i64)\n"
                "declare void @smd_b_start(ptr, ptr, i64)\ndeclare void @smd_b_keep(ptr)\n"
                "declare void @smd_b_bool(ptr, i64)\ndeclare void @smd_b_byte(ptr, i64)\n"
                "declare void @smd_b_f64(ptr, double)\ndeclare void @smd_b_line(ptr, i64)\n"
                "declare ptr @smd_cstr(ptr, i64)\ndeclare void @smd_cstr_text(ptr, ptr)\n"
                "declare void @smd_read_file(ptr, ptr, i64)\ndeclare i64 @smd_write_file(ptr, i64, ptr, i64, i64)\n"
                "declare i64 @smd_file_exists(ptr, i64)\ndeclare i64 @smd_delete_file(ptr, i64)\n"
                "declare void @smd_read_chunk(ptr)\ndeclare i64 @smd_time_ms()\ndeclare i64 @smd_time_seed()\n"
                "declare i64 @smd_qpc_freq()\ndeclare void @smd_sleep(i64)\ndeclare void @smd_cmdline(ptr)\n"
                "declare void @smd_exit(i64)\ndeclare i64 @smd_spawn(ptr)\n"
                "declare i64 @smd_key(i64)\ndeclare i64 @smd_key_pressed(i64)\n\n";

        for (Stmt* s : m.globals)
        {
            Var* v = s->var;
            std::string g = "@\"g." + v->name + "." + itos(v->order) + "\"";
            globals[v] = g;
            if (isBlock(v->type)) out += g + " = global [" + itos(std::max(1, v->type->slots)) + " x i64] zeroinitializer\n";
            else out += g + " = global " + ty(v->type) + " " + zero(v->type) + "\n";
        }

        std::vector<Fn*> reach;
        std::set<Fn*> seen;
        std::vector<Fn*> todo = {mainFn};
        for (Fn* f : init->calls) todo.push_back(f);
        for (Fn* f : m.fns)
            if (f->prelude && f->name == "_smolder_gc_note") todo.push_back(f);  // the runtime calls it
        while (!todo.empty())
        {
            Fn* f = todo.back();
            todo.pop_back();
            if (!f || seen.count(f)) continue;
            seen.insert(f);
            reach.push_back(f);
            for (Fn* g : f->calls) todo.push_back(g);
        }
        for (Fn* f : reach)
            if (f->prelude && f->name == "thread") threaded = true;
        for (Fn* f : reach)
            if (!f->ext) fn(f);

        // smd_main: set up the globals, then run main.
        initDummy.ret = TY_VOID;
        begin(&initDummy);
        for (Stmt* s : m.globals) stmt(s);
        std::string code = "0";
        if (mainFn->ret == TY_INT) code = val("call i64 " + fname(mainFn) + "()");
        else ins("call void " + fname(mainFn) + "()");
        if (console)
        {
            // As the lite build does: normal colours and the cursor back.
            std::string b = newBuf();
            putText(b, "\x1b[0m\x1b[?25h");
            ins("call void @smd_b_line(ptr " + b + ", i64 0)");
        }
        ins("ret i64 " + code);
        term = true;
        out += "define i64 @smd_main() {\nentry:\n" + allocas + body + "}\n\n";

        // Wrappers that let plain functions be called as values.
        for (Fn* f : valueFns)
        {
            begin(&initDummy);
            std::string args;
            if (isBlock(f->ret)) args = "ptr %ret";
            for (size_t k = 0; k < f->params.size(); k++)
                args += std::string(args.empty() ? "" : ", ") + ty(f->params[k]->type) + " %p" + itos((int64_t)k);
            std::string rt = retOf(f);
            if (rt == "void")
            {
                ins("call void " + fname(f) + "(" + args + ")");
                ins("ret void");
            }
            else
            {
                ins("ret " + rt + " " + val("call " + rt + " " + fname(f) + "(" + args + ")"));
            }
            out += "define internal " + rt + " @\"smd.v." + f->name + "\"(" + paramsOf(f, true) + ") {\nentry:\n" +
                   allocas + body + "}\n";
            out += "@\"r." + f->name + "\" = internal global ptr @\"smd.v." + f->name + "\"\n\n";
        }

        // The entries C calls Smolder functions through.
        for (auto& [k, name] : callbacks) callbackFn(k.first, k.second, name);

        // The printers that were asked for (they may ask for more).
        while (!writerTodo.empty())
        {
            Type t = writerTodo.back();
            writerTodo.pop_back();
            writer(t);
        }
        out += "!100 = !{!\"smolder\"}\n!101 = !{!\"list header\", !100, i64 0}\n!102 = !{!101, !101, i64 0}\n"
               "!103 = !{!\"list item\", !100, i64 0}\n!104 = !{!103, !103, i64 0}\n";
        out += meta;
        return head + out;
    }

    void begin(Fn* f)
    {
        cur = f;
        body.clear();
        allocas.clear();
        term = false;
        loops.clear();
        defers.clear();
    }

    void fn(Fn* f)
    {
        begin(f);
        bool env = f->lambda;
        for (size_t k = 0; k < f->params.size(); k++)
        {
            Var* p = f->params[k];
            std::string in = "%p" + itos((int64_t)k);
            if (isBlock(p->type))
            {
                std::string s = blockSlot(p->type);
                copy(s, in, p->type);  // the function gets its own copy
                slots[p] = s;
            }
            else
            {
                std::string s = slot(ty(p->type));
                ins("store " + ty(p->type) + " " + in + ", ptr " + s);
                slots[p] = s;
            }
        }
        // A fn written inline: copy the variables it uses out of its record.
        int off = 8;
        for (auto& c : f->captures)
        {
            Var* in = c.second;
            Type t = in->type;
            std::string s = isBlock(t) ? blockSlot(t) : slot(ty(t));
            store(t, s, load(t, gep("%env", off)));
            slots[in] = s;
            off += 8 * t->slots;
        }
        block(f->body);
        if (!term)
        {
            if (retOf(f) == "void") ins("ret void");
            else ins("ret " + ty(f->ret) + " " + zero(f->ret));
            term = true;
        }
        std::string head = std::string(f->prelude && f->name == "_smolder_gc_note" ? "define " : "define internal ") + retOf(f) + " ", tail = "(" + paramsOf(f, env) + ") {\nentry:\n";
        // A small function that calls itself: a second copy, with each
        // copy calling the other. LLVM then puts one inside the other, as
        // gcc does, which halves the calls and lets it share repeated ones.
        std::string me = fname(f) + "(", twin = fname(f).substr(0, fname(f).size() - 1) + ".r\"(";
        bool endless = !canFinish(f->body, f, true);
        if (endless) noTail(me);
        if (!endless && !env && body.size() < 4000 && body.find(me) != std::string::npos)
        {
            std::string b2 = body;
            for (size_t at = 0; (at = b2.find(me, at)) != std::string::npos; at += twin.size()) b2.replace(at, me.size(), twin);
            out += head + twin.substr(0, twin.size() - 1) + tail + allocas + body + "}\n\n";
            body = b2;
        }
        out += head + fname(f) + tail + allocas + body + "}\n\n";
    }

    // A function with no way out but calling itself again never ends,
    // and LLVM would happily make that a loop that spins forever. Its
    // calls to itself are marked notail instead, so it runs out of stack
    // and says so, as it does in the lite build.
    bool callsSelf(Expr* e, Fn* f)
    {
        if (!e) return false;
        if (e->kind == E_CALL && e->fn == f) return true;
        if (callsSelf(e->lhs, f) || callsSelf(e->rhs, f) || callsSelf(e->self, f)) return true;
        for (Expr* x : e->args)
            if (callsSelf(x, f)) return true;
        return false;
    }

    // Can the function get out of these statements without calling
    // itself? top: the function's own body, which it can also leave by
    // reaching the end.
    bool canFinish(std::vector<Stmt*>& list, Fn* f, bool top)
    {
        for (Stmt* s : list)
        {
            if (s->kind == S_RETURN && !callsSelf(s->e, f)) return true;
            if (s->kind == S_DEFER) continue;
            if (canFinish(s->body, f, false) || canFinish(s->els, f, false)) return true;
            for (Arm& arm : s->arms)
                if (canFinish(arm.body, f, false)) return true;
        }
        if (!top) return false;
        if (list.empty()) return true;
        Stmt* last = list.back();
        bool ends = last->kind == S_RETURN || (last->kind == S_EXPR && callsSelf(last->e, f));
        return !ends;
    }

    void noTail(const std::string& me)
    {
        for (size_t at = 0; (at = body.find(me, at)) != std::string::npos; at += me.size())
        {
            size_t line = body.rfind('\n', at), call = body.rfind("call ", at);
            if (call == std::string::npos || (line != std::string::npos && call < line)) continue;
            if (call >= 7 && body.compare(call - 7, 7, "notail ") == 0) continue;  // done already
            body.insert(call, "notail ");
            at += 7;
        }
    }

    void runDefers(size_t depth)
    {
        for (size_t k = defers.size(); k > depth; k--)
        {
            std::vector<Stmt*> list = defers[k - 1];
            for (auto it = list.rbegin(); it != list.rend(); ++it) block((*it)->body);
        }
    }

    void retValue(Expr* e)
    {
        if (isBlock(cur->ret))
        {
            copy("%ret", expr(e), cur->ret);
            runDefers(0);
            ins("ret void");
        }
        else
        {
            std::string v = expr(e);
            runDefers(0);
            ins("ret " + ty(cur->ret) + " " + v);
        }
        term = true;
    }


    // ---- statements ----

    void block(const std::vector<Stmt*>& list)
    {
        defers.push_back({});
        for (Stmt* s : list) stmt(s);
        if (!term)
        {
            std::vector<Stmt*> mine = defers.back();
            for (auto it = mine.rbegin(); it != mine.rend(); ++it) block((*it)->body);
        }
        defers.pop_back();
    }

    // for x in a list: the list's header, the index's slot, the item size.
    struct ListItem
    {
        std::string coll, idx;
        int size;
    };
    std::map<Var*, ListItem> listItems;

    std::string varAddr(Var* v)
    {
        if (v->global) return globals.at(v);
        auto it = slots.find(v);
        if (it == slots.end()) no(v->pos, "this variable");
        auto li = listItems.find(v);
        if (li != listItems.end())
        {
            // Worked out at each use: the list may have grown and moved.
            std::string data = hload(ptrTy(), li->second.coll);
            std::string i = load(TY_INT, li->second.idx);
            return itemAt(data, i, li->second.size);
        }
        if (v->ref) return load(ptrTy(), it->second);
        return it->second;
    }

    void initValue(Type t, const std::string& a)
    {
        if (t->kind == K_STRUCT)
        {
            if (t->st->cLayout)
            {
                for (int k = 0; k < t->slots; k++) ins("store i64 0, ptr " + gep(a, 8 * k));
                for (Field* f : t->st->fields)
                {
                    if (!f->ck) initValue(f->type, gep(a, f->off));
                    else if (f->hasDef) storeC(f->ck, gep(a, f->off), isFloat(f->type) ? fbits(f->num) : itos(f->num));
                }
                return;
            }
            for (Field* f : t->st->fields) initField(f, gep(a, f->off));
        }
        else if (t->kind == K_ARRAY)
        {
            for (int64_t k = 0; k < t->count; k++) initValue(t->elem, gep(a, (int)(k * 8 * t->elem->slots)));
        }
        else if (t->kind == K_LIST)
        {
            store(t, a, val("call ptr @smd_list_new()"));
        }
        else
        {
            store(t, a, zero(t));
        }
    }

    void initField(Field* f, const std::string& a)
    {
        Type t = f->type;
        if (f->hasDef && t->kind == K_STR) store(t, a, strVal(f->text));
        else if (f->hasDef && isFloat(t)) store(t, a, fbits(f->num));
        else if (f->hasDef && !isBlock(t) && t->kind != K_LIST) store(t, a, ty(t) == "ptr" ? "null" : itos(f->num));
        else
        {
            initValue(t, a);
            for (Field::Sub& s : f->subs) initField(&s.value, gep(a, s.off));
        }
    }

    void stmt(Stmt* s)
    {
        switch (s->kind)
        {
        case S_EXPR:
            if (s->tail && cur->ret != TY_VOID) retValue(s->e);
            else expr(s->e);
            break;
        case S_VAR:
        {
            Var* v = s->var;
            std::string a;
            if (v->global) a = globals.at(v);
            else a = slots[v] = isBlock(v->type) ? blockSlot(v->type) : slot(ty(v->type));
            if (s->e) store(v->type, a, expr(s->e));
            else initValue(v->type, a);
            break;
        }
        case S_ASSIGN:
        {
            std::string v = expr(s->e);
            Expr* t = s->e2;
            if (t->kind == E_FIELD && t->field && t->field->ck)
            {
                storeC(t->field->ck, place(t, nullptr), v);
                break;
            }
            bool pk = false;
            std::string a = place(t, &pk);
            bool item = (t->kind == E_INDEX && t->lhs->type->kind == K_LIST) || t->kind == E_FIELD;
            std::string md = item ? ITEM : "";
            if (scopes.count(t)) md += scopes[t];
            store(t->type, a, v, pk, md);
            break;
        }
        case S_IF:
        {
            std::string yes = label(), other = label(), end = label();
            cbr(cond(s->e), yes, other);
            bind(yes);
            block(s->body);
            br(end);
            bind(other);
            block(s->els);
            bind(end);
            break;
        }
        case S_WHILE:
        {
            std::string test = label(), top = label(), end = label();
            bind(test);
            cbr(cond(s->e), top, end);
            bind(top);
            loops.push_back({test, end, s->label, defers.size()});
            block(s->body);
            loops.pop_back();
            br(test);
            bind(end);
            break;
        }
        case S_FOR:
            if (s->each) forEach(s);
            else forRange(s);
            break;
        case S_MATCH:
            match(s);
            break;
        case S_RETURN:
            if (s->e)
            {
                retValue(s->e);
            }
            else
            {
                runDefers(0);
                ins(retOf(cur) == "void" ? "ret void" : "ret " + ty(cur->ret) + " " + zero(cur->ret));
                term = true;
            }
            break;
        case S_BREAK:
        case S_CONTINUE:
        {
            Loop l = loops.back();
            for (Loop& x : loops)
                if (!s->label.empty() && x.label == s->label) l = x;
            runDefers(l.depth);
            br(s->kind == S_BREAK ? l.brk : l.cont);
            break;
        }
        case S_DEFER:
            defers.back().push_back(s);
            break;
        }
    }

    // for i in a..b { list.add(x) } with x a number or a plain variable:
    // the list is made big enough once, so the loop only writes items
    // (and LLVM can turn it into a fill of the whole block).
    Expr* fillAdd(Stmt* s)
    {
        if (s->body.size() != 1 || s->body[0]->kind != S_EXPR) return nullptr;
        Expr* c = s->body[0]->e;
        if (c->kind != E_CALL || c->listOp != LOP_ADD || c->args.size() != 1) return nullptr;
        Expr* l = c->self;
        if (!l || l->kind != E_NAME || !l->var || l->var->ref || l->type->kind != K_LIST) return nullptr;
        if (isBlock(l->type->elem)) return nullptr;
        Expr* x = c->args[0];
        bool simple = x->kind == E_INT || x->kind == E_BOOL || x->kind == E_FLOAT ||
                      (x->kind == E_NAME && x->var && x->var != l->var && x->type->kind != K_LIST);
        return simple ? c : nullptr;
    }

    void forRange(Stmt* s)
    {
        Var* v = s->var;
        std::string i = slots[v] = slot("i64");
        ins("store i64 " + expr(s->e) + ", ptr " + i);
        std::string hi = expr(s->e2);
        if (s->incl) hi = val("add i64 " + hi + ", 1");
        if (Expr* c = fillAdd(s))
        {
            Type el = c->self->type->elem;
            int esz = itemSize(el);
            std::string lo = load(TY_INT, i);
            std::string d = val("sub i64 " + hi + ", " + lo);
            // How many items: b - a, or none when the range runs backwards.
            std::string more = val("icmp sgt i64 " + d + ", 0");
            std::string n = val("select i1 " + more + ", i64 " + d + ", i64 0");
            std::string l = expr(c->self);
            ins("call void @smd_list_reserve(ptr " + l + ", i64 " + n + ", i64 " + itos(esz) + ")");
            std::string len = hload(TY_INT, gep(l, 8));
            std::string data = hload(ptrTy(), l);
            std::string base = itemAt(data, len, esz);
            std::string k = slot("i64");
            ins("store i64 0, ptr " + k);
            std::string test = label(), top = label(), end = label();
            br(test);
            bind(test);
            std::string kv = load(TY_INT, k);
            cbr(val("icmp slt i64 " + kv + ", " + n), top, end);
            bind(top);
            ins("store i64 " + val("add i64 " + lo + ", " + kv) + ", ptr " + i);
            std::string x = expr(c->args[0]);
            std::string at = itemAt(base, kv, esz);
            store(el, at, x, true, ITEM);
            ins("store i64 " + val("add i64 " + kv + ", 1") + ", ptr " + k);
            br(test);
            bind(end);
            ins("store i64 " + val("add i64 " + len + ", " + n) + ", ptr " + gep(l, 8) + HEAD);
            return;
        }
        // An innermost loop that reads list[base + i]: check both ends
        // once, then run a copy of the loop with no check per item, which
        // LLVM can also turn into vector code. If an end is outside, the
        // usual loop runs, and stops at the bad index as always.
        std::vector<Expr*> fast = hoist(s);
        if (!fast.empty())
        {
            std::string lo = load(TY_INT, i);
            std::string ok = val("icmp slt i64 " + lo + ", " + hi);
            std::string last = val("sub i64 " + hi + ", 1");
            for (Expr* x : fast)
            {
                Expr* base = indexBase(x->rhs, v);
                std::string b = base ? expr(base) : "0";
                std::string n = x->lhs->type->kind == K_LIST ? hload(TY_INT, gep(expr(x->lhs), 8))
                                                             : itos(x->lhs->type->count);
                std::string a = val("icmp ult i64 " + val("add i64 " + b + ", " + lo) + ", " + n);
                std::string z = val("icmp ult i64 " + val("add i64 " + b + ", " + last) + ", " + n);
                ok = val("and i1 " + ok + ", " + val("and i1 " + a + ", " + z));
            }
            // Different lists never share items. If the loop writes to one
            // of its lists, check they are all different lists, and tell
            // LLVM so; then it can keep items in registers and use vectors.
            std::vector<Var*> lists;
            bool writes = false;
            for (Expr* x : fast)
            {
                if (x->lhs->type->kind != K_LIST) continue;
                if (std::find(lists.begin(), lists.end(), x->lhs->var) == lists.end()) lists.push_back(x->lhs->var);
            }
            std::function<void(std::vector<Stmt*>&)> look = [&](std::vector<Stmt*>& body) {
                for (Stmt* t : body)
                {
                    if (t->kind == S_ASSIGN && t->e2->kind == E_INDEX && t->e2->lhs->type->kind == K_LIST) writes = true;
                    look(t->body);
                    look(t->els);
                }
            };
            look(s->body);
            if (writes && lists.size() >= 2 && lists.size() <= 8)
            {
                std::vector<std::string> heads;
                for (Var* l : lists) heads.push_back(load(ptrTy(), varAddr(l)));
                for (size_t a = 0; a < heads.size(); a++)
                    for (size_t b = a + 1; b < heads.size(); b++)
                        ok = val("and i1 " + ok + ", " + val("icmp ne ptr " + heads[a] + ", " + heads[b]));
                int domain = nmeta++;
                meta += "!" + itos(domain) + " = distinct !{!" + itos(domain) + "}\n";
                std::vector<int> scope;
                for (size_t k = 0; k < lists.size(); k++)
                {
                    scope.push_back(nmeta++);
                    meta += "!" + itos(scope[k]) + " = distinct !{!" + itos(scope[k]) + ", !" + itos(domain) + "}\n";
                }
                std::vector<std::string> tag;
                for (size_t k = 0; k < lists.size(); k++)
                {
                    int mine = nmeta++, rest = nmeta++;
                    std::string others;
                    for (size_t j = 0; j < lists.size(); j++)
                        if (j != k) others += std::string(others.empty() ? "" : ", ") + "!" + itos(scope[j]);
                    meta += "!" + itos(mine) + " = !{!" + itos(scope[k]) + "}\n";
                    meta += "!" + itos(rest) + " = !{" + others + "}\n";
                    tag.push_back(", !alias.scope !" + itos(mine) + ", !noalias !" + itos(rest));
                }
                for (Expr* x : fast)
                    if (x->lhs->type->kind == K_LIST)
                        scopes[x] = tag[std::find(lists.begin(), lists.end(), x->lhs->var) - lists.begin()];
            }
            std::string quick = label(), slow = label(), done = label();
            cbr(ok, quick, slow);
            bind(quick);
            unchecked.insert(fast.begin(), fast.end());
            rangeLoop(s, i, hi);
            for (Expr* x : fast) unchecked.erase(x), scopes.erase(x);
            br(done);
            bind(slow);
            rangeLoop(s, i, hi);
            br(done);
            bind(done);
            return;
        }
        rangeLoop(s, i, hi);
    }

    void rangeLoop(Stmt* s, const std::string& i, const std::string& hi)
    {
        std::string test = label(), top = label(), next = label(), end = label();
        br(test);
        bind(test);
        std::string x = load(TY_INT, i);
        cbr(val("icmp slt i64 " + x + ", " + hi), top, end);
        bind(top);
        loops.push_back({next, end, s->label, defers.size()});
        block(s->body);
        loops.pop_back();
        bind(next);
        std::string y = load(TY_INT, i);
        ins("store i64 " + val("add i64 " + y + ", 1") + ", ptr " + i);
        br(test);
        bind(end);
    }

    // ---- checking list indexes once per loop ----

    // For an index i, base + i or i + base: base (nullptr for just i).
    // Returns e itself if it is not one of those.
    static Expr* indexBase(Expr* e, Var* i)
    {
        auto isI = [&](Expr* x) { return x->kind == E_NAME && x->var == i; };
        if (isI(e)) return nullptr;
        if (e->kind == E_BINARY && e->op == T_PLUS)
        {
            if (isI(e->rhs)) return e->lhs;
            if (isI(e->lhs)) return e->rhs;
        }
        return e;
    }

    // A value that stays the same through the loop: numbers, and
    // variables the loop does not set, with + - *.
    static bool steady(Expr* e, const std::set<Var*>& set)
    {
        switch (e->kind)
        {
        case E_INT: return true;
        case E_NAME: return e->var && !e->var->global && !set.count(e->var) && isInt(e->type);
        case E_BINARY:
            return (e->op == T_PLUS || e->op == T_MINUS || e->op == T_STAR) &&
                   steady(e->lhs, set) && steady(e->rhs, set);
        default: return false;
        }
    }

    // The loop's list[base + i] reads and writes that can be checked
    // before it, or none if the loop may change a list's length. Only an
    // innermost loop with no calls that could reach a list, and no fn
    // values (whose code would be made twice).
    std::vector<Expr*> hoist(Stmt* loop)
    {
        std::set<Var*> set;  // variables the loop sets
        std::vector<Expr*> found;
        bool ok = true;
        std::function<void(Expr*)> look = [&](Expr* e) {
            if (!e || !ok) return;
            if (e->kind == E_FNREF || e->kind == E_MAPAT) ok = false;
            if (e->kind == E_CALL)
            {
                if (e->listOp != LOP_NONE || (e->fn && !e->fn->prelude) || e->fn == nullptr) ok = false;
                for (Expr* a : e->args)
                    if (a->type && (a->type->kind == K_LIST || a->type->kind == K_PTR || isMap(a->type))) ok = false;
                if (e->self) ok = false;
            }
            if (e->kind == E_INDEX && e->lhs->kind == E_NAME && e->lhs->var &&
                (e->lhs->type->kind == K_LIST || e->lhs->type->kind == K_ARRAY))
                found.push_back(e);
            look(e->lhs);
            look(e->rhs);
            look(e->self);
            for (Expr* a : e->args) look(a);
        };
        std::function<void(std::vector<Stmt*>&)> walk = [&](std::vector<Stmt*>& list) {
            for (Stmt* s : list)
            {
                if (!ok) return;
                if (s->kind == S_FOR || s->kind == S_WHILE || s->kind == S_DEFER || s->kind == S_MATCH) ok = false;
                if (s->kind == S_VAR && s->var) set.insert(s->var);
                if (s->kind == S_ASSIGN)
                {
                    Expr* to = s->e2;
                    while (to && (to->kind == E_FIELD || to->kind == E_INDEX)) to = to->lhs;
                    if (to && to->kind == E_NAME && to->var)
                    {
                        if (s->e2->kind == E_NAME) set.insert(to->var);
                        if (to->var->type->kind == K_LIST && s->e2->kind == E_NAME) ok = false;
                    }
                    else ok = false;
                }
                look(s->e);
                look(s->e2);
                walk(s->body);
                walk(s->els);
            }
        };
        walk(loop->body);
        std::vector<Expr*> out;
        if (!ok) return out;
        for (Expr* x : found)
        {
            Expr* base = indexBase(x->rhs, loop->var);
            if (base == x->rhs || (base && !steady(base, set))) continue;
            if (set.count(x->lhs->var) || x->lhs->var->global) continue;
            out.push_back(x);
        }
        return out;
    }

    void forEach(Stmt* s)
    {
        Type ct = s->e->type;
        bool list = ct->kind == K_LIST;
        Type el = ct->elem;
        int esz = list ? itemSize(el) : 8 * el->slots;
        std::string coll = list ? expr(s->e) : place(s->e, nullptr);
        std::string idx = s->var2 ? (slots[s->var2] = slot("i64")) : slot("i64");
        ins("store i64 0, ptr " + idx);
        std::string at = slots[s->var] = slot("ptr");
        if (list && narrow(el)) packedRefs.insert(s->var);
        if (list) listItems[s->var] = {coll, idx, esz};
        std::string test = label(), top = label(), next = label(), end = label();
        bind(test);
        std::string i = load(TY_INT, idx);
        std::string n = list ? hload(TY_INT, gep(coll, 8)) : itos(ct->count);
        cbr(val("icmp slt i64 " + i + ", " + n), top, end);
        bind(top);
        std::string data = list ? hload(ptrTy(), coll) : coll;
        std::string item = itemAt(data, i, esz);
        ins("store ptr " + item + ", ptr " + at);
        loops.push_back({next, end, s->label, defers.size()});
        block(s->body);
        loops.pop_back();
        bind(next);
        std::string j = load(TY_INT, idx);
        ins("store i64 " + val("add i64 " + j + ", 1") + ", ptr " + idx);
        br(test);
        bind(end);
    }

    void match(Stmt* s)
    {
        Type t = s->e->type;
        std::string x = expr(s->e);
        std::string end = label();
        for (Arm& arm : s->arms)
        {
            std::string bodyL = label(), next = label();
            if (arm.other)
            {
                br(bodyL);
            }
            else
            {
                std::string any = "false";
                if (t == TY_STR)
                {
                    for (const std::string& txt : arm.texts)
                    {
                        std::string o = strVal(txt);
                        std::string eq = val("call i64 @smd_str_eq(ptr " + sptr(x) + ", i64 " + slen(x) + ", ptr " +
                                             sptr(o) + ", i64 " + slen(o) + ")");
                        std::string c = val("icmp ne i64 " + eq + ", 0");
                        any = any == "false" ? c : val("or i1 " + any + ", " + c);
                    }
                }
                else
                {
                    for (int64_t v : arm.vals)
                    {
                        std::string c = val("icmp eq i64 " + x + ", " + itos(v));
                        any = any == "false" ? c : val("or i1 " + any + ", " + c);
                    }
                }
                cbr(any, bodyL, next);
            }
            bind(bodyL);
            block(arm.body);
            br(end);
            bind(next);
        }
        bind(end);
    }

    // ---- places ----

    std::string place(Expr* e, bool* pk)
    {
        if (pk) *pk = false;
        switch (e->kind)
        {
        case E_NAME:
            if (!e->var) no(e->pos, "this name as a place");
            if (pk) *pk = e->var->ref && packedRefs.count(e->var) && narrow(e->type);
            return varAddr(e->var);
        case E_FIELD:
        {
            if (e->lhs->type->kind != K_PTR) return gep(place(e->lhs, nullptr), e->field->off);
            std::string base = expr(e->lhs);
            bool sure = e->lhs->kind == E_NAME && e->lhs->var && e->lhs->var->sure;
            if (!sure)  // p.x with p nil stops the program, as in the lite build
            {
                std::string ok = label(), bad = label();
                cbr(val("icmp ne ptr " + base + ", null"), ok, bad);
                bind(bad);
                panic(4, "0", "0", e->lhs->pos);
                bind(ok);
            }
            return gep(base, e->field->off);
        }
        case E_INDEX:
        {
            Type bt = e->lhs->type;
            bool list = bt->kind == K_LIST;
            if (pk) *pk = list && narrow(e->type);
            std::string i = expr(e->rhs);
            std::string data, n;
            if (list)
            {
                std::string h = expr(e->lhs);
                data = hload(ptrTy(), h);
                n = hload(TY_INT, gep(h, 8));
            }
            else
            {
                data = place(e->lhs, nullptr);
                n = itos(bt->count);
            }
            if (!unchecked.count(e))
            {
                std::string ok = label(), bad = label();
                cbr(val("icmp ult i64 " + i + ", " + n), ok, bad);
                bind(bad);
                panic(0, i, n, e->pos);
                bind(ok);
            }
            int esz = list ? itemSize(e->type) : 8 * e->type->slots;
            return itemAt(data, i, esz);
        }
        case E_DEREF:
            if (pk) *pk = narrow(e->type);
            return expr(e->lhs);
        case E_MAPAT:
            if (pk) *pk = narrow(e->type);
            return mapAt(e);
        default:
            if (isBlock(e->type)) return expr(e);
            no(e->pos, "this as a place");
        }
    }

    // ---- expressions ----

    std::string cond(Expr* e) { return val("icmp ne i64 " + expr(e) + ", 0"); }

    std::string expr(Expr* e)
    {
        switch (e->kind)
        {
        case E_INT:
        case E_ENUMVAL:
            if (ty(e->type) == "ptr") return "null";  // nil
            return itos(e->num);
        case E_BOOL:
            return e->num ? "1" : "0";
        case E_FLOAT:
            return fbits(e->num);
        case E_STR:
            return strVal(e->text);
        case E_NAME:
            if (e->con)
            {
                if (e->con->type == TY_STR) return strVal(e->con->text);
                if (isFloat(e->con->type)) return fbits(e->con->num);
                return itos(e->con->num);
            }
            if (!e->var) no(e->pos, "this name");
            return load(e->type, varAddr(e->var), e->var->ref && packedRefs.count(e->var));
        case E_FIELD:
            if (e->field && e->field->ck) return loadC(e->field->ck, place(e, nullptr));
            // A field is never part of a list's header: tagging it lets a
            // loop keep the list's length in a register while it writes fields.
            return load(e->type, place(e, nullptr), false, ITEM);
        case E_INDEX:
        {
            if (e->lhs->type == TY_STR)
            {
                std::string s = expr(e->lhs);
                std::string i = expr(e->rhs);
                std::string n = slen(s);
                std::string ok = label(), bad = label();
                cbr(val("icmp ult i64 " + i + ", " + n), ok, bad);
                bind(bad);
                panic(5, i, n, e->pos);
                bind(ok);
                return val("zext i8 " + val("load i8, ptr " + gepv(sptr(s), i)) + " to i64");
            }
            bool pk;
            std::string a = place(e, &pk);
            std::string md = e->lhs->type->kind == K_LIST ? ITEM : "";
            if (scopes.count(e)) md += scopes[e];
            return load(e->type, a, pk, md);
        }
        case E_DEREF:
        {
            std::string p = expr(e->lhs);
            std::string ok = label(), bad = label();
            cbr(val("icmp ne ptr " + p + ", null"), ok, bad);
            bind(bad);
            panic(4, "0", "0", e->lhs->pos);
            bind(ok);
            return load(e->type, p, true);
        }
        case E_ADDR:
            return place(e->lhs, nullptr);
        case E_LEN:
        {
            Type bt = e->lhs->type;
            if (bt->kind == K_ARRAY) return itos(bt->count);
            std::string v = expr(e->lhs);
            if (bt->kind == K_LIST) return hload(TY_INT, gep(v, 8));
            return slen(v);
        }
        case E_UNARY:
        {
            std::string v = expr(e->lhs);
            if (isFloat(e->type)) return val("fneg double " + v);
            if (e->op == T_MINUS) return cut(e->type, val("sub i64 0, " + v));
            if (e->op == T_TILDE) return cut(e->type, val("xor i64 " + v + ", -1"));
            return val("xor i64 " + v + ", 1");
        }
        case E_BINARY:
            return binary(e);
        case E_IF:
        {
            std::string r = isBlock(e->type) ? blockSlot(e->type) : slot(ty(e->type));
            std::string yes = label(), other = label(), end = label();
            cbr(cond(e->lhs), yes, other);
            bind(yes);
            store(e->type, r, expr(e->rhs));
            br(end);
            bind(other);
            store(e->type, r, expr(e->args[0]));
            bind(end);
            return load(e->type, r);
        }
        case E_STRUCTLIT:
        {
            std::string a = blockSlot(e->type);
            bool c = e->type->st->cLayout;
            if (c)
            {
                initValue(e->type, a);
            }
            else
            {
                for (Field* f : e->type->st->fields)
                {
                    bool given = false;
                    for (Field* g : e->fields) given = given || g == f;
                    if (!given) initField(f, gep(a, f->off));
                }
            }
            for (size_t k = 0; k < e->args.size(); k++)
            {
                Field* f = e->fields[k];
                std::string v = expr(e->args[k]);
                if (f->ck) storeC(f->ck, gep(a, f->off), v);
                else store(f->type, gep(a, f->off), v);
            }
            return a;
        }
        case E_LIST:
        {
            Type t = e->type;
            Type el = t->elem;
            if (t->kind == K_ARRAY)
            {
                std::string a = blockSlot(t);
                for (size_t k = 0; k < e->args.size(); k++)
                    store(el, gep(a, (int)k * 8 * el->slots), expr(e->args[k]));
                return a;
            }
            std::string l = val("call ptr @smd_list_new()");
            for (Expr* x : e->args)
            {
                std::string v = expr(x);
                std::string p = val("call ptr @smd_list_add(ptr " + l + ", i64 " + itos(itemSize(el)) + ")");
                store(el, p, v, true);
            }
            return l;
        }
        case E_INTERP:
        {
            // A string that starts with another one may go on where that
            // one ends (see smd_b_start). Not with threads: two could
            // take the same room.
            std::string b = newBuf();
            size_t from = 0;
            Expr* first = e->args.empty() ? nullptr : e->args[0];
            if (!threaded && first && first->kind != E_STR && first->type == TY_STR)
            {
                std::string v = expr(first);
                ins("call void @smd_b_start(ptr " + b + ", ptr " + sptr(v) + ", i64 " + slen(v) + ")");
                from = 1;
            }
            for (size_t k = from; k < e->args.size(); k++) write(b, e->args[k]);
            if (!threaded) ins("call void @smd_b_keep(ptr " + b + ")");
            return bufStr(b);
        }
        case E_FNREF:
            return fnRecord(e->fn);
        case E_CALLBACK:
            return val("ptrtoint ptr " + callbackName(e->fn, e->type) + " to i64");
        case E_RETYPE:
            return expr(e->lhs);  // the same address, now a C function
        case E_MAPAT:
        {
            std::string a = mapAt(e);
            return load(e->type, a, true);
        }
        case E_CALL:
            return call(e);
        default:
            no(e->pos, "this expression");
        }
    }

    std::string binary(Expr* e)
    {
        Tok op = e->op;
        if (op == T_AND || op == T_OR)
        {
            std::string r = slot("i64"), more = label(), end = label();
            std::string l = expr(e->lhs);
            ins("store i64 " + l + ", ptr " + r);
            std::string c = val("icmp ne i64 " + l + ", 0");
            if (op == T_AND) cbr(c, more, end);
            else cbr(c, end, more);
            bind(more);
            ins("store i64 " + expr(e->rhs) + ", ptr " + r);
            bind(end);
            return load(TY_INT, r);
        }
        Type t = e->lhs->type;
        std::string l = expr(e->lhs);
        std::string r = expr(e->rhs);
        if (t == TY_STR)
        {
            std::string eq = val("call i64 @smd_str_eq(ptr " + sptr(l) + ", i64 " + slen(l) + ", ptr " + sptr(r) +
                                 ", i64 " + slen(r) + ")");
            return op == T_EQ ? eq : val("xor i64 " + eq + ", 1");
        }
        if (isFloat(t))
        {
            const char* cmp = op == T_EQ ? "oeq" : op == T_NE ? "une" : op == T_LT ? "olt" : op == T_LE ? "ole" :
                              op == T_GT ? "ogt" : op == T_GE ? "oge" : nullptr;
            if (cmp) return val("zext i1 " + val(std::string("fcmp ") + cmp + " double " + l + ", " + r) + " to i64");
            const char* ar = op == T_PLUS ? "fadd" : op == T_MINUS ? "fsub" : op == T_STAR ? "fmul" : "fdiv";
            std::string v = val(std::string(ar) + " double " + l + ", " + r);
            if (t == TY_F32) v = val("fpext float " + val("fptrunc double " + v + " to float") + " to double");
            return v;
        }
        const char* cmp = op == T_EQ ? "eq" : op == T_NE ? "ne" : op == T_LT ? "slt" : op == T_LE ? "sle" :
                          op == T_GT ? "sgt" : op == T_GE ? "sge" : nullptr;
        if (cmp)
        {
            std::string a = l, b = r;
            if (ty(t) == "ptr")
            {
                a = val("ptrtoint ptr " + l + " to i64");
                b = val("ptrtoint ptr " + r + " to i64");
            }
            return val("zext i1 " + val(std::string("icmp ") + cmp + " i64 " + a + ", " + b) + " to i64");
        }
        if (op == T_SLASH || op == T_PERCENT)
        {
            std::string ok = label(), bad = label();
            cbr(val("icmp ne i64 " + r + ", 0"), ok, bad);
            bind(bad);
            panic(2, "0", "0", e->pos);
            bind(ok);
        }
        std::string v;
        switch (op)
        {
        case T_PLUS: v = val("add i64 " + l + ", " + r); break;
        case T_MINUS: v = val("sub i64 " + l + ", " + r); break;
        case T_STAR: v = val("mul i64 " + l + ", " + r); break;
        case T_SLASH:
        case T_PERCENT:
        {
            // Dividing by -1 is done apart, as the lite build does: the
            // smallest int / -1 would not fit, and LLVM leaves it undefined.
            std::string minus = val("icmp eq i64 " + r + ", -1");
            std::string d = val("select i1 " + minus + ", i64 1, i64 " + r);
            if (op == T_SLASH)
            {
                std::string q = val("sdiv i64 " + l + ", " + d);
                std::string neg = val("sub i64 0, " + l);
                v = val("select i1 " + minus + ", i64 " + neg + ", i64 " + q);
            }
            else
            {
                std::string m = val("srem i64 " + l + ", " + d);
                v = val("select i1 " + minus + ", i64 0, i64 " + m);
            }
            break;
        }
        case T_AMP: return val("and i64 " + l + ", " + r);
        case T_PIPE: return val("or i64 " + l + ", " + r);
        case T_TILDE: return val("xor i64 " + l + ", " + r);
        case T_SHL: v = val("shl i64 " + l + ", " + val("and i64 " + r + ", 63")); break;
        case T_SHR: return val("ashr i64 " + l + ", " + val("and i64 " + r + ", 63"));
        default: no(e->pos, "this operator");
        }
        return cut(t, v);
    }

    // ---- calls ----

    std::string call(Expr* e)
    {
        if (e->listOp) return listCall(e);
        if (e->lhs->kind == E_NAME && Checker::builtin(e->lhs->text)) return builtin(e);
        if (!e->fn) return e->lhs->type->kind == K_CFN ? callCValue(e) : callValue(e);
        Fn* g = e->fn;
        if (g->prelude && (g->name == "clear" || g->name == "cursor" || g->name == "hide_cursor" || g->name == "show_cursor"))
            console = true;
        return direct(e->fn, e->args, e->self, e->selfMode);
    }

    std::string direct(Fn* g, const std::vector<Expr*>& xs, Expr* self = nullptr, int selfMode = 0)
    {
        if (g->ext) return callExtern(g, xs);
        std::string args, retAt;
        if (isBlock(g->ret))
        {
            retAt = blockSlot(g->ret);
            args = "ptr " + retAt;
        }
        auto add = [&](Type t, const std::string& v) {
            if (!args.empty()) args += ", ";
            args += ty(t) + " " + v;
        };
        size_t first = 0;
        if (self)
        {
            Var* p = g->params[0];
            bool wantPtr = selfMode & 1, havePtr = selfMode & 2;
            std::string v;
            if (wantPtr) v = havePtr ? expr(self) : place(self, nullptr);
            else if (havePtr) v = load(p->type, expr(self));
            else v = expr(self);
            add(p->type, v);
            first = 1;
        }
        for (size_t k = 0; k < xs.size(); k++) add(g->params[first + k]->type, expr(xs[k]));
        if (retOf(g) == "void")
        {
            ins("call void " + fname(g) + "(" + args + ")");
            return retAt;
        }
        return val("call " + ty(g->ret) + " " + fname(g) + "(" + args + ")");
    }

    // A function value: the address of its record {code, copies...}.
    std::string fnRecord(Fn* g)
    {
        if (!g->lambda)
        {
            valueFns.insert(g);
            return "@\"r." + g->name + "\"";
        }
        if (g->captures.empty())
        {
            std::string r = "@\"r." + g->name + "\"";
            if (!declared.count(r))
            {
                declared.insert(r);
                out += r + " = internal global ptr " + fname(g) + "\n";
            }
            return r;
        }
        int size = 8;
        for (auto& c : g->captures) size += 8 * c.first->type->slots;
        std::string rec = val("call ptr @smd_alloc(i64 " + itos(size) + ")");
        ins("store ptr " + fname(g) + ", ptr " + rec);
        int off = 8;
        for (auto& c : g->captures)
        {
            Type t = c.first->type;
            std::string v = load(t, varAddr(c.first), c.first->ref && packedRefs.count(c.first));
            store(t, gep(rec, off), v);
            off += 8 * t->slots;
        }
        return rec;
    }

    std::string callValue(Expr* e)
    {
        Type ft = e->lhs->type;
        std::string rec = expr(e->lhs);
        std::string ok = label(), bad = label();
        cbr(val("icmp ne ptr " + rec + ", null"), ok, bad);
        bind(bad);
        panic(7, "0", "0", e->pos);
        bind(ok);
        std::string code = load(ptrTy(), rec);
        std::string args = "ptr " + rec, retAt;
        if (isBlock(ft->ret))
        {
            retAt = blockSlot(ft->ret);
            args += ", ptr " + retAt;
        }
        for (size_t k = 0; k < e->args.size(); k++) args += ", " + ty(ft->params[k]) + " " + expr(e->args[k]);
        if (ft->ret == TY_VOID || isBlock(ft->ret))
        {
            ins("call void " + code + "(" + args + ")");
            return retAt;
        }
        return val("call " + ty(ft->ret) + " " + code + "(" + args + ")");
    }

    // A DLL function, called as C calls it on 64-bit Windows: structs of
    // 1, 2, 4 or 8 bytes go as numbers, bigger ones as the address of a
    // copy; a big struct comes back through a hidden first address.
    // What a C call needs to know (see Gen::CSig).
    struct CSig
    {
        std::vector<Type> types;
        std::vector<int> cks;
        Type ret = TY_VOID;
        int retCk = CK_NONE;
    };

    std::string callExtern(Fn* g, const std::vector<Expr*>& xs)
    {
        // One list per DLL, whatever case its name is written in: two
        // lists would both make the same .lib and the last would win.
        std::string dll = g->dll;
        for (char& c : dll) c = (char)tolower((unsigned char)c);
        imports[dll].insert(g->sym);
        CSig s;
        for (Var* p : g->params)
        {
            s.types.push_back(p->type);
            s.cks.push_back(p->ck);
        }
        s.ret = g->ret;
        s.retCk = g->retCk;
        return callC(s, xs, "@\"" + g->sym + "\"", true);
    }

    // f(x) for f an extern fn value: check it is set, then call the address.
    std::string callCValue(Expr* e)
    {
        Type ct = e->lhs->type;
        std::string f = expr(e->lhs);
        std::string ok = label(), bad = label();
        cbr(val("icmp ne i64 " + f + ", 0"), ok, bad);
        bind(bad);
        panic(7, "0", "0", e->pos);
        bind(ok);
        CSig s;
        s.types = ct->params;
        s.cks = ct->cks;
        s.ret = ct->ret;
        s.retCk = ct->retCk;
        return callC(s, e->args, val("inttoptr i64 " + f + " to ptr"), false);
    }

    // callee: a DLL function's name (dll set, declared once) or an address.
    std::string callC(const CSig& sig, const std::vector<Expr*>& xs, const std::string& callee, bool dll)
    {
        auto cStruct = [](Type t) { return t->kind == K_STRUCT && t->st->cLayout; };
        auto small = [](int n) { return n == 1 || n == 2 || n == 4 || n == 8; };
        std::string declParams, args, retC = "void", retAt;
        bool sret = false;
        Type rt = sig.ret;
        if (cStruct(rt))
        {
            int n = rt->st->cBytes;
            if (small(n))
            {
                retC = "i" + itos(8 * n);
            }
            else
            {
                sret = true;
                retAt = blockSlot(rt);
                declParams = "ptr sret([" + itos(n) + " x i8])";
                args = "ptr sret([" + itos(n) + " x i8]) " + retAt;
            }
        }
        else if (rt != TY_VOID)
        {
            retC = rt->kind == K_PTR ? "ptr" : cty(sig.retCk);
        }
        for (size_t k = 0; k < xs.size(); k++)
        {
            Type t = sig.types[k];
            int ck = sig.cks[k];
            std::string v = expr(xs[k]), c, cv;
            if (cStruct(t))
            {
                int n = t->st->cBytes;
                if (small(n))
                {
                    c = "i" + itos(8 * n);
                    cv = val("load " + c + ", ptr " + v);
                }
                else
                {
                    c = "ptr";
                    cv = blockSlot(t);
                    copy(cv, v, t);
                }
            }
            else if (t->kind == K_PTR)
            {
                c = "ptr";
                cv = v;
            }
            else if (ck == CK_STR)
            {
                c = "ptr";
                cv = val("call ptr @smd_cstr(ptr " + sptr(v) + ", i64 " + slen(v) + ")");
            }
            else
            {
                c = cty(ck);
                cv = toC(ck, v);
            }
            declParams += std::string(declParams.empty() ? "" : ", ") + c;
            args += std::string(args.empty() ? "" : ", ") + c + " " + cv;
        }
        const std::string& sym = callee;
        if (dll && !declared.count(sym))
        {
            declared.insert(sym);
            out += "declare dllimport " + retC + " " + sym + "(" + declParams + ")\n";
        }
        if (retC == "void")
        {
            ins("call void " + sym + "(" + args + ")");
            return sret ? retAt : "";
        }
        std::string r = val("call " + retC + " " + sym + "(" + args + ")");
        if (cStruct(rt))
        {
            std::string a = blockSlot(rt);
            ins("store " + retC + " " + r + ", ptr " + a);
            return a;
        }
        if (rt->kind == K_PTR) return r;
        if (sig.retCk == CK_STR)
        {
            std::string b = newBuf();
            ins("call void @smd_cstr_text(ptr " + b + ", ptr " + r + ")");
            return bufStr(b);
        }
        return fromC(sig.retCk, r);
    }

    // ---- callbacks: C calling a Smolder function ----
    //
    // A Smolder function handed to C is the address of a small C function
    // made for it, which changes the C values to Smolder ones, calls it,
    // and gives its result back as a C value.
    std::map<std::pair<Fn*, Type>, std::string> callbacks;

    std::string callbackName(Fn* g, Type ct)
    {
        std::string& n = callbacks[{g, ct}];
        if (n.empty()) n = "@\"cb." + itos((int64_t)callbacks.size()) + "." + g->name + "\"";
        return n;
    }

    void callbackFn(Fn* g, Type ct, const std::string& name)
    {
        begin(&initDummy);
        std::string params, args = g->lambda ? "ptr null" : "";
        for (size_t k = 0; k < ct->params.size(); k++)
        {
            Type t = ct->params[k];
            int ck = ct->cks[k];
            std::string in = "%c" + itos((int64_t)k), c, v;
            if (t->kind == K_PTR)
            {
                c = "ptr";
                v = in;
            }
            else if (ck == CK_STR)
            {
                c = "ptr";
                std::string b = newBuf();
                ins("call void @smd_cstr_text(ptr " + b + ", ptr " + in + ")");
                v = bufStr(b);
            }
            else
            {
                c = cty(ck);
                v = fromC(ck, in);
            }
            params += std::string(params.empty() ? "" : ", ") + c + " " + in;
            args += std::string(args.empty() ? "" : ", ") + ty(t) + " " + v;
        }
        std::string retC = "void";
        if (ct->ret != TY_VOID) retC = ct->ret->kind == K_PTR ? "ptr" : cty(ct->retCk);
        if (retOf(g) == "void")
        {
            ins("call void " + fname(g) + "(" + args + ")");
        }
        else
        {
            std::string r = val("call " + ty(g->ret) + " " + fname(g) + "(" + args + ")");
            if (retC != "void")
            {
                ins("ret " + retC + " " + (ct->ret->kind == K_PTR ? r : toC(ct->retCk, r)));
                term = true;
            }
        }
        if (!term) ins("ret void");
        term = true;
        out += "define internal " + retC + " " + name + "(" + params + ") {\nentry:\n" + allocas + body + "}\n\n";
    }

    std::string listCall(Expr* e)
    {
        if (e->listOp == LOP_SLICE)
        {
            std::string s = expr(e->self);
            std::string a = expr(e->args[0]), b = expr(e->args[1]);
            std::string n = slen(s);
            std::string ok = label(), bad = label();
            std::string c1 = val("icmp sle i64 0, " + a), c2 = val("icmp sle i64 " + a + ", " + b),
                        c3 = val("icmp sle i64 " + b + ", " + n);
            cbr(val("and i1 " + val("and i1 " + c1 + ", " + c2) + ", " + c3), ok, bad);
            bind(bad);
            panic(6, a, b, e->pos);
            bind(ok);
            return makeStr(gepv(sptr(s), a), val("sub i64 " + b + ", " + a));
        }
        if (e->listOp == LOP_MAPCLEAR)
        {
            std::string mp = place(e->self, nullptr);
            for (int k = 0; k < 3; k++) ins("store i64 0, ptr " + gep(load(ptrTy(), gep(mp, 8 * k)), 8));
            return "";
        }
        if (e->listOp == LOP_MAPDEL)
        {
            Type vt = e->self->type->elem;
            int esz = itemSize(vt);
            std::string i = direct(e->fn, e->args);
            std::string go = label(), end = label();
            cbr(val("icmp sge i64 " + i + ", 0"), go, end);
            bind(go);
            std::string vals = load(ptrTy(), gep(place(e->self, nullptr), 8 * MAP_VALS));
            std::string last = val("sub i64 " + load(TY_INT, gep(vals, 8)) + ", 1");
            ins("store i64 " + last + ", ptr " + gep(vals, 8));
            std::string data = load(ptrTy(), vals);
            std::string from = itemAt(data, last, esz);
            std::string to = itemAt(data, i, esz);
            ins("call void @llvm.memcpy.p0.p0.i64(ptr " + to + ", ptr " + from + ", i64 " + itos(esz) + ", i1 false)");
            bind(end);
            return "";
        }
        Type el = e->self->type->elem;
        std::string esz = itos(itemSize(el));
        switch (e->listOp)
        {
        case LOP_ADD:
        {
            std::string v = expr(e->args.back());
            std::string l = expr(e->self);
            store(el, addSlot(l, itemSize(el)), v, true, ITEM);
            return "";
        }
        case LOP_INSERT:
        {
            std::string v = expr(e->args[1]);
            std::string i = expr(e->args[0]);
            std::string l = expr(e->self);
            store(el, val("call ptr @smd_list_insert(ptr " + l + ", i64 " + i + ", i64 " + esz + ", " + where(e->pos) + ")"),
                  v, true);
            return "";
        }
        case LOP_REMOVE:
        {
            std::string i = expr(e->args[0]);
            std::string l = expr(e->self);
            ins("call void @smd_list_remove(ptr " + l + ", i64 " + i + ", i64 " + esz + ", " + where(e->pos) + ")");
            return "";
        }
        case LOP_POP:
        {
            std::string l = expr(e->self);
            return load(el, val("call ptr @smd_list_pop(ptr " + l + ", i64 " + esz + ", " + where(e->pos) + ")"), true);
        }
        case LOP_CLEAR:
            ins("store i64 0, ptr " + gep(expr(e->self), 8));
            return "";
        default:
            no(e->pos, "this list method");
        }
    }

    // The place for a new item at the end of list l: right there when it
    // has room (most of the time), else the run time makes it bigger.
    std::string addSlot(const std::string& l, int esz)
    {
        std::string n = hload(TY_INT, gep(l, 8)), cap = hload(TY_INT, gep(l, 16));
        std::string fast = label(), slow = label(), done = label();
        cbr(val("icmp slt i64 " + n + ", " + cap), fast, slow);
        bind(fast);
        std::string data = hload(ptrTy(), l);
        std::string p1 = itemAt(data, n, esz);
        ins("store i64 " + val("add i64 " + n + ", 1") + ", ptr " + gep(l, 8) + HEAD);
        br(done);
        bind(slow);
        std::string p2 = val("call ptr @smd_list_add(ptr " + l + ", i64 " + itos(esz) + ")");
        br(done);
        bind(done);
        return val("phi ptr [" + p1 + ", %" + fast + "], [" + p2 + ", %" + slow + "]");
    }

    // m[k]: the address of the value; a missing key reads as a zero
    // value, and a write (num 1) adds it.
    std::string mapAt(Expr* e)
    {
        Type vt = e->type;
        int esz = itemSize(vt);
        std::string i = direct(e->fn, e->args);
        std::string r = slot("ptr");
        std::string have = label(), done = label();
        if (e->num == 0)
        {
            std::string miss = label();
            cbr(val("icmp sge i64 " + i + ", 0"), have, miss);
            bind(miss);
            std::string z = blockSlot(vt);
            initValue(vt, z);
            ins("store ptr " + z + ", ptr " + r);
            br(done);
        }
        else
        {
            std::string vals = load(ptrTy(), gep(place(e->lhs, nullptr), 8 * MAP_VALS));
            std::string n = load(TY_INT, gep(vals, 8));
            std::string add = label();
            cbr(val("icmp slt i64 " + i + ", " + n), have, add);
            bind(add);
            std::string p = val("call ptr @smd_list_add(ptr " + vals + ", i64 " + itos(esz) + ")");
            if (narrow(vt)) store(vt, p, zero(vt), true);
            else if (isBlock(vt) || vt->kind == K_LIST) initValue(vt, p);
            else store(vt, p, zero(vt));
            br(have);
        }
        bind(have);
        std::string vals = load(ptrTy(), gep(place(e->lhs, nullptr), 8 * MAP_VALS));
        std::string data = load(ptrTy(), vals);
        std::string item = itemAt(data, i, esz);
        ins("store ptr " + item + ", ptr " + r);
        bind(done);
        return load(ptrTy(), r);
    }

    // ---- built-in functions ----

    std::string builtin(Expr* e)
    {
        const std::string& n = e->lhs->text;
        auto arg = [&](size_t k) { return expr(e->args[k]); };
        if (n == "print" || n == "write")
        {
            std::string b = newBuf();
            write(b, e->args[0]);
            ins("call void @smd_b_line(ptr " + b + ", i64 " + (n == "print" ? "1" : "0") + ")");
            return "";
        }
        if (n == "draw")
        {
            console = true;
            direct(e->fn, {e->args[0], e->args[1]});
            std::string b = newBuf();
            write(b, e->args[2]);
            ins("call void @smd_b_line(ptr " + b + ", i64 0)");
            return "";
        }
        if (n == "color" || n == "background")
        {
            console = true;
            std::string b = newBuf();
            putText(b, e->text);
            ins("call void @smd_b_line(ptr " + b + ", i64 0)");
            return "";
        }
        if (Type to = numType(n))
        {
            std::string v = arg(0);
            Type from = e->args[0]->type;
            if (isInt(to) && isFloat(from))
            {
                // Out of range (or nan) gives the smallest int, as the CPU's
                // own conversion does in the lite build; LLVM leaves it undefined.
                std::string low = val("fcmp oge double " + v + ", -9.2233720368547758e18");
                std::string high = val("fcmp olt double " + v + ", 9.2233720368547758e18");
                std::string fits = val("and i1 " + low + ", " + high);
                std::string safe = val("select i1 " + fits + ", double " + v + ", double 0.0");
                std::string n = val("fptosi double " + safe + " to i64");
                std::string r = val("select i1 " + fits + ", i64 " + n + ", i64 -9223372036854775808");
                return cut(to, r);
            }
            if (isFloat(to) && isInt(from)) v = val("sitofp i64 " + v + " to double");
            if (to == TY_F32) return val("fpext float " + val("fptrunc double " + v + " to float") + " to double");
            if (isSmall(to) && from != to) return cut(to, v);
            return v;
        }
        if (n == "sqrt" || n == "floor" || n == "ceil") return val("call double @llvm." + n + ".f64(double " + arg(0) + ")");
        if (n == "abs")
        {
            std::string v = arg(0);
            if (isFloat(e->type)) return val("call double @llvm.fabs.f64(double " + v + ")");
            std::string neg = val("icmp slt i64 " + v + ", 0");
            return cut(e->type, val("select i1 " + neg + ", i64 " + val("sub i64 0, " + v) + ", i64 " + v));
        }
        if (n == "min" || n == "max" || n == "clamp")
        {
            bool f = isFloat(e->type);
            std::string t = f ? "double" : "i64";
            auto pick = [&](const std::string& a, const std::string& b, bool wantMin) {
                std::string c = val(f ? std::string("fcmp ") + (wantMin ? "olt" : "ogt") + " double " + a + ", " + b
                                      : std::string("icmp ") + (wantMin ? "slt" : "sgt") + " i64 " + a + ", " + b);
                return val("select i1 " + c + ", " + t + " " + a + ", " + t + " " + b);
            };
            std::string a = arg(0), b = arg(1);
            if (n == "min") return pick(a, b, true);
            if (n == "max") return pick(a, b, false);
            return pick(pick(a, b, false), arg(2), true);
        }
        if (n == "char")
        {
            std::string v = arg(0);
            std::string b = newBuf();
            ins("call void @smd_b_byte(ptr " + b + ", i64 " + v + ")");
            return bufStr(b);
        }
        if (n == "exit")
        {
            ins("call void @smd_exit(i64 " + arg(0) + ")");
            return "";
        }
        if (n == "new")
        {
            Expr* x = e->args[0];
            Type t = x->type;
            std::string p = val("call ptr @smd_alloc(i64 " + itos(8 * std::max(1, t->slots)) + ")");
            if (x->kind == E_STRUCTLIT) store(t, p, expr(x));
            else initValue(t, p);
            return p;
        }
        if (n == "free")
        {
            Expr* x = e->args[0];
            std::string v = expr(x);
            if (x->type->kind == K_LIST)
            {
                ins("call void @smd_list_free(ptr " + v + ")");
            }
            else
            {
                ins("call void @smd_free(ptr " + v + ")");
                if (Checker::addressable(x)) store(x->type, place(x, nullptr), "null");
            }
            return "";
        }
        if (n == "read_file")
        {
            std::string s = arg(0);
            std::string b = newBuf();
            ins("call void @smd_read_file(ptr " + b + ", ptr " + sptr(s) + ", i64 " + slen(s) + ")");
            return bufStr(b);
        }
        if (n == "write_file" || n == "append_file")
        {
            std::string f = arg(0), t = arg(1);
            return val("call i64 @smd_write_file(ptr " + sptr(f) + ", i64 " + slen(f) + ", ptr " + sptr(t) + ", i64 " +
                       slen(t) + ", i64 " + (n == "append_file" ? "1" : "0") + ")");
        }
        if (n == "file_exists" || n == "delete_file")
        {
            std::string f = arg(0);
            return val("call i64 @smd_" + n + "(ptr " + sptr(f) + ", i64 " + slen(f) + ")");
        }
        // Small helpers of the built-in library.
        if (n == "_smolder_flush") { ins("call void @smd_flush()"); return ""; }
        if (n == "_smolder_time_ms") return val("call i64 @smd_time_ms()");
        if (n == "_smolder_time_seed" || n == "_smolder_tsc") return val("call i64 @smd_time_seed()");
        if (n == "_smolder_qpc_freq") return val("call i64 @smd_qpc_freq()");
        if (n == "_smolder_sleep") { ins("call void @smd_sleep(i64 " + arg(0) + ")"); return ""; }
        if (n == "_smolder_key") return val("call i64 @smd_key(i64 " + arg(0) + ")");
        if (n == "_smolder_key_pressed") return val("call i64 @smd_key_pressed(i64 " + arg(0) + ")");
        if (n == "_smolder_alloc") return val("ptrtoint ptr " + val("call ptr @smd_alloc(i64 " + arg(0) + ")") + " to i64");
        if (n == "_smolder_free") { ins("call void @smd_free(ptr " + val("inttoptr i64 " + arg(0) + " to ptr") + ")"); return ""; }
        if (n == "_smolder_f64_bits") return val("bitcast i64 " + arg(0) + " to double");
        if (n == "_smolder_bits_of") return val("bitcast double " + arg(0) + " to i64");
        if (n == "_smolder_peek") return val("load i64, ptr " + val("inttoptr i64 " + arg(0) + " to ptr"));
        if (n == "_smolder_poke")
        {
            std::string at = val("inttoptr i64 " + arg(0) + " to ptr");
            ins("store i64 " + arg(1) + ", ptr " + at);
            return "";
        }
        if (n == "_smolder_teb") return val("load i64, ptr addrspace(256) inttoptr (i64 48 to ptr addrspace(256))");
        if (n == "_smolder_spawn") return val("call i64 @smd_spawn(ptr " + arg(0) + ")");
        if (n == "_smolder_read_chunk" || n == "_smolder_cmdline" || n == "_smolder_cstr")
        {
            std::string b = newBuf();
            if (n == "_smolder_read_chunk") ins("call void @smd_read_chunk(ptr " + b + ")");
            else if (n == "_smolder_cmdline") ins("call void @smd_cmdline(ptr " + b + ")");
            else ins("call void @smd_cstr_text(ptr " + b + ", ptr " + val("inttoptr i64 " + arg(0) + " to ptr") + ")");
            return bufStr(b);
        }
        no(e->pos, "'" + n + "'");
    }

    // ---- writing values as text (print, "{...}") ----

    void write(const std::string& b, Expr* x)
    {
        if (x->kind == E_INTERP)
        {
            for (Expr* part : x->args) write(b, part);
            return;
        }
        if (x->kind == E_STR)
        {
            putText(b, x->text);
            return;
        }
        writeTyped(b, x->type, expr(x), false);
    }

    void writeTyped(const std::string& b, Type t, const std::string& v, bool quote)
    {
        if (t == TY_BOOL)
        {
            ins("call void @smd_b_bool(ptr " + b + ", i64 " + v + ")");
        }
        else if (isInt(t))
        {
            ins("call void @smd_b_int(ptr " + b + ", i64 " + v + ")");
        }
        else if (isFloat(t))
        {
            ins("call void @smd_b_f64(ptr " + b + ", double " + v + ")");
        }
        else if (t->kind == K_STR)
        {
            if (quote) putText(b, "\"");
            ins("call void @smd_b_str(ptr " + b + ", ptr " + sptr(v) + ", i64 " + slen(v) + ")");
            if (quote) putText(b, "\"");
        }
        else if (t->kind == K_ENUM)
        {
            std::string tab = enumTable(t);
            std::string n = itos((int64_t)t->en->items.size());
            std::string p = val("load ptr, ptr " + val("getelementptr [" + n + " x ptr], ptr @\"" + tab + ".p\", i64 0, i64 " + v));
            std::string len = val("load i64, ptr " + val("getelementptr [" + n + " x i64], ptr @\"" + tab + ".n\", i64 0, i64 " + v));
            ins("call void @smd_b_str(ptr " + b + ", ptr " + p + ", i64 " + len + ")");
        }
        else if (t->kind == K_PTR)
        {
            std::string nil = label(), some = label(), end = label();
            cbr(val("icmp eq ptr " + v + ", null"), nil, some);
            bind(nil);
            putText(b, "nil");
            br(end);
            bind(some);
            putText(b, t->name);
            bind(end);
        }
        else if (t->kind == K_FN)
        {
            putText(b, t->name);
        }
        else if (t->kind == K_CFN)
        {
            std::string nil = label(), some = label(), end = label();
            cbr(val("icmp eq i64 " + v + ", 0"), nil, some);
            bind(nil);
            putText(b, "nil");
            br(end);
            bind(some);
            putText(b, t->name);
            bind(end);
        }
        else
        {
            ins("call void " + writerName(t) + "(ptr " + b + ", " + ty(t) + " " + v + ")");
        }
    }

    std::string enumTable(Type t)
    {
        auto it = enumTables.find(t);
        if (it != enumTables.end()) return it->second;
        std::string name = "en." + t->name + "." + itos((int64_t)enumTables.size());
        std::string ps, ns;
        for (const std::string& item : t->en->items)
        {
            ps += std::string(ps.empty() ? "" : ", ") + "ptr " + strPtr(item);
            ns += std::string(ns.empty() ? "" : ", ") + "i64 " + itos((int64_t)item.size());
        }
        std::string n = itos((int64_t)t->en->items.size());
        out += "@\"" + name + ".p\" = private constant [" + n + " x ptr] [" + ps + "]\n";
        out += "@\"" + name + ".n\" = private constant [" + n + " x i64] [" + ns + "]\n";
        return enumTables[t] = name;
    }

    std::string writerName(Type t)
    {
        auto it = writers.find(t);
        if (it != writers.end()) return it->second;
        std::string name = "@\"smd.w." + itos((int64_t)writers.size()) + "\"";
        writers[t] = name;
        writerTodo.push_back(t);
        return name;
    }

    // A function that writes a struct, list, array, map or enum with
    // values: Player{hp = 3}, [1, 2], {"a": 1}, Circle(2).
    void writer(Type t)
    {
        // Keep the function being built, if any.
        std::string oldBody = body, oldAllocas = allocas;
        bool oldTerm = term;
        Fn* oldCur = cur;
        auto oldLoops = loops;
        auto oldDefers = defers;
        begin(&initDummy);
        std::string b = "%b", v = "%v";
        if (isMap(t))
        {
            putText(b, "{");
            std::string keys = load(ptrTy(), gep(v, 8 * MAP_KEYS)), vals = load(ptrTy(), gep(v, 8 * MAP_VALS));
            each(keys, [&](const std::string& i)
            {
                std::string first = label(), go = label();
                cbr(val("icmp eq i64 " + i + ", 0"), first, go);
                bind(go);
                putText(b, ", ");
                bind(first);
                writeItem(b, t->key, keys, i);
                putText(b, ": ");
                writeItem(b, t->elem, vals, i);
            });
            putText(b, "}");
        }
        else if (isTagged(t))
        {
            EnumDecl* en = t->st->tagged;
            std::string tag = load(TY_INT, v);
            std::string end = label();
            for (size_t k = 0; k < en->items.size(); k++)
            {
                std::string yes = label(), next = label();
                cbr(val("icmp eq i64 " + tag + ", " + itos((int64_t)k)), yes, next);
                bind(yes);
                putText(b, en->items[k]);
                auto& d = en->data[k];
                for (size_t j = 0; j < d.size(); j++)
                {
                    putText(b, j ? ", " : "(");
                    writeTyped(b, d[j]->type, load(d[j]->type, gep(v, d[j]->off)), true);
                }
                if (!d.empty()) putText(b, ")");
                br(end);
                bind(next);
            }
            bind(end);
        }
        else if (t->kind == K_STRUCT)
        {
            putText(b, t->name + "{");
            const std::vector<Field*>& fs = t->st->fields;
            for (size_t k = 0; k < fs.size(); k++)
            {
                Field* f = fs[k];
                putText(b, (k ? ", " : "") + f->name + " = ");
                std::string a = gep(v, f->off);
                writeTyped(b, f->type, f->ck ? loadC(f->ck, a) : load(f->type, a), true);
            }
            putText(b, "}");
        }
        else  // a list or an array
        {
            putText(b, "[");
            auto one = [&](const std::string& i, const std::string& data) {
                std::string first = label(), go = label();
                cbr(val("icmp eq i64 " + i + ", 0"), first, go);
                bind(go);
                putText(b, ", ");
                bind(first);
                int esz = t->kind == K_LIST ? itemSize(t->elem) : 8 * t->elem->slots;
                std::string a = itemAt(data, i, esz);
                writeTyped(b, t->elem, load(t->elem, a, t->kind == K_LIST), true);
            };
            if (t->kind == K_LIST)
            {
                each(v, [&](const std::string& i) { one(i, load(ptrTy(), v)); });
            }
            else
            {
                std::string idx = slot("i64");
                ins("store i64 0, ptr " + idx);
                std::string test = label(), top = label(), end = label();
                bind(test);
                std::string i = load(TY_INT, idx);
                cbr(val("icmp slt i64 " + i + ", " + itos(t->count)), top, end);
                bind(top);
                one(i, v);
                ins("store i64 " + val("add i64 " + i + ", 1") + ", ptr " + idx);
                br(test);
                bind(end);
            }
            putText(b, "]");
        }
        ins("ret void");
        term = true;
        out += "define internal void " + writers[t] + "(ptr %b, " + ty(t) + " %v) {\nentry:\n" + allocas + body + "}\n\n";
        body = oldBody;
        allocas = oldAllocas;
        term = oldTerm;
        cur = oldCur;
        loops = oldLoops;
        defers = oldDefers;
    }

    // Item i of the list at l, written.
    void writeItem(const std::string& b, Type el, const std::string& l, const std::string& i)
    {
        std::string data = load(ptrTy(), l);
        std::string a = itemAt(data, i, itemSize(el));
        writeTyped(b, el, load(el, a, true), true);
    }

    // Run f(i) for each index of the list l.
    template <class F> void each(const std::string& l, F f)
    {
        std::string idx = slot("i64");
        ins("store i64 0, ptr " + idx);
        std::string test = label(), top = label(), end = label();
        bind(test);
        std::string i = load(TY_INT, idx);
        cbr(val("icmp slt i64 " + i + ", " + load(TY_INT, gep(l, 8))), top, end);
        bind(top);
        f(i);
        ins("store i64 " + val("add i64 " + load(TY_INT, idx) + ", 1") + ", ptr " + idx);
        br(test);
        bind(end);
    }
};

// Where LLVM's clang is: an llvm folder next to smolder.exe (the Speed
// download), or one set up for this user.
static std::string findLlvm()
{
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string here(exe, n);
    here = here.substr(0, here.find_last_of("\\/") + 1);
    std::vector<std::string> tries = {here + "llvm\\bin\\"};
    if (const char* la = getenv("LOCALAPPDATA")) tries.push_back(std::string(la) + "\\smolder-llvm\\llvm\\bin\\");
    for (const std::string& d : tries)
        if (GetFileAttributesA((d + "clang.exe").c_str()) != INVALID_FILE_ATTRIBUTES) return d;
    return "";
}

// Run a program and wait; returns its exit code.
static int runTool(const std::vector<std::string>& args)
{
    std::vector<std::string> words;
    for (const std::string& w : args)
        words.push_back(w.find_first_of(" \t") != std::string::npos ? "\"" + w + "\"" : w);
    std::vector<const char*> argv;
    for (const std::string& w : words) argv.push_back(w.c_str());
    argv.push_back(nullptr);
    return (int)_spawnv(_P_WAIT, args[0].c_str(), argv.data());
}

// Build the .exe from LLVM IR with clang and lld. Returns "" or an error.
static std::string speedBuild(const std::string& ll, const std::string& out, bool gui, bool native,
                               const std::map<std::string, std::set<std::string>>& imports)
{
    std::string bin = findLlvm();
    if (bin.empty())
        return "the speed build needs LLVM: use the Smolder Speed download, which has an llvm folder next to smolder.exe";
    char tmp[MAX_PATH];
    GetTempPathA(MAX_PATH, tmp);
    // A folder of its own, so two builds at once (VS Code and a
    // terminal, say) don't write over each other's files.
    std::string dir = std::string(tmp) + "smolder_speed_" + std::to_string(GetCurrentProcessId()) + "\\";
    CreateDirectoryA(dir.c_str(), nullptr);
    std::vector<std::string> made;
    auto write = [&](const std::string& path, const std::string& text) {
        FILE* f = fopen(path.c_str(), "wb");
        if (!f) return false;
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
        made.push_back(path);
        return true;
    };
    // An import library for each DLL the program uses (kernel32, user32,
    // and any 'extern' DLL like raylib), listing the functions it calls.
    std::vector<std::string> args = {bin + "clang.exe", "-O2", "--target=x86_64-pc-windows-msvc", "-fuse-ld=lld",
                                     "-nostdlib", "-mno-stack-arg-probe", "-fno-builtin", "-Wno-override-module",
                                     "-march=x86-64-v2",  // SSE4.1 rounding, as the lite build uses
                                     "-ffunction-sections", "-fdata-sections",  // unused run time left out
                                     // Branches, not conditional moves, in loops: a branch that
                                     // usually goes the same way costs less than a cmov chain.
                                     "-mllvm", "-x86-cmov-converter-force-all",
                                     dir + "program.ll", dir + "speed_rt.c"};
    // --native: every instruction this processor has (AVX2 and wider
    // vectors on most), for a program that will run on this computer.
    // Floats are not fused (no FMA), so the answers stay the same.
    if (native) args.push_back("-march=native");
    // Each library file gets its own number: "a.dll" and "a.l" would
    // otherwise both make a.lib, and the second would replace the first.
    int libNo = 0;
    for (auto& [dll, fns] : imports)
    {
        std::string base = "imp" + std::to_string(libNo++) + "_" + dll.substr(0, dll.find_last_of('.'));
        std::string def = "LIBRARY " + dll + "\nEXPORTS\n";
        for (const std::string& f : fns) def += f + "\n";
        std::string lib = dir + base + ".lib";
        write(dir + base + ".def", def);
        if (runTool({bin + "llvm-dlltool.exe", "-m", "i386:x86-64", "-d", dir + base + ".def", "-l", lib}) != 0)
            return "llvm-dlltool could not make " + base + ".lib";
        args.push_back(lib);
        made.push_back(lib);
    }
    if (!write(dir + "program.ll", ll) || !write(dir + "speed_rt.c", runtimeText())) return "cannot write to " + dir;
    args.push_back(std::string("-Wl,/entry:smd_start,/stack:8388608,/subsystem:") + (gui ? "windows" : "console"));
    args.push_back("-o");
    args.push_back(out);
    int code = runTool(args);
    if (code != 0) return "clang could not build it (exit code " + std::to_string(code) + "); the IR is in " + dir + "program.ll";
    for (const std::string& f : made) DeleteFileA(f.c_str());
    RemoveDirectoryA(dir.c_str());
    return "";
}

// Read, tokenize and parse one source file into the module.
static void loadFile(Module& mod, int id, const std::string& text, bool prelude)
{
    Pos start;
    start.file = id;
    Lexer lex(text, start);
    lex.run();
    Parser parser(lex.out);
    parser.parse(mod, prelude);
}

// The full path of a file, for telling whether two names are the same file.
static std::string fullPath(const std::string& path)
{
    char buf[MAX_PATH];
    DWORD n = GetFullPathNameA(path.c_str(), MAX_PATH, buf, nullptr);
    std::string r = n > 0 && n < MAX_PATH ? std::string(buf, n) : path;
    for (char& ch : r) ch = (char)tolower((unsigned char)ch);
    return r;
}

static std::string dirOf(const std::string& path)
{
    size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? "" : path.substr(0, slash + 1);
}

// Find an imported file: next to the file that imports it, then in
// the lib folder next to smolder.exe.
static std::string findImport(const std::string& from, std::string name)
{
    if (name.size() < 4 || name.compare(name.size() - 4, 4, ".smd") != 0) name += ".smd";
    std::string here = dirOf(from) + name;
    if (GetFileAttributesA(here.c_str()) != INVALID_FILE_ATTRIBUTES) return here;
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string lib = dirOf(std::string(exe, n)) + "lib\\" + name;
    if (GetFileAttributesA(lib.c_str()) != INVALID_FILE_ATTRIBUTES) return lib;
    return "";
}

// Load the program and everything it imports. Globals are then put in
// an order where each file's come after those of the files it imports,
// so they are set up first.
static void loadProgram(Module& mod, const std::string& src, const std::string& text)
{
    fileNames = {"<smolder library>", src};
    loadFile(mod, 0, preludeText(), true);
    loadFile(mod, 1, text, false);

    std::vector<std::string> full = {"", fullPath(src)};
    for (size_t k = 0; k < mod.imports.size(); k++)
    {
        ImportDecl im = mod.imports[k];  // a copy: loading adds to the list
        std::string path = findImport(fileNames[im.pos.file], im.path);
        if (path.empty())
        {
            std::string name = im.path;
            if (name.size() < 4 || name.compare(name.size() - 4, 4, ".smd") != 0) name += ".smd";
            fail(im.pos, "cannot find '" + name + "' next to this file or in the lib "
                         "folder next to smolder.exe");
        }
        std::string fp = fullPath(path);
        int id = -1;
        for (size_t f = 0; f < full.size(); f++)
            if (full[f] == fp) id = (int)f;
        if (id < 0)
        {
            std::string body;
            if (!readFile(path, body)) fail(im.pos, "cannot read " + path);
            id = (int)fileNames.size();
            fileNames.push_back(path);
            full.push_back(fp);
            loadFile(mod, id, body, false);
        }
        mod.imports[k].target = id;
    }

    // Order files so that imported ones come first.
    std::vector<int> rank(fileNames.size(), -1);
    std::vector<bool> busy(fileNames.size(), false);
    int next = 0;
    auto visit = [&](auto& self, int f) -> void {
        if (rank[f] >= 0 || busy[f]) return;
        busy[f] = true;
        for (ImportDecl& im : mod.imports)
            if (im.pos.file == f) self(self, im.target);
        rank[f] = next++;
    };
    visit(visit, 0);
    for (int f = 1; f < (int)fileNames.size(); f++) visit(visit, f);
    std::stable_sort(mod.globals.begin(), mod.globals.end(), [&](Stmt* a, Stmt* b)
    {
        return rank[a->var->pos.file] < rank[b->var->pos.file];
    });
}

// game.exe -> C:\full\path\game.profile
static std::string profilePath(const std::string& exe)
{
    char buf[MAX_PATH];
    DWORD n = GetFullPathNameA(exe.c_str(), MAX_PATH, buf, nullptr);
    std::string p = n > 0 && n < MAX_PATH ? std::string(buf, n) : exe;
    size_t dot = p.find_last_of('.');
    if (dot != std::string::npos && dot > p.find_last_of("/\\")) p = p.substr(0, dot);
    return p + ".profile";
}

// After 'smolder run --profile': the functions that took the most time.
static void printProfile(const std::string& path)
{
    std::string text;
    if (!readFile(path, text))
    {
        printf("\n(no profile: the program did not finish normally)\n");
        return;
    }
    struct Row { std::string name, where; long long calls, self, total; };
    std::vector<Row> rows;
    long long ticks = 1, micros = 0;
    size_t at = 0;
    while (at < text.size())
    {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        if (line.rfind("ticks ", 0) == 0) ticks = std::max(1LL, atoll(line.c_str() + 6));
        if (line.rfind("micros ", 0) == 0) micros = atoll(line.c_str() + 7);
        std::vector<std::string> f;
        size_t s = 0, bar;
        while ((bar = line.find('|', s)) != std::string::npos)
        {
            f.push_back(line.substr(s, bar - s));
            s = bar + 1;
        }
        f.push_back(line.substr(s));
        if (f.size() != 6) continue;
        std::string file = f[0].substr(f[0].find_last_of("/\\") + 1);
        rows.push_back({f[2], file + ":" + f[1], atoll(f[3].c_str()), atoll(f[4].c_str()),
                        atoll(f[5].c_str())});
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.self > b.self; });
    double msPerTick = micros / 1000.0 / (double)ticks;
    printf("\nprofile: %.1f ms in all (written to %s)\n", micros / 1000.0, path.c_str());
    printf("  %10s %6s %10s %10s  %s\n", "self ms", "self%", "total ms", "calls", "function");
    for (size_t k = 0; k < rows.size() && k < 12; k++)
    {
        const Row& r = rows[k];
        if (r.calls == 0) continue;
        printf("  %10.2f %5.1f%% %10.2f %10lld  %s  (%s)\n", r.self * msPerTick,
               100.0 * r.self / (double)ticks, r.total * msPerTick, r.calls,
               r.name.c_str(), r.where.c_str());
    }
}

static bool save(const std::string& path, const std::vector<u8>& bytes)
{
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    return fclose(f) == 0 && ok;
}

// hello.smd -> hello.exe
static std::string exePath(const std::string& src)
{
    size_t dot = src.find_last_of('.');
    size_t slash = src.find_last_of("/\\");
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash))
        return src.substr(0, dot) + ".exe";
    return src + ".exe";
}

// Who made it, which one it is, and what it was built with:
// the first thing you see, like gcc --version.
static void banner(FILE* to)
{
    fprintf(to,
            "Smolder " VERSION " (updated " UPDATED ")\n"
            "Copyright (c) 2026 " HOLDER ". MIT License: free to use, change and share;\n"
            "comes with no warranty. See LICENSE for the full text.\n"
            "Target: x86_64-windows. Built %s with g++ %s, C++%ld.\n\n",
            __DATE__, __VERSION__, (long)(__cplusplus / 100 % 100));
}

static void usage()
{
    banner(stderr);
    fprintf(stderr,
            "usage: smolder <file.smd> [-o out.exe]   build an .exe\n"
            "       smolder run <file.smd> [words]     build and run it; the words go to\n"
            "                                          the program (see args())\n"
            "options: --version                      who made it, which version, built when\n"
            "         --stats                        show what is in the .exe\n"
            "         --ll                           a speed build that also keeps the LLVM IR (.ll)\n"
            "         --window                       no console window (for raylib games)\n"
            "         --speed                        build with LLVM for the fastest program\n"
            "                                        (Smolder Speed download; part of the language so far)\n"
            "         --native                       a speed build using all of this processor\n"
            "                                        (AVX2...); it may not run on older ones\n"
            "         --profile                      time every function while it runs;\n"
            "                                        results go to <name>.profile\n");
}

int main(int argc, char** argv)
{
    std::vector<std::string> args(argv + 1, argv + argc);
    bool run = false;
    bool stats = false;
    bool gui = false;
    bool speed = false;  // --speed: LLVM builds the .exe
    bool native = false; // --native: a speed build for this processor only
    bool keepLl = false; // --ll: also keep the LLVM IR, as game.ll
    bool profile = false;
    std::string src, out;
    std::vector<std::string> progArgs;

    for (size_t k = 0; k < args.size(); k++)
    {
        const std::string& x = args[k];
        if (k == 0 && x == "run")
        {
            run = true;
        }
        else if (x == "-o" && k + 1 < args.size())
        {
            out = args[++k];
        }
        else if (x == "--profile")
        {
            profile = true;
        }
        else if (x == "--window")
        {
            gui = true;
        }
        else if (x == "--speed")
        {
            speed = true;
        }
        else if (x == "--gc-test")
        {
            gcTest = true;
        }
        else if (x == "--native")
        {
            native = speed = true;
        }
        else if (x == "--ll")
        {
            keepLl = speed = true;
        }
        else if (x == "--stats")
        {
            stats = true;
        }
        else if (x == "--version" || x == "-v")
        {
            banner(stdout);
            return 0;
        }
        else if (x == "-h" || x == "--help")
        {
            usage();
            return 0;
        }
        else if (src.empty() && x[0] != '-')
        {
            src = x;
            if (run)
            {
                // smolder run game.smd a b: a and b are for the program.
                progArgs.assign(args.begin() + k + 1, args.end());
                break;
            }
        }
        else
        {
            usage();
            return 1;
        }
    }
    if (src.empty())
    {
        usage();
        return 1;
    }
    if (out.empty()) out = exePath(src);

    std::string text;
    if (!readFile(src, text))
    {
        fprintf(stderr, "error: cannot read %s\n", src.c_str());
        return 1;
    }

    Module mod;
    loadProgram(mod, src, text);
    Checker checker(mod);
    checker.run();

    if (speed)
    {
        // The speed build: LLVM makes the .exe.
        LLGen lg(mod);
        std::string ll = lg.run(&checker.initFn, checker.mainFn);
        if (keepLl)
        {
            std::string at = out.substr(0, out.find_last_of('.')) + ".ll";
            if (FILE* f = fopen(at.c_str(), "wb"))
            {
                fwrite(ll.data(), 1, ll.size(), f);
                fclose(f);
            }
        }
        std::string err = speedBuild(ll, out, gui, native, lg.imports);
        if (!err.empty())
        {
            fprintf(stderr, "error: %s\n", err.c_str());
            return 1;
        }
        // DLLs from the lib folder (like raylib.dll) go next to the .exe.
        for (auto& [dll, fns] : lg.imports)
        {
            char exeName[MAX_PATH];
            DWORD n = GetModuleFileNameA(nullptr, exeName, MAX_PATH);
            std::string from = dirOf(std::string(exeName, n)) + "lib\\" + dll;
            if (GetFileAttributesA(from.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            std::string to = dirOf(fullPath(out)) + dll;
            if (fullPath(from) != fullPath(to)) CopyFileA(from.c_str(), to.c_str(), FALSE);
        }
        if (!run)
        {
            WIN32_FILE_ATTRIBUTE_DATA a;
            GetFileAttributesExA(out.c_str(), GetFileExInfoStandard, &a);
            printf("wrote %s (%lu bytes, speed build)\n", out.c_str(), (unsigned long)a.nFileSizeLow);
            return 0;
        }
    }

    Program prog;
    Gen gen(prog, mod);
    std::string profPath = profilePath(out);
    if (profile)
    {
        gen.profiling = true;
        gen.profPath = profPath;
        DeleteFileA(profPath.c_str());  // an old one would be misleading
    }
    u32 entry = gen.run(&checker.initFn, checker.mainFn);
    std::vector<u8> exe = writePe(prog, entry, gui);

    if (!save(out, exe))
    {
        fprintf(stderr, "error: cannot write %s\n", out.c_str());
        return 1;
    }

    // DLLs the program calls that are in the lib folder next to
    // smolder.exe (like raylib.dll) are copied next to the .exe, where
    // Windows looks for them.
    for (Fn* f : gen.reach)
    {
        if (!f->ext) continue;
        char exeName[MAX_PATH];
        DWORD n = GetModuleFileNameA(nullptr, exeName, MAX_PATH);
        std::string from = dirOf(std::string(exeName, n)) + "lib\\" + f->dll;
        std::string to = dirOf(fullPath(out)) + f->dll;
        if (GetFileAttributesA(from.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        if (fullPath(from) == fullPath(to)) continue;
        WIN32_FILE_ATTRIBUTE_DATA a, b;
        bool have = GetFileAttributesExA(to.c_str(), GetFileExInfoStandard, &b);
        GetFileAttributesExA(from.c_str(), GetFileExInfoStandard, &a);
        if (have && CompareFileTime(&a.ftLastWriteTime, &b.ftLastWriteTime) <= 0) continue;
        if (CopyFileA(from.c_str(), to.c_str(), FALSE) && !run)
            printf("copied %s next to the .exe\n", f->dll.c_str());
    }

    if (!run)
    {
        printf("wrote %s (%zu bytes)\n", out.c_str(), exe.size());
        if (stats)
        {
            printf("  code %zu bytes, data and imports %zu bytes, globals %u bytes (memory only)\n",
                   prog.code.size(), prog.data.size(), prog.bss);
            printf("  functions used: %zu of %zu\n", gen.reach.size(), mod.fns.size());
        }
        return 0;
    }

    fflush(stdout);
    // Quoted, so names with spaces stay one word for the program.
    std::vector<std::string> words = {out};
    for (const std::string& x : progArgs) words.push_back(x);
    for (std::string& w : words)
        if (w.empty() || w.find_first_of(" \t") != std::string::npos) w = "\"" + w + "\"";
    std::vector<const char*> child;
    for (const std::string& w : words) child.push_back(w.c_str());
    child.push_back(nullptr);
    intptr_t code = _spawnv(_P_WAIT, out.c_str(), child.data());
    if (profile && code != -1) printProfile(profPath);
    if (code == -1)
    {
        fprintf(stderr, "error: cannot run %s\n", out.c_str());
        return 1;
    }
    return (int)code;
}
