// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_utils.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#endif

namespace RocProfVis
{
namespace View
{
// Portable, deprecation-safe wrapper around getenv. Returns the value of `name`
// or an empty string if unset. On MSVC, std::getenv is /W4-deprecated as C4996
// in favor of _dupenv_s (which copies into a heap buffer the caller must free);
// on POSIX the std::getenv pointer is used directly. The std::string return
// hides the platform-specific lifetime so call sites stay simple.
std::string
safe_getenv(const char* name)
{
    if(name == nullptr) return {};
#ifdef _WIN32
    char*  buf      = nullptr;
    size_t buf_size = 0;
    if(_dupenv_s(&buf, &buf_size, name) != 0 || buf == nullptr) return {};
    std::unique_ptr<char, decltype(&std::free)> owner(buf, &std::free);
    return std::string(owner.get());
#else
    const char* value = std::getenv(name);
    return value ? std::string(value) : std::string();
#endif
}

// Sanitizing barrier for environment-derived directory paths. Values read from
// environment variables (LOCALAPPDATA/XDG_CONFIG_HOME/HOME) are treated as
// untrusted input that must not flow unchecked into file-open APIs (settings
// ofstream/ifstream, spdlog log fopen, imgui.ini). Normalize the path and reject
// anything that is not an absolute path or that still contains ".." traversal;
// callers fall back to a known-safe location when this returns empty.
static std::filesystem::path
sanitize_base_dir(const std::string& raw)
{
    if(raw.empty()) return {};

    std::filesystem::path normalized = std::filesystem::path(raw).lexically_normal();
    if(!normalized.is_absolute()) return {};

    for(const auto& component : normalized)
    {
        if(component == "..") return {};
    }
    return normalized;
}

// The working directory, or empty if it can't be read (e.g. it was deleted).
static std::filesystem::path
current_path_or_empty()
{
    std::error_code ec;
    std::filesystem::path path = std::filesystem::current_path(ec);
    return ec ? std::filesystem::path() : path;
}

// Magnitude of a finite ns value truncated toward zero, writing "-" to `sign` only
// when the truncated magnitude is non-zero, matching nanosecond_to_timecode_str.
static uint64_t
split_ns_sign(double ns, const char*& sign)
{
    uint64_t magnitude = static_cast<uint64_t>(std::abs(ns));
    sign               = (std::signbit(ns) && magnitude > 0) ? "-" : "";
    return magnitude;
}
}  // namespace View
}  // namespace RocProfVis

std::string
RocProfVis::View::nanosecond_to_str(double time_point_ns, bool include_units) {
    if(!std::isfinite(time_point_ns)) return "NaN";
    const char*        sign    = "";
    uint64_t           ns_uint = split_ns_sign(time_point_ns, sign);
    std::ostringstream oss;
    oss << sign << ns_uint;
    if(include_units)
    {
        oss << " " << timeformat_sufix(TimeFormat::kNanoseconds);
    }
    return oss.str();
}

std::string
RocProfVis::View::nanosecond_to_us_str(double ns, bool include_units)
{
    if(!std::isfinite(ns)) return "NaN";
    const char*        sign    = "";
    uint64_t           ns_uint = split_ns_sign(ns, sign);
    uint64_t           us_uint = ns_uint / TimeConstants::ns_per_us;
    uint64_t           ns_rem  = ns_uint % TimeConstants::ns_per_us;
    std::ostringstream oss;
    oss << sign << us_uint << '.' << std::setw(3) << std::setfill('0') << ns_rem;
    if(include_units)
    {
        oss << " " << timeformat_sufix(TimeFormat::kMicroseconds);
    }
    return oss.str();
}

std::string
RocProfVis::View::nanosecond_to_ms_str(double ns, bool include_units)
{
    if(!std::isfinite(ns)) return "NaN";
    const char*        sign    = "";
    uint64_t           ns_uint = split_ns_sign(ns, sign);
    uint64_t           ms_uint = ns_uint / TimeConstants::ns_per_ms;
    uint64_t           ns_rem  = ns_uint % TimeConstants::ns_per_ms;
    std::ostringstream oss;
    oss << sign << ms_uint << '.' << std::setw(6) << std::setfill('0') << ns_rem;
    if(include_units)
    {
        oss << " " << timeformat_sufix(TimeFormat::kMilliseconds);
    }
    return oss.str();
}

