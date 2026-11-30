// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_markdown.h"
#include "rocprofvis_markdown_parser.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

using namespace RocProfVis::View;

namespace
{

// {b}, {i}, {s}, {c}, and @ around a styled run, so a test can see emphasis.
std::string
mark_tag(uint32_t flags, int32_t link)
{
    std::string tag;
    if((flags & kMarkdownBold) != 0)
    {
        tag += 'b';
    }
    if((flags & kMarkdownItalic) != 0)
    {
        tag += 'i';
    }
    if((flags & kMarkdownStrike) != 0)
    {
        tag += 's';
    }
    if((flags & kMarkdownCode) != 0)
    {
        tag += 'c';
    }
    if(link >= 0)
    {
        tag += '@';
    }
    return tag;
}

// The drawn text with those tags around each styled run.
std::string
markdown_marked_text(std::string_view text)
{
    MarkdownDocument document;
    if(!MarkdownParser(document).Parse(text))
    {
        document = MarkdownDocument();
        MarkdownParser::BuildPlain(document, text);
    }

    std::vector<MarkdownSpan> spans;
    for(const MarkdownBlock& block : document.blocks)
    {
        if(block.marker_span.end > block.marker_span.begin)
        {
            spans.push_back(block.marker_span);
        }
        spans.insert(spans.end(), block.spans.begin(), block.spans.end());
        for(const std::vector<MarkdownCell>& row : block.rows)
        {
            for(const MarkdownCell& cell : row)
            {
                spans.insert(spans.end(), cell.spans.begin(), cell.spans.end());
            }
        }
    }
    std::sort(spans.begin(), spans.end(),
              [](const MarkdownSpan& left, const MarkdownSpan& right) {
                  return left.begin < right.begin;
              });

    std::string out;
    uint32_t    cursor = 0;
    for(const MarkdownSpan& span : spans)
    {
        if(span.end <= cursor || span.begin >= document.text.size())
        {
            continue;
        }
        const uint32_t from = std::max(span.begin, cursor);
        if(from > cursor)
        {
            out.append(document.text, cursor, from - cursor);
        }
        const uint32_t to =
            std::min(span.end, static_cast<uint32_t>(document.text.size()));
        const std::string body = document.text.substr(from, to - from);
        const std::string tag  = mark_tag(span.flags, span.link);
        if(tag.empty())
        {
            out += body;
        }
        else
        {
            out += '{';
            out += tag;
            out += '}';
            out += body;
            out += "{/}";
        }
        cursor = to;
    }
    if(cursor < document.text.size())
    {
        out.append(document.text, cursor, std::string::npos);
    }
    return out;
}

std::string
plain(std::string_view text, uint32_t flags = MARKDOWN_SELECTABLE)
{
    MarkdownView view;
    view.SetText(text, flags);
    return view.GetPlainText();
}

std::string
marks(std::string_view text)
{
    return markdown_marked_text(text);
}

constexpr const char* BULLET = "\xE2\x80\xA2 ";

}  // namespace

TEST_CASE("Emphasis stays literal when it does not wrap a word", "[markdown]")
{
    CHECK(plain("a * b") == "a * b");
    CHECK(plain("float*") == "float*");
    CHECK(plain("snake_case") == "snake_case");
    CHECK(plain("*bold*") == "bold");
    CHECK(plain("**strong**") == "strong");
    CHECK(plain("~~gone~~") == "gone");
}

TEST_CASE("Lists keep nesting, numbers, and task boxes", "[markdown]")
{
    CHECK(plain("- a\n- b") == std::string(BULLET) + "a\n" + BULLET + "b");
    CHECK(plain("1. a\n9. b") == "1. a\n2. b");
    CHECK(plain("- [x] done\n- [ ] todo") == "[x] done\n[ ] todo");

    const std::string nested = plain("1. a\n   1. b");
    CHECK(nested == "1. a\n1. b");
}

TEST_CASE("A tab indents a nested list", "[markdown]")
{
    const std::string text = plain("- a\n\t- b");
    CHECK(text == std::string(BULLET) + "a\n" + BULLET + "b");
    CHECK(text.find('\t') == std::string::npos);
}

TEST_CASE("Tables drop extra cells and pad short rows", "[markdown]")
{
    CHECK(plain("| a | b |\n|---|---|\n| 1 | 2 |\n") == "a\tb\n1\t2");
    CHECK(plain("| a | b |\n|---|---|\n| 1 |\n") == "a\tb\n1\t");
    CHECK(plain("| a | b |\n|---|---|\n| 1 | 2 | 3 |\n") == "a\tb\n1\t2");
}

TEST_CASE("Fenced code inside a quote keeps the code text", "[markdown]")
{
    CHECK(plain("> ```\n> code\n> ```\n") == "code");
}

