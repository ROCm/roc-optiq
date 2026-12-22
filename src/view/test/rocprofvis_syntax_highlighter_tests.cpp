// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "widgets/rocprofvis_syntax_highlighter.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

using namespace RocProfVis::View;

using Token  = SyntaxToken;
using Tokens = std::vector<std::pair<std::string, SyntaxToken>>;

// The colored pieces of a line with their text, checking the span contract.
static Tokens
highlight(SyntaxHighlighter& highlighter, std::string_view line)
{
    Tokens tokens;
    size_t previous_end = 0;
    for(const SyntaxSpan& span : highlighter.HighlightLine(line))
    {
        REQUIRE(span.begin >= previous_end);
        REQUIRE(span.begin < span.end);
        REQUIRE(span.end <= line.size());
        REQUIRE(span.token != Token::kPlain);
        previous_end = span.end;
        tokens.emplace_back(line.substr(span.begin, span.end - span.begin), span.token);
    }
    return tokens;
}

static Tokens
highlight_cpp(std::string_view line)
{
    SyntaxHighlighter highlighter(SyntaxLanguage::kCpp);
    return highlight(highlighter, line);
}

TEST_CASE("Languages are picked from the file extension", "[syntax]")
{
    CHECK(syntax_language_from_path("kernel.c") == SyntaxLanguage::kC);
    CHECK(syntax_language_from_path("/src/a.b/kernel.cpp") == SyntaxLanguage::kCpp);
    CHECK(syntax_language_from_path("C:\\src\\Kernel.HIP") == SyntaxLanguage::kCpp);
    CHECK(syntax_language_from_path("kernel.C") == SyntaxLanguage::kCpp);
    CHECK(syntax_language_from_path("vector.h") == SyntaxLanguage::kCpp);
    CHECK(syntax_language_from_path("kernel.f90") == SyntaxLanguage::kPlainText);
    CHECK(syntax_language_from_path("/src.cpp/Makefile") == SyntaxLanguage::kPlainText);
    CHECK(syntax_language_from_path("kernel.") == SyntaxLanguage::kPlainText);
    CHECK(syntax_language_from_path("") == SyntaxLanguage::kPlainText);
}

TEST_CASE("Plain text has no spans", "[syntax]")
{
    SyntaxHighlighter highlighter(SyntaxLanguage::kPlainText);
    CHECK(highlighter.HighlightLine("int main() { /* text").empty());
    CHECK(highlighter.HighlightLine("return 0;").empty());
}

TEST_CASE("A HIP kernel signature is split by meaning", "[syntax]")
{
    CHECK(highlight_cpp("__global__ void vadd(const float4* a, uint32_t n)") ==
          Tokens{ { "__global__", Token::kGpuQualifier },
                  { "void", Token::kType },
                  { "vadd", Token::kFunction },
                  { "const", Token::kKeyword },
                  { "float4", Token::kType },
                  { "uint32_t", Token::kType } });
    CHECK(highlight_cpp("int i = threadIdx.x;") ==
          Tokens{ { "int", Token::kType }, { "threadIdx", Token::kGpuQualifier } });
}

TEST_CASE("Words are matched whole", "[syntax]")
{
    CHECK(highlight_cpp("format integer float5 forx _t").empty());
    CHECK(highlight_cpp("if (x)") == Tokens{ { "if", Token::kKeyword } });
    CHECK(highlight_cpp("run (x)") == Tokens{ { "run", Token::kFunction } });
}

TEST_CASE("C and C++ have their own keywords", "[syntax]")
{
    SyntaxHighlighter c(SyntaxLanguage::kC);
    CHECK(highlight(c, "class = new;").empty());
    CHECK(highlight(c, "restrict") == Tokens{ { "restrict", Token::kKeyword } });
    CHECK(highlight(c, "threadIdx").empty());
    CHECK(highlight_cpp("class new") ==
          Tokens{ { "class", Token::kKeyword }, { "new", Token::kKeyword } });
    CHECK(highlight_cpp("restrict").empty());
}

TEST_CASE("Numbers keep their suffixes, separators, and exponents", "[syntax]")
{
    for(const std::string number : { "0", "42u", "1.5e-3f", ".5f", "0x1Fu", "0x1.8p+3",
                                     "0b1010", "1'000'000", "1.f" })
    {
        CAPTURE(number);
        CHECK(highlight_cpp("x=" + number + ";") == Tokens{ { number, Token::kNumber } });
    }
    CHECK(highlight_cpp("0xe+1") ==
          Tokens{ { "0xe", Token::kNumber }, { "1", Token::kNumber } });
    CHECK(highlight_cpp("a1 b.c").empty());
}

TEST_CASE("Strings hide what looks like code", "[syntax]")
{
    CHECK(highlight_cpp(R"(f("a \" // b", 'c', '\'');)") ==
          Tokens{ { "f", Token::kFunction },
                  { R"("a \" // b")", Token::kString },
                  { "'c'", Token::kString },
                  { R"('\'')", Token::kString } });
    CHECK(highlight_cpp(R"(u8"text" L'x')") ==
          Tokens{ { R"(u8"text")", Token::kString }, { "L'x'", Token::kString } });
}