std::string
RocProfVis::View::nanosecond_to_s_str(double ns, bool include_units)
{
    if(!std::isfinite(ns)) return "NaN";
    const char*        sign    = "";
    uint64_t           ns_uint = split_ns_sign(ns, sign);
    uint64_t           s_uint  = ns_uint / TimeConstants::ns_per_s;
    uint64_t           ns_rem  = ns_uint % TimeConstants::ns_per_s;
    std::ostringstream oss;
    oss << sign << s_uint << '.' << std::setw(9) << std::setfill('0') << ns_rem;
    if(include_units)
    { 
        oss << " " << timeformat_sufix(TimeFormat::kSeconds);
    }
    return oss.str();
}

std::string
RocProfVis::View::nanosecond_to_timecode_str(double time_point_ns,
                                             bool   condensed /*= true*/,
                                             bool   round_before_cast /*= false*/)
{
    // Handle non-finite cases first
    if(!std::isfinite(time_point_ns))
    {
        if(std::isnan(time_point_ns)) return "NaN";
        // For Inf, signbit helps distinguish +Inf and -Inf
        if(std::signbit(time_point_ns)) return "-Inf";
        return "+Inf";
    }

    bool is_negative_originally = false;
    if(std::signbit(time_point_ns))
    {
        // Determine if the original negative value is significant enough
        // to remain non-zero after conversion to integer nanoseconds.
        double threshold_for_non_zero_magnitude = round_before_cast ? 0.5 : 1.0;
        if(std::abs(time_point_ns) >= threshold_for_non_zero_magnitude)
        {
            is_negative_originally = true;
        }
        // If std::abs(double_ns_duration) is less than the threshold,
        // its magnitude will become 0 after conversion, so it won't be treated as
        // negative.
    }

    double   abs_val_for_conversion = std::abs(time_point_ns);
    uint64_t ns_duration_magnitude;

    if(round_before_cast)
    {
        ns_duration_magnitude = static_cast<uint64_t>(std::round(abs_val_for_conversion));
    }
    else
    {
        ns_duration_magnitude =
            static_cast<uint64_t>(abs_val_for_conversion);  // Truncates towards zero
    }

    // If the magnitude is zero (after potential rounding/truncation),
    // it's always displayed as positive zero, regardless of original sign.
    if(ns_duration_magnitude == 0)
    {
        if(condensed)
            return "0.000000000";
        else
            return "00:00.000000000";
    }

    std::string sign_prefix = "";
    if(is_negative_originally)
    {
        sign_prefix = "-";
    }

    uint32_t nanoseconds_part =
        static_cast<uint32_t>(ns_duration_magnitude % TimeConstants::ns_per_s);
    uint64_t total_seconds   = ns_duration_magnitude / TimeConstants::ns_per_s;
    uint8_t  display_seconds = static_cast<uint8_t>(total_seconds % TimeConstants::minute_in_s);
    uint64_t total_minutes   = total_seconds / TimeConstants::minute_in_s;
    uint8_t  display_minutes = static_cast<uint8_t>(total_minutes % TimeConstants::minute_in_s);
    uint64_t display_hours   = total_minutes / TimeConstants::minute_in_s;

    std::ostringstream oss;
    oss << sign_prefix;
    // Do not display hours if they are zero
    if(!condensed || display_hours > 0)
    {
        oss << std::setw(2) << std::setfill('0') << display_hours << ":";
    }
    // Display minutes only if hours are displayed or minutes are non-zero
    if(!condensed || display_hours > 0 || display_minutes > 0)
    {
        oss << std::setw(2) << std::setfill('0') << static_cast<int>(display_minutes)
            << ":";
    }
    oss << std::setw(2) << std::setfill('0') << static_cast<int>(display_seconds) << "."
        << std::setw(9) << std::setfill('0') << nanoseconds_part;

    return oss.str();
}

