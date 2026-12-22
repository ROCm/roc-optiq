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

static Tokens
highlight_fortran(std::string_view line)
{
    SyntaxHighlighter highlighter(SyntaxLanguage::kFortran);
    return highlight(highlighter, line);
}

static Tokens
highlight_fixed(std::string_view line)
{
    SyntaxHighlighter highlighter(SyntaxLanguage::kFortranFixed);
    return highlight(highlighter, line);
}

TEST_CASE("Languages are picked from the file extension", "[syntax]")
{
    CHECK(syntax_language_from_path("kernel.c") == SyntaxLanguage::kC);
    CHECK(syntax_language_from_path("/src/a.b/kernel.cpp") == SyntaxLanguage::kCpp);
    CHECK(syntax_language_from_path("C:\\src\\Kernel.HIP") == SyntaxLanguage::kCpp);
    CHECK(syntax_language_from_path("kernel.C") == SyntaxLanguage::kCpp);
    CHECK(syntax_language_from_path("vector.h") == SyntaxLanguage::kCpp);
    CHECK(syntax_language_from_path("kernel.cl") == SyntaxLanguage::kOpenCl);
    CHECK(syntax_language_from_path("solver.f90") == SyntaxLanguage::kFortran);
    CHECK(syntax_language_from_path("solver.F90") == SyntaxLanguage::kFortran);
    CHECK(syntax_language_from_path("solver.f") == SyntaxLanguage::kFortranFixed);
    CHECK(syntax_language_from_path("solver.FOR") == SyntaxLanguage::kFortranFixed);
    CHECK(syntax_language_from_path("kernel.py") == SyntaxLanguage::kPlainText);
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

TEST_CASE("OpenCL C adds its qualifiers and wider vectors to C", "[syntax][opencl]")
{
    SyntaxHighlighter highlighter(SyntaxLanguage::kOpenCl);
    CHECK(highlight(highlighter, "__kernel void add(__global const float16* a)") ==
          Tokens{ { "__kernel", Token::kGpuQualifier },
                  { "void", Token::kType },
                  { "add", Token::kFunction },
                  { "__global", Token::kGpuQualifier },
                  { "const", Token::kKeyword },
                  { "float16", Token::kType } });
    CHECK(highlight(highlighter, "size_t i = get_global_id(0);") ==
          Tokens{ { "size_t", Token::kType },
                  { "get_global_id", Token::kGpuQualifier },
                  { "0", Token::kNumber } });
    CHECK(highlight(highlighter, "local half8 image2d_t uint2") ==
          Tokens{ { "local", Token::kGpuQualifier },
                  { "half8", Token::kType },
                  { "image2d_t", Token::kType },
                  { "uint2", Token::kType } });
    CHECK(highlight(highlighter, "float5 class threadIdx").empty());
    CHECK(highlight(highlighter, "/* open") == Tokens{ { "/* open", Token::kComment } });
    CHECK(highlight(highlighter, "*/") == Tokens{ { "*/", Token::kComment } });
    // The bare names are ordinary in C++.
    CHECK(highlight_cpp("kernel local float16").empty());
}

TEST_CASE("Fortran ignores case", "[syntax][fortran]")
{
    for(const std::string word : { "do", "DO", "Do", "EndDo" })
    {
        CAPTURE(word);
        CHECK(highlight_fortran(word) == Tokens{ { word, Token::kKeyword } });
    }
    CHECK(highlight_fortran("REAL(Real64), INTENT(IN) :: x(n) ! input") ==
          Tokens{ { "REAL", Token::kType },
                  { "Real64", Token::kType },
                  { "INTENT", Token::kKeyword },
                  { "IN", Token::kKeyword },
                  { "! input", Token::kComment } });
}

TEST_CASE("Fortran calls are told apart from array elements", "[syntax][fortran]")
{
    CHECK(highlight_fortran("a(i) = b(i) + sqrt(c(i))") ==
          Tokens{ { "sqrt", Token::kFunction } });
    CHECK(highlight_fortran("call saxpy(n, x)") ==
          Tokens{ { "call", Token::kKeyword }, { "saxpy", Token::kFunction } });
    CHECK(highlight_fortran("call grid%level%update(x)") ==
          Tokens{ { "call", Token::kKeyword }, { "update", Token::kFunction } });
    CHECK(highlight_fortran("end subroutine saxpy") ==
          Tokens{ { "end", Token::kKeyword },
                  { "subroutine", Token::kKeyword },
                  { "saxpy", Token::kFunction } });
    CHECK(highlight_fortran("pure function norm(x) result(y)") ==
          Tokens{ { "pure", Token::kKeyword },
                  { "function", Token::kKeyword },
                  { "norm", Token::kFunction },
                  { "result", Token::kKeyword } });
    CHECK(highlight_fortran("stat = hipMalloc(p) + omp_get_wtime()") ==
          Tokens{ { "hipMalloc", Token::kFunction },
                  { "omp_get_wtime", Token::kFunction } });
}

TEST_CASE("Fortran names may be spelled like keywords", "[syntax][fortran]")
{
    CHECK(highlight_fortran("data(i) = value + target(j)").empty());
    CHECK(highlight_fortran("result(i) = x%type + size").empty());
    CHECK(highlight_fortran("if = 1; in(i) = out(i)") ==
          Tokens{ { "1", Token::kNumber } });
    CHECK(highlight_fortran("integer, value, target :: data") ==
          Tokens{ { "integer", Token::kType },
                  { "value", Token::kKeyword },
                  { "target", Token::kKeyword } });
    CHECK(highlight_fortran("data x /1/") ==
          Tokens{ { "data", Token::kKeyword }, { "1", Token::kNumber } });
    CHECK(highlight_fortran("if (bad) error stop") ==
          Tokens{ { "if", Token::kKeyword },
                  { "error", Token::kKeyword },
                  { "stop", Token::kKeyword } });
}

TEST_CASE("A continued Fortran line is not a new statement", "[syntax][fortran]")
{
    SyntaxHighlighter free_form(SyntaxLanguage::kFortran);
    CHECK(highlight(free_form, "call & ! why") ==
          Tokens{ { "call", Token::kKeyword }, { "! why", Token::kComment } });
    CHECK(highlight(free_form, "  copy(n, &") == Tokens{ { "copy", Token::kFunction } });
    CHECK(highlight(free_form, "  ! note") == Tokens{ { "! note", Token::kComment } });
    CHECK(highlight(free_form, "  data, value)").empty());
    CHECK(highlight(free_form, "data x") == Tokens{ { "data", Token::kKeyword } });

    SyntaxHighlighter fixed_form(SyntaxLanguage::kFortranFixed);
    CHECK(highlight(fixed_form, "      call copy(n,") ==
          Tokens{ { "call", Token::kKeyword }, { "copy", Token::kFunction } });
    CHECK(highlight(fixed_form, "     & data, value)").empty());
    CHECK(highlight(fixed_form, "      data x") == Tokens{ { "data", Token::kKeyword } });
}

TEST_CASE("Fortran numbers stop at dotted operators", "[syntax][fortran]")
{
    for(const std::string number :
        { "42", "1.", ".5", "1.0d0", "1.e-3_dp", "2D+4", "3_int64" })
    {
        CAPTURE(number);
        CHECK(highlight_fortran("x=" + number + "*y") ==
              Tokens{ { number, Token::kNumber } });
    }
    CHECK(highlight_fortran("i.eq.1.AND.j.ne.2..or..true.") ==
          Tokens{ { ".eq.", Token::kKeyword },
                  { "1", Token::kNumber },
                  { ".AND.", Token::kKeyword },
                  { ".ne.", Token::kKeyword },
                  { "2.", Token::kNumber },
                  { ".or.", Token::kKeyword },
                  { ".true.", Token::kKeyword } });
    CHECK(highlight_fortran("a .cross. b").empty());
}

TEST_CASE("Fortran strings double their quotes and ignore backslashes",
          "[syntax][fortran]")
{
    CHECK(highlight_fortran(R"(print *, 'don''t ! \', "it's" // s)") ==
          Tokens{ { "print", Token::kKeyword },
                  { R"('don''t ! \')", Token::kString },
                  { R"("it's")", Token::kString } });

    SyntaxHighlighter highlighter(SyntaxLanguage::kFortran);
    CHECK(highlight(highlighter, "s = 'one & ") ==
          Tokens{ { "'one & ", Token::kString } });
    CHECK(highlight(highlighter, "  ! between") ==
          Tokens{ { "! between", Token::kComment } });
    CHECK(highlight(highlighter, "").empty());
    CHECK(highlight(highlighter, "  &two' // 'x'") ==
          Tokens{ { "&two'", Token::kString }, { "'x'", Token::kString } });
    CHECK(highlight(highlighter, "s = 'open") == Tokens{ { "'open", Token::kString } });
    CHECK(highlight(highlighter, "return") == Tokens{ { "return", Token::kKeyword } });

    highlighter.HighlightLine("s = 'one &");
    highlighter.Reset();
    CHECK(highlight(highlighter, "return") == Tokens{ { "return", Token::kKeyword } });
}

TEST_CASE("Fortran compiler directives are not comments", "[syntax][fortran]")
{
    CHECK(highlight_fortran("  !$omp target teams map(to: x) ! offload") ==
          Tokens{ { "!$omp target teams map(to: x) ", Token::kPreprocessor },
                  { "! offload", Token::kComment } });
    CHECK(highlight_fortran("!$OMP& private(i)") ==
          Tokens{ { "!$OMP& private(i)", Token::kPreprocessor } });
    CHECK(highlight_fortran("!DIR$ IVDEP") ==
          Tokens{ { "!DIR$ IVDEP", Token::kPreprocessor } });
    CHECK(highlight_fortran("!$Id: solver.f90 $") ==
          Tokens{ { "!$Id: solver.f90 $", Token::kComment } });
    CHECK(highlight_fortran("x = 1 !$omp") ==
          Tokens{ { "1", Token::kNumber }, { "!$omp", Token::kComment } });
    CHECK(highlight_fixed("c$omp parallel do") ==
          Tokens{ { "c$omp parallel do", Token::kPreprocessor } });
    CHECK(highlight_fortran("#ifdef USE_GPU") ==
          Tokens{ { "#ifdef", Token::kPreprocessor } });
}

TEST_CASE("Fixed-form Fortran gives meaning to columns", "[syntax][fortran]")
{
    for(const std::string line : { "c call me", "C call", "* call", "! call" })
    {
        CAPTURE(line);
        CHECK(highlight_fixed(line) == Tokens{ { line, Token::kComment } });
    }
    CHECK(highlight_fortran("c = 1") == Tokens{ { "1", Token::kNumber } });
    CHECK(highlight_fixed("   10 continue") ==
          Tokens{ { "10", Token::kNumber }, { "continue", Token::kKeyword } });
    // The mark in the sixth column is not code, whatever it is.
    CHECK(highlight_fixed("     1 return") == Tokens{ { "return", Token::kKeyword } });
    CHECK(highlight_fixed("     ! return") == Tokens{ { "return", Token::kKeyword } });
    CHECK(highlight_fixed("\t1return") == Tokens{ { "return", Token::kKeyword } });

    SyntaxHighlighter highlighter(SyntaxLanguage::kFortranFixed);
    CHECK(highlight(highlighter, "      s = 'one") ==
          Tokens{ { "'one", Token::kString } });
    CHECK(highlight(highlighter, "     & two' // t") ==
          Tokens{ { " two'", Token::kString } });
    CHECK(highlight(highlighter, "      s = 'open") ==
          Tokens{ { "'open", Token::kString } });
    CHECK(highlight(highlighter, "      return") ==
          Tokens{ { "return", Token::kKeyword } });
}

TEST_CASE("Unusual Fortran input is left alone", "[syntax][fortran]")
{
    for(const std::string line :
        { "", "\r\n", "   ", "&", ".", "..", "%", "\t", "     " })
    {
        CAPTURE(line);
        CHECK(highlight_fortran(line).empty());
        CHECK(highlight_fixed(line).empty());
    }
    CHECK(highlight_fortran("!") == Tokens{ { "!", Token::kComment } });
    CHECK(highlight_fortran("'") == Tokens{ { "'", Token::kString } });
}
