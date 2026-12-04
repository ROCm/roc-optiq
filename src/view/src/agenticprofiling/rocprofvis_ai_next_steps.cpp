// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_ai_next_steps.h"

#include <cctype>
#include <cstring>
#include <sstream>

#include "rocprofvis_core_string_utils.h"

namespace RocProfVis
{
namespace View
{

namespace
{

// A follow-up longer than this is prose the model wrapped around the list, so it
// is dropped rather than cut off mid-question. Twice what the prompt asks for,
// which leaves room for one that ran a little long. Counted in characters, so a
// script that needs several bytes a character gets the same room as English.
constexpr size_t ASSISTANT_MAX_NEXT_STEP_CHARS = 160;
// List markers a model puts in front of a follow-up despite being asked not to.
// The last is a bullet point, U+2022.
constexpr const char* ASSISTANT_NEXT_STEP_BULLETS[] = { "- ", "* ", "\xE2\x80\xA2 " };

// One pair of marks a model wraps a follow-up in.
struct NextStepWrapper
{
    const char* open;
    const char* close;
};
// Bold, straight quotes, code, and curly quotes (U+201C and U+201D).
constexpr NextStepWrapper ASSISTANT_NEXT_STEP_WRAPPERS[] = {
    { "**", "**" }, { "\"", "\"" }, { "`", "`" }, { "\xE2\x80\x9C", "\xE2\x80\x9D" }
};

// The top two bits of a byte that continues a UTF-8 character, rather than
// starting one.
constexpr unsigned char UTF8_CONTINUATION_MASK = 0xC0;
constexpr unsigned char UTF8_CONTINUATION_BITS = 0x80;
// Everything below the space is a control character, and so is the last ASCII
// character, DEL. Every byte above it belongs to a multi-byte character.
constexpr unsigned char ASCII_FIRST_PRINTABLE = 0x20;
constexpr unsigned char ASCII_LAST            = 0x7F;

// Drops a leading "1." or "1)", or a bullet. A dot with a digit after it is a
// decimal point, as in "2.5 ms gaps", so that line is kept whole.
std::string
StripListMarker(const std::string& line)
{
    size_t digits = 0;
    while(digits < line.size() && line[digits] >= '0' && line[digits] <= '9')
    {
        ++digits;
    }
    if(digits > 0 && digits < line.size() && (line[digits] == '.' || line[digits] == ')'))
    {
        const size_t after   = digits + 1;
        const bool   decimal = line[digits] == '.' && after < line.size() &&
                               line[after] >= '0' && line[after] <= '9';
        if(!decimal)
        {
            return line.substr(after);
        }
    }
    for(const char* bullet : ASSISTANT_NEXT_STEP_BULLETS)
    {
        if(Core::String::starts_with(line, bullet))
        {
            return line.substr(std::strlen(bullet));
        }
    }
    return line;
}

// Drops one pair of wrapping marks from a follow-up. Marks that also appear
// inside belong to two spans, as in "**A** or **B**", rather than wrapping the
// whole line, so those are left alone.
std::string
UnwrapNextStep(const std::string& step)
{
    for(const NextStepWrapper& wrapper : ASSISTANT_NEXT_STEP_WRAPPERS)
    {
        const size_t open  = std::strlen(wrapper.open);
        const size_t close = std::strlen(wrapper.close);
        if(step.size() > open + close && Core::String::starts_with(step, wrapper.open) &&
           Core::String::ends_with(step, wrapper.close))
        {
            const std::string inner = step.substr(open, step.size() - open - close);
            if(inner.find(wrapper.close) == std::string::npos)
            {
                return Core::String::trim_copy(inner);
            }
        }
    }
    return step;
}

// A Markdown heading: a run of # followed by a space, or by nothing at all.
bool
IsHeading(const std::string& line)
{
    if(line.empty() || line[0] != '#')
    {
        return false;
    }
    const size_t text = line.find_first_not_of('#');
    return text == std::string::npos || line[text] == ' ' || line[text] == '\t';
}

// Whether a line holds a letter or a digit. Characters outside ASCII cannot be
// told apart byte by byte, so they count. A rule such as "---" has none.
bool
HasWords(const std::string& line)
{
    for(const char c : line)
    {
        const unsigned char byte = static_cast<unsigned char>(c);
        if(byte > ASCII_LAST || std::isalnum(byte) != 0)
        {
            return true;
        }
    }
    return false;
}

size_t
CountCharacters(const std::string& text)
{
    size_t count = 0;
    for(const char c : text)
    {
        const unsigned char byte = static_cast<unsigned char>(c);
        if((byte & UTF8_CONTINUATION_MASK) != UTF8_CONTINUATION_BITS)
        {
            ++count;
        }
    }
    return count;
}

// A control character has no glyph, so it becomes a space. ImGui shows a label
// only up to its first "##", so a run of # is cut to one.
std::string
PrintableStep(const std::string& text)
{
    std::string step;
    step.reserve(text.size());
    for(const char c : text)
    {
        if(c == '#' && !step.empty() && step.back() == '#')
        {
            continue;
        }
        const unsigned char byte    = static_cast<unsigned char>(c);
        const bool          control = byte < ASCII_FIRST_PRINTABLE || byte == ASCII_LAST;
        step += control ? ' ' : c;
    }
    return step;
}

}  // namespace

std::vector<std::string>
ParseAssistantNextSteps(const std::string& reply, size_t max_steps)
{
    std::vector<std::string> steps;
    std::istringstream       lines(reply);
    std::string              line;
    while(steps.size() < max_steps && std::getline(lines, line))
    {
        std::string step = Core::String::trim_copy(line);
        if(Core::String::starts_with(step, "```") || IsHeading(step))
        {
            continue;
        }
        // Numbering and wrapping nest either way round, as in 1. **"..."** and
        // **1. ...**, so both are peeled until neither is left.
        std::string previous;
        do
        {
            previous = step;
            step     = UnwrapNextStep(Core::String::trim_copy(StripListMarker(step)));
        } while(step != previous);
        step = Core::String::trim_copy(PrintableStep(step));
        if(!HasWords(step) || Core::String::ends_with(step, ":") ||
           CountCharacters(step) > ASSISTANT_MAX_NEXT_STEP_CHARS)
        {
            continue;
        }
        steps.push_back(step);
    }
    return steps;
}

}  // namespace View
}  // namespace RocProfVis