std::string
RocProfVis::View::nanosecond_to_formatted_str(double time_point_ns, TimeFormat format, bool include_units)
{
    switch(format)
    {
        case TimeFormat::kTimecode:
            return RocProfVis::View::nanosecond_to_timecode_str(time_point_ns, false);
        case TimeFormat::kTimecodeCondensed:
            return RocProfVis::View::nanosecond_to_timecode_str(time_point_ns, true);
        case TimeFormat::kSeconds:
            return RocProfVis::View::nanosecond_to_s_str(time_point_ns, include_units);
        case TimeFormat::kMilliseconds:
            return RocProfVis::View::nanosecond_to_ms_str(time_point_ns, include_units);
        case TimeFormat::kMicroseconds:
            return RocProfVis::View::nanosecond_to_us_str(time_point_ns, include_units);
        case TimeFormat::kNanoseconds:
        default: return RocProfVis::View::nanosecond_to_str(time_point_ns, include_units);
    }
}

std::string
RocProfVis::View::nanosecond_str_to_formatted_str(const std::string& time_str, double offset_ns,
                                TimeFormat time_format, bool include_units)
{
    if(time_str.empty())
    {
        return time_str;
    }

    // convert string to double
    double time_ns = 0;
    try
    {
        time_ns = std::stod(time_str);
    } catch(const std::exception&)
    {
        return time_str;
    }

    return nanosecond_to_formatted_str(time_ns - offset_ns, time_format, include_units);
}

std::string
RocProfVis::View::timeformat_sufix(TimeFormat format)
{
    switch(format)
    {
        case TimeFormat::kTimecode:
        case TimeFormat::kTimecodeCondensed:
            return "timecode";
        case TimeFormat::kSeconds:
            return "s";
        case TimeFormat::kMilliseconds:
            return "ms";
        case TimeFormat::kMicroseconds:
            return "us";
        case TimeFormat::kNanoseconds:
        default: 
            return "ns";
    }
}

double 
RocProfVis::View::calculate_nice_interval(double view_range, int target_divisions) 
{
    if(view_range <= 0.0 || target_divisions <= 0)
    {
        return 1.0;  // Avoid division by zero or log of non-positive
    }

    //Calculate the ideal, but possibly "ugly" interval
    double ideal_interval = view_range / target_divisions;

    //Calculate the order of magnitude, which is a power of 10
    double exponent = std::floor(std::log10(ideal_interval));
    double scale = std::pow(10.0, exponent);

    //Normalize the ideal interval to find a "nice" multiplier (1, 2, 5)
    double normalized_interval = ideal_interval / scale;
    
    double nice_multiplier;
    if(normalized_interval < 1.5)
    {
        nice_multiplier = 1;
    }
    else if(normalized_interval < 3.0)
    {
        nice_multiplier = 2;
    }
    else if(normalized_interval < 4.5)
    {
        nice_multiplier = 4;
    }
    else if(normalized_interval < 7.0)
    {
        nice_multiplier = 5;
    }
    else
    {
        nice_multiplier = 10;
    }

    return nice_multiplier * scale;
}

RocProfVis::View::FittedGraphAxisInterval
RocProfVis::View::fit_graph_axis_interval(double max_ns, float available_width,
                                               float label_width, bool pad_first_and_last,
                                               int min_intervals)
{
    // calculate the number of intervals based on available width and label width
    // reserve space for first and last label if requested
    int interval_count =
        label_width > 0
            ? (static_cast<int>((pad_first_and_last ? available_width - label_width * 2.0f
                                                    : available_width) /
                                label_width))
            : 0;
    if(interval_count < 1) interval_count = 1;

    double pixels_per_ns = available_width / max_ns;
    double interval_ns   = calculate_nice_interval(max_ns, interval_count);
    double step_size_px  = interval_ns * pixels_per_ns;

    int pad_amount = 2; // +2 for the first and last label

    // If the step size is smaller than the label size, try to adjust the interval
    // count
    while(step_size_px < label_width)
    {
        interval_count--;
        interval_ns  = calculate_nice_interval(max_ns, interval_count);
        step_size_px = interval_ns * pixels_per_ns;
        // If the interval count is too small break out
        if(interval_count <= min_intervals)
        {
            break;
        }
    }
    return { interval_ns, interval_count + pad_amount };
}

