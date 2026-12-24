// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once
#include <cstdint>
#include <deque>
#include <iostream>
#include <string>
#include <string_view>

namespace RocProfVis
{
namespace View
{

template <typename T>
class CircularBuffer
{
public:
    CircularBuffer(size_t capacity)
    : m_max_capacity(capacity)
    {}

    void Clear() { m_buffer.clear(); }

    void Push(const T& item)
    {
        if(m_buffer.size() == m_max_capacity)
        {
            m_buffer.pop_front();  // Remove the oldest item
        }
        m_buffer.push_back(item);
    }

    void Pop()
    {
        if(m_buffer.empty())
        {
            // Do nothing if empty
            return;
        }
        m_buffer.pop_front();
    }

    bool IsFull() const { return m_buffer.size() == m_max_capacity; }

    bool IsEmpty() const { return m_buffer.empty(); }

    // Resize the buffer
    void Resize(size_t new_capacity)
    {
        m_max_capacity = new_capacity;

        // If the new capacity is smaller, remove the oldest items
        while(m_buffer.size() > m_max_capacity)
        {
            m_buffer.pop_front();
        }
    }

    const std::deque<T>& GetContainer() { return m_buffer; }

    // Methods to get iterators
    typename std::deque<T>::iterator begin() { return m_buffer.begin(); }

    typename std::deque<T>::iterator end() { return m_buffer.end(); }

    typename std::deque<T>::const_iterator begin() const { return m_buffer.begin(); }

