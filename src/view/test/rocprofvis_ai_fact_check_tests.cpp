// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// How roc-optiq-cli --eval reads an answer: the figures and units it finds, the
// rounding it allows, when a kernel counts as named, and which figures nothing
// the model read can vouch for.

#include "agenticprofiling/rocprofvis_ai_fact_check.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using namespace RocProfVis::View;

namespace
{

constexpr double RELATIVE_EPSILON = 1e-9;

bool
Near(double actual, double expected)
{
    return std::fabs(actual - expected) <=
           RELATIVE_EPSILON * std::max(1.0, std::fabs(expected));
}

// The figures in text a check could compare: every one but those in a unit
// nothing compares.
std::vector<FactCheckNumber>
Comparable(const std::string& text)
{
    std::vector<FactCheckNumber> kept;
    for(const FactCheckNumber& number : ExtractFactCheckNumbers(text))
    {
        if(number.unit != FactCheckUnit::kOther)
        {
            kept.push_back(number);
        }
    }
    return kept;
}

FactCheckExpectation
Expect(FactCheckKind kind, double value)
{
    FactCheckExpectation expectation;
    expectation.label = "figure";
    expectation.kind  = kind;
    expectation.value = value;
    return expectation;
}

FactCheckExpectation
ExpectName(const std::string& name)
{
    FactCheckExpectation expectation;
    expectation.label = "name";
    expectation.kind  = FactCheckKind::kName;
    expectation.name  = name;
    return expectation;
}

FactCheckVerdict
Verdict(const FactCheckExpectation& expectation, const std::string& answer)
{
    return CheckFact(expectation, answer).verdict;
}

}  // namespace

TEST_CASE("Durations are read in every unit they are written in", "[fact_check]")
{
    struct Case
    {
        const char* text;
        double      ns;
    };
    const Case cases[] = {
        { "1.234 ms", 1234000.0 },   { "12,345 ns", 12345.0 },
        { "4.5 \xC2\xB5s", 4500.0 }, { "4.5 \xCE\xBCs", 4500.0 },
        { "4.5 us", 4500.0 },        { "4.5 microseconds", 4500.0 },
        { "2.5 seconds", 2.5e9 },    { "1.5s", 1.5e9 },
        { "3 min", 180.0e9 },        { "1.2e6 ns", 1.2e6 },
        { "4.5\xC2\xA0ms", 4.5e6 },
    };
    for(const Case& c : cases)
    {
        INFO(c.text);
        const std::vector<FactCheckNumber> numbers =
            ExtractFactCheckNumbers(std::string("It took ") + c.text + ".");
        REQUIRE(numbers.size() == 1);
        CHECK(numbers[0].unit == FactCheckUnit::kDuration);
        CHECK(Near(numbers[0].value, c.ns));
    }

    // The digits written decide how much rounding the figure carries.
    const std::vector<FactCheckNumber> rounded = ExtractFactCheckNumbers("1.23 ms");
    REQUIRE(rounded.size() == 1);
    CHECK(Near(rounded[0].resolution, 5000.0));
    CHECK(rounded[0].text == "1.23 ms");

    // A figure used as an adjective joins its unit with a hyphen.
    const std::vector<FactCheckNumber> adjective =
        ExtractFactCheckNumbers("a 159.1-second capture with 5-ms gaps");
    REQUIRE(adjective.size() == 2);
    CHECK(adjective[0].unit == FactCheckUnit::kDuration);
    CHECK(Near(adjective[0].value, 159.1e9));
    CHECK(adjective[0].text == "159.1-second");
    CHECK(adjective[1].unit == FactCheckUnit::kDuration);
    CHECK(Near(adjective[1].value, 5.0e6));
}

TEST_CASE("Digits in names, versions, ranks and list markers are not figures",
          "[fact_check]")
{
    CHECK(Comparable("Cijk_Alik_MT128x128 on gfx942 under ROCm 6.2.1 at 12:30").empty());
    CHECK(Comparable("1. Read the summary\n2) Rank the kernels\n#1 is the busiest")
              .empty());
    CHECK(Comparable("run-2 and trace_70b_1024_32.rpd").empty());

    // A unit has to end where its word does: the s of samples is not seconds.
    const std::vector<FactCheckNumber> plain = ExtractFactCheckNumbers("in 3 samples");
    REQUIRE(plain.size() == 1);
    CHECK(plain[0].unit == FactCheckUnit::kPlain);

    const std::vector<FactCheckNumber> negative =
        ExtractFactCheckNumbers("a -12% change");
    REQUIRE(negative.size() == 1);
    CHECK(negative[0].unit == FactCheckUnit::kPercent);
    CHECK(Near(negative[0].value, -12.0));
}

