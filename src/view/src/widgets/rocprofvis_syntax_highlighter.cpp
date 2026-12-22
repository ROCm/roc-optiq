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
    { "c", SyntaxLanguage::kC },
    { "c++", SyntaxLanguage::kCpp },
    { "cc", SyntaxLanguage::kCpp },
    { "cpp", SyntaxLanguage::kCpp },
    { "cu", SyntaxLanguage::kCpp },
    { "cuh", SyntaxLanguage::kCpp },
    { "cxx", SyntaxLanguage::kCpp },
    { "h", SyntaxLanguage::kCpp },
    { "h++", SyntaxLanguage::kCpp },
    { "hh", SyntaxLanguage::kCpp },
    { "hip", SyntaxLanguage::kCpp },
    { "hpp", SyntaxLanguage::kCpp },
    { "hxx", SyntaxLanguage::kCpp },
    { "inl", SyntaxLanguage::kCpp },
    { "ipp", SyntaxLanguage::kCpp },
    { "tpp", SyntaxLanguage::kCpp },
    { "cl", SyntaxLanguage::kOpenCl },
    { "clh", SyntaxLanguage::kOpenCl },
    { "f03", SyntaxLanguage::kFortran },
    { "f08", SyntaxLanguage::kFortran },
    { "f18", SyntaxLanguage::kFortran },
    { "f90", SyntaxLanguage::kFortran },
    { "f95", SyntaxLanguage::kFortran },
    { "f", SyntaxLanguage::kFortranFixed },
    { "f77", SyntaxLanguage::kFortranFixed },
    { "for", SyntaxLanguage::kFortranFixed },
    { "ftn", SyntaxLanguage::kFortranFixed },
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

// What OpenCL C adds to C. The address spaces also exist without underscores.
constexpr std::string_view OPENCL_QUALIFIERS[] = {
    "__constant",
    "__generic",
    "__global",
    "__kernel",
    "__local",
    "__private",
    "__read_only",
    "__read_write",
    "__write_only",
    "constant",
    "generic",
    "get_enqueued_local_size",
    "get_global_id",
    "get_global_linear_id",
    "get_global_offset",
    "get_global_size",
    "get_group_id",
    "get_local_id",
    "get_local_linear_id",
    "get_local_size",
    "get_num_groups",
    "get_num_sub_groups",
    "get_sub_group_id",
    "get_sub_group_local_id",
    "get_sub_group_size",
    "get_work_dim",
    "global",
    "kernel",
    "local",
    "pipe",
    "private",
    "read_only",
    "read_write",
    "write_only",
};

constexpr std::string_view OPENCL_VECTOR_BASE_TYPES[] = {
    "char",  "double", "float", "half",  "int",    "long",
    "short", "uchar",  "uint",  "ulong", "ushort",
};
constexpr std::string_view OPENCL_VECTOR_SIZES[] = { "16", "2", "3", "4", "8" };

// Fortran ignores case, so its lists are lower case and so are the looked-up words.
constexpr std::string_view FORTRAN_KEYWORDS[] = {
    "abstract",
    "allocatable",
    "allocate",
    "associate",
    "asynchronous",
    "backspace",
    "bind",
    "call",
    "case",
    "class",
    "close",
    "codimension",
    "common",
    "concurrent",
    "contains",
    "contiguous",
    "continue",
    "critical",
    "cycle",
    "deallocate",
    "default",
    "deferred",
    "dimension",
    "do",
    "elemental",
    "else",
    "elseif",
    "elsewhere",
    "end",
    "endassociate",
    "endblock",
    "enddo",
    "endforall",
    "endfunction",
    "endif",
    "endinterface",
    "endmodule",
    "endprogram",
    "endselect",
    "endsubroutine",
    "endtype",
    "endwhere",
    "entry",
    "enum",
    "enumerator",
    "equivalence",
    "exit",
    "extends",
    "external",
    "flush",
    "forall",
    "format",
    "function",
    "go",
    "goto",
    "if",
    "implicit",
    "import",
    "impure",
    "include",
    "inquire",
    "intent",
    "interface",
    "intrinsic",
    "module",
    "namelist",
    "non_overridable",
    "none",
    "nopass",
    "nullify",
    "only",
    "open",
    "operator",
    "optional",
    "parameter",
    "print",
    "private",
    "procedure",
    "program",
    "protected",
    "public",
    "pure",
    "read",
    "recursive",
    "return",
    "rewind",
    "rewrite",
    "save",
    "select",
    "stop",
    "submodule",
    "subroutine",
    "sync",
    "then",
    "type",
    "use",
    "volatile",
    "wait",
    "where",
    "while",
    "write",
};