RocProfVis::View::ViewRangeNS
RocProfVis::View::calculate_adaptive_view_range(double item_start_ns,
                                                double item_duration_ns)
{
    // Compute a smooth, monotonic view span around the item using a
    // linear blend between two padding regimes (short vs long items).
    // span = duration * (1 + 2*pad) with pad blended between pad_short and pad_long.

    // 100 microseconds minimum view span
    const double min_visible_span_ns = 100.0 * TimeConstants::ns_per_us;
    const double T1 = 10.0 * TimeConstants::ns_per_us;  // 10 microseconds (ns)
    const double T2 = 5.0 * TimeConstants::ns_per_ms;   // 5 milliseconds (ns)

    const double pad_short = 9.0;  // generous padding for tiny items
    const double pad_long  = 1.0;  // modest padding for large items

    double d   = std::max(item_duration_ns, 1.0);  // guard against zero
    double pad = pad_short;
    if(d >= T2)
        pad = pad_long;
    else if(d > T1)
        pad = pad_short + (pad_long - pad_short) * ((d - T1) / (T2 - T1));

    double span = d * (1.0 + 2.0 * pad);
    if(span < min_visible_span_ns) span = min_visible_span_ns;

    double center               = item_start_ns + d * 0.5;
    double viewable_range_start = center - span * 0.5;
    double viewable_range_end   = center + span * 0.5;

    return { viewable_range_start, viewable_range_end };
}

std::string
RocProfVis::View::get_application_config_path(bool create_dirs)
{
#ifdef _WIN32
    const char*           app_config_dir_name = "AMD\\ROCm-Optiq";
    std::filesystem::path base                = sanitize_base_dir(safe_getenv("LOCALAPPDATA"));
    std::filesystem::path config_dir =
        !base.empty() ? base : current_path_or_empty();
#elif defined(__APPLE__)
    const char*           app_config_dir_name = "ROCm-Optiq";
    std::filesystem::path home                = sanitize_base_dir(safe_getenv("HOME"));
    std::filesystem::path config_dir =
        !home.empty() ? (home / "Library" / "Application Support")
                       : current_path_or_empty();
#else
    const char*           app_config_dir_name = "rocm-optiq";
    std::filesystem::path config_dir          = sanitize_base_dir(safe_getenv("XDG_CONFIG_HOME"));
    if(config_dir.empty())
    {
        std::filesystem::path home = sanitize_base_dir(safe_getenv("HOME"));
        config_dir = !home.empty() ? (home / ".config") : current_path_or_empty();
    }
#endif
    config_dir /= app_config_dir_name;
    config_dir = config_dir.lexically_normal();
    if(create_dirs)
    {
        // A folder that can't be created must not stop the app from starting;
        // it runs without saved settings or a log file instead.
        std::error_code ec;
        std::filesystem::create_directories(config_dir, ec);
    }

    return config_dir.string();
}

std::string
RocProfVis::View::get_default_remote_cache_path()
{
    // The user's Downloads folder; stays empty when it cannot be determined.
    std::filesystem::path downloads;
#ifdef _WIN32
    PWSTR wide_path = nullptr;
    if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, KF_FLAG_DEFAULT, nullptr,
                                      &wide_path)))
    {
        downloads = std::filesystem::path(wide_path).lexically_normal();
    }
    CoTaskMemFree(wide_path);
