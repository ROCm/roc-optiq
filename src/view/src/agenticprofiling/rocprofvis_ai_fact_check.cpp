// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_ai_fact_check.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

namespace
{

constexpr double  NO_SCALE      = 1.0;
constexpr double  NS_PER_NS     = 1.0;
constexpr double  NS_PER_US     = 1.0e3;
constexpr double  NS_PER_MS     = 1.0e6;
constexpr double  NS_PER_S      = 1.0e9;
constexpr double  NS_PER_MINUTE = 60.0e9;
constexpr double  THOUSAND      = 1.0e3;
constexpr double  MILLION       = 1.0e6;
constexpr double  BILLION       = 1.0e9;
constexpr double  DECIMAL_BASE  = 10.0;
constexpr int32_t DECIMAL_RADIX = 10;
constexpr double  HALF_STEP     = 0.5;
constexpr double  PERCENT_SCALE = 100.0;

// How far a duration may sit from the truth however many digits it was written
// with. Tools print whole nanoseconds, so this has only float noise to absorb;
// anything looser would pass a figure rounded the wrong way.
constexpr double DURATION_RELATIVE_TOLERANCE = 0.001;
// Tools truncate a time to whole nanoseconds, so an average of 412.9 ns reaches
// the model as 412.
constexpr double DURATION_ABSOLUTE_TOLERANCE_NS = 1.0;
// Tools print a share to one decimal place, so an answer that copies it out to
// two places can sit this far from the unrounded share.
constexpr double PERCENT_ABSOLUTE_TOLERANCE = 0.05;
// Bare counts this small are mostly ranks and list sizes.
constexpr double SMALL_COUNT_LIMIT = 10.0;
// A miss by this factor, or by its square or cube, is a slip between units such
// as milliseconds and microseconds rather than a wrong reading.
constexpr double  UNIT_SLIP_FACTOR    = 1000.0;
constexpr int32_t UNIT_SLIP_STEPS     = 3;
constexpr double  UNIT_SLIP_TOLERANCE = 0.01;
// Shorter forms of a name than this match too much ordinary prose to count.
constexpr size_t MIN_NAME_FORM_CHARS = 3;
// Largest exponent read, which keeps pow() finite.
constexpr int32_t MAX_EXPONENT = 300;
// Digits between two thousands separators.
constexpr size_t THOUSANDS_GROUP_DIGITS = 3;
// What an Itanium-mangled name starts with, and the marker of a nested one.
constexpr const char* MANGLED_PREFIX = "_Z";
constexpr char        MANGLED_NESTED = 'N';
// rocprofv3 lists a kernel by its descriptor symbol, which ends in .kd, and a
// compiler clone of one as "<signature> [clone .kd]". Answers name the kernel.
constexpr const char* DESCRIPTOR_CLONE_SUFFIX = "[clone .kd]";
constexpr const char* DESCRIPTOR_SUFFIX       = ".kd";

constexpr const char* NO_BREAK_SPACE        = "\xC2\xA0";
constexpr const char* THIN_SPACE            = "\xE2\x80\x89";
constexpr const char* NARROW_NO_BREAK_SPACE = "\xE2\x80\xAF";
constexpr const char* MINUS_SIGN            = "\xE2\x88\x92";
constexpr const char* EN_DASH               = "\xE2\x80\x93";
constexpr const char* EM_DASH               = "\xE2\x80\x94";

const char* const WIDE_SPACES[] = { NO_BREAK_SPACE, THIN_SPACE, NARROW_NO_BREAK_SPACE };

// What may stand between the ends of a range, as in "12-15 ms" or "between 12
// and 15 ms". The first figure takes the unit written after the second.
const char* const RANGE_SEPARATORS[] = { "-", EN_DASH, EM_DASH, "/", "to", "and" };

// How a unit written after a figure is read.
struct UnitSpelling
{
    const char*   text;
    FactCheckUnit unit;
    // Nanoseconds per unit for a duration, the multiplier for a magnitude, else
    // NO_SCALE.
    double scale;
    // Matched letter for letter. Symbols are, so "Ms" is not milliseconds and
    // "US" is not microseconds; words are not.
    bool case_sensitive;
    // Only counts written against the figure, as in 12K. "12 K" is a figure
    // followed by a letter.
    bool attached_only;
};

const UnitSpelling UNIT_SPELLINGS[] = {
    { "nanoseconds", FactCheckUnit::kDuration, NS_PER_NS, false, false },
    { "nanosecond", FactCheckUnit::kDuration, NS_PER_NS, false, false },
    { "nanosec", FactCheckUnit::kDuration, NS_PER_NS, false, false },
    { "nsec", FactCheckUnit::kDuration, NS_PER_NS, false, false },
    { "ns", FactCheckUnit::kDuration, NS_PER_NS, true, false },
    { "microseconds", FactCheckUnit::kDuration, NS_PER_US, false, false },
    { "microsecond", FactCheckUnit::kDuration, NS_PER_US, false, false },
    { "microsec", FactCheckUnit::kDuration, NS_PER_US, false, false },
    { "usec", FactCheckUnit::kDuration, NS_PER_US, false, false },
    { "us", FactCheckUnit::kDuration, NS_PER_US, true, false },
    // The micro sign and the Greek mu look alike and both get written.
    { "\xC2\xB5sec", FactCheckUnit::kDuration, NS_PER_US, true, false },
    { "\xC2\xB5s", FactCheckUnit::kDuration, NS_PER_US, true, false },
    { "\xCE\xBCsec", FactCheckUnit::kDuration, NS_PER_US, true, false },
    { "\xCE\xBCs", FactCheckUnit::kDuration, NS_PER_US, true, false },
    { "milliseconds", FactCheckUnit::kDuration, NS_PER_MS, false, false },
    { "millisecond", FactCheckUnit::kDuration, NS_PER_MS, false, false },
    { "millisec", FactCheckUnit::kDuration, NS_PER_MS, false, false },
    { "msec", FactCheckUnit::kDuration, NS_PER_MS, false, false },
    { "ms", FactCheckUnit::kDuration, NS_PER_MS, true, false },
    { "seconds", FactCheckUnit::kDuration, NS_PER_S, false, false },
    { "second", FactCheckUnit::kDuration, NS_PER_S, false, false },
    { "secs", FactCheckUnit::kDuration, NS_PER_S, false, false },
    { "sec", FactCheckUnit::kDuration, NS_PER_S, false, false },
    { "s", FactCheckUnit::kDuration, NS_PER_S, true, false },
    { "minutes", FactCheckUnit::kDuration, NS_PER_MINUTE, false, false },
    { "minute", FactCheckUnit::kDuration, NS_PER_MINUTE, false, false },
    { "mins", FactCheckUnit::kDuration, NS_PER_MINUTE, false, false },
    { "min", FactCheckUnit::kDuration, NS_PER_MINUTE, true, false },
    { "%", FactCheckUnit::kPercent, NO_SCALE, true, false },
    { "percent", FactCheckUnit::kPercent, NO_SCALE, false, false },
    { "thousand", FactCheckUnit::kPlain, THOUSAND, false, false },
    { "million", FactCheckUnit::kPlain, MILLION, false, false },
    { "billion", FactCheckUnit::kPlain, BILLION, false, false },
    { "K", FactCheckUnit::kPlain, THOUSAND, true, true },
    { "k", FactCheckUnit::kPlain, THOUSAND, true, true },
    { "M", FactCheckUnit::kPlain, MILLION, true, true },
    // Units no check compares, listed so a figure in them is not taken for a
    // count. B is here rather than with the magnitudes: 64B is a cache line.
    { "bytes", FactCheckUnit::kOther, NO_SCALE, false, false },
    { "byte", FactCheckUnit::kOther, NO_SCALE, false, false },
    { "B", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "KB", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "MB", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "GB", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "TB", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "KiB", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "MiB", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "GiB", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "TiB", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "Hz", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "kHz", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "MHz", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "GHz", FactCheckUnit::kOther, NO_SCALE, true, false },
    { "FLOPS", FactCheckUnit::kOther, NO_SCALE, false, false },
    { "GFLOPS", FactCheckUnit::kOther, NO_SCALE, false, false },
    { "TFLOPS", FactCheckUnit::kOther, NO_SCALE, false, false },
    { "x", FactCheckUnit::kOther, NO_SCALE, true, true },
    { "X", FactCheckUnit::kOther, NO_SCALE, true, true },
};

// A figure while it is being read.
struct RawFigure
{
    // First byte, its sign included.
    size_t start = 0;
    // One past the digits.
    size_t digits_end = 0;
    // One past the unit, or the digits when it has none.
    size_t end      = 0;
    double mantissa = 0.0;
    // Digits after the point, less the exponent: the place of the last digit.
    int32_t       decimals = 0;
    double        scale    = NO_SCALE;
    FactCheckUnit unit     = FactCheckUnit::kPlain;
};

bool
IsDigit(char c)
{
    return c >= '0' && c <= '9';
}

bool
IsLetter(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool
IsIdentifierChar(char c)
{
    return IsDigit(c) || IsLetter(c) || c == '_';
}

char
AsciiLower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string
AsciiLowerCopy(const std::string& text)
{
    std::string lowered = text;
    std::transform(lowered.begin(), lowered.end(), lowered.begin(), AsciiLower);
    return lowered;
}

std::string
TrimCopy(const std::string& text)
{
    const char*  blanks = " \t\r\n";
    const size_t first  = text.find_first_not_of(blanks);
    if(first == std::string::npos)
    {
        return std::string();
    }
    return text.substr(first, text.find_last_not_of(blanks) - first + 1);
}

// Whether text holds prefix at pos, letter for letter or ignoring ASCII case.
bool
MatchesAt(const std::string& text, size_t pos, const char* prefix, bool case_sensitive)
{
    const size_t length = std::strlen(prefix);
    if(pos > text.size() || text.size() - pos < length)
    {
        return false;
    }
    bool matches = true;
    for(size_t i = 0; i < length && matches; ++i)
    {
        const char have = text[pos + i];
        const char want = prefix[i];
        matches = case_sensitive ? have == want : AsciiLower(have) == AsciiLower(want);
    }
    return matches;
}

// Bytes of horizontal space at pos: a space, a tab, or a no-break or thin space.
size_t
SpaceBytes(const std::string& text, size_t pos)
{
    size_t bytes = 0;
    if(pos < text.size() && (text[pos] == ' ' || text[pos] == '\t'))
    {
        bytes = 1;
    }
    else
    {
        for(const char* space : WIDE_SPACES)
        {
            if(MatchesAt(text, pos, space, true))
            {
                bytes = std::strlen(space);
                break;
            }
        }
    }
    return bytes;
}

size_t
SkipSpaces(const std::string& text, size_t pos)
{
    size_t bytes = SpaceBytes(text, pos);
    while(bytes > 0)
    {
        pos += bytes;
        bytes = SpaceBytes(text, pos);
    }
    return pos;
}

// Whether only blanks stand between the start of the line and pos.
bool
AtLineStart(const std::string& text, size_t pos)
{
    while(pos > 0 && (text[pos - 1] == ' ' || text[pos - 1] == '\t'))
    {
        --pos;
    }
    return pos == 0 || text[pos - 1] == '\n';
}

// Whether the comma at pos separates thousands: exactly three digits follow it.
bool
IsThousandsSeparator(const std::string& text, size_t pos)
{
    if(text[pos] != ',' || pos + THOUSANDS_GROUP_DIGITS >= text.size())
    {
        return false;
    }
    for(size_t i = 1; i <= THOUSANDS_GROUP_DIGITS; ++i)
    {
        if(!IsDigit(text[pos + i]))
        {
            return false;
        }
    }
    const size_t after = pos + THOUSANDS_GROUP_DIGITS + 1;
    return after >= text.size() || !IsDigit(text[after]);
}

// The unit written at pos: the longest spelling that fits, or null.
const UnitSpelling*
MatchUnit(const std::string& text, size_t pos, bool attached, size_t& length_out)
{
    const UnitSpelling* best = nullptr;
    length_out               = 0;
    for(const UnitSpelling& spelling : UNIT_SPELLINGS)
    {
        const size_t length = std::strlen(spelling.text);
        if((spelling.attached_only && !attached) || length <= length_out ||
           !MatchesAt(text, pos, spelling.text, spelling.case_sensitive))
        {
            continue;
        }
        // A unit that ends in a letter ends where its word does: the "s" of
        // "5 samples" is not seconds.
        const size_t after = pos + length;
        if(IsIdentifierChar(spelling.text[length - 1]) && after < text.size() &&
           IsIdentifierChar(text[after]))
        {
            continue;
        }
        best       = &spelling;
        length_out = length;
    }
    return best;
}

// Reads the figure whose first digit is at pos and moves pos past it. False
// when the digits are not a figure: part of a name, a version, a time of day,
// or the marker of a numbered list.
bool
ReadFigure(const std::string& text, size_t& pos, RawFigure& figure)
{
    const size_t digits_start = pos;
    const size_t minus_bytes  = std::strlen(MINUS_SIGN);
    bool         keep         = true;
    double       sign         = 1.0;
    figure.start              = digits_start;
    if(digits_start > 0)
    {
        const char before = text[digits_start - 1];
        if(IsIdentifierChar(before) || before == '.' || before == '#')
        {
            // gfx942, MT128, v.2, #1
            keep = false;
        }
        else if(before == '-' || before == '+')
        {
            const char ahead = digits_start > 1 ? text[digits_start - 2] : ' ';
            if(IsLetter(ahead) || ahead == '_')
            {
                // A hyphenated name such as run-2.
                keep = false;
            }
            else if(!IsDigit(ahead))
            {
                // With a digit before it, the dash makes a range, as in 12-15.
                sign         = before == '-' ? -1.0 : 1.0;
                figure.start = digits_start - 1;
            }
        }
        else if(digits_start >= minus_bytes &&
                MatchesAt(text, digits_start - minus_bytes, MINUS_SIGN, true))
        {
            sign         = -1.0;
            figure.start = digits_start - minus_bytes;
        }
    }

    double whole = 0.0;
    while(pos < text.size() && (IsDigit(text[pos]) || IsThousandsSeparator(text, pos)))
    {
        if(IsDigit(text[pos]))
        {
            whole = whole * DECIMAL_BASE + static_cast<double>(text[pos] - '0');
        }
        ++pos;
    }

    double  fraction = 0.0;
    int32_t decimals = 0;
    if(pos + 1 < text.size() && text[pos] == '.' && IsDigit(text[pos + 1]))
    {
        ++pos;
        double place = 1.0;
        while(pos < text.size() && IsDigit(text[pos]))
        {
            place /= DECIMAL_BASE;
            fraction += place * static_cast<double>(text[pos] - '0');
            ++decimals;
            ++pos;
        }
    }

    int32_t exponent = 0;
    if(pos < text.size() && (text[pos] == 'e' || text[pos] == 'E'))
    {
        size_t  digit         = pos + 1;
        int32_t exponent_sign = 1;
        if(digit < text.size() && (text[digit] == '+' || text[digit] == '-'))
        {
            exponent_sign = text[digit] == '-' ? -1 : 1;
            ++digit;
        }
        if(digit < text.size() && IsDigit(text[digit]))
        {
            int32_t magnitude = 0;
            while(digit < text.size() && IsDigit(text[digit]))
            {
                magnitude = std::min(MAX_EXPONENT,
                                     magnitude * DECIMAL_RADIX + (text[digit] - '0'));
                ++digit;
            }
            exponent = exponent_sign * magnitude;
            pos      = digit;
        }
    }

    figure.digits_end = pos;
    figure.end        = pos;
    figure.mantissa   = sign * (whole + fraction) * std::pow(DECIMAL_BASE, exponent);
    figure.decimals   = decimals - exponent;

    // 6.2.1 or 12:30: the whole run is skipped so its tail is not read either.
    if(pos + 1 < text.size() && (text[pos] == '.' || text[pos] == ':') &&
       IsDigit(text[pos + 1]))
    {
        while(pos < text.size() &&
              (IsDigit(text[pos]) || text[pos] == '.' || text[pos] == ':'))
        {
            ++pos;
        }
        return false;
    }

    // "1. " or "2) " opening a line numbers a list item.
    if(decimals == 0 && exponent == 0 && pos < text.size() &&
       (text[pos] == '.' || text[pos] == ')') &&
       (pos + 1 >= text.size() || SpaceBytes(text, pos + 1) > 0 ||
        text[pos + 1] == '\n' || text[pos + 1] == '\r') &&
       AtLineStart(text, figure.start))
    {
        return false;
    }

    size_t unit_pos    = SkipSpaces(text, pos);
    bool   attached    = unit_pos == pos;
    size_t unit_length = 0;
    // A figure used as an adjective takes its unit after a hyphen, as in "a
    // 159.1-second capture". A digit after the hyphen makes a range instead.
    if(attached && pos + 1 < text.size() && text[pos] == '-' && IsLetter(text[pos + 1]) &&
       MatchUnit(text, pos + 1, false, unit_length) != nullptr)
    {
        unit_pos = pos + 1;
        attached = false;
    }
    const UnitSpelling* spelling = MatchUnit(text, unit_pos, attached, unit_length);
    if(spelling != nullptr)
    {
        figure.unit  = spelling->unit;
        figure.scale = spelling->scale;
        figure.end   = unit_pos + unit_length;
        pos          = figure.end;
    }
    else if(attached && pos < text.size() && IsLetter(text[pos]))
    {
        // Letters against the digits make them part of a word: 2D, 5th, 0x1F.
        figure.unit = FactCheckUnit::kOther;
        while(pos < text.size() && IsIdentifierChar(text[pos]))
        {
            ++pos;
        }
        figure.end = pos;
    }
    return keep;
}

// Whether only a range separator stands between from and to.
bool
IsRangeSeparator(const std::string& text, size_t from, size_t to)
{
    const size_t first     = SkipSpaces(text, from);
    bool         separator = false;
    for(const char* candidate : RANGE_SEPARATORS)
    {
        if(MatchesAt(text, first, candidate, false) &&
           SkipSpaces(text, first + std::strlen(candidate)) == to)
        {
            separator = true;
            break;
        }
    }
    return separator;
}

// "12-15 ms" writes the unit once, after the second figure.
void
CarryRangeUnits(const std::string& text, std::vector<RawFigure>& figures)
{
    for(size_t i = figures.size(); i-- > 1;)
    {
        RawFigure&       first  = figures[i - 1];
        const RawFigure& second = figures[i];
        if(first.unit == FactCheckUnit::kPlain && first.end == first.digits_end &&
           (second.unit == FactCheckUnit::kDuration ||
            second.unit == FactCheckUnit::kPercent) &&
           IsRangeSeparator(text, first.end, second.start))
        {
            first.unit  = second.unit;
            first.scale = second.scale;
        }
    }
}

bool
UnitFits(FactCheckKind kind, FactCheckUnit unit)
{
    bool fits = false;
    switch(kind)
    {
        case FactCheckKind::kDuration:
        {
            fits = unit == FactCheckUnit::kDuration;
            break;
        }
        case FactCheckKind::kCount:
        {
            fits = unit == FactCheckUnit::kPlain;
            break;
        }
        case FactCheckKind::kPercent:
        {
            fits = unit == FactCheckUnit::kPercent;
            break;
        }
        case FactCheckKind::kName:
        {
            break;
        }
    }
    return fits;
}

// How far number may sit from expected and still pass as kind.
double
Tolerance(FactCheckKind kind, const FactCheckNumber& number, double expected)
{
    double tolerance = number.resolution;
    if(kind == FactCheckKind::kDuration)
    {
        tolerance =
            std::max({ tolerance, std::fabs(expected) * DURATION_RELATIVE_TOLERANCE,
                       DURATION_ABSOLUTE_TOLERANCE_NS });
    }
    else if(kind == FactCheckKind::kPercent)
    {
        tolerance = std::max(tolerance, PERCENT_ABSOLUTE_TOLERANCE);
    }
    return tolerance;
}

const char*
KindNoun(FactCheckKind kind)
{
    const char* noun = "name";
    switch(kind)
    {
        case FactCheckKind::kDuration:
        {
            noun = "duration";
            break;
        }
        case FactCheckKind::kCount:
        {
            noun = "count";
            break;
        }
        case FactCheckKind::kPercent:
        {
            noun = "percentage";
            break;
        }
        case FactCheckKind::kName:
        {
            break;
        }
    }
    return noun;
}

// How a figure missed: by a factor that reads as a unit slip, or by how much.
std::string
DescribeMiss(FactCheckKind kind, double found, double expected)
{
    char buffer[128];
    buffer[0] = '\0';
    if(kind == FactCheckKind::kDuration && found != 0.0 && expected != 0.0)
    {
        const double ratio  = found / expected;
        double       factor = 1.0;
        for(int32_t step = 0; step < UNIT_SLIP_STEPS && buffer[0] == '\0'; ++step)
        {
            factor *= UNIT_SLIP_FACTOR;
            if(std::fabs(ratio / factor - 1.0) <= UNIT_SLIP_TOLERANCE)
            {
                std::snprintf(buffer, sizeof(buffer),
                              "%.0fx too large, which looks like a unit slip", factor);
            }
            else if(std::fabs(ratio * factor - 1.0) <= UNIT_SLIP_TOLERANCE)
            {
                std::snprintf(buffer, sizeof(buffer),
                              "%.0fx too small, which looks like a unit slip", factor);
            }
        }
    }
    if(buffer[0] != '\0')
    {
        return buffer;
    }
    if(kind == FactCheckKind::kPercent)
    {
        std::snprintf(buffer, sizeof(buffer), "off by %.2f points",
                      std::fabs(found - expected));
    }
    else if(expected != 0.0)
    {
        std::snprintf(buffer, sizeof(buffer), "off by %.2f%%",
                      std::fabs(found - expected) / std::fabs(expected) * PERCENT_SCALE);
    }
    else
    {
        std::snprintf(buffer, sizeof(buffer), "expected zero");
    }
    return buffer;
}

void
AddNameForm(std::vector<std::string>& forms, const std::string& form)
{
    const std::string trimmed = TrimCopy(form);
    if(trimmed.size() >= MIN_NAME_FORM_CHARS &&
       std::find(forms.begin(), forms.end(), trimmed) == forms.end())
    {
        forms.push_back(trimmed);
    }
}

// The source name inside an Itanium-mangled one: _Z9transposePfS_ii holds
// transpose, and _ZN2ns4gemmEv holds gemm, its innermost part.
std::string
MangledBaseName(const std::string& name)
{
    std::string base;
    if(name.compare(0, std::strlen(MANGLED_PREFIX), MANGLED_PREFIX) != 0)
    {
        return base;
    }
    size_t pos = std::strlen(MANGLED_PREFIX);
    if(pos < name.size() && name[pos] == MANGLED_NESTED)
    {
        ++pos;
    }
    while(pos < name.size() && IsDigit(name[pos]))
    {
        size_t length = 0;
        while(pos < name.size() && IsDigit(name[pos]))
        {
            length = length * static_cast<size_t>(DECIMAL_RADIX) +
                     static_cast<size_t>(name[pos] - '0');
            ++pos;
        }
        if(length == 0 || length > name.size() - pos)
        {
            break;
        }
        base = name.substr(pos, length);
        pos += length;
    }
    return base;
}

bool
EndsWith(const std::string& text, const char* suffix)
{
    const size_t length = std::strlen(suffix);
    return text.size() >= length &&
           text.compare(text.size() - length, length, suffix) == 0;
}

std::string
WithoutDescriptorSuffix(const std::string& name)
{
    std::string listed = TrimCopy(name);
    if(EndsWith(listed, DESCRIPTOR_CLONE_SUFFIX))
    {
        listed = TrimCopy(
            listed.substr(0, listed.size() - std::strlen(DESCRIPTOR_CLONE_SUFFIX)));
    }
    if(EndsWith(listed, DESCRIPTOR_SUFFIX))
    {
        listed = listed.substr(0, listed.size() - std::strlen(DESCRIPTOR_SUFFIX));
    }
    return listed;
}

// The name as listed, then the shorter forms an answer may use for it: without
// its descriptor suffix, its parameter list, its return type, its template
// arguments, or its namespaces, and the source name inside a mangled one.
std::vector<std::string>
NameForms(const std::string& name)
{
    std::vector<std::string> forms;
    AddNameForm(forms, name);
    const std::string listed = WithoutDescriptorSuffix(name);
    AddNameForm(forms, listed);

    std::string base       = TrimCopy(listed.substr(0, listed.find('(')));
    int32_t     depth      = 0;
    size_t      last_space = std::string::npos;
    for(size_t i = 0; i < base.size(); ++i)
    {
        if(base[i] == '<')
        {
            ++depth;
        }
        else if(base[i] == '>' && depth > 0)
        {
            --depth;
        }
        else if(base[i] == ' ' && depth == 0)
        {
            last_space = i;
        }
    }
    if(last_space != std::string::npos)
    {
        base = base.substr(last_space + 1);
    }
    AddNameForm(forms, base);

    const std::string plain = base.substr(0, base.find('<'));
    AddNameForm(forms, plain);
    const size_t scope = plain.rfind("::");
    if(scope != std::string::npos)
    {
        AddNameForm(forms, plain.substr(scope + 2));
    }
    AddNameForm(forms, MangledBaseName(listed));
    return forms;
}

// Whether text holds form as a whole word. An identifier character against
// either end would make it part of a longer name: transpose_v2 does not name
// transpose.
bool
ContainsWord(const std::string& text, const std::string& form)
{
    bool   found = false;
    size_t pos   = text.find(form);
    while(pos != std::string::npos && !found)
    {
        const size_t after     = pos + form.size();
        const bool   open_left = !IsIdentifierChar(form.front()) || pos == 0 ||
                               !IsIdentifierChar(text[pos - 1]);
        const bool open_right = !IsIdentifierChar(form.back()) || after >= text.size() ||
                                !IsIdentifierChar(text[after]);
        found = open_left && open_right;
        pos   = text.find(form, pos + 1);
    }
    return found;
}

bool
MatchesFact(const FactCheckNumber& number, const std::vector<FactCheckExpectation>& facts)
{
    bool matches = false;
    for(const FactCheckExpectation& fact : facts)
    {
        if(UnitFits(fact.kind, number.unit) &&
           std::fabs(number.value - fact.value) <=
               Tolerance(fact.kind, number, fact.value))
        {
            matches = true;
            break;
        }
    }
    return matches;
}

// Whether some figure the model was shown vouches for number. Tool replies
// print times as bare nanoseconds, so a bare source figure stands for a
// duration as well as for a count.
bool
MatchesSource(const FactCheckNumber& number, const std::vector<FactCheckNumber>& sources)
{
    bool matches = false;
    for(const FactCheckNumber& source : sources)
    {
        const double miss = std::fabs(number.value - source.value);
        if(number.unit == FactCheckUnit::kDuration)
        {
            matches = (source.unit == FactCheckUnit::kPlain ||
                       source.unit == FactCheckUnit::kDuration) &&
                      miss <= Tolerance(FactCheckKind::kDuration, number, source.value);
        }
        else if(number.unit == FactCheckUnit::kPercent)
        {
            matches = (source.unit == FactCheckUnit::kPlain ||
                       source.unit == FactCheckUnit::kPercent) &&
                      miss <= Tolerance(FactCheckKind::kPercent, number, source.value);
        }
        else if(number.unit == FactCheckUnit::kPlain)
        {
            matches = source.unit == FactCheckUnit::kPlain &&
                      miss <= Tolerance(FactCheckKind::kCount, number, source.value);
        }
        if(matches)
        {
            break;
        }
    }
    return matches;
}

std::string
FormatCount(double value)
{
    const int64_t     rounded = static_cast<int64_t>(std::llround(value));
    const std::string digits  = std::to_string(rounded < 0 ? -rounded : rounded);
    std::string       out;
    size_t            written = 0;
    for(size_t i = digits.size(); i-- > 0;)
    {
        if(written > 0 && written % THOUSANDS_GROUP_DIGITS == 0)
        {
            out.insert(out.begin(), ',');
        }
        out.insert(out.begin(), digits[i]);
        ++written;
    }
    if(rounded < 0)
    {
        out.insert(out.begin(), '-');
    }
    return out;
}

// A time in the largest unit it fills, then in raw nanoseconds, which is how
// the tools printed it to the model.
std::string
FormatDuration(double ns)
{
    char         buffer[64];
    const double magnitude = std::fabs(ns);
    if(magnitude >= NS_PER_S)
    {
        std::snprintf(buffer, sizeof(buffer), "%.3f s", ns / NS_PER_S);
    }
    else if(magnitude >= NS_PER_MS)
    {
        std::snprintf(buffer, sizeof(buffer), "%.3f ms", ns / NS_PER_MS);
    }
    else if(magnitude >= NS_PER_US)
    {
        std::snprintf(buffer, sizeof(buffer), "%.3f us", ns / NS_PER_US);
    }
    else
    {
        return FormatCount(ns) + " ns";
    }
    return std::string(buffer) + " (" + FormatCount(ns) + " ns)";
}

}  // namespace

std::vector<FactCheckNumber>
ExtractFactCheckNumbers(const std::string& text)
{
    std::vector<RawFigure> figures;
    size_t                 pos = 0;
    while(pos < text.size())
    {
        if(!IsDigit(text[pos]))
        {
            ++pos;
            continue;
        }
        RawFigure figure;
        if(ReadFigure(text, pos, figure))
        {
            figures.push_back(figure);
        }
    }
    CarryRangeUnits(text, figures);

    std::vector<FactCheckNumber> numbers;
    numbers.reserve(figures.size());
    for(const RawFigure& figure : figures)
    {
        FactCheckNumber number;
        number.unit  = figure.unit;
        number.value = figure.mantissa * figure.scale;
        number.resolution =
            HALF_STEP * std::pow(DECIMAL_BASE, -figure.decimals) * figure.scale;
        number.text = text.substr(figure.start, figure.end - figure.start);
        numbers.push_back(number);
    }
    return numbers;
}

FactCheckOutcome
CheckFact(const FactCheckExpectation& expectation, const std::string& answer)
{
    FactCheckOutcome outcome;
    if(expectation.kind == FactCheckKind::kName)
    {
        const std::string lowered = AsciiLowerCopy(answer);
        outcome.verdict           = FactCheckVerdict::kFail;
        outcome.note              = "not named";
        for(const std::string& form : NameForms(expectation.name))
        {
            if(ContainsWord(lowered, AsciiLowerCopy(form)))
            {
                outcome.verdict = FactCheckVerdict::kPass;
                outcome.found   = form;
                outcome.note.clear();
                break;
            }
        }
        return outcome;
    }

    const std::vector<FactCheckNumber> numbers      = ExtractFactCheckNumbers(answer);
    const FactCheckNumber*             matched      = nullptr;
    const FactCheckNumber*             closest      = nullptr;
    double                             closest_miss = std::numeric_limits<double>::max();
    for(const FactCheckNumber& number : numbers)
    {
        if(!UnitFits(expectation.kind, number.unit))
        {
            continue;
        }
        const double miss = std::fabs(number.value - expectation.value);
        if(miss <= Tolerance(expectation.kind, number, expectation.value))
        {
            matched = &number;
            break;
        }
        if(miss < closest_miss)
        {
            closest_miss = miss;
            closest      = &number;
        }
    }

    if(matched != nullptr)
    {
        outcome.verdict = FactCheckVerdict::kPass;
        outcome.found   = matched->text;
    }
    else if(closest != nullptr)
    {
        outcome.verdict = FactCheckVerdict::kFail;
        outcome.found   = closest->text;
        outcome.note = DescribeMiss(expectation.kind, closest->value, expectation.value);
    }
    else
    {
        outcome.verdict = FactCheckVerdict::kMissing;
        outcome.note = std::string("no ") + KindNoun(expectation.kind) + " in the answer";
    }
    return outcome;
}

std::vector<FactCheckNumber>
FindUngroundedNumbers(const std::string& answer, const std::string& evidence,
                      const std::vector<FactCheckExpectation>& facts)
{
    const std::vector<FactCheckNumber> sources = ExtractFactCheckNumbers(evidence);
    std::vector<FactCheckNumber>       ungrounded;
    for(const FactCheckNumber& number : ExtractFactCheckNumbers(answer))
    {
        const bool ignored = number.unit == FactCheckUnit::kOther ||
                             (number.unit == FactCheckUnit::kPlain &&
                              std::fabs(number.value) <= SMALL_COUNT_LIMIT);
        if(!ignored && !MatchesFact(number, facts) && !MatchesSource(number, sources))
        {
            ungrounded.push_back(number);
        }
    }
    return ungrounded;
}

std::string
FormatFactCheckExpectation(const FactCheckExpectation& expectation)
{
    std::string text;
    switch(expectation.kind)
    {
        case FactCheckKind::kDuration:
        {
            text = FormatDuration(expectation.value);
            break;
        }
        case FactCheckKind::kCount:
        {
            text = FormatCount(expectation.value);
            break;
        }
        case FactCheckKind::kPercent:
        {
            char buffer[32];
            std::snprintf(buffer, sizeof(buffer), "%.1f%%", expectation.value);
            text = buffer;
            break;
        }
        case FactCheckKind::kName:
        {
            text = expectation.name;
            break;
        }
    }
    return text;
}

const char*
FactCheckVerdictName(FactCheckVerdict verdict)
{
    const char* name = "MISSING";
    switch(verdict)
    {
        case FactCheckVerdict::kPass:
        {
            name = "PASS";
            break;
        }
        case FactCheckVerdict::kFail:
        {
            name = "FAIL";
            break;
        }
        case FactCheckVerdict::kMissing:
        {
            break;
        }
    }
    return name;
}

}  // namespace View
}  // namespace RocProfVis