// Keywords that are also common variable names. They count as keywords only where
// a variable could not be: at the start of a statement, or before a ::.
constexpr std::string_view FORTRAN_NAME_LIKE_KEYWORDS[] = {
    "block", "data",    "error",    "final",  "generic",
    "pass",  "pointer", "sequence", "target", "value",
};

constexpr std::string_view FORTRAN_TYPES[] = {
    "c_bool",
    "c_char",
    "c_double",
    "c_double_complex",
    "c_float",
    "c_float_complex",
    "c_funptr",
    "c_int",
    "c_long",
    "c_long_long",
    "c_ptr",
    "c_short",
    "c_signed_char",
    "character",
    "complex",
    "double",
    "doubleprecision",
    "int16",
    "int32",
    "int64",
    "int8",
    "integer",
    "logical",
    "precision",
    "real",
    "real128",
    "real32",
    "real64",
};

// Built-in procedures. Without a list, a call looks the same as an array element.
constexpr std::string_view FORTRAN_INTRINSICS[] = {
    "abs",
    "achar",
    "acos",
    "adjustl",
    "adjustr",
    "aimag",
    "aint",
    "all",
    "allocated",
    "anint",
    "any",
    "asin",
    "associated",
    "atan",
    "atan2",
    "bit_size",
    "btest",
    "c_associated",
    "c_f_pointer",
    "c_funloc",
    "c_loc",
    "c_sizeof",
    "ceiling",
    "char",
    "cmplx",
    "command_argument_count",
    "conjg",
    "cos",
    "cosh",
    "count",
    "cpu_time",
    "cshift",
    "dabs",
    "date_and_time",
    "dble",
    "dcos",
    "dexp",
    "dim",
    "dlog",
    "dmax1",
    "dmin1",
    "dot_product",
    "dsin",
    "dsqrt",
    "eoshift",
    "epsilon",
    "erf",
    "erfc",
    "exp",
    "exponent",
    "float",
    "floor",
    "fraction",
    "gamma",
    "get_command_argument",
    "get_environment_variable",
    "huge",
    "iachar",
    "iand",
    "ibclr",
    "ibset",
    "ichar",
    "ieor",
    "index",
    "int",
    "ior",
    "ishft",
    "kind",
    "lbound",
    "len",
    "len_trim",
    "log",
    "log10",
    "log_gamma",
    "matmul",
    "max",
    "maxloc",
    "maxval",
    "merge",
    "min",
    "minloc",
    "minval",
    "mod",
    "modulo",
    "move_alloc",
    "nearest",
    "nint",
    "norm2",
    "not",
    "pack",
    "present",
    "product",
    "radix",
    "random_number",
    "random_seed",
    "range",
    "repeat",
    "reshape",
    "scan",
    "selected_int_kind",
    "selected_real_kind",
    "shape",
    "sign",
    "sin",
    "sinh",
    "size",
    "sizeof",
    "spacing",
    "spread",
    "sqrt",
    "storage_size",
    "sum",
    "system_clock",
    "tan",
    "tanh",
    "tiny",
    "transfer",
    "transpose",
    "trim",
    "ubound",
    "unpack",
    "verify",
};
constexpr std::string_view FORTRAN_LIBRARY_PREFIXES[] = { "hip", "omp_" };