#else
    std::filesystem::path home = sanitize_base_dir(safe_getenv("HOME"));
    if(!home.empty())
    {
        downloads = home / "Downloads";
#    ifndef __APPLE__
        // XDG user-dirs names the folder, translated on localized desktops, as
        // XDG_DOWNLOAD_DIR="$HOME/..." or an absolute path.
        std::filesystem::path config_dir = sanitize_base_dir(safe_getenv("XDG_CONFIG_HOME"));
        std::ifstream file((config_dir.empty() ? home / ".config" : config_dir) /
                           "user-dirs.dirs");
        if(file.is_open())
        {
            const std::string key = "XDG_DOWNLOAD_DIR=";
            std::string       line;
            while(std::getline(file, line))
            {
                if(line.rfind(key, 0) == 0)
                {
                    std::string value = line.substr(key.size());
                    if(value.size() >= 2 && value.front() == '"' && value.back() == '"')
                    {
                        value = value.substr(1, value.size() - 2);
                    }
                    if(value.rfind("$HOME", 0) == 0)
                    {
                        value = home.string() + value.substr(5);
                    }
                    std::filesystem::path configured = sanitize_base_dir(value);
                    if(!configured.empty())
                    {
                        downloads = configured;
                    }
                }
            }
        }
#    endif
    }
#endif
    return (downloads.empty()
                ? std::filesystem::path(get_application_config_path(false)) / "remote_cache"
                : downloads / "ROCm-Optiq")
        .lexically_normal()
        .string();
}

std::string
RocProfVis::View::get_application_log_path(bool create_dirs)
{
#ifdef __APPLE__
    std::filesystem::path home = sanitize_base_dir(safe_getenv("HOME"));
    std::filesystem::path log_dir =
        !home.empty() ? (home / "Library" / "Logs") : current_path_or_empty();
    log_dir /= "ROCm-Optiq";
    log_dir = log_dir.lexically_normal();
    if(create_dirs)
    {
        std::error_code ec;
        std::filesystem::create_directories(log_dir, ec);
    }

    return log_dir.string();
#else
    return get_application_config_path(create_dirs);
#endif
}

// Number of decimal places to show for a value of the given magnitude. Fewer
// decimals for larger numbers keeps things readable while preserving precision
// for small values.
static int
adaptive_decimal_places(double magnitude)
{
    return magnitude >= 100.0 ? 0 : (magnitude >= 10.0 ? 1 : 2);
}

std::string
RocProfVis::View::compact_number_format(double number)
{
    if(!std::isfinite(number))
    {
        if(std::isnan(number)) return "NaN";
        return std::signbit(number) ? "-Inf" : "+Inf";
    }

    bool   negative = std::signbit(number);
    double value    = std::fabs(number);

    const char* suffixes[] = { "", "K", "M", "B", "T", "P", "E" };
    uint32_t    magnitude  = 0;
    constexpr size_t max_suffix = std::size(suffixes) - 1;

    while(std::fabs(number) >= 1000.0 && magnitude < std::size(suffixes) - 1)
    {
        number /= 1000.0;
        ++magnitude;
    }

    std::ostringstream output;
    if(magnitude == max_suffix && value >= 1000.0)
    {
        int    exp  = static_cast<int>(std::floor(std::log10(value)));
        double base = value / std::pow(10.0, exp);
        output << (negative ? "-" : "") << std::fixed << std::setprecision(0) << base
               << "e" << (exp >= 0 ? "+" : "") << exp;
        return output.str();
    }

    output << std::fixed << std::setprecision(adaptive_decimal_places(number)) << number
           << suffixes[magnitude];
    return output.str();
}

std::string
RocProfVis::View::full_number_format(double number)
{
    if(!std::isfinite(number))
    {
        if(std::isnan(number)) return "NaN";
        return std::signbit(number) ? "-Inf" : "+Inf";
    }

    std::ostringstream output;
    output << std::fixed << std::setprecision(adaptive_decimal_places(std::fabs(number)))
           << number;
    return output.str();
}