    typename std::deque<T>::const_iterator end() const { return m_buffer.end(); }

private:
    std::deque<T> m_buffer;
    size_t        m_max_capacity;
};

/**
 * @brief Formats a time point, originally from a double representing nanoseconds (can be
 * negative), into a human-readable [+-]HH:MM:SS.nanoseconds string.
 *
 * @param time_point_ns The time point in nanoseconds, stored as a double.
 * @param condensed If true, omits leading hours or minutes if they are zero.
 * @param round_before_cast If true, std::round will be applied to the absolute value
 *                          before casting to integer nanoseconds. Otherwise, it
 * truncates.
 * @return std::string The formatted duration string. Handles positive, negative, and zero
 * values. Also handles NaN and Inf.
 */
std::string
nanosecond_to_timecode_str(double time_point_ns, bool condensed = true,
                           bool round_before_cast = false);

/**
 * @brief Converts a double representing nanoseconds into a string representation in
 * microseconds.
 *
 * @param time_point_ns The duration in nanoseconds as a double.
 * @param include_units If true, appends the appropriate time unit suffix to the string.
 * @return std::string The formatted duration string in microseconds.
 */
std::string
nanosecond_to_us_str(double time_point_ns, bool include_units = false);

/**
 * @brief Converts a double representing nanoseconds into a string representation in
 * milliseconds.
 *
 * @param time_point_ns The duration in nanoseconds as a double.
 * @param include_units If true, appends the appropriate time unit suffix to the string.
 * @return std::string The formatted duration string in milliseconds.
 */
std::string
nanosecond_to_ms_str(double time_point_ns, bool include_units = false);

/**
 * @brief Converts a double representing nanoseconds into a string representation in
 * seconds.
 *
 * @param time_point_ns The duration in nanoseconds as a double.
 * @param include_units If true, appends the appropriate time unit suffix to the string.
 * @return std::string The formatted duration string in seconds.
 */
std::string
nanosecond_to_s_str(double time_point_ns, bool include_units = false);

/**
 * @brief Converts a double representing nanoseconds into a string representation.
 *
 * @param time_point_ns The duration in nanoseconds as a double.
 * @param include_units If true, appends the appropriate time unit suffix to the string.
 * @return std::string The formatted duration string in nanoseconds.
 */
std::string
nanosecond_to_str(double time_point_ns, bool include_units = false);

enum class TimeFormat
{
    kTimecode,
    kTimecodeCondensed,
    kSeconds,
    kMilliseconds,
    kMicroseconds,
    kNanoseconds
};

/**
 * @brief Converts a double representing nanoseconds into a string representation
 * based on the specified TimeFormat.
 *
 * @param time_point_ns The duration in nanoseconds as a double.
 * @param format The desired TimeFormat for the output string.
 * @param include_units If true, appends the appropriate time unit suffix to the string.
 * @return std::string The formatted duration string.
 */
std::string
nanosecond_to_formatted_str(double time_point_ns, TimeFormat format, bool include_units = false);

/**
 * @brief Converts a string representing nanoseconds into a formatted string representation
 * based on the specified TimeFormat.
 *
 * @param time_str The duration in nanoseconds as a string.
 * @param offset A double offset in nanoseconds to subtract from the parsed value.
 * @param time_format The desired TimeFormat for the output string.
 * @param include_units If true, appends the appropriate time unit suffix to the string.
 * @return std::string The formatted duration string.
 */
std::string 
nanosecond_str_to_formatted_str(const std::string& time_ns_str, double offset_ns,
                                TimeFormat time_format, bool include_units);

std::string
timeformat_sufix(TimeFormat format);

/**
 * @brief Calculates a "nice" grid interval for a timeline.
 *
 * @param viewRange The total duration of the visible timeline range in nanoseconds,
 * specified as a double.
 * @param targetDivisions The desired number of divisions on the screen.
 * @return A "nice" interval in nanoseconds (e.g., 1000, 2000, 5000, 10000...).
 */
double
calculate_nice_interval(double view_range, int target_divisions);

typedef struct FittedGraphAxisInterval
{
    double interval_ns;
    int    interval_count;
} FittedGraphAxisInterval;

/**
 * @brief Calculates an axis interval that is fitted to the axis label width without
 * labels overlap.
 *
 * @param max_ns             Max axis value.
 * @param available_width    Axis width.
 * @param label_width        Width of axis label.
 * @param pad_first_and_last If true, reserves 2 label_width of space for first/last
 * labels.
 * @param min_intervals      Floor number of intervals.
 * @return FittedGraphAxisInterval struct with interval count and size.
 */
FittedGraphAxisInterval
fit_graph_axis_interval(double max_ns, float available_width, float label_width,
                        bool pad_first_and_last, int min_intervals);

typedef struct ViewRangeNS
{
    double start_ns;
    double end_ns;
} ViewRangeNS;

/**
 * @brief Calculates an adaptive view range based on the item start time and duration.
 *        Centers the item in view with an adaptive padding around it.
 *
 * @param item_start_ns The start time of the item in nanoseconds.
 * @param item_duration_ns The duration of the item in nanoseconds.
 * @return A ViewRangeNS struct representing the calculated view range.
 */
ViewRangeNS
calculate_adaptive_view_range(double item_start_ns, double item_duration_ns);

namespace TimeConstants
{
constexpr uint64_t ns_per_us    = 1000;
constexpr uint64_t ns_per_ms    = 1000 * ns_per_us;
constexpr uint64_t ns_per_s     = 1000 * ns_per_ms;
constexpr uint64_t minute_in_s  = 60;
constexpr uint64_t minute_in_ns = minute_in_s * ns_per_s;
}  // namespace TimeConstants

std::string 
get_application_config_path(bool create_dirs);

std::string 
get_application_log_path(bool create_dirs);

/*
 * Default folder for files downloaded from remote hosts: <Downloads>/ROCm-Optiq,
 * where Downloads is the Windows known folder (which follows a moved or
 * redirected Downloads), ~/Downloads on macOS, and XDG_DOWNLOAD_DIR from
 * user-dirs.dirs on Linux (falling back to ~/Downloads). When no Downloads
 * folder can be determined, <config>/remote_cache. The folder is not created.
 */
std::string
get_default_remote_cache_path();

// Map a remote POSIX path to a single filename for the local download cache.
std::string
remote_cache_file_name(const std::string& remote_path);

std::string
compact_number_format(double number);

// Full (non-abbreviated) number with adaptive decimal precision that matches
// compact_number_format, so small values keep the same precision as their
// compact form instead of being truncated.
std::string
full_number_format(double number);

/**
 * @brief Parses a user-entered number that may carry a compact magnitude suffix
 * (K/M/B/G/T/P, where G is an alias for B) and/or a trailing units string. This
 * is the inverse of compact_number_format, tolerant of surrounding whitespace.
 *
 * @param input     The raw user input, e.g. "25.2M bytes", "35K", "50 %".
 * @param units     Units to strip from the end if present (case-insensitive).
 * @param out_value Receives the parsed value on success.
 * @return true if the input parsed to a finite number, false otherwise.
 */
bool
parse_compact_number(std::string_view input, std::string_view units, double& out_value);

/**
 * @brief Whether `text` contains `needle`, ignoring ASCII case.
 * @return true for an empty needle.
 */
bool
contains_ignore_case(const std::string& text, const std::string& needle);

bool 
open_url(const std::string& url);

std::string
get_executable_name(const std::string& fullPath);

std::string
posix_base_name(const std::string& path);

std::string
posix_file_extension(const std::string& path);

std::string
normalize_posix_path(const std::string& path);

bool
is_posix_root_path(const std::string& path);

std::string
posix_parent_path(const std::string& path);

std::string
join_posix_path(const std::string& dir, const std::string& name);

// Formats a byte count with a binary unit, e.g. "512 B" or "19.4 MiB".
std::string
format_byte_size(uint64_t bytes);

/**
 * @brief Detects whether the current process appears to be running in a remote
 *        session where xdg-desktop-portal file dialogs cannot reach the user.
 *
 * Returns true when any of `SSH_CONNECTION`, `SSH_CLIENT`, or `SSH_TTY` is set,
 * or when `DISPLAY` matches the pattern `localhost:N[.S]` with `N >= 10` (the
 * display-number range SSH uses for X11 forwarding; local X servers use :0/:1).
 *
 * The result is cached on first call.
 */
bool
is_remote_display_session();

/**
 * @brief Removes ANSI escape sequences and most C0 control characters from text so it is safe to
 *        show in ImGui (UTF-8) without replacement glyphs. Newline, carriage return, and tab are
 *        preserved.
 */
std::string
strip_ansi_for_display(std::string const& text);

/**
 * @brief True when a time range is one the view can be driven to.
 *
 * Non-finite values have to be rejected explicitly: every comparison against
 * NaN is false, so an `end <= start` guard on its own lets NaN and infinity
 * through into the view transform.
 */
bool
is_usable_time_range(double start_ns, double end_ns);

}  // namespace View
}  // namespace RocProfVis