// A name right after one of these is being called or defined.
constexpr std::string_view FORTRAN_CALL_KEYWORDS[] = {
    "call",
    "function",
    "subroutine",
};

constexpr std::string_view FORTRAN_DOT_WORDS[] = {
    ".and.", ".eq.", ".eqv.",  ".false.", ".ge.", ".gt.",   ".le.",
    ".lt.",  ".ne.", ".neqv.", ".not.",   ".or.", ".true.", ".xor.",
};

// What follows the comment mark in a line that is an instruction to the compiler.
constexpr std::string_view FORTRAN_DIRECTIVES[] = {
    "$acc", "$omp", "$ompx", "dec$", "dir$", "gcc$",
};

// Words that are keywords only after another word, as in intent(in).
struct FollowingKeyword
{
    std::string_view previous;
    std::string_view word;
};

constexpr FollowingKeyword FORTRAN_FOLLOWING_KEYWORDS[] = {
    { "intent", "in" }, { "intent", "inout" }, { "intent", "out" },
    { "class", "is" },  { "type", "is" },      { "go", "to" },
};

constexpr std::string_view FORTRAN_DECLARATION   = "::";
constexpr std::string_view FORTRAN_FIXED_COMMENT = "cC*!";
constexpr std::string_view FORTRAN_EXPONENTS     = "eEdDqQ";
// In fixed layout a mark in the sixth column continues the line before.
constexpr size_t FORTRAN_CONTINUATION_COLUMN = 5;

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
static_assert(is_sorted_list(OPENCL_QUALIFIERS));
static_assert(is_sorted_list(OPENCL_VECTOR_BASE_TYPES));
static_assert(is_sorted_list(FORTRAN_KEYWORDS));
static_assert(is_sorted_list(FORTRAN_NAME_LIKE_KEYWORDS));
static_assert(is_sorted_list(FORTRAN_TYPES));
static_assert(is_sorted_list(FORTRAN_INTRINSICS));
static_assert(is_sorted_list(FORTRAN_CALL_KEYWORDS));
static_assert(is_sorted_list(FORTRAN_DOT_WORDS));
static_assert(is_sorted_list(FORTRAN_DIRECTIVES));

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
is_letter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