bool
RocProfVis::View::parse_compact_number(std::string_view input, std::string_view units,
                                       double& out_value)
{
    auto trim = [](std::string_view s) -> std::string_view {
        const size_t begin = s.find_first_not_of(" \t\r\n");
        if(begin == std::string_view::npos) return {};
        return s.substr(begin, s.find_last_not_of(" \t\r\n") - begin + 1);
    };

    std::string_view sv = trim(input);

    if(!units.empty() && sv.size() >= units.size())
    {
        std::string_view tail  = sv.substr(sv.size() - units.size());
        bool             match = true;
        for(size_t i = 0; i < units.size() && match; ++i)
        {
            match = std::tolower(static_cast<unsigned char>(tail[i])) ==
                    std::tolower(static_cast<unsigned char>(units[i]));
        }
        if(match)
        {
            sv = trim(sv.substr(0, sv.size() - units.size()));
        }
    }

    double multiplier = 1.0;
    if(!sv.empty())
    {
        switch(std::toupper(static_cast<unsigned char>(sv.back())))
        {
        case 'K': multiplier = 1e3; break;
        case 'M': multiplier = 1e6; break;
        case 'B':
        case 'G': multiplier = 1e9; break;
        case 'T': multiplier = 1e12; break;
        case 'P': multiplier = 1e15; break;
        default: break;
        }
        if(multiplier != 1.0)
        {
            sv = trim(sv.substr(0, sv.size() - 1));
        }
    }

    if(sv.empty())
    {
        return false;
    }

    double result = 0.0;
    bool   parsed = false;
#if defined(__APPLE__)
    // macOS doesn't support from_chars for floating point yet, use strtod.
    char*       end_ptr = nullptr;
    std::string null_terminated(sv);
    result = std::strtod(null_terminated.c_str(), &end_ptr);
    parsed = (end_ptr == null_terminated.c_str() + null_terminated.size());
#else
    const char* last = sv.data() + sv.size();
    auto [ptr, ec]   = std::from_chars(sv.data(), last, result, std::chars_format::general);
    parsed           = (ec == std::errc{} && ptr == last);
#endif

    result *= multiplier;
    if(parsed && std::isfinite(result))
    {
        out_value = result;
        return true;
    }
    return false;
}

#ifndef _WIN32
// Single-quotes an argument for /bin/sh. URLs can come from model output, and
// unquoted, a $(...) or ; in one would run as part of the command.
static std::string
quote_for_shell(const std::string& text)
{
    std::string quoted = "'";
    for(const char c : text)
    {
        if(c == '\'')
        {
            quoted += "'\\''";
        }
        else
        {
            quoted += c;
        }
    }
    quoted += "'";
    return quoted;
}
#endif

bool RocProfVis::View::open_url(const std::string& url)
{
    if (url.empty()) {
        return false;
    }

#ifdef _WIN32
    HINSTANCE result = ShellExecuteA(NULL, "open", url.c_str(), NULL, NULL, SW_SHOWNORMAL);
    if ((uintptr_t)result <= 32) {
        return false;
    }
    return true;
#elif defined(__APPLE__)
    std::string command = "open " + quote_for_shell(url);
    int status = system(command.c_str());
    return status == 0;
#else
    std::string command = "xdg-open " + quote_for_shell(url);
    int status = system(command.c_str());
    return status == 0;
#endif
}

std::string
RocProfVis::View::get_executable_name(const std::string& fullPath)
{
    const auto pos = fullPath.find_last_of("/\\");
    return (pos == std::string::npos)
        ? fullPath
        : fullPath.substr(pos + 1);
}

