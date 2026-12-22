// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_syntax_highlighter.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace RocProfVis
{
namespace View
{

constexpr size_t           NPOS              = std::string_view::npos;
constexpr std::string_view LINE_COMMENT      = "//";
constexpr std::string_view BLOCK_COMMENT     = "/*";
constexpr std::string_view BLOCK_COMMENT_END = "*/";
constexpr std::string_view TYPE_SUFFIX       = "_t";
constexpr size_t           MAX_RAW_DELIMITER = 16;  // The C++ standard's limit.
constexpr char             MIN_VECTOR_SIZE   = '1';
constexpr char             MAX_VECTOR_SIZE   = '4';
constexpr unsigned char    FIRST_NON_ASCII   = 0x80;

struct ExtensionLanguage
{
    std::string_view extension;
    SyntaxLanguage   language;
};

// Lower case, without the dot. A .h file can be either language; C++ also covers
// what C headers contain.
constexpr ExtensionLanguage EXTENSION_LANGUAGES[] = {
    { "c", SyntaxLanguage::kC },     { "c++", SyntaxLanguage::kCpp },
    { "cc", SyntaxLanguage::kCpp },  { "cpp", SyntaxLanguage::kCpp },
    { "cu", SyntaxLanguage::kCpp },  { "cuh", SyntaxLanguage::kCpp },
    { "cxx", SyntaxLanguage::kCpp }, { "h", SyntaxLanguage::kCpp },
    { "h++", SyntaxLanguage::kCpp }, { "hh", SyntaxLanguage::kCpp },
    { "hip", SyntaxLanguage::kCpp }, { "hpp", SyntaxLanguage::kCpp },
    { "hxx", SyntaxLanguage::kCpp }, { "inl", SyntaxLanguage::kCpp },
    { "ipp", SyntaxLanguage::kCpp }, { "tpp", SyntaxLanguage::kCpp },
};

// The word lists are searched with a binary search, so they stay sorted.
constexpr std::string_view SHARED_KEYWORDS[] = {
    "__asm__",      "__attribute__", "__extension__", "__inline", "__inline__",
    "__restrict",   "__restrict__",  "__volatile__",  "alignas",  "alignof",
    "asm",          "auto",          "break",         "case",     "const",
    "constexpr",    "continue",      "default",       "do",       "else",
    "enum",         "extern",        "false",         "for",      "goto",
    "if",           "inline",        "nullptr",       "register", "return",
    "sizeof",       "static",        "static_assert", "struct",   "switch",
    "thread_local", "true",          "typedef",       "typeof",   "union",
    "volatile",     "while",
};

constexpr std::string_view C_KEYWORDS[] = {
    "_Alignas",   "_Alignof",  "_Atomic",        "_Complex",      "_Generic",
    "_Imaginary", "_Noreturn", "_Static_assert", "_Thread_local", "restrict",
};

constexpr std::string_view CPP_KEYWORDS[] = {
    "and",      "and_eq",       "bitand",    "bitor",     "catch",
    "class",    "co_await",     "co_return", "co_yield",  "compl",
    "concept",  "const_cast",   "consteval", "constinit", "decltype",
    "delete",   "dynamic_cast", "explicit",  "export",    "final",
    "friend",   "mutable",      "namespace", "new",       "noexcept",
    "not",      "not_eq",       "operator",  "or",        "or_eq",
    "override", "private",      "protected", "public",    "reinterpret_cast",
    "requires", "static_cast",  "template",  "this",      "throw",
    "try",      "typeid",       "typename",  "using",     "virtual",
    "xor",      "xor_eq",
};

constexpr std::string_view GPU_QUALIFIERS[] = {
    "__constant__",      "__device__",  "__forceinline__", "__global__", "__host__",
    "__launch_bounds__", "__managed__", "__noinline__",    "__shared__", "blockDim",
    "blockIdx",          "gridDim",     "threadIdx",       "warpSize",
};

constexpr std::string_view TYPES[] = {
    "_Bool", "_Float16", "__half", "__half2",  "__int128", "bool",
    "dim3",  "half",     "signed", "unsigned", "void",
};

// Types on their own, and GPU vector types with a size of 1 to 4, as in float4.
constexpr std::string_view VECTOR_BASE_TYPES[] = {
    "char",  "double", "float", "int",   "long",      "longlong",
    "short", "uchar",  "uint",  "ulong", "ulonglong", "ushort",
};

constexpr std::string_view STRING_PREFIXES[]     = { "L", "U", "u", "u8" };
constexpr std::string_view RAW_STRING_PREFIXES[] = { "LR", "R", "UR", "u8R", "uR" };

constexpr std::string_view INCLUDE_DIRECTIVES[] = { "import", "include", "include_next" };
// Directives whose arguments are not ordinary code.
constexpr std::string_view TEXT_DIRECTIVES[] = { "error", "pragma", "warning" };

template <size_t N>
static constexpr bool
is_sorted_list(const std::string_view (&words)[N])
{
    for(size_t i = 1; i < N; ++i)
    {
        if(!(words[i - 1] < words[i]))
        {
            return false;
        }
    }
    return true;
}

static_assert(is_sorted_list(SHARED_KEYWORDS));
static_assert(is_sorted_list(C_KEYWORDS));
static_assert(is_sorted_list(CPP_KEYWORDS));
static_assert(is_sorted_list(GPU_QUALIFIERS));
static_assert(is_sorted_list(TYPES));
static_assert(is_sorted_list(VECTOR_BASE_TYPES));
static_assert(is_sorted_list(STRING_PREFIXES));
static_assert(is_sorted_list(RAW_STRING_PREFIXES));
static_assert(is_sorted_list(INCLUDE_DIRECTIVES));
static_assert(is_sorted_list(TEXT_DIRECTIVES));

template <size_t N>
static bool
contains_word(const std::string_view (&words)[N], std::string_view word)
{
    return std::binary_search(std::begin(words), std::end(words), word);
}

// <cctype> depends on the locale, and source text is not in the user's locale.
static bool
is_space(char c)
{
    return c == ' ' || c == '\t' || c == '\v' || c == '\f';
}

static bool
is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool
is_word_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' ||
           static_cast<unsigned char>(c) >= FIRST_NON_ASCII;
}

static bool
is_word_char(char c)
{
    return is_word_start(c) || is_digit(c);
}

static bool
starts_with_at(std::string_view text, size_t at, std::string_view prefix)
{
    return text.compare(at, prefix.size(), prefix) == 0;
}

static size_t
skip_spaces(std::string_view text, size_t at)
{
    while(at < text.size() && is_space(text[at]))
    {
        ++at;
    }
    return at;
}

static size_t
skip_word(std::string_view text, size_t at)
{
    while(at < text.size() && is_word_char(text[at]))
    {
        ++at;
    }
    return at;
}

static bool
is_type_name(std::string_view word)
{
    std::string_view base = word;
    if(base.back() >= MIN_VECTOR_SIZE && base.back() <= MAX_VECTOR_SIZE)
    {
        base.remove_suffix(1);
    }
    const bool has_type_suffix =
        word.size() > TYPE_SUFFIX.size() &&
        word.substr(word.size() - TYPE_SUFFIX.size()) == TYPE_SUFFIX;
    return has_type_suffix || contains_word(TYPES, word) ||
           contains_word(VECTOR_BASE_TYPES, base);
}

static void
add_span(std::vector<SyntaxSpan>& spans, size_t begin, size_t end, SyntaxToken token)
{
    if(begin < end && token != SyntaxToken::kPlain)
    {
        spans.push_back(
            { static_cast<uint32_t>(begin), static_cast<uint32_t>(end), token });
    }
}

SyntaxLanguage
syntax_language_from_path(std::string_view path)
{
    const size_t           separator = path.find_last_of("/\\");
    const std::string_view name = separator == NPOS ? path : path.substr(separator + 1);
    const size_t           dot  = name.rfind('.');
    SyntaxLanguage         language = SyntaxLanguage::kPlainText;
    if(dot != NPOS)
    {
        std::string extension(name.substr(dot + 1));
        if(extension == "C")
        {
            // By convention an upper-case .C is C++, unlike .c.
            language = SyntaxLanguage::kCpp;
        }
        else
        {
            for(char& c : extension)
            {
                c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
            }
            for(const ExtensionLanguage& entry : EXTENSION_LANGUAGES)
            {
                if(entry.extension == extension)
                {
                    language = entry.language;
                    break;
                }
            }
        }
    }
    return language;
}

SyntaxHighlighter::SyntaxHighlighter(SyntaxLanguage language)
: m_language(language)
{}

void
SyntaxHighlighter::Reset()
{
    m_carry                = Carry::kNone;
    m_follows_continuation = false;
}

std::vector<SyntaxSpan>
SyntaxHighlighter::HighlightLine(std::string_view line)
{
    LineScan scan;
    if(m_language != SyntaxLanguage::kPlainText)
    {
        while(!line.empty() && (line.back() == '\n' || line.back() == '\r'))
        {
            line.remove_suffix(1);
        }
        scan.line      = line;
        scan.continues = !line.empty() && line.back() == '\\';

        // A '#' opens a directive only as the first thing on a logical line.
        bool   at_line_start = m_carry == Carry::kNone && !m_follows_continuation;
        size_t at            = ScanCarried(scan);
        while((at = skip_spaces(line, at)) < line.size())
        {
            const char c = line[at];
            if(c == '#' && at_line_start)
            {
                at = ScanDirective(scan, at);
            }
            else if(starts_with_at(line, at, LINE_COMMENT))
            {
                at = ScanLineComment(scan, at);
            }
            else if(starts_with_at(line, at, BLOCK_COMMENT))
            {
                at = ScanBlockComment(scan, at, at + BLOCK_COMMENT.size());
            }
            else if(c == '"' || c == '\'')
            {
                at = ScanQuoted(scan, at, at + 1, c);
            }
            else if(is_digit(c) ||
                    (c == '.' && at + 1 < line.size() && is_digit(line[at + 1])))
            {
                at = ScanNumber(scan, at);
            }
            else if(is_word_start(c))
            {
                at = ScanWord(scan, at);
            }
            else
            {
                ++at;
            }
            at_line_start = false;
        }
        m_follows_continuation = scan.continues;
    }
    return std::move(scan.spans);
}

size_t
SyntaxHighlighter::ScanCarried(LineScan& scan)
{
    const Carry carry = m_carry;
    m_carry           = Carry::kNone;
    size_t end        = 0;
    switch(carry)
    {
        case Carry::kBlockComment: end = ScanBlockComment(scan, 0, 0); break;
        case Carry::kLineComment: end = ScanLineComment(scan, 0); break;
        case Carry::kQuoted: end = ScanQuoted(scan, 0, 0, m_quote); break;
        case Carry::kRawString: end = ScanRawStringText(scan, 0, 0); break;
        case Carry::kDirectiveText: end = ScanDirectiveText(scan, 0, 0); break;
        case Carry::kNone: break;
    }
    return end;
}

size_t
SyntaxHighlighter::ScanDirective(LineScan& scan, size_t begin)
{
    const size_t           name_begin = skip_spaces(scan.line, begin + 1);
    size_t                 end        = skip_word(scan.line, name_begin);
    const std::string_view name       = scan.line.substr(name_begin, end - name_begin);
    if(contains_word(TEXT_DIRECTIVES, name))
    {
        end = ScanDirectiveText(scan, begin, end);
    }
    else
    {
        add_span(scan.spans, begin, end, SyntaxToken::kPreprocessor);
        const size_t header = skip_spaces(scan.line, end);
        if(contains_word(INCLUDE_DIRECTIVES, name) && header < scan.line.size() &&
           scan.line[header] == '<')
        {
            const size_t close = scan.line.find('>', header);
            end                = close == NPOS ? scan.line.size() : close + 1;
            add_span(scan.spans, header, end, SyntaxToken::kString);
        }
    }
    return end;
}

size_t
SyntaxHighlighter::ScanDirectiveText(LineScan& scan, size_t begin, size_t text_begin)
{
    const size_t end =
        std::min({ scan.line.find(LINE_COMMENT, text_begin),
                   scan.line.find(BLOCK_COMMENT, text_begin), scan.line.size() });
    add_span(scan.spans, begin, end, SyntaxToken::kPreprocessor);
    if(end == scan.line.size() && scan.continues)
    {
        m_carry = Carry::kDirectiveText;
    }
    return end;
}

size_t
SyntaxHighlighter::ScanLineComment(LineScan& scan, size_t begin)
{
    add_span(scan.spans, begin, scan.line.size(), SyntaxToken::kComment);
    if(scan.continues)
    {
        m_carry = Carry::kLineComment;
    }
    return scan.line.size();
}

size_t
SyntaxHighlighter::ScanBlockComment(LineScan& scan, size_t begin, size_t text_begin)
{
    const size_t close = scan.line.find(BLOCK_COMMENT_END, text_begin);
    const size_t end =
        close == NPOS ? scan.line.size() : close + BLOCK_COMMENT_END.size();
    add_span(scan.spans, begin, end, SyntaxToken::kComment);
    if(close == NPOS)
    {
        m_carry = Carry::kBlockComment;
    }
    return end;
}

size_t
SyntaxHighlighter::ScanQuoted(LineScan& scan, size_t begin, size_t text_begin, char quote)
{
    size_t end    = text_begin;
    bool   closed = false;
    while(end < scan.line.size() && !closed)
    {
        closed = scan.line[end] == quote;
        // An escape takes the next character with it, so \" does not close.
        end += scan.line[end] == '\\' ? 2 : 1;
    }
    end = std::min(end, scan.line.size());
    add_span(scan.spans, begin, end, SyntaxToken::kString);
    // Without a backslash, an unclosed quote is a mistake that ends with its line.
    if(!closed && scan.continues)
    {
        m_carry = Carry::kQuoted;
        m_quote = quote;
    }
    return end;
}

size_t
SyntaxHighlighter::ScanRawString(LineScan& scan, size_t begin, size_t quote_at)
{
    const size_t           delimiter_begin = quote_at + 1;
    const size_t           open            = scan.line.find('(', delimiter_begin);
    const std::string_view delimiter =
        open == NPOS ? std::string_view{}
                     : scan.line.substr(delimiter_begin, open - delimiter_begin);
    size_t end = 0;
    if(open == NPOS || delimiter.size() > MAX_RAW_DELIMITER ||
       delimiter.find_first_of(" \t\v\f\\)\"") != NPOS)
    {
        end = ScanQuoted(scan, begin, delimiter_begin, '"');
    }
    else
    {
        m_raw_string_end = ")";
        m_raw_string_end += delimiter;
        m_raw_string_end += '"';
        end = ScanRawStringText(scan, begin, open + 1);
    }
    return end;
}

size_t
SyntaxHighlighter::ScanRawStringText(LineScan& scan, size_t begin, size_t text_begin)
{
    const size_t close = scan.line.find(m_raw_string_end, text_begin);
    const size_t end = close == NPOS ? scan.line.size() : close + m_raw_string_end.size();
    add_span(scan.spans, begin, end, SyntaxToken::kString);
    if(close == NPOS)
    {
        m_carry = Carry::kRawString;
    }
    return end;
}

size_t
SyntaxHighlighter::ScanNumber(LineScan& scan, size_t begin)
{
    const std::string_view line = scan.line;
    // In hexadecimal 'e' is a digit, and only 'p' starts an exponent.
    const bool hex =
        starts_with_at(line, begin, "0x") || starts_with_at(line, begin, "0X");
    const char exponent       = hex ? 'p' : 'e';
    const char exponent_upper = hex ? 'P' : 'E';
    size_t     end            = begin + 1;
    bool       in_number      = true;
    while(end < line.size() && in_number)
    {
        const char c             = line[end];
        const char previous      = line[end - 1];
        const bool exponent_sign = (c == '+' || c == '-') &&
                                   (previous == exponent || previous == exponent_upper);
        const bool separator =
            c == '\'' && end + 1 < line.size() && is_word_char(line[end + 1]);
        in_number = is_word_char(c) || c == '.' || exponent_sign || separator;
        end += in_number ? 1 : 0;
    }
    add_span(scan.spans, begin, end, SyntaxToken::kNumber);
    return end;
}

size_t
SyntaxHighlighter::ScanWord(LineScan& scan, size_t begin)
{
    const std::string_view line = scan.line;
    size_t                 end  = skip_word(line, begin);
    const std::string_view word = line.substr(begin, end - begin);
    const char             next = end < line.size() ? line[end] : '\0';
    if(next == '"' && m_language == SyntaxLanguage::kCpp &&
       contains_word(RAW_STRING_PREFIXES, word))
    {
        end = ScanRawString(scan, begin, end);
    }
    else if((next == '"' || next == '\'') && contains_word(STRING_PREFIXES, word))
    {
        end = ScanQuoted(scan, begin, end + 1, next);
    }
    else
    {
        SyntaxToken  token = ClassifyWord(word);
        const size_t after = skip_spaces(line, end);
        if(token == SyntaxToken::kPlain && after < line.size() && line[after] == '(')
        {
            token = SyntaxToken::kFunction;
        }
        add_span(scan.spans, begin, end, token);
    }
    return end;
}

SyntaxToken
SyntaxHighlighter::ClassifyWord(std::string_view word) const
{
    const bool  is_cpp = m_language == SyntaxLanguage::kCpp;
    SyntaxToken token  = SyntaxToken::kPlain;
    if(contains_word(SHARED_KEYWORDS, word) ||
       (is_cpp ? contains_word(CPP_KEYWORDS, word) : contains_word(C_KEYWORDS, word)))
    {
        token = SyntaxToken::kKeyword;
    }
    else if(is_cpp && contains_word(GPU_QUALIFIERS, word))
    {
        token = SyntaxToken::kGpuQualifier;
    }
    else if(is_type_name(word))
    {
        token = SyntaxToken::kType;
    }
    return token;
}

}  // namespace View
}  // namespace RocProfVis