static std::string
to_lower(std::string_view text)
{
    std::string lower(text);
    for(char& c : lower)
    {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return lower;
}

static bool
is_word_start(char c)
{
    return is_letter(c) || c == '_' || c == '$' ||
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

static size_t
skip_digits(std::string_view text, size_t at)
{
    while(at < text.size() && is_digit(text[at]))
    {
        ++at;
    }
    return at;
}

// The last character before an offset that is not a space, or 0 if there is none.
static char
last_char_before(std::string_view text, size_t at)
{
    while(at > 0 && is_space(text[at - 1]))
    {
        --at;
    }
    return at > 0 ? text[at - 1] : '\0';
}

static bool
ends_with(std::string_view text, std::string_view suffix)
{
    return text.size() > suffix.size() &&
           text.substr(text.size() - suffix.size()) == suffix;
}

static bool
has_type_suffix(std::string_view word)
{
    return ends_with(word, TYPE_SUFFIX);
}

static bool
is_type_name(std::string_view word)
{
    std::string_view base = word;
    if(base.back() >= MIN_VECTOR_SIZE && base.back() <= MAX_VECTOR_SIZE)
    {
        base.remove_suffix(1);
    }
    return has_type_suffix(word) || contains_word(TYPES, word) ||
           contains_word(VECTOR_BASE_TYPES, base);
}

static bool
is_opencl_type_name(std::string_view word)
{
    std::string_view base = word;
    for(const std::string_view size : OPENCL_VECTOR_SIZES)
    {
        if(ends_with(word, size))
        {
            base.remove_suffix(size.size());
            break;
        }
    }
    return has_type_suffix(word) || contains_word(TYPES, word) ||
           contains_word(OPENCL_VECTOR_BASE_TYPES, base);
}

// Just past a word between dots, as in .and., or the same offset if there is none.
static size_t
dot_word_end(std::string_view line, size_t begin)
{
    size_t end = begin + 1;
    while(end < line.size() && is_letter(line[end]))
    {
        ++end;
    }
    const bool closed = end > begin + 1 && end < line.size() && line[end] == '.';
    return closed ? end + 1 : begin;
}

static bool
is_fortran_comment_line(std::string_view line, size_t first, bool fixed)
{
    const bool in_first_column =
        fixed && !line.empty() && FORTRAN_FIXED_COMMENT.find(line.front()) != NPOS;
    const bool after_spaces = first < line.size() && line[first] == '!' &&
                              !(fixed && first == FORTRAN_CONTINUATION_COLUMN);
    return in_first_column || after_spaces;
}

// Just past the mark that continues the line before in fixed layout, or 0.
static size_t
fortran_continuation_end(std::string_view line)
{
    size_t end = 0;
    if(line.size() > 1 && line.front() == '\t')
    {
        // A common extension: a tab, then a digit other than zero.
        end = is_digit(line[1]) && line[1] != '0' ? 2 : 0;
    }
    else if(line.size() > FORTRAN_CONTINUATION_COLUMN &&
            line.find_first_not_of(' ') >= FORTRAN_CONTINUATION_COLUMN)
    {
        const char mark = line[FORTRAN_CONTINUATION_COLUMN];
        end = is_space(mark) || mark == '0' ? 0 : FORTRAN_CONTINUATION_COLUMN + 1;
    }
    return end;
}

static bool
is_following_keyword(std::string_view previous, std::string_view word)
{
    return std::any_of(std::begin(FORTRAN_FOLLOWING_KEYWORDS),
                       std::end(FORTRAN_FOLLOWING_KEYWORDS),
                       [&](const FollowingKeyword& entry) {
                           return entry.previous == previous && entry.word == word;
                       });
}

static bool
is_fortran_library_function(std::string_view word)
{
    return contains_word(FORTRAN_INTRINSICS, word) ||
           std::any_of(std::begin(FORTRAN_LIBRARY_PREFIXES),
                       std::end(FORTRAN_LIBRARY_PREFIXES), [&](std::string_view prefix) {
                           return word.size() > prefix.size() &&
                                  starts_with_at(word, 0, prefix);
                       });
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
        const std::string_view extension = name.substr(dot + 1);
        if(extension == "C")
        {
            // By convention an upper-case .C is C++, unlike .c.
            language = SyntaxLanguage::kCpp;
        }
        else
        {
            const std::string lower = to_lower(extension);
            for(const ExtensionLanguage& entry : EXTENSION_LANGUAGES)
            {
                if(entry.extension == lower)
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
    m_previous_word.clear();
}

std::vector<SyntaxSpan>
SyntaxHighlighter::HighlightLine(std::string_view line)
{
    while(!line.empty() && (line.back() == '\n' || line.back() == '\r'))
    {
        line.remove_suffix(1);
    }
    LineScan scan;
    scan.line = line;
    switch(m_language)
    {
        case SyntaxLanguage::kC:
        case SyntaxLanguage::kCpp:
        case SyntaxLanguage::kOpenCl: HighlightCFamilyLine(scan); break;
        case SyntaxLanguage::kFortran:
        case SyntaxLanguage::kFortranFixed: HighlightFortranLine(scan); break;
        case SyntaxLanguage::kPlainText: break;
    }
    return std::move(scan.spans);
}

void
SyntaxHighlighter::HighlightCFamilyLine(LineScan& scan)
{
    const std::string_view line = scan.line;
    scan.continues              = !line.empty() && line.back() == '\\';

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
    const bool  is_cpp    = m_language == SyntaxLanguage::kCpp;
    const bool  is_opencl = m_language == SyntaxLanguage::kOpenCl;
    SyntaxToken token     = SyntaxToken::kPlain;
    if(contains_word(SHARED_KEYWORDS, word) ||
       (is_cpp ? contains_word(CPP_KEYWORDS, word) : contains_word(C_KEYWORDS, word)))
    {
        token = SyntaxToken::kKeyword;
    }
    else if((is_cpp && contains_word(GPU_QUALIFIERS, word)) ||
            (is_opencl && contains_word(OPENCL_QUALIFIERS, word)))
    {
        token = SyntaxToken::kGpuQualifier;
    }
    else if(is_opencl ? is_opencl_type_name(word) : is_type_name(word))
    {
        token = SyntaxToken::kType;
    }
    return token;
}

void
SyntaxHighlighter::HighlightFortranLine(LineScan& scan)
{
    const std::string_view line    = scan.line;
    const bool             fixed   = m_language == SyntaxLanguage::kFortranFixed;
    const size_t           first   = skip_spaces(line, 0);
    const bool             comment = is_fortran_comment_line(line, first, fixed);
    if(comment)
    {
        ScanFortranCommentLine(scan, first);
    }
    // Comments and blank lines may sit between the parts of a continued string.
    else if(first < line.size())
    {
        const bool   in_string = m_carry == Carry::kQuoted;
        const size_t continued = fixed ? fortran_continuation_end(line) : 0;
        size_t       at        = continued;
        m_carry                = Carry::kNone;

        if(!(fixed ? continued > 0 : m_follows_continuation))
        {
            m_previous_word.clear();
        }
        m_follows_continuation = false;

        const size_t declaration = line.rfind(FORTRAN_DECLARATION);
        scan.declaration_end     = declaration == NPOS ? 0 : declaration;
        if(line.front() == '#')
        {
            at = ScanDirective(scan, 0);
        }
        else if(in_string && (!fixed || continued > 0))
        {
            at = fixed ? continued : first;
            at = ScanFortranString(scan, at, at, m_quote);
        }

        while((at = skip_spaces(line, at)) < line.size())
        {
            const char c = line[at];
            if(c == '!')
            {
                at = ScanLineComment(scan, at);
                break;
            }
            m_follows_continuation = c == '&';
            if(c == '"' || c == '\'')
            {
                at = ScanFortranString(scan, at, at + 1, c);
            }
            else if(is_digit(c) ||
                    (c == '.' && at + 1 < line.size() && is_digit(line[at + 1])))
            {
                at = ScanFortranNumber(scan, at);
            }
            else if(c == '.')
            {
                at = ScanFortranDot(scan, at);
            }
            else if(is_word_start(c))
            {
                at = ScanFortranWord(scan, at);
            }
            else
            {
                if(c == ';')
                {
                    // The next word starts a new statement.
                    m_previous_word.clear();
                }
                ++at;
            }
        }
    }
}

size_t
SyntaxHighlighter::ScanFortranCommentLine(LineScan& scan, size_t begin)
{
    const size_t      word_end = skip_word(scan.line, begin + 1);
    const std::string word = to_lower(scan.line.substr(begin + 1, word_end - begin - 1));
    size_t            comment = begin;
    if(contains_word(FORTRAN_DIRECTIVES, word))
    {
        comment = std::min(scan.line.find('!', word_end), scan.line.size());
        add_span(scan.spans, begin, comment, SyntaxToken::kPreprocessor);
    }
    return ScanLineComment(scan, comment);
}

size_t
SyntaxHighlighter::ScanFortranString(LineScan& scan, size_t begin, size_t text_begin,
                                     char quote)
{
    const std::string_view line   = scan.line;
    size_t                 end    = text_begin;
    bool                   closed = false;
    while(end < line.size() && !closed)
    {
        const bool at_quote = line[end] == quote;
        // Two quotes in a row stand for one inside the string.
        const bool doubled = at_quote && end + 1 < line.size() && line[end + 1] == quote;
        closed             = at_quote && !doubled;
        end += doubled ? 2 : 1;
    }
    add_span(scan.spans, begin, end, SyntaxToken::kString);
    // In fixed layout only the next line tells whether this one continues.
    if(!closed && (m_language == SyntaxLanguage::kFortranFixed ||
                   last_char_before(line, line.size()) == '&'))
    {
        m_carry = Carry::kQuoted;
        m_quote = quote;
    }
    return end;
}

size_t
SyntaxHighlighter::ScanFortranNumber(LineScan& scan, size_t begin)
{
    const std::string_view line = scan.line;
    size_t                 end  = skip_digits(line, begin);
    // In 1.eq.2 the dot belongs to the operator, not to the number.
    if(end < line.size() && line[end] == '.' && dot_word_end(line, end) == end)
    {
        end = skip_digits(line, end + 1);
    }
    if(end < line.size() && FORTRAN_EXPONENTS.find(line[end]) != NPOS)
    {
        size_t digits = end + 1;
        if(digits < line.size() && (line[digits] == '+' || line[digits] == '-'))
        {
            ++digits;
        }
        const size_t exponent_end = skip_digits(line, digits);
        end                       = exponent_end > digits ? exponent_end : end;
    }
    // The kind, as in 1.0_real64.
    if(end < line.size() && line[end] == '_')
    {
        end = skip_word(line, end);
    }
    add_span(scan.spans, begin, end, SyntaxToken::kNumber);
    return end;
}

size_t
SyntaxHighlighter::ScanFortranDot(LineScan& scan, size_t begin)
{
    const size_t end = dot_word_end(scan.line, begin);
    if(contains_word(FORTRAN_DOT_WORDS, to_lower(scan.line.substr(begin, end - begin))))
    {
        add_span(scan.spans, begin, end, SyntaxToken::kKeyword);
    }
    return std::max(end, begin + 1);
}

size_t
SyntaxHighlighter::ScanFortranWord(LineScan& scan, size_t begin)
{
    const std::string_view line     = scan.line;
    const size_t           end      = skip_word(line, begin);
    const size_t           after    = skip_spaces(line, end);
    const char             next     = after < line.size() ? line[after] : '\0';
    const char             before   = last_char_before(line, begin);
    std::string            word     = to_lower(line.substr(begin, end - begin));
    const std::string&     previous = m_previous_word;
    SyntaxToken            token    = SyntaxToken::kPlain;
    if(next == '%')
    {
        // An object. In call grid%update() the call applies to the last name.
        word = previous;
    }
    else if(contains_word(FORTRAN_CALL_KEYWORDS, previous) && before != '(')
    {
        token = SyntaxToken::kFunction;
    }
    else if(next != '=' && before != '%')
    {
        // Anything assigned to is a name, even one spelled like a keyword.
        const bool declares = begin < scan.declaration_end;
        const bool starts_statement =
            next != '(' && (previous.empty() || previous == "end" || before == ')');
        if(contains_word(FORTRAN_KEYWORDS, word) ||
           is_following_keyword(previous, word) ||
           ((declares || starts_statement) &&
            contains_word(FORTRAN_NAME_LIKE_KEYWORDS, word)) ||
           (word == "result" && next == '(' && before == ')'))
        {
            token = SyntaxToken::kKeyword;
        }
        else if(contains_word(FORTRAN_TYPES, word) || has_type_suffix(word))
        {
            token = SyntaxToken::kType;
        }
        else if(next == '(' && is_fortran_library_function(word))
        {
            token = SyntaxToken::kFunction;
        }
    }
    add_span(scan.spans, begin, end, token);
    m_previous_word = std::move(word);
    return end;
}

}  // namespace View
}  // namespace RocProfVis