std::string
RocProfVis::View::posix_base_name(const std::string& path)
{
    std::string::size_type pos = path.find_last_of('/');
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

#ifdef _WIN32
// Win32 matches device names before the first dot, ignoring case and trailing spaces.
static bool
is_windows_device_name(const std::string& name)
{
    std::string stem = name.substr(0, name.find('.'));
    stem.erase(stem.find_last_not_of(' ') + 1);
    for(char& c : stem)
    {
        if(c >= 'a' && c <= 'z')
        {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }

    if(stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
       stem == "CONIN$" || stem == "CONOUT$")
    {
        return true;
    }

    constexpr size_t PORT_PREFIX_LENGTH = std::string_view("COM").size();
    if(stem.compare(0, PORT_PREFIX_LENGTH, "COM") != 0 &&
       stem.compare(0, PORT_PREFIX_LENGTH, "LPT") != 0)
    {
        return false;
    }
    const std::string_view digit = std::string_view(stem).substr(PORT_PREFIX_LENGTH);
    if(digit.size() == 1 && digit.front() >= '1' && digit.front() <= '9')
    {
        return true;
    }

    // Superscript 1, 2 and 3 are also DOS port digits. Check UTF-8 remote names
    // and the local ANSI decoding used by the download's narrow file-open API.
    if(digit == "\xC2\xB9" || digit == "\xC2\xB2" || digit == "\xC2\xB3")
    {
        return true;
    }
    wchar_t native_digit = 0;
    constexpr size_t MAX_MULTIBYTE_CHAR = 4;
    return !digit.empty() && digit.size() <= MAX_MULTIBYTE_CHAR &&
           MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, digit.data(),
                               static_cast<int>(digit.size()), &native_digit, 1) == 1 &&
           (native_digit == L'\u00b9' || native_digit == L'\u00b2' || native_digit == L'\u00b3');
}
#endif

std::string
RocProfVis::View::remote_cache_file_name(const std::string& remote_path)
{
    std::string name = posix_base_name(remote_path);
    constexpr unsigned char ASCII_SPACE  = 0x20;
    constexpr unsigned char ASCII_DELETE = 0x7f;
    for(char& c : name)
    {
        const unsigned char byte = static_cast<unsigned char>(c);
        if(byte < ASCII_SPACE || byte == ASCII_DELETE || std::strchr("\\/:*?\"<>|", c) != nullptr)
        {
            c = '_';
        }
    }
    if(name.find_first_not_of(". ") == std::string::npos)
    {
        return "trace";
    }
#ifdef _WIN32
    if(is_windows_device_name(name))
    {
        name.insert(name.begin(), '_');
    }
#endif
    return name;
}

std::string
RocProfVis::View::posix_file_extension(const std::string& path)
{
    std::string name = posix_base_name(path);
    std::string::size_type pos = name.find_last_of('.');
    if(pos == std::string::npos || pos == 0)
    {
        return std::string();
    }
    return name.substr(pos + 1);
}

std::string
RocProfVis::View::normalize_posix_path(const std::string& path)
{
    if(path.empty())
    {
        return ".";
    }

    bool absolute = (path[0] == '/');
    std::vector<std::string> parts;

    std::string::size_type start = 0;
    while(start <= path.size())
    {
        std::string::size_type slash = path.find('/', start);
        std::string segment = (slash == std::string::npos) ? path.substr(start)
                                                           : path.substr(start, slash - start);
        if(!segment.empty() && segment != ".")
        {
            if(segment == "..")
            {
                if(!parts.empty() && parts.back() != "..")
                {
                    parts.pop_back();
                }
                else if(!absolute)
                {
                    parts.push_back("..");
                }
            }
            else
            {
                parts.push_back(segment);
            }
        }
        if(slash == std::string::npos)
        {
            break;
        }
        start = slash + 1;
    }

    std::string result = absolute ? "/" : "";
    for(size_t i = 0; i < parts.size(); i++)
    {
        result += parts[i];
        if(i + 1 < parts.size())
        {
            result += "/";
        }
    }
    if(result.empty())
    {
        result = absolute ? "/" : ".";
    }
    return result;
}

bool
RocProfVis::View::is_posix_root_path(const std::string& path)
{
    std::string normalized = normalize_posix_path(path);
    return normalized == "/" || normalized == ".";
}

std::string
RocProfVis::View::posix_parent_path(const std::string& path)
{
    std::string normalized = normalize_posix_path(path);
    if(is_posix_root_path(normalized))
    {
        return normalized;
    }

    std::string::size_type pos = normalized.find_last_of('/');
    if(pos == std::string::npos)
    {
        return ".";
    }
    if(pos == 0)
    {
        return "/";
    }
    return normalized.substr(0, pos);
}

std::string
RocProfVis::View::join_posix_path(const std::string& dir, const std::string& name)
{
    if(name == "..")
    {
        return posix_parent_path(dir);
    }
    if(!name.empty() && name[0] == '/')
    {
        return normalize_posix_path(name);
    }

    std::string joined = dir;
    if(joined.empty())
    {
        joined = name;
    }
    else if(joined.back() == '/')
    {
        joined += name;
    }
    else
    {
        joined += "/" + name;
    }
    return normalize_posix_path(joined);
}

std::string
RocProfVis::View::format_byte_size(uint64_t bytes)
{
    constexpr const char* UNITS[]    = { "B", "KiB", "MiB", "GiB", "TiB" };
    constexpr int         LAST_UNIT  = 4;
    constexpr double      UNIT_RATIO = 1024.0;

    double size = static_cast<double>(bytes);
    int    unit = 0;
    while(size >= UNIT_RATIO && unit < LAST_UNIT)
    {
        size /= UNIT_RATIO;
        unit++;
    }

    char buf[32];
    if(unit == 0)
    {
        std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
    }
    else
    {
        std::snprintf(buf, sizeof(buf), "%.1f %s", size, UNITS[unit]);
    }
    return std::string(buf);
}

namespace
{
// Returns true if DISPLAY looks like an SSH X11-forwarded display, e.g.
// "localhost:10.0". SSH always uses the "localhost:" prefix and allocates
// display numbers starting at 10 by default (X11DisplayOffset in sshd_config).
bool
display_looks_forwarded()
{
    const std::string disp = RocProfVis::View::safe_getenv("DISPLAY");
    if(disp.empty())
    {
        return false;
    }
    constexpr const char* kPrefix   = "localhost:";
    constexpr size_t      kPrefixSz = 10;
    if(disp.compare(0, kPrefixSz, kPrefix) != 0)
    {
        return false;
    }
    const char* num_begin = disp.c_str() + kPrefixSz;
    if(!std::isdigit(static_cast<unsigned char>(*num_begin)))
    {
        return false;
    }
    char*    end  = nullptr;
    long     port = std::strtol(num_begin, &end, 10);
    return end != num_begin && port >= 10;
}
}  // namespace

bool
RocProfVis::View::is_remote_display_session()
{
    static const bool s_cached = []() {
        const bool ssh_connection = !safe_getenv("SSH_CONNECTION").empty();
        const bool ssh_client     = !safe_getenv("SSH_CLIENT").empty();
        const bool ssh_tty        = !safe_getenv("SSH_TTY").empty();
        const bool forwarded      = display_looks_forwarded();
        return ssh_connection || ssh_client || ssh_tty || forwarded;
    }();
    return s_cached;
}

std::string
RocProfVis::View::strip_ansi_for_display(std::string const& text)
{
    std::string out;
    out.reserve(text.size());
    size_t i = 0;
    while (i < text.size())
    {
        unsigned char const c = static_cast<unsigned char>(text[i]);
        if (c == 0x1BU)
        {
            if (i + 1 < text.size() && text[i + 1] == '[')
            {
                i += 2;
                while (i < text.size())
                {
                    unsigned char const ch = static_cast<unsigned char>(text[i]);
                    ++i;
                    if (ch >= 0x40U && ch <= 0x7EU)
                    {
                        break;
                    }
                }
                continue;
            }
            if (i + 1 < text.size() && text[i + 1] == ']')
            {
                i += 2;
                while (i < text.size())
                {
                    if (text[i] == '\a')
                    {
                        ++i;
                        break;
                    }
                    if (text[i] == '\x1b' && i + 1 < text.size() && text[i + 1] == '\\')
                    {
                        i += 2;
                        break;
                    }
                    ++i;
                }
                continue;
            }
            if (i + 1 < text.size())
            {
                i += 2;
                continue;
            }
            ++i;
            continue;
        }
        if (c < 0x20U && c != '\n' && c != '\r' && c != '\t')
        {
            ++i;
            continue;
        }
        out.push_back(static_cast<char>(c));
        ++i;
    }
    return out;
}

bool
RocProfVis::View::is_usable_time_range(double start_ns, double end_ns)
{
    return std::isfinite(start_ns) && std::isfinite(end_ns) && end_ns > start_ns;
}

bool
RocProfVis::View::contains_ignore_case(const std::string& text, const std::string& needle)
{
    if(needle.empty())
    {
        return true;
    }
    std::string::const_iterator it =
        std::search(text.begin(), text.end(), needle.begin(), needle.end(),
                    [](char a, char b) {
                        return std::tolower(static_cast<unsigned char>(a)) ==
                               std::tolower(static_cast<unsigned char>(b));
                    });
    return it != text.end();
}
