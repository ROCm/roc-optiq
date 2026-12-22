// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace RocProfVis
{
namespace View
{

enum class SyntaxLanguage : uint8_t
{
    kPlainText,
    kC,
    kCpp,  // Includes the HIP and CUDA extensions.
    kOpenCl,
    kFortran,
    kFortranFixed  // The older layout, where columns 1 to 6 have a meaning.
};

enum class SyntaxToken : uint8_t
{
    kPlain,  // Never emitted; text outside every span is plain.
    kKeyword,
    kType,
    kGpuQualifier,  // __global__, __kernel, threadIdx, and the like.
    kFunction,
    kString,
    kNumber,
    kComment,
    kPreprocessor,
    kCount
};

// A byte range of one line. A line's spans are ascending and never overlap.
struct SyntaxSpan
{
    uint32_t    begin = 0;
    uint32_t    end   = 0;
    SyntaxToken token = SyntaxToken::kPlain;
};

/**
 * @brief Picks a language from a source file's extension.
 * @param path A file name or path, with either kind of separator.
 * @return kPlainText when the extension is missing or not a known language.
 */
SyntaxLanguage
syntax_language_from_path(std::string_view path);

/**
 * @brief Splits source code into colored spans, one line at a time.
 *
 * Lines must be passed in file order: comments, strings, and continued lines
 * carry over to the next call. This is a lexer, not a parser, so names declared
 * by the program are only recognized by how they are written.
 */
class SyntaxHighlighter
{
public:
    explicit SyntaxHighlighter(SyntaxLanguage language);

    std::vector<SyntaxSpan> HighlightLine(std::string_view line);

    // Forgets what the previous line left open, for a gap in the source.
    void Reset();

private:
    // What the previous line left open.
    enum class Carry : uint8_t
    {
        kNone,
        kBlockComment,
        kLineComment,
        kQuoted,
        kRawString,
        kDirectiveText
    };

    struct LineScan
    {
        std::string_view        line;
        bool                    continues = false;  // Ends in a backslash.
        std::vector<SyntaxSpan> spans;
        size_t                  declaration_end = 0;  // Where the last :: is, in Fortran.
    };

    void HighlightCFamilyLine(LineScan& scan);
    void HighlightFortranLine(LineScan& scan);

    // Each scan adds its span and returns the offset just past it.
    size_t ScanCarried(LineScan& scan);
    size_t ScanDirective(LineScan& scan, size_t begin);
    size_t ScanDirectiveText(LineScan& scan, size_t begin, size_t text_begin);
    size_t ScanLineComment(LineScan& scan, size_t begin);
    size_t ScanBlockComment(LineScan& scan, size_t begin, size_t text_begin);
    size_t ScanQuoted(LineScan& scan, size_t begin, size_t text_begin, char quote);
    size_t ScanRawString(LineScan& scan, size_t begin, size_t quote_at);
    size_t ScanRawStringText(LineScan& scan, size_t begin, size_t text_begin);
    size_t ScanNumber(LineScan& scan, size_t begin);
    size_t ScanWord(LineScan& scan, size_t begin);
    size_t ScanFortranCommentLine(LineScan& scan, size_t begin);
    size_t ScanFortranString(LineScan& scan, size_t begin, size_t text_begin, char quote);
    size_t ScanFortranNumber(LineScan& scan, size_t begin);
    size_t ScanFortranDot(LineScan& scan, size_t begin);
    size_t ScanFortranWord(LineScan& scan, size_t begin);

    SyntaxToken ClassifyWord(std::string_view word) const;

    SyntaxLanguage m_language;
    Carry          m_carry                = Carry::kNone;
    bool           m_follows_continuation = false;
    char           m_quote                = '\0';
    std::string    m_raw_string_end;  // )delimiter" of the open raw string.
    std::string    m_previous_word;   // Lower case, within a Fortran statement.
};

}  // namespace View
}  // namespace RocProfVis