TEST_CASE("An unclosed string ends with its line", "[syntax]")
{
    SyntaxHighlighter highlighter(SyntaxLanguage::kCpp);
    CHECK(highlight(highlighter, "\"open") == Tokens{ { "\"open", Token::kString } });
    CHECK(highlight(highlighter, "return") == Tokens{ { "return", Token::kKeyword } });

    CHECK(highlight(highlighter, "\"open \\") ==
          Tokens{ { "\"open \\", Token::kString } });
    CHECK(highlight(highlighter, "more\" return") ==
          Tokens{ { "more\"", Token::kString }, { "return", Token::kKeyword } });
}

TEST_CASE("Raw strings run to their own delimiter", "[syntax]")
{
    SyntaxHighlighter highlighter(SyntaxLanguage::kCpp);
    CHECK(highlight(highlighter, "R\"x(one )\" \\") ==
          Tokens{ { "R\"x(one )\" \\", Token::kString } });
    CHECK(highlight(highlighter, "// still text") ==
          Tokens{ { "// still text", Token::kString } });
    CHECK(highlight(highlighter, ")x\"; return") ==
          Tokens{ { ")x\"", Token::kString }, { "return", Token::kKeyword } });
}

TEST_CASE("Block comments carry over lines", "[syntax]")
{
    SyntaxHighlighter highlighter(SyntaxLanguage::kCpp);
    CHECK(highlight(highlighter, "int a; /* one") ==
          Tokens{ { "int", Token::kType }, { "/* one", Token::kComment } });
    CHECK(highlight(highlighter, "#include return") ==
          Tokens{ { "#include return", Token::kComment } });
    CHECK(highlight(highlighter, "").empty());
    CHECK(highlight(highlighter, "two */ return") ==
          Tokens{ { "two */", Token::kComment }, { "return", Token::kKeyword } });
    CHECK(highlight_cpp("/*/ a */ if") ==
          Tokens{ { "/*/ a */", Token::kComment }, { "if", Token::kKeyword } });

    highlighter.HighlightLine("/* open");
    highlighter.Reset();
    CHECK(highlight(highlighter, "return") == Tokens{ { "return", Token::kKeyword } });
}

TEST_CASE("A backslash continues a line comment", "[syntax]")
{
    SyntaxHighlighter highlighter(SyntaxLanguage::kCpp);
    CHECK(highlight(highlighter, "// one \\\r\n") ==
          Tokens{ { "// one \\", Token::kComment } });
    CHECK(highlight(highlighter, "return") == Tokens{ { "return", Token::kComment } });
    CHECK(highlight(highlighter, "return") == Tokens{ { "return", Token::kKeyword } });
}

TEST_CASE("Preprocessor directives", "[syntax]")
{
    CHECK(highlight_cpp("#include <hip/hip_runtime.h> // x") ==
          Tokens{ { "#include", Token::kPreprocessor },
                  { "<hip/hip_runtime.h>", Token::kString },
                  { "// x", Token::kComment } });
    CHECK(highlight_cpp("#include \"a.h\"") ==
          Tokens{ { "#include", Token::kPreprocessor }, { "\"a.h\"", Token::kString } });
    CHECK(highlight_cpp("  # define N 4") ==
          Tokens{ { "# define", Token::kPreprocessor }, { "4", Token::kNumber } });
    CHECK(highlight_cpp("#error don't /* x */") ==
          Tokens{ { "#error don't ", Token::kPreprocessor },
                  { "/* x */", Token::kComment } });
    CHECK(highlight_cpp("#if a < b") == Tokens{ { "#if", Token::kPreprocessor } });
}

TEST_CASE("Directives continue over a backslash", "[syntax]")
{
    SyntaxHighlighter highlighter(SyntaxLanguage::kCpp);
    CHECK(highlight(highlighter, "#pragma omp target \\") ==
          Tokens{ { "#pragma omp target \\", Token::kPreprocessor } });
    CHECK(highlight(highlighter, "  map(to: a)") ==
          Tokens{ { "  map(to: a)", Token::kPreprocessor } });
    CHECK(highlight(highlighter, "return") == Tokens{ { "return", Token::kKeyword } });

    // In a macro body '#' makes a string, it does not open a directive.
    highlighter.HighlightLine("#define TEXT(x) \\");
    CHECK(highlight(highlighter, "#x").empty());
    CHECK(highlight(highlighter, "#endif") ==
          Tokens{ { "#endif", Token::kPreprocessor } });
}

TEST_CASE("Unusual bytes are left alone", "[syntax]")
{
    CHECK(highlight_cpp("").empty());
    CHECK(highlight_cpp("\r\n").empty());
    CHECK(highlight_cpp("#") == Tokens{ { "#", Token::kPreprocessor } });
    CHECK(highlight_cpp("\\").empty());
    CHECK(highlight_cpp("\xCE\xB1 = 1") == Tokens{ { "1", Token::kNumber } });
    CHECK(highlight_cpp(std::string_view("a\0b 1", 5)) ==
          Tokens{ { "1", Token::kNumber } });
}