TEST_CASE("Counts and shares are read with their magnitudes", "[fact_check]")
{
    const std::vector<FactCheckNumber> numbers = ExtractFactCheckNumbers(
        "1,234 dispatches, 12.3K calls, 2.5 million rows, 45.3% and 7 percent, 64 GB");
    REQUIRE(numbers.size() == 6);
    CHECK(numbers[0].unit == FactCheckUnit::kPlain);
    CHECK(Near(numbers[0].value, 1234.0));
    CHECK(Near(numbers[0].resolution, 0.5));
    CHECK(numbers[1].unit == FactCheckUnit::kPlain);
    CHECK(Near(numbers[1].value, 12300.0));
    CHECK(Near(numbers[1].resolution, 50.0));
    CHECK(Near(numbers[2].value, 2.5e6));
    CHECK(Near(numbers[2].resolution, 5.0e4));
    CHECK(numbers[3].unit == FactCheckUnit::kPercent);
    CHECK(Near(numbers[3].value, 45.3));
    CHECK(numbers[4].unit == FactCheckUnit::kPercent);
    CHECK(Near(numbers[4].value, 7.0));
    CHECK(numbers[5].unit == FactCheckUnit::kOther);
}

TEST_CASE("Ranges carry their unit back to the first figure", "[fact_check]")
{
    for(const char* text :
        { "between 12 and 15 ms", "12-15 ms", "12 to 15 ms", "12/15 ms" })
    {
        INFO(text);
        const std::vector<FactCheckNumber> numbers = ExtractFactCheckNumbers(text);
        REQUIRE(numbers.size() == 2);
        CHECK(numbers[0].unit == FactCheckUnit::kDuration);
        CHECK(Near(numbers[0].value, 12.0e6));
        CHECK(numbers[1].unit == FactCheckUnit::kDuration);
        CHECK(Near(numbers[1].value, 15.0e6));
    }
}

TEST_CASE("A duration passes within the rounding it was written to", "[fact_check]")
{
    const FactCheckExpectation total = Expect(FactCheckKind::kDuration, 1234567.0);
    CHECK(Verdict(total, "Kernels ran for 1.23 ms.") == FactCheckVerdict::kPass);
    CHECK(Verdict(total, "Kernels ran for 1.2 ms.") == FactCheckVerdict::kPass);
    CHECK(Verdict(total, "Kernels ran for 1,234,567 ns.") == FactCheckVerdict::kPass);
    CHECK(Verdict(total, "Kernels ran for 1234.6 us.") == FactCheckVerdict::kPass);
    CHECK(Verdict(total, "Kernels ran for 1.24 ms.") == FactCheckVerdict::kFail);
    CHECK(Verdict(total, "Kernels ran for 1.3 ms.") == FactCheckVerdict::kFail);
    CHECK(Verdict(total, "Kernels ran for about a millisecond.") ==
          FactCheckVerdict::kMissing);
    // A bare figure beside the time does not stand in for it.
    CHECK(Verdict(total, "There were 1234567 of them.") == FactCheckVerdict::kMissing);

    // The tool truncated the average to whole nanoseconds before the model saw it.
    const FactCheckExpectation average = Expect(FactCheckKind::kDuration, 412.9);
    CHECK(Verdict(average, "It averages 412 ns.") == FactCheckVerdict::kPass);
    CHECK(Verdict(average, "It averages 410 ns.") == FactCheckVerdict::kFail);
}

TEST_CASE("A miss by a power of a thousand reads as a unit slip", "[fact_check]")
{
    const FactCheckExpectation total = Expect(FactCheckKind::kDuration, 1234567.0);

    const FactCheckOutcome too_large = CheckFact(total, "Kernels ran for 1.23 s.");
    CHECK(too_large.verdict == FactCheckVerdict::kFail);
    CHECK(too_large.found == "1.23 s");
    CHECK(too_large.note.find("1000x too large") != std::string::npos);

    const FactCheckOutcome too_small = CheckFact(total, "Kernels ran for 1.23 us.");
    CHECK(too_small.verdict == FactCheckVerdict::kFail);
    CHECK(too_small.note.find("1000x too small") != std::string::npos);

    const FactCheckOutcome plain_miss = CheckFact(total, "Kernels ran for 2 ms.");
    CHECK(plain_miss.note.find("unit slip") == std::string::npos);
}

TEST_CASE("A count has to be exact unless written with a magnitude", "[fact_check]")
{
    const FactCheckExpectation calls = Expect(FactCheckKind::kCount, 1234.0);
    CHECK(Verdict(calls, "It ran 1,234 times.") == FactCheckVerdict::kPass);
    CHECK(Verdict(calls, "It ran 1234 times.") == FactCheckVerdict::kPass);
    CHECK(Verdict(calls, "It ran 1,235 times.") == FactCheckVerdict::kFail);
    CHECK(Verdict(calls, "It ran 1.2K times.") == FactCheckVerdict::kPass);
    CHECK(Verdict(calls, "It ran 1.3K times.") == FactCheckVerdict::kFail);
    CHECK(Verdict(calls, "It ran for 1.2 ms in total.") == FactCheckVerdict::kMissing);
}

