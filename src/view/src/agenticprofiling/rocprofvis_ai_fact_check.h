// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

/*
 * The figure-reading half of roc-optiq-cli --eval: pulls the numbers out of an
 * Ask Optiq answer, with the units written beside them, and checks them against
 * what an answer key says the trace holds.
 *
 * Text in, verdicts out. Nothing here reads a trace, the UI, or an endpoint,
 * so the rules it applies - which units it understands, how much rounding a
 * figure may carry, when a kernel counts as named - are unit-tested on their
 * own in roc-optiq-assistant-tests.
 */

// What the unit written after a figure says it measures.
enum class FactCheckUnit : uint8_t
{
    // No unit: a count, or a figure the sentence around it explains.
    kPlain,
    // A time, held in nanoseconds whatever unit it was written in.
    kDuration,
    kPercent,
    // Nothing a check compares: bytes, hertz, a multiplier, a version number,
    // or digits that belong to a name.
    kOther
};

// One figure read from text.
struct FactCheckNumber
{
    double value = 0.0;
    // Half a step of the last digit written, in value's units: a figure rounded
    // to the precision it shows sits within this of the truth.
    double        resolution = 0.0;
    FactCheckUnit unit       = FactCheckUnit::kPlain;
    // As written, unit included.
    std::string text;
};

// What a check looks for in an answer.
enum class FactCheckKind : uint8_t
{
    // value is in nanoseconds.
    kDuration,
    kCount,
    // value runs from 0 to 100.
    kPercent,
    // name has to be named.
    kName
};

struct FactCheckExpectation
{
    std::string   label;
    FactCheckKind kind  = FactCheckKind::kCount;
    double        value = 0.0;
    std::string   name;
};

enum class FactCheckVerdict : uint8_t
{
    kPass,
    // The answer gives figures of the right kind and none is close enough, or
    // it does not name what it should.
    kFail,
    // The answer gives no figure of the right kind at all.
    kMissing
};

struct FactCheckOutcome
{
    FactCheckVerdict verdict = FactCheckVerdict::kMissing;
    // The figure that matched, else the closest one that did not.
    std::string found;
    // What else there is to say: how far off it is, or a slip of units.
    std::string note;
};

// Every figure in text, in order. Digits inside a name, a version, or a list
// marker are left out rather than read as figures.
std::vector<FactCheckNumber>
ExtractFactCheckNumbers(const std::string& text);

/*
 * Whether answer gives what expectation asks for.
 *
 * A figure passes when the truth rounds to it at the precision it was written
 * to, so "1.2 ms" stands for anything from 1.15 to 1.25 ms. A duration may
 * also sit within a tenth of a percent or a nanosecond of the truth, and a
 * share within 0.05 points, which absorbs the tool's own rounding when it
 * printed it. A count has to be exact unless it was written with K, M, or a
 * word like million.
 * A kernel counts as named in any of the short forms people use for it, with
 * or without the .kd suffix of a descriptor symbol.
 */
FactCheckOutcome
CheckFact(const FactCheckExpectation& expectation, const std::string& answer);

/*
 * The figures in answer that match none of facts and appear nowhere in
 * evidence - the briefing and tool replies the model was given - so nothing
 * it read can vouch for them. A figure the model derived, such as a ratio it
 * worked out, lands here as well as an invented one. Bare counts of ten or
 * less are left out: they are mostly ranks and list sizes.
 */
std::vector<FactCheckNumber>
FindUngroundedNumbers(const std::string& answer, const std::string& evidence,
                      const std::vector<FactCheckExpectation>& facts);

// The expected value the way a report shows it.
std::string
FormatFactCheckExpectation(const FactCheckExpectation& expectation);

const char*
FactCheckVerdictName(FactCheckVerdict verdict);

}  // namespace View
}  // namespace RocProfVis
