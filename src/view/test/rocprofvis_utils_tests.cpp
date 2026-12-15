// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_utils.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace RocProfVis::View;

TEST_CASE("Only Windows escapes device names in the remote cache", "[utils][remote_cache]")
{
    for(const char* name : {"CON", "prn", "aUx", "nuL.db", "NUL .trace.db", "PrN...",
                            "conin$", "ConOut$.rpd", "lPt1.db", "COM9", "com2.db.bak",
                            "COM\xC2\xB9.db", "LPT\xC2\xB2", "com\xC2\xB3.rpd"})
    {
        CAPTURE(name);
        const std::string remote_path = std::string("/profiles/") + name;
#ifdef _WIN32
        CHECK(remote_cache_file_name(remote_path) == std::string("_") + name);
#else
        CHECK(remote_cache_file_name(remote_path) == name);
#endif
    }
}

TEST_CASE("Remote cache names preserve ordinary basenames and cannot be paths",
          "[utils][remote_cache]")
{
    for(const char* name : {"console.db", ".NUL", "NULled.db", "trace.CON", "COM10.db",
                            "COM.db", "LPT2x", "_NUL.db", "trace-\xC2\xB2.rpd"})
    {
        CAPTURE(name);
        CHECK(remote_cache_file_name(std::string("/NUL/") + name) == name);
    }
    CHECK(remote_cache_file_name("/profiles/dir\\capture:1.db") == "dir_capture_1.db");
    CHECK(remote_cache_file_name("/profiles/a\tb.db") == "a_b.db");
    CHECK(remote_cache_file_name("/profiles/.. ") == "trace");
    CHECK(remote_cache_file_name("/profiles/") == "trace");
}

TEST_CASE("Unit formatters print positive values unchanged", "[utils][time_format]")
{
    CHECK(nanosecond_to_str(1234567) == "1234567");
    CHECK(nanosecond_to_us_str(1234567) == "1234.567");
    CHECK(nanosecond_to_ms_str(1234567) == "1.234567");
    CHECK(nanosecond_to_s_str(1234567) == "0.001234567");
}

TEST_CASE("Unit formatters print negative values with a sign", "[utils][time_format]")
{
    CHECK(nanosecond_to_str(-1234567) == "-1234567");
    CHECK(nanosecond_to_us_str(-1234567) == "-1234.567");
    CHECK(nanosecond_to_ms_str(-1234567) == "-1.234567");
    CHECK(nanosecond_to_s_str(-1234567) == "-0.001234567");
    CHECK(nanosecond_to_s_str(-2500000000.0, true) == "-2.500000000 s");
    CHECK(nanosecond_to_formatted_str(-1500, TimeFormat::kMicroseconds) == "-1.500");
}

TEST_CASE("Unit formatters drop the sign when the value truncates to zero",
          "[utils][time_format]")
{
    CHECK(nanosecond_to_str(-0.5) == "0");
    CHECK(nanosecond_to_us_str(-0.0) == "0.000");
    CHECK(nanosecond_to_ms_str(-0.9) == "0.000000");
    CHECK(nanosecond_to_s_str(-0.5) == "0.000000000");
}

TEST_CASE("Unit formatters reject non-finite values", "[utils][time_format]")
{
    CHECK(nanosecond_to_str(std::nan("")) == "NaN");
    CHECK(nanosecond_to_us_str(-INFINITY) == "NaN");
    CHECK(nanosecond_to_ms_str(INFINITY) == "NaN");
    CHECK(nanosecond_to_s_str(std::nan("")) == "NaN");
}