TEST_CASE("Four spaces start a code block", "[markdown]")
{
    CHECK(plain("    int x;") == "int x;");
}

TEST_CASE("A setext heading is not a rule", "[markdown]")
{
    CHECK(plain("Title\n=====\n") == "Title");
    CHECK(plain("---\n") == "");
    CHECK(plain("para\n---\n") == "para");
}

TEST_CASE("Escapes and HTML entities are expanded", "[markdown]")
{
    CHECK(plain("\\*star\\*") == "*star*");
    CHECK(plain("a &amp; b") == "a & b");
    CHECK(plain("&lt;") == "<");
}

TEST_CASE("Plain text drops carriage returns", "[markdown]")
{
    CHECK(plain("a\r\nb\r", MARKDOWN_PLAIN | MARKDOWN_SELECTABLE) == "a\nb");
}

TEST_CASE("Unmatched markers parse within a time bound", "[markdown]")
{
    std::string stars = "**ok** ";
    std::string ticks;
    std::string brackets;
    std::string names;
    stars.reserve(80 * 3);
    for(int32_t i = 0; i < 80; ++i)
    {
        stars += "*a ";
        ticks += "`a ";
        brackets += "[a ";
        names += "_Z3foov ";
    }

    const auto   start = std::chrono::steady_clock::now();
    MarkdownView view;
    view.SetText(stars);
    view.SetText(ticks);
    view.SetText(brackets);
    view.SetText(names);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    CHECK(elapsed < std::chrono::milliseconds(250));
    CHECK(view.GetPlainText().find("_Z3foov") != std::string::npos);
    // A budget miss would leave the whole reply as source, markers included.
    CHECK(plain(stars).find("**ok**") == std::string::npos);
    CHECK(plain(stars).find("ok") != std::string::npos);
    CHECK(marks(stars).find("{b}ok{/}") != std::string::npos);
}

TEST_CASE("Emphasis follows CommonMark delimiter runs", "[markdown]")
{
    CHECK(marks("*foo*") == "{i}foo{/}");
    CHECK(marks("**foo**") == "{b}foo{/}");
    CHECK(marks("***foo***") == "{bi}foo{/}");
    CHECK(marks("****foo****") == "{b}foo{/}");
    CHECK(marks("**foo*") == "*{i}foo{/}");
    CHECK(marks("***foo**") == "*{b}foo{/}");
    CHECK(marks("*foo**") == "{i}foo{/}*");
    CHECK(marks("*foo**bar*") == "{i}foo**bar{/}");
    CHECK(marks("*foo **bar** baz*") == "{i}foo {/}{bi}bar{/}{i} baz{/}");
    CHECK(marks("**foo *bar* baz**") == "{b}foo {/}{bi}bar{/}{b} baz{/}");
    CHECK(marks("***foo** bar*") == "{bi}foo{/}{i} bar{/}");
    CHECK(marks("foo***bar***baz") == "foo{bi}bar{/}baz");
    CHECK(marks("foo******bar*********baz") == "foo{b}bar{/}***baz");
    CHECK(marks("_foo_") == "{i}foo{/}");
    CHECK(marks("__foo__") == "{b}foo{/}");
    CHECK(marks("snake_case") == "snake_case");
    CHECK(marks("a * b") == "a * b");
    CHECK(marks("~~gone~~") == "{s}gone{/}");
    // A line of three tildes is a code fence. Inside a paragraph the run is
    // text, because strike pairs only a run of exactly two.
    CHECK(marks("x ~~~gone~~~ y") == "x ~~~gone~~~ y");
    CHECK(marks("x ~~foo~~~ y") == "x ~~foo~~~ y");
    CHECK(marks("*~~a~~*") == "{is}a{/}");
    CHECK(marks("`*a*`") == "{c}*a*{/}");
    CHECK(marks("*foo\nbar*") == "{i}foo bar{/}");
}

TEST_CASE("Emphasis wraps a link and stays inside its label", "[markdown]")
{
    CHECK(marks("*foo [bar](http://e.com)*") == "{i}foo {/}{i@}bar{/}");
    CHECK(marks("[*b*](http://e.com)") == "{i@}b{/}");
    CHECK(marks("*[foo*](http://e.com)") == "*{@}foo*{/}");
    CHECK(plain("*foo [bar](http://e.com)*") == "foo bar");
}

TEST_CASE("Select all copies the drawn text and clears", "[markdown]")
{
    MarkdownView view;
    view.SetText("**hello**\n\nworld");
    view.SelectAll();
    CHECK(view.HasSelection());
    CHECK(view.GetSelectedText() == "hello\nworld");
    view.ClearSelection();
    CHECK_FALSE(view.HasSelection());
}