TEST_CASE("A share allows for the tool's own rounding", "[fact_check]")
{
    const FactCheckExpectation share = Expect(FactCheckKind::kPercent, 45.2789);
    CHECK(Verdict(share, "It holds 45.3% of kernel time.") == FactCheckVerdict::kPass);
    CHECK(Verdict(share, "It holds 45% of kernel time.") == FactCheckVerdict::kPass);
    CHECK(Verdict(share, "It holds 45.30% of kernel time.") == FactCheckVerdict::kPass);
    CHECK(Verdict(share, "It holds 46% of kernel time.") == FactCheckVerdict::kFail);
    CHECK(Verdict(share, "It holds 45.3 of kernel time.") == FactCheckVerdict::kMissing);
}

TEST_CASE("A kernel counts as named in any of its usual short forms", "[fact_check]")
{
    const FactCheckExpectation templated =
        ExpectName("void transpose_kernel<float>(float*, float const*, int, int)");
    CHECK(Verdict(templated, "The busiest is `transpose_kernel`.") ==
          FactCheckVerdict::kPass);
    CHECK(Verdict(templated, "The busiest is transpose_kernel<float>.") ==
          FactCheckVerdict::kPass);
    CHECK(Verdict(templated, "The busiest is TRANSPOSE_KERNEL.") ==
          FactCheckVerdict::kPass);
    CHECK(Verdict(templated, "The busiest is transpose_kernel_v2.") ==
          FactCheckVerdict::kFail);
    CHECK(Verdict(templated, "The busiest is the transpose kernel.") ==
          FactCheckVerdict::kFail);

    CHECK(Verdict(ExpectName("ns::detail::gemm_tile(int)"), "gemm_tile leads.") ==
          FactCheckVerdict::kPass);
    CHECK(Verdict(ExpectName("_Z9transposePfS_ii"), "transpose leads.") ==
          FactCheckVerdict::kPass);

    // rocprofv3 lists kernels by their descriptor symbols.
    CHECK(Verdict(ExpectName("attn_fwd.kd"), "attn_fwd leads.") ==
          FactCheckVerdict::kPass);
    CHECK(Verdict(ExpectName("attn_fwd.kd"), "attn_fwd.kd leads.") ==
          FactCheckVerdict::kPass);
    CHECK(Verdict(ExpectName("ncclDevKernel_Generic(ncclDevKernelArgsStorage<4096ul>) "
                             "[clone .kd]"),
                  "ncclDevKernel_Generic leads.") == FactCheckVerdict::kPass);
    CHECK(Verdict(ExpectName("__amd_rocclr_copyBuffer.kd"),
                  "__amd_rocclr_copyBuffer leads.") == FactCheckVerdict::kPass);
    CHECK(Verdict(ExpectName("attn_fwd.kd"), "attn_bwd leads.") ==
          FactCheckVerdict::kFail);
}

TEST_CASE("Grounding lists the figures nothing the model read vouches for",
          "[fact_check]")
{
    const std::string evidence = "kernel_exec_time_total_ns: 1234567\n"
                                 "  1. transpose_kernel  pct=40.5  calls=42  "
                                 "sum_ns=500000\n";
    const std::string answer =
        "Kernels ran for 1.23 ms. The busiest took 0.5 ms (40.5%) over 42 calls "
        "across 3 queues, and the GPU sat idle for 17.2 ms.";
    const std::vector<FactCheckNumber> ungrounded =
        FindUngroundedNumbers(answer, evidence, {});
    REQUIRE(ungrounded.size() == 1);
    CHECK(ungrounded[0].text == "17.2 ms");

    // A fact the run already holds vouches for a figure as well.
    const FactCheckExpectation span = Expect(FactCheckKind::kDuration, 2.0e9);
    CHECK(FindUngroundedNumbers("The trace spans 2.00 s.", evidence, { span }).empty());
}

TEST_CASE("Expected values read the way a report shows them", "[fact_check]")
{
    CHECK(FormatFactCheckExpectation(Expect(FactCheckKind::kDuration, 1234567.0)) ==
          "1.235 ms (1,234,567 ns)");
    CHECK(FormatFactCheckExpectation(Expect(FactCheckKind::kDuration, 512.0)) ==
          "512 ns");
    CHECK(FormatFactCheckExpectation(Expect(FactCheckKind::kCount, 1234567.0)) ==
          "1,234,567");
    CHECK(FormatFactCheckExpectation(Expect(FactCheckKind::kPercent, 45.2789)) ==
          "45.3%");
    CHECK(FormatFactCheckExpectation(ExpectName("transpose")) == "transpose");
}
