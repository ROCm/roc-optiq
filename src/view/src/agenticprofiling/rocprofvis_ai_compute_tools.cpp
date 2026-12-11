// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// The tools that read a compute workload, and the formatters that turn what
// they read into text. Nothing here touches TraceDataModel: a compute trace has
// one, but it is empty, so reading it would answer confidently that the trace
// has no tracks and no events.
//
// Five of the eight answer from memory. A compute trace loads its whole
// workload/kernel/metric-catalogue/roofline tree up front, so kernel names,
// dispatch statistics, units and descriptions cost nothing to read and need no
// request id. kernel_triage and get_metrics query through the assistant's own
// client id - FetchMetrics keys both the request slot and the ComputeDataModel
// store off that, which is what lets the assistant read a metric table while
// the user is looking at one. kernel_pc_samples reads PC samples through the
// ISA View's slots instead, and never while the view has one of its own in
// flight.
//
// With ROCPROFVIS_ENABLE_AGENTIC_COMPUTE off, all of this compiles to the stubs
// at the end of the file: the handler table is empty, and the dispatcher turns
// a compute tab away before it would search it.
#include "rocprofvis_ai_tools_internal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "json.h"

#include "compute/isa/rocprofvis_compute_isa_data.h"
#include "model/compute/rocprofvis_compute_data_model.h"
#include "rocprofvis_core_string_utils.h"
#include "rocprofvis_data_provider.h"
#include "rocprofvis_json_utils.h"
#include "rocprofvis_requests.h"

namespace RocProfVis
{
namespace View
{

#ifdef ROCPROFVIS_ENABLE_AGENTIC_COMPUTE

namespace
{

constexpr size_t ASSISTANT_COMPUTE_MAX_RESULT_CHARS = 20000;
constexpr size_t ASSISTANT_COMPUTE_TOP_KERNELS      = 10;
constexpr size_t ASSISTANT_COMPUTE_MAX_KERNELS      = 200;
// Room kept back for one more kernel row plus the paging footer and the
// shortened-names note, so a long listing ends on a whole row.
constexpr size_t ASSISTANT_COMPUTE_KERNEL_ROW_RESERVE = 1024;
// Catalogue rows one list_metrics call may name. Low on purpose: a search that
// matches more than this is too broad to be useful, and the model is better
// served by being told to narrow it than by a page of near-misses.
constexpr size_t ASSISTANT_COMPUTE_MAX_METRIC_ROWS = 60;
// Longest metric selector list one get_metrics call may carry. A category on
// its own can expand to hundreds of entries, so the cap is on selectors rather
// than on what they resolve to.
constexpr size_t ASSISTANT_COMPUTE_MAX_SELECTORS = 16;
// A metric id is category.table.entry; a shorter one selects everything under
// it.
constexpr size_t ASSISTANT_METRIC_ID_PARTS = 3;
// Past this a metric value prints in exponent form: its digits stop meaning
// anything to the reader long before they stop fitting the buffer.
constexpr double ASSISTANT_METRIC_MAX_FIXED = 1e15;
// Longest kernel name printed whole anywhere but kernel_summary. Templated
// kernels demangle to thousands of characters, which would fill a listing
// before its statistics and be re-sent with every later round. The head says
// what the kernel is and the tail tells its instantiations apart.
constexpr size_t      ASSISTANT_KERNEL_NAME_CHARS      = 200;
constexpr size_t      ASSISTANT_KERNEL_NAME_TAIL_CHARS = 60;
constexpr const char* ASSISTANT_KERNEL_NAME_GAP        = " ... ";

// Instructions one kernel_pc_samples call lists, most-sampled first.
constexpr size_t ASSISTANT_PC_DEFAULT_INSTRUCTIONS = 10;
constexpr size_t ASSISTANT_PC_MAX_INSTRUCTIONS     = 30;
// Source files whose line tables one call reads to put line numbers on the
// instructions it lists. Each is a read of its own, and hot instructions rarely
// span more than the kernel's file and a header or two.
constexpr size_t ASSISTANT_PC_MAX_SOURCE_FILES = 4;
// Reasons listed against one instruction, most common first.
constexpr size_t ASSISTANT_PC_REASONS_PER_INSTRUCTION = 3;
// Longest source line quoted beside an instruction.
constexpr size_t ASSISTANT_PC_MAX_CODE_CHARS = 100;
// Marks the assistant's PC-sampling reads for the ISA View, which drops any
// completion whose generation is not its own. The view counts its generations
// up from zero, one per kernel selection, so it never reaches this one.
constexpr uint32_t    ASSISTANT_PC_SAMPLING_GENERATION = UINT32_MAX;
constexpr const char* ASSISTANT_NO_PC_SAMPLES =
    "No PC sampling data was found for that kernel. rocprof-compute records PC "
    "samples in a capture of their own, apart from the hardware counters, so a "
    "trace usually carries one or the other.";
constexpr const char* ASSISTANT_PC_SAMPLES_UNSUPPORTED =
    "This trace has no PC samples to read: it was written with a compute schema "
    "older than 2.2, and Optiq reads PC samples only from 2.2 on. That is the "
    "trace, not a failed read, so do not retry it.";

/*
 * The tables a first look at any kernel needs, by name rather than by id.
 *
 * Between them they carry the launch geometry, the register and scratch
 * allocation, the speed-of-light summary, the arithmetic split by precision,
 * the instruction mix, and the two efficiency rates - coalescing and LDS bank
 * conflicts - that name a memory problem instead of merely reporting that
 * memory was slow. That is the standard triage set for this profiler, not a
 * guess at what one workload will need.
 *
 * Matched against the catalogue's own table names because the dotted ids move
 * with the accelerator and the profiling mode, while these names do not. A
 * table this trace did not record contributes no selector, and kernel_triage
 * names it in its reply.
 */
constexpr const char* ASSISTANT_TRIAGE_TABLE_NAMES[] = {
    "System Speed-of-Light",           "Wavefront Launch Stats",
    "Wavefront Runtime Stats",         "Roofline Performance Rates",
    "Overall Instruction Mix",         "VALU Arithmetic Instruction Mix",
    "VMEM Instruction Mix",            "vL1D Speed-of-Light",
    "LDS Speed-of-Light",
    // These three name a defect outright rather than describing a symptom:
    // which resource capped residency, a reduction serialised on one LDS
    // address, and scalar access that should have been vectorised.
    "Workgroup Manager - Resource Allocation",
    "LDS Statistics",
    "Vector L1 data-return path or Texture Data (TD)",
};

// Display names for the roofline enums, kept in step with the ones the Roofline
// widget draws so the model and the user name the same line.
constexpr const char* ASSISTANT_CEILING_COMPUTE_NAMES[] = {
    "MFMA FP4",  "MFMA FP6",  "MFMA FP8",  "VALU I8",   "MFMA I8",
    "VALU FP16", "MFMA FP16", "MFMA BF16", "VALU FP32", "MFMA FP32",
    "VALU I32",  "VALU FP64", "MFMA FP64", "VALU I64",
};
constexpr const char* ASSISTANT_CEILING_BANDWIDTH_NAMES[] = { "HBM", "L2", "L1",
                                                               "LDS", "L0" };
static_assert(sizeof(ASSISTANT_CEILING_COMPUTE_NAMES) /
                      sizeof(ASSISTANT_CEILING_COMPUTE_NAMES[0]) ==
                  __KRPVControllerRooflineCeilingComputeTypeLast,
              "One display name per roofline compute ceiling.");
static_assert(sizeof(ASSISTANT_CEILING_BANDWIDTH_NAMES) /
                      sizeof(ASSISTANT_CEILING_BANDWIDTH_NAMES[0]) ==
                  __KRPVControllerRooflineCeilingBandwidthTypeLast,
              "One display name per roofline bandwidth ceiling.");

const char*
CeilingComputeName(rocprofvis_controller_roofline_ceiling_compute_type_t type)
{
    const size_t index = static_cast<size_t>(type);
    if(index >= sizeof(ASSISTANT_CEILING_COMPUTE_NAMES) /
                    sizeof(ASSISTANT_CEILING_COMPUTE_NAMES[0]))
    {
        return "unknown";
    }
    return ASSISTANT_CEILING_COMPUTE_NAMES[index];
}

const char*
CeilingBandwidthName(rocprofvis_controller_roofline_ceiling_bandwidth_type_t type)
{
    const size_t index = static_cast<size_t>(type);
    if(index >= sizeof(ASSISTANT_CEILING_BANDWIDTH_NAMES) /
                    sizeof(ASSISTANT_CEILING_BANDWIDTH_NAMES[0]))
    {
        return "unknown";
    }
    return ASSISTANT_CEILING_BANDWIDTH_NAMES[index];
}

const char*
IntensityName(rocprofvis_controller_roofline_kernel_intensity_type_t type)
{
    switch(type)
    {
        case kRPVControllerRooflineKernelIntensityTypeHBM: return "HBM";
        case kRPVControllerRooflineKernelIntensityTypeL2: return "L2";
        case kRPVControllerRooflineKernelIntensityTypeL1: return "L1";
        case kRPVControllerRooflineKernelIntensityTypeLDS: return "LDS";
        case kRPVControllerRooflineKernelIntensityTypeL0: return "L0";
    }
    return "unknown";
}

std::string
TrimComputeResult(std::string text)
{
    return TrimAssistantText(std::move(text), ASSISTANT_COMPUTE_MAX_RESULT_CHARS,
                             "\n... truncated. Narrow the request and ask again ...\n");
}

// Prints a metric value at a fixed precision rather than through the UI's unit
// formatter: these carry their own units from the catalogue, and a counter, a
// percentage and a GB/s figure must not all be reformatted as a time.
//
// A whole number prints in full, because launch geometry and allocation sizes
// get divided by one another, and %g turned a grid of 65536 into 6.554e+04.
// Other values keep the two decimals the metric tables show, except below one,
// where two decimals would print a small rate as zero.
std::string
FormatMetricNumber(double value)
{
    const double magnitude = std::fabs(value);
    char         buffer[64];
    if(!std::isfinite(value) || magnitude >= ASSISTANT_METRIC_MAX_FIXED)
    {
        std::snprintf(buffer, sizeof(buffer), "%.6g", value);
    }
    else if(value == std::trunc(value))
    {
        std::snprintf(buffer, sizeof(buffer), "%.0f", value);
    }
    else if(magnitude >= 1.0)
    {
        std::snprintf(buffer, sizeof(buffer), "%.2f", value);
    }
    else
    {
        std::snprintf(buffer, sizeof(buffer), "%.4g", value);
    }
    return std::string(buffer);
}

ComputeDataModel&
Model(const AssistantToolContext& context)
{
    return context.data_provider->ComputeModel();
}

// A kernel name as the listings print it: whole when it is short enough, else
// its head and tail either side of ASSISTANT_KERNEL_NAME_GAP.
std::string
ShortKernelName(const std::string& name)
{
    if(name.size() <= ASSISTANT_KERNEL_NAME_CHARS)
    {
        return name;
    }
    const size_t head_end = Core::String::utf8_floor(
        name, ASSISTANT_KERNEL_NAME_CHARS - ASSISTANT_KERNEL_NAME_TAIL_CHARS);
    const size_t tail_begin =
        Core::String::utf8_ceil(name, name.size() - ASSISTANT_KERNEL_NAME_TAIL_CHARS);
    return name.substr(0, head_end) + ASSISTANT_KERNEL_NAME_GAP + name.substr(tail_begin);
}

void
AppendShortenedNamesNote(std::ostringstream& out)
{
    out << "note: names longer than " << ASSISTANT_KERNEL_NAME_CHARS
        << " characters show only their head and tail, around \""
        << ASSISTANT_KERNEL_NAME_GAP
        << "\". kernel_summary prints a name whole, and kernel_id is the way to name a "
           "kernel to the other tools.\n";
}

// The request slot kernel_triage and get_metrics share. Derived from the
// assistant's client id, so it can never be the one a metric table is waiting on.
uint64_t
ComputeMetricsRequestId()
{
    return RequestIdBuilder::MakeClientRequestId(RequestType::kFetchMetrics,
                                                 DataProvider::ASSISTANT_CLIENT_ID);
}

// Whether the model passed an argument at all. A null counts as leaving it out,
// since that is how some models spell an optional argument they are not using.
bool
HasArg(const jt::Json& args, const char* key)
{
    jt::Json& mutable_args = const_cast<jt::Json&>(args);
    return mutable_args.contains(key) && !mutable_args[key].isNull();
}

/*
 * Which workload a tool is talking about.
 *
 * An explicit workload_id wins. With none, the only workload in the trace is
 * used, which is the usual case and keeps every tool callable without one. A
 * trace with several workloads has to be told which: the toolbar is not an
 * input, and taking the first would answer about a workload nobody asked for.
 * An id that was passed but names nothing is refused for the same reason.
 */
const WorkloadInfo*
ResolveWorkload(const AssistantToolContext& context, const jt::Json& args,
                std::string& error_out)
{
    ComputeDataModel& model = Model(context);

    if(HasArg(args, "workload_id"))
    {
        const uint64_t      requested = JsonU64(args, "workload_id", UINT64_MAX);
        const WorkloadInfo* workload =
            requested <= UINT32_MAX ? model.GetWorkload(static_cast<uint32_t>(requested))
                                    : nullptr;
        if(workload == nullptr)
        {
            error_out = "That workload_id is not in this trace. compute_overview lists "
                        "the workloads it has.";
        }
        return workload;
    }

    const std::vector<const WorkloadInfo*>& workloads = model.GetWorkloadList();
    if(workloads.size() > 1)
    {
        error_out = "This trace has more than one workload. Pass workload_id - "
                    "compute_overview with no arguments lists them.";
        return nullptr;
    }
    if(workloads.empty() || workloads.front() == nullptr)
    {
        error_out = "This compute trace has no workloads in it.";
        return nullptr;
    }
    return workloads.front();
}

// Finds a kernel by exact name first, then by unique substring or the shortened
// form a listing printed. Names come back mangled and are long, so requiring
// the whole string would make the tool unusable; resolving an ambiguous
// fragment would answer about the wrong kernel, so that is refused instead.
const KernelInfo*
KernelByName(const WorkloadInfo& workload, const std::string& name, bool& ambiguous_out)
{
    ambiguous_out = false;
    for(const KernelInfo* kernel : workload.ordered_kernels)
    {
        if(kernel != nullptr && kernel->name == name)
        {
            return kernel;
        }
    }

    const std::string  needle = Core::String::to_lower_copy(name);
    const KernelInfo*  match  = nullptr;
    for(const KernelInfo* kernel : workload.ordered_kernels)
    {
        if(kernel == nullptr ||
           (ShortKernelName(kernel->name) != name &&
            Core::String::to_lower_copy(kernel->name).find(needle) == std::string::npos))
        {
            continue;
        }
        if(match != nullptr)
        {
            ambiguous_out = true;
            return nullptr;
        }
        match = kernel;
    }
    return match;
}

/*
 * Which kernel a tool is talking about: the one the call names, else the
 * workload's only kernel. The toolbar is not an input - its combo picks the
 * first kernel on open whether or not the user did.
 *
 * named_out separates "no kernel was named" from "a kernel was named and does
 * not exist", which the caller has to report differently. A kernel_id that
 * cannot be read - a name passed in the id field, say - counts as named, so it
 * is refused rather than ignored.
 */
const KernelInfo*
ResolveKernel(const AssistantToolContext& context, const WorkloadInfo& workload,
              const jt::Json& args, bool& named_out, std::string& error_out)
{
    named_out = false;

    if(HasArg(args, "kernel_id"))
    {
        named_out                = true;
        const uint64_t requested = JsonU64(args, "kernel_id", UINT64_MAX);
        if(requested > UINT32_MAX)
        {
            error_out = "kernel_id must be a kernel's number from list_kernels. Pass a "
                        "name as kernel_name instead.";
            return nullptr;
        }
        const KernelInfo* kernel =
            Model(context).GetKernelInfo(workload.id, static_cast<uint32_t>(requested));
        if(kernel == nullptr)
        {
            error_out = "No kernel with id " + std::to_string(requested) +
                        " in this workload. Call list_kernels for the ids.";
        }
        return kernel;
    }

    const std::string name = JsonUtils::GetString(args, "kernel_name", "");
    if(!name.empty())
    {
        named_out      = true;
        bool ambiguous = false;
        const KernelInfo* kernel = KernelByName(workload, name, ambiguous);
        if(kernel == nullptr)
        {
            error_out = ambiguous ? "\"" + name +
                                        "\" matches more than one kernel. Pass a "
                                        "kernel_id from list_kernels instead."
                                  : "No kernel matching \"" + name +
                                        "\" in this workload. Call list_kernels.";
        }
        return kernel;
    }

    if(workload.ordered_kernels.size() == 1)
    {
        return workload.ordered_kernels.front();
    }
    return nullptr;
}

// The two-column name/value tables a workload carries for system info and
// profiling config. Column 0 is names and column 1 values; anything else is
// skipped rather than guessed at.
void
AppendNameValueTable(std::ostringstream& out, const char* label,
                     const std::vector<std::vector<std::string>>& table)
{
    if(table.size() != 2 || table[0].size() != table[1].size() || table[0].empty())
    {
        return;
    }
    out << label << ":\n";
    for(size_t i = 0; i < table[0].size(); ++i)
    {
        out << "  " << table[0][i] << ": " << table[1][i] << "\n";
    }
}

// One listing row. True when the row's name had to be shortened.
bool
AppendKernelRow(std::ostringstream& out, const KernelInfo& kernel)
{
    out << "  kernel_id=" << kernel.id
        << " invocations=" << kernel.dispatch_metrics[KernelInfo::InvocationCount]
        << " duration_total_ns=" << kernel.dispatch_metrics[KernelInfo::DurationTotal]
        << " duration_mean_ns=" << kernel.dispatch_metrics[KernelInfo::DurationMean]
        << " duration_median_ns=" << kernel.dispatch_metrics[KernelInfo::DurationMedian]
        << " duration_min_ns=" << kernel.dispatch_metrics[KernelInfo::DurationMin]
        << " duration_max_ns=" << kernel.dispatch_metrics[KernelInfo::DurationMax]
        << " name=\"" << ShortKernelName(kernel.name) << "\"\n";
    return kernel.name.size() > ASSISTANT_KERNEL_NAME_CHARS;
}

// One kernel's position on the roofline, at each memory level the trace
// measured. Walks the enum in order so repeated answers agree with each other.
void
AppendKernelIntensities(std::ostringstream& out, const KernelInfo& kernel)
{
    if(kernel.roofline.intensities.empty())
    {
        out << "kernel_intensities: (none recorded for this kernel)\n";
        return;
    }

    out << "kernel_intensities:\n";
    for(uint32_t i = kRPVControllerRooflineKernelIntensityTypeHBM;
        i < __kRPVControllerRooflineKernelIntensityTypeLast; ++i)
    {
        const rocprofvis_controller_roofline_kernel_intensity_type_t type =
            static_cast<rocprofvis_controller_roofline_kernel_intensity_type_t>(i);
        if(kernel.roofline.intensities.count(type) == 0)
        {
            continue;
        }
        const KernelInfo::Roofline::Intensity& intensity =
            kernel.roofline.intensities.at(type);
        out << "  " << IntensityName(type) << ": arithmetic_intensity="
            << FormatMetricNumber(intensity.position.x)
            << " performance=" << FormatMetricNumber(intensity.position.y) << "\n";
    }
}

uint64_t
TotalKernelTimeNs(const WorkloadInfo& workload)
{
    uint64_t total = 0;
    for(const KernelInfo* kernel : workload.ordered_kernels)
    {
        if(kernel != nullptr)
        {
            total += kernel->dispatch_metrics[KernelInfo::DurationTotal];
        }
    }
    return total;
}

std::string
FormatPercentOf(uint64_t part, uint64_t whole)
{
    if(whole == 0)
    {
        return "0.0";
    }
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.1f",
                  static_cast<double>(part) / static_cast<double>(whole) * 100.0);
    return std::string(buffer);
}

// One part of a dotted id: digits only, and small enough for a uint32_t.
bool
ParseMetricIdPart(const std::string& text, size_t begin, size_t end, uint32_t& out)
{
    if(begin == end)
    {
        return false;
    }
    uint64_t value = 0;
    for(size_t i = begin; i < end; ++i)
    {
        if(text[i] < '0' || text[i] > '9')
        {
            return false;
        }
        value = value * 10 + static_cast<uint64_t>(text[i] - '0');
        if(value > UINT32_MAX)
        {
            return false;
        }
    }
    out = static_cast<uint32_t>(value);
    return true;
}

// Reads "2", "2.1" or "2.1.4". An empty part - "2..1", or a trailing dot - is
// refused, and so is a fourth part.
bool
ParseDottedMetricId(const std::string& text, MetricsRequestParams::MetricID& out)
{
    uint32_t parts[ASSISTANT_METRIC_ID_PARTS] = {};
    size_t   count                            = 0;
    size_t   begin                            = 0;
    bool     more                             = true;
    while(more)
    {
        const size_t dot = text.find('.', begin);
        const size_t end = dot == std::string::npos ? text.size() : dot;
        if(count == ASSISTANT_METRIC_ID_PARTS ||
           !ParseMetricIdPart(text, begin, end, parts[count]))
        {
            return false;
        }
        ++count;
        more  = dot != std::string::npos;
        begin = end + 1;
    }

    out             = MetricsRequestParams::MetricID{};
    out.category_id = parts[0];
    if(count > 1)
    {
        out.table_id = parts[1];
    }
    if(count > 2)
    {
        out.entry_id = parts[2];
    }
    return true;
}

// Whether a selector names something this workload's catalogue has. Checked
// before fetching, so a wrong id is reported as wrong instead of coming back as
// an empty result that reads like a metric the trace does not record.
bool
SelectorInCatalogue(const AvailableMetrics&               catalogue,
                    const MetricsRequestParams::MetricID& selector)
{
    auto category = catalogue.tree.find(selector.category_id);
    if(category == catalogue.tree.end())
    {
        return false;
    }
    if(!selector.table_id.has_value())
    {
        return true;
    }
    auto table = category->second.tables.find(selector.table_id.value());
    if(table == category->second.tables.end())
    {
        return false;
    }
    return !selector.entry_id.has_value() ||
           table->second.entries.count(selector.entry_id.value()) > 0;
}

/*
 * Reads a dotted-id argument into the selectors FetchMetrics takes.
 *
 * Each is an id from list_metrics: "2" is a whole category, "2.1" a table,
 * "2.1.4" one entry. A name is refused rather than guessed at - the catalogue
 * is per-workload and its names are free-form, so matching one loosely here
 * would fetch a metric the model did not ask for - and so is an id this
 * workload's catalogue does not have.
 *
 * Shared by get_metrics and by list_metrics' describe mode, so the two accept
 * exactly the same ids and a model that has learned one has learned both.
 */
bool
ParseMetricSelectors(const jt::Json& args, const char* key,
                     const AvailableMetrics&                      catalogue,
                     std::vector<MetricsRequestParams::MetricID>& out,
                     std::string&                                 error_out)
{
    jt::Json& mutable_args = const_cast<jt::Json&>(args);
    if(!mutable_args.contains(key) || !mutable_args[key].isArray())
    {
        error_out = std::string(key) +
                    " must be an array of dotted ids from list_metrics, for "
                    "example [\"2.1\"] for a whole table or [\"2.1.4\"] for one "
                    "entry.";
        return false;
    }

    std::vector<jt::Json>& entries = mutable_args[key].getArray();
    if(!CheckArrayLength(entries, key, error_out))
    {
        return false;
    }
    if(entries.size() > ASSISTANT_COMPUTE_MAX_SELECTORS)
    {
        error_out = std::string(key) + " has too many entries. Use at most " +
                    std::to_string(ASSISTANT_COMPUTE_MAX_SELECTORS) +
                    ", and prefer a whole table id over listing its entries.";
        return false;
    }

    for(jt::Json& entry : entries)
    {
        if(!entry.isString())
        {
            error_out = std::string("Every entry of ") + key +
                        " must be a dotted id string from list_metrics, such as "
                        "\"2.1.4\".";
            return false;
        }

        const std::string              text = Core::String::trim_copy(entry.getString());
        MetricsRequestParams::MetricID selector{};
        if(!ParseDottedMetricId(text, selector))
        {
            error_out = "\"" + text +
                        "\" is not a metric id. Use the dotted ids list_metrics "
                        "printed, such as \"2.1\" or \"2.1.4\".";
            return false;
        }
        if(!SelectorInCatalogue(catalogue, selector))
        {
            error_out = "\"" + text +
                        "\" is not in this workload's metric catalogue. Call "
                        "list_metrics for the ids it does have.";
            return false;
        }
        out.push_back(selector);
    }

    if(out.empty())
    {
        error_out = std::string(key) + " was empty. Pass at least one id from "
                                       "list_metrics.";
        return false;
    }
    return true;
}

// Whether one catalogue entry falls under a selector. A selector with no table
// covers a whole category, one with no entry a whole table.
bool
EntryMatchesSelector(const AvailableMetrics::Entry&        entry,
                     const MetricsRequestParams::MetricID& selector)
{
    if(entry.category_id != selector.category_id)
    {
        return false;
    }
    if(selector.table_id.has_value() && entry.table_id != selector.table_id.value())
    {
        return false;
    }
    if(selector.entry_id.has_value() && entry.id != selector.entry_id.value())
    {
        return false;
    }
    return true;
}

// One catalogue row as list_metrics prints it: id, name, and the unit when there
// is one, then the description on its own line when that was asked for.
void
AppendCatalogueEntry(std::ostringstream& out, const AvailableMetrics::Entry& entry,
                     bool with_description)
{
    out << "  " << entry.category_id << "." << entry.table_id << "." << entry.id << "  "
        << entry.name;
    if(!entry.unit.empty())
    {
        out << "  [" << entry.unit << "]";
    }
    out << "\n";
    if(with_description && !entry.description.empty())
    {
        out << "    " << entry.description << "\n";
    }
}

// --- Tools ---------------------------------------------------------------

AssistantToolStartResult
ToolComputeOverview(const AssistantToolContext& context, const jt::Json& args,
                    const std::string&)
{
    const std::vector<const WorkloadInfo*>& workloads = Model(context).GetWorkloadList();
    std::ostringstream                      out;
    out << "workload_count: " << workloads.size() << "\n";
    if(workloads.size() > 1)
    {
        out << "workloads:\n";
        for(const WorkloadInfo* entry : workloads)
        {
            if(entry != nullptr)
            {
                out << "  workload_id=" << entry->id << " kernels="
                    << entry->ordered_kernels.size() << " name=\"" << entry->name
                    << "\"\n";
            }
        }
    }

    std::string         error;
    const WorkloadInfo* workload = ResolveWorkload(context, args, error);
    if(workload == nullptr)
    {
        // With several workloads and none named, the list is the overview:
        // every other compute tool's error sends the model here for it.
        if(workloads.size() > 1 && !HasArg(args, "workload_id"))
        {
            out << "note: call compute_overview again with one of these "
                   "workload_id values to read that workload.\n";
            return DoneResult(TrimComputeResult(out.str()), "Listed the workloads");
        }
        // A workload_id this trace does not have gets the list with the
        // refusal, rather than being sent back here to ask for it.
        return DoneResult(workloads.size() > 1
                              ? error + "\n" + TrimComputeResult(out.str())
                              : error,
                          "Unknown workload");
    }

    out << "workload_id: " << workload->id << "\n";
    out << "workload_name: " << workload->name << "\n";
    AppendNameValueTable(out, "system_info", workload->system_info);
    AppendNameValueTable(out, "profiling_config", workload->profiling_config);

    const uint64_t total_ns = TotalKernelTimeNs(*workload);
    out << "kernel_count: " << workload->ordered_kernels.size() << "\n";
    out << "kernel_time_total_ns: " << total_ns << "\n";
    out << "metric_count: " << workload->available_metrics.list.size() << "\n";

    std::vector<const KernelInfo*> kernels = workload->ordered_kernels;
    std::sort(kernels.begin(), kernels.end(),
              [](const KernelInfo* a, const KernelInfo* b) {
                  return a->dispatch_metrics[KernelInfo::DurationTotal] >
                         b->dispatch_metrics[KernelInfo::DurationTotal];
              });

    const size_t shown     = std::min(kernels.size(), ASSISTANT_COMPUTE_TOP_KERNELS);
    bool         shortened = false;
    out << "top_kernels_by_total_time:\n";
    for(size_t i = 0; i < shown; ++i)
    {
        out << "  " << (i + 1) << ". share_pct="
            << FormatPercentOf(kernels[i]->dispatch_metrics[KernelInfo::DurationTotal],
                               total_ns)
            << "\n";
        shortened = AppendKernelRow(out, *kernels[i]) || shortened;
    }
    if(kernels.size() > shown)
    {
        out << "  ... " << (kernels.size() - shown)
            << " more kernels, see list_kernels\n";
    }
    if(shortened)
    {
        AppendShortenedNamesNote(out);
    }
    out << "note: these are aggregate dispatch statistics. A compute trace has no "
           "timeline, so there is no ordering or start time for an individual "
           "dispatch.";
    if(workload->available_metrics.list.empty())
    {
        out << " This workload records no hardware counters, so list_metrics, "
               "kernel_triage and get_metrics have nothing to read; kernel_pc_samples "
               "reads its PC samples if it has any.\n";
    }
    else
    {
        out << " Hardware metrics are not here - kernel_triage reads the standard "
               "panel for one kernel, and get_metrics whatever it leaves open.\n";
    }

    return DoneResult(TrimComputeResult(out.str()), "Read the workload overview");
}

AssistantToolStartResult
ToolListKernels(const AssistantToolContext& context, const jt::Json& args,
                const std::string&)
{
    std::string         error;
    const WorkloadInfo* workload = ResolveWorkload(context, args, error);
    if(workload == nullptr)
    {
        return DoneResult(error, "Unknown workload");
    }

    std::vector<const KernelInfo*> kernels;
    const std::string              filter =
        Core::String::to_lower_copy(JsonUtils::GetString(args, "name_contains", ""));
    for(const KernelInfo* kernel : workload->ordered_kernels)
    {
        if(kernel == nullptr)
        {
            continue;
        }
        if(!filter.empty() &&
           Core::String::to_lower_copy(kernel->name).find(filter) == std::string::npos)
        {
            continue;
        }
        kernels.push_back(kernel);
    }

    const std::string sort_by =
        Core::String::to_lower_copy(JsonUtils::GetString(args, "sort_by", "duration_total"));
    const bool descending =
        Core::String::to_lower_copy(JsonUtils::GetString(args, "sort_order", "desc")) !=
        "asc";

    KernelInfo::DispatchMetric metric   = KernelInfo::DurationTotal;
    bool                       by_name  = false;
    if(sort_by == "name")
    {
        by_name = true;
    }
    else if(sort_by == "invocations")
    {
        metric = KernelInfo::InvocationCount;
    }
    else if(sort_by == "duration_min")
    {
        metric = KernelInfo::DurationMin;
    }
    else if(sort_by == "duration_max")
    {
        metric = KernelInfo::DurationMax;
    }
    else if(sort_by == "duration_mean")
    {
        metric = KernelInfo::DurationMean;
    }
    else if(sort_by == "duration_median")
    {
        metric = KernelInfo::DurationMedian;
    }
    else if(sort_by != "duration_total")
    {
        return DoneResult(
            "Unknown sort_by \"" + sort_by +
                "\". Use name, invocations, duration_total, duration_mean, "
                "duration_median, duration_min, or duration_max.",
            "Bad sort_by");
    }

    std::sort(kernels.begin(), kernels.end(),
              [&](const KernelInfo* a, const KernelInfo* b) {
                  if(by_name)
                  {
                      return descending ? a->name > b->name : a->name < b->name;
                  }
                  return descending ? a->dispatch_metrics[metric] > b->dispatch_metrics[metric]
                                    : a->dispatch_metrics[metric] < b->dispatch_metrics[metric];
              });

    const int32_t requested = JsonUtils::GetInt(
        args, "limit", static_cast<int32_t>(ASSISTANT_DEFAULT_ROW_LIMIT));
    const size_t limit =
        requested <= 0 ? ASSISTANT_DEFAULT_ROW_LIMIT
                       : std::min(static_cast<size_t>(requested),
                                  ASSISTANT_COMPUTE_MAX_KERNELS);
    const size_t offset = static_cast<size_t>(JsonU64(args, "offset", 0));

    std::ostringstream out;
    out << "workload_id: " << workload->id << "\n";
    out << "matching_kernels: " << kernels.size() << "\n";
    const uint64_t total_ns = TotalKernelTimeNs(*workload);
    out << "kernel_time_total_ns: " << total_ns << "\n";
    if(kernels.empty())
    {
        out << "kernels: (none)\n";
        out << (filter.empty() ? "This workload has no kernels in it.\n"
                               : "Nothing matches that name_contains. Call again "
                                 "without it to see every kernel.\n");
        return DoneResult(out.str(), "Listed kernels");
    }

    out << "kernels:\n";
    if(offset >= kernels.size())
    {
        out << "  (offset " << offset << " is past the end of " << kernels.size()
            << " matching kernels)\n";
        return DoneResult(out.str(), "Listed kernels");
    }
    size_t end       = std::min(kernels.size(), offset + limit);
    bool   shortened = false;
    for(size_t i = offset; i < end; ++i)
    {
        // Stop on a whole row while the footer still fits. The first row always
        // prints, so paging by the offset below cannot stall.
        if(i > offset && static_cast<size_t>(out.tellp()) +
                                 ASSISTANT_COMPUTE_KERNEL_ROW_RESERVE >
                             ASSISTANT_COMPUTE_MAX_RESULT_CHARS)
        {
            end = i;
            break;
        }
        shortened = AppendKernelRow(out, *kernels[i]) || shortened;
    }
    if(end < kernels.size())
    {
        out << "  ... " << (kernels.size() - end) << " more, page with offset=" << end
            << "\n";
    }
    if(shortened)
    {
        AppendShortenedNamesNote(out);
    }

    return DoneResult(TrimComputeResult(out.str()), "Listed kernels");
}

AssistantToolStartResult
ToolKernelSummary(const AssistantToolContext& context, const jt::Json& args,
                  const std::string&)
{
    std::string         error;
    const WorkloadInfo* workload = ResolveWorkload(context, args, error);
    if(workload == nullptr)
    {
        return DoneResult(error, "Unknown workload");
    }

    bool              named  = false;
    const KernelInfo* kernel = ResolveKernel(context, *workload, args, named, error);
    if(kernel == nullptr)
    {
        return DoneResult(named ? error
                                : "kernel_summary needs a kernel_id or kernel_name. "
                                  "Call list_kernels for the ids.",
                          "No kernel");
    }

    const uint64_t total_ns = TotalKernelTimeNs(*workload);

    std::ostringstream out;
    out << "workload_id: " << workload->id << "\n";
    out << "kernel_id: " << kernel->id << "\n";
    out << "kernel_name: " << kernel->name << "\n";
    out << "invocations: " << kernel->dispatch_metrics[KernelInfo::InvocationCount]
        << "\n";
    out << "duration_total_ns: " << kernel->dispatch_metrics[KernelInfo::DurationTotal]
        << "\n";
    out << "share_of_kernel_time_pct: "
        << FormatPercentOf(kernel->dispatch_metrics[KernelInfo::DurationTotal], total_ns)
        << "\n";
    out << "duration_mean_ns: " << kernel->dispatch_metrics[KernelInfo::DurationMean]
        << "\n";
    out << "duration_median_ns: " << kernel->dispatch_metrics[KernelInfo::DurationMedian]
        << "\n";
    out << "duration_min_ns: " << kernel->dispatch_metrics[KernelInfo::DurationMin]
        << "\n";
    out << "duration_max_ns: " << kernel->dispatch_metrics[KernelInfo::DurationMax]
        << "\n";

    if(!kernel->roofline.intensities.empty())
    {
        AppendKernelIntensities(out, *kernel);
        out << "note: call kernel_roofline for the ceilings these sit under.\n";
    }

    return DoneResult(TrimComputeResult(out.str()), "Read the kernel summary");
}

AssistantToolStartResult
ToolListMetrics(const AssistantToolContext& context, const jt::Json& args,
                const std::string&)
{
    std::string         error;
    const WorkloadInfo* workload = ResolveWorkload(context, args, error);
    if(workload == nullptr)
    {
        return DoneResult(error, "Unknown workload");
    }

    const AvailableMetrics& metrics = workload->available_metrics;
    if(metrics.list.empty())
    {
        return DoneResult("This workload carries no metric definitions, so only the "
                          "kernel dispatch statistics are available.",
                          "No metrics");
    }

    std::ostringstream out;
    out << "workload_id: " << workload->id << "\n";
    out << "metric_id_format: category.table.entry\n";

    // Descriptions, for ids the model already has. Asked for by name because
    // they are the expensive half of the catalogue and are rarely needed: a
    // metric's name is usually enough to interpret it.
    if(HasArg(args, "describe"))
    {
        std::vector<MetricsRequestParams::MetricID> selectors;
        if(!ParseMetricSelectors(args, "describe", metrics, selectors, error))
        {
            return DoneResult(error, "Bad describe");
        }

        size_t matched = 0;
        for(const AvailableMetrics::Entry& entry : metrics.list)
        {
            bool wanted = false;
            for(const MetricsRequestParams::MetricID& selector : selectors)
            {
                if(EntryMatchesSelector(entry, selector))
                {
                    wanted = true;
                    break;
                }
            }
            if(!wanted)
            {
                continue;
            }
            ++matched;
            if(matched <= ASSISTANT_COMPUTE_MAX_METRIC_ROWS)
            {
                AppendCatalogueEntry(out, entry, true);
            }
        }
        if(matched == 0)
        {
            out << "  (no metrics are listed under those ids)\n";
        }
        else if(matched > ASSISTANT_COMPUTE_MAX_METRIC_ROWS)
        {
            out << "note: " << (matched - ASSISTANT_COMPUTE_MAX_METRIC_ROWS)
                << " more matched than are listed. Describe fewer ids at a time.\n";
        }
        return DoneResult(TrimComputeResult(out.str()), "Described metrics");
    }

    // By word, over the flat catalogue. Names and units only - enough to pick
    // an id out and pass it to get_metrics, which labels its values anyway.
    const std::string search =
        Core::String::to_lower_copy(JsonUtils::GetString(args, "search", ""));
    if(!search.empty())
    {
        size_t matched = 0;
        size_t shown   = 0;
        for(const AvailableMetrics::Entry& entry : metrics.list)
        {
            if(Core::String::to_lower_copy(entry.name).find(search) ==
                   std::string::npos &&
               Core::String::to_lower_copy(entry.description).find(search) ==
                   std::string::npos)
            {
                continue;
            }
            ++matched;
            if(shown >= ASSISTANT_COMPUTE_MAX_METRIC_ROWS)
            {
                continue;
            }
            ++shown;
            AppendCatalogueEntry(out, entry, false);
        }

        if(matched == 0)
        {
            out << "  (nothing matches \"" << JsonUtils::GetString(args, "search", "")
                << "\" - call with no arguments to see the tables, or try a "
                   "broader word)\n";
            return DoneResult(out.str(), "Listed metrics");
        }
        out << "matched_metrics: " << matched << "\n";
        if(matched > shown)
        {
            out << "note: " << (matched - shown)
                << " more matched than are listed. Use a narrower word.\n";
        }
        out << "note: pass these ids to get_metrics, or to describe if you need to "
               "know what one measures.\n";
        return DoneResult(TrimComputeResult(out.str()), "Listed metrics");
    }

    // The default, and the cheap one: which tables exist, not what is in them.
    // A full catalogue is hundreds of entries and the model needs a table id to
    // fetch, so listing every entry up front spends a lot of context on rows it
    // will not use. It narrows with search or fetches a whole table from here.
    out << "tables:\n";
    for(const AvailableMetrics::Category* category : metrics.ordered_categories)
    {
        if(category == nullptr)
        {
            continue;
        }
        for(const AvailableMetrics::Table* table : category->ordered_tables)
        {
            if(table == nullptr)
            {
                continue;
            }
            out << "  " << category->id << "." << table->id << "  " << category->name
                << " / " << table->name << "  (" << table->ordered_entries.size()
                << " metrics)";
            if(!table->value_names.empty())
            {
                out << "  value_names:";
                for(const std::string& value_name : table->value_names)
                {
                    out << " " << value_name;
                }
            }
            out << "\n";
        }
    }
    out << "total_metrics: " << metrics.list.size() << "\n";
    out << "note: this is the shape of the catalogue, not its contents. Pass a "
           "table id to get_metrics to read all of it, call again with search to "
           "find one metric by word, or with describe to see what given ids "
           "measure. A metric that is not in this workload does not exist in this "
           "trace, whatever the architecture usually records.\n";

    return DoneResult(TrimComputeResult(out.str()), "Listed metrics");
}

AssistantToolStartResult
ToolKernelRoofline(const AssistantToolContext& context, const jt::Json& args,
                   const std::string&)
{
    std::string         error;
    const WorkloadInfo* workload = ResolveWorkload(context, args, error);
    if(workload == nullptr)
    {
        return DoneResult(error, "Unknown workload");
    }

    if(workload->roofline.ceiling_bandwidth.empty() &&
       workload->roofline.ceiling_compute.empty())
    {
        return DoneResult("This workload has no roofline data, so there is no "
                          "memory-bound or compute-bound verdict to read off one.",
                          "No roofline");
    }

    std::ostringstream out;
    out << "workload_id: " << workload->id << "\n";
    out << "axes: x=arithmetic_intensity(FLOP/byte) y=performance(GFLOP/s)\n";

    // Both ceiling maps are two indexes over the same objects, and a ceiling's
    // throughput does not vary with what it is paired against - which is why
    // the Roofline widget takes begin()->second too. Printing the cross product
    // would repeat every figure once per pairing.
    //
    // Walking the enum ranges rather than the maps keeps the order stable from
    // one answer to the next; an unordered_map would reorder the lines.
    out << "bandwidth_ceilings_gb_per_s:\n";
    for(uint32_t i = __KRPVControllerRooflineCeilingBandwidthTypeFirst;
        i < __KRPVControllerRooflineCeilingBandwidthTypeLast; ++i)
    {
        const rocprofvis_controller_roofline_ceiling_bandwidth_type_t type =
            static_cast<rocprofvis_controller_roofline_ceiling_bandwidth_type_t>(i);
        if(workload->roofline.ceiling_bandwidth.count(type) == 0 ||
           workload->roofline.ceiling_bandwidth.at(type).empty())
        {
            continue;
        }
        out << "  " << CeilingBandwidthName(type) << ": "
            << FormatMetricNumber(
                   workload->roofline.ceiling_bandwidth.at(type).begin()->second.throughput)
            << "\n";
    }

    out << "compute_ceilings_gflop_per_s:\n";
    for(uint32_t i = __KRPVControllerRooflineCeilingComputeTypeFirst;
        i < __KRPVControllerRooflineCeilingComputeTypeLast; ++i)
    {
        const rocprofvis_controller_roofline_ceiling_compute_type_t type =
            static_cast<rocprofvis_controller_roofline_ceiling_compute_type_t>(i);
        if(workload->roofline.ceiling_compute.count(type) == 0 ||
           workload->roofline.ceiling_compute.at(type).empty())
        {
            continue;
        }
        out << "  " << CeilingComputeName(type) << ": "
            << FormatMetricNumber(
                   workload->roofline.ceiling_compute.at(type).begin()->second.throughput)
            << "\n";
    }

    bool              named  = false;
    const KernelInfo* kernel = ResolveKernel(context, *workload, args, named, error);
    if(kernel == nullptr && named)
    {
        return DoneResult(error, "No kernel");
    }
    if(kernel != nullptr)
    {
        out << "kernel_id: " << kernel->id << "\n";
        out << "kernel_name: " << ShortKernelName(kernel->name) << "\n";
        AppendKernelIntensities(out, *kernel);
    }
    else
    {
        out << "note: no kernel was named, so only the workload's ceilings are "
               "shown. Pass kernel_id to place a kernel against them.\n";
    }

    return DoneResult(TrimComputeResult(out.str()), "Read the roofline");
}

// Every triage table this workload actually recorded, as table-wide selectors,
// and the standard names it has no table for.
void
CollectTriageSelectors(const WorkloadInfo&                          workload,
                       std::vector<MetricsRequestParams::MetricID>& out,
                       std::vector<std::string>&                    missing_out)
{
    std::vector<std::string> wanted;
    for(const char* name : ASSISTANT_TRIAGE_TABLE_NAMES)
    {
        wanted.push_back(Core::String::to_lower_copy(name));
    }
    std::vector<bool> found(wanted.size(), false);

    for(const AvailableMetrics::Category* category :
        workload.available_metrics.ordered_categories)
    {
        if(category == nullptr)
        {
            continue;
        }
        for(const AvailableMetrics::Table* table : category->ordered_tables)
        {
            if(table == nullptr)
            {
                continue;
            }
            const std::vector<std::string>::const_iterator match = std::find(
                wanted.begin(), wanted.end(), Core::String::to_lower_copy(table->name));
            if(match == wanted.end())
            {
                continue;
            }
            found[static_cast<size_t>(match - wanted.begin())] = true;
            MetricsRequestParams::MetricID selector{};
            selector.category_id = category->id;
            selector.table_id    = table->id;
            out.push_back(selector);
        }
    }

    for(size_t i = 0; i < found.size(); ++i)
    {
        if(!found[i])
        {
            missing_out.push_back(ASSISTANT_TRIAGE_TABLE_NAMES[i]);
        }
    }
}

/*
 * Starts a metric read into the assistant's own store, or parks behind the one
 * already in flight there. A null kernel reads the workload's own values.
 *
 * The slot is the assistant's alone, so a pending request in it is an earlier
 * call of ours rather than a widget's: wait that out and run again instead of
 * formatting values that answer the earlier call. Clearing the scope first is
 * what lets the formatter print everything in the store rather than carrying
 * the selector list through the wait - whatever is there afterwards is what
 * this call asked for.
 */
AssistantToolStartResult
StartComputeMetricsFetch(const AssistantToolContext& context,
                         const WorkloadInfo& workload, const KernelInfo* kernel,
                         const std::vector<MetricsRequestParams::MetricID>& selectors,
                         const char*                                        status_line)
{
    AssistantToolStartResult result;
    result.pending    = true;
    result.fetch.kind = AssistantFetchKind::kComputeMetrics;
    result.request_ids.push_back(ComputeMetricsRequestId());
    if(context.data_provider->IsRequestPending(result.request_ids.front()))
    {
        result.status_line = "Waiting for the previous metric fetch...";
        return result;
    }

    ComputeDataModel&     model = Model(context);
    std::vector<uint32_t> kernel_ids;
    if(kernel != nullptr)
    {
        kernel_ids.push_back(kernel->id);
        model.ClearKernelMetricValues(DataProvider::ASSISTANT_CLIENT_ID, kernel->id);
    }
    else
    {
        model.ClearWorkloadMetricValues(DataProvider::ASSISTANT_CLIENT_ID, workload.id);
    }

    if(!context.data_provider->FetchMetrics(MetricsRequestParams(
           workload.id, kernel_ids, selectors, DataProvider::ASSISTANT_CLIENT_ID)))
    {
        return DoneResult("The metric fetch could not be started, so nothing was read.",
                          "Fetch refused");
    }

    // The slot is the assistant's own, so a stopped turn or a timed-out read
    // may cancel it rather than leave the next metric read queued behind it.
    result.started_fetch     = true;
    result.owns_requests     = true;
    result.fetch.workload_id = workload.id;
    result.fetch.kernel_id =
        kernel != nullptr ? kernel->id : ASSISTANT_COMPUTE_WORKLOAD_SCOPE;
    result.status_line = status_line;
    return result;
}

/*
 * One kernel's whole diagnostic panel, in a single query.
 *
 * The alternative - searching the catalogue a word at a time and fetching each
 * table as the thought occurs - costs a round trip per idea and only ever finds
 * the defect that was already suspected. Reading the standard set at once puts
 * scratch beside coalescing beside the precision split, so the evidence for the
 * defect that is actually present is there whether or not it was looked for.
 */
AssistantToolStartResult
ToolKernelTriage(const AssistantToolContext& context, const jt::Json& args,
                 const std::string&)
{
    std::string         error;
    const WorkloadInfo* workload = ResolveWorkload(context, args, error);
    if(workload == nullptr)
    {
        return DoneResult(error, "Unknown workload");
    }

    bool              named  = false;
    const KernelInfo* kernel = ResolveKernel(context, *workload, args, named, error);
    if(kernel == nullptr)
    {
        return DoneResult(named ? error
                                : "kernel_triage needs a kernel_id or kernel_name. "
                                  "Call list_kernels for the ids.",
                          "No kernel");
    }

    std::vector<MetricsRequestParams::MetricID> selectors;
    std::vector<std::string>                    missing;
    CollectTriageSelectors(*workload, selectors, missing);
    if(selectors.empty())
    {
        return DoneResult("This workload recorded none of the standard triage tables, "
                          "so there is no panel to read. Call list_metrics to see what "
                          "it does carry.",
                          "No triage tables");
    }

    AssistantToolStartResult result = StartComputeMetricsFetch(
        context, *workload, kernel, selectors, "Reading the triage panel...");
    result.fetch.compute_triage = result.pending;
    // Without this, a table the panel lacks is simply not there, and the
    // defect it would have shown reads as one the kernel does not have.
    if(result.pending && !missing.empty())
    {
        std::ostringstream note;
        note << "note: not in this panel, because this workload has no table named";
        for(size_t i = 0; i < missing.size(); ++i)
        {
            note << (i == 0 ? " \"" : ", \"") << missing[i] << "\"";
        }
        note << ". Nothing below says those counters are healthy - they were not "
                "read. list_metrics search may find them under another name.\n";
        result.content = note.str();
    }
    return result;
}

AssistantToolStartResult
ToolGetMetrics(const AssistantToolContext& context, const jt::Json& args,
               const std::string&)
{
    std::string         error;
    const WorkloadInfo* workload = ResolveWorkload(context, args, error);
    if(workload == nullptr)
    {
        return DoneResult(error, "Unknown workload");
    }

    std::vector<MetricsRequestParams::MetricID> selectors;
    if(!ParseMetricSelectors(args, "metrics", workload->available_metrics, selectors,
                             error))
    {
        return DoneResult(error, "Bad metrics");
    }

    // Workload scope is asked for by name, so a kernel read that forgot its
    // kernel_id is refused rather than quietly answered with workload values.
    const std::string scope =
        Core::String::to_lower_copy(JsonUtils::GetString(args, "scope", "kernel"));
    if(scope == "workload")
    {
        if(HasArg(args, "kernel_id") ||
           !JsonUtils::GetString(args, "kernel_name", "").empty())
        {
            return DoneResult("scope=\"workload\" reads the workload's own values, so it "
                              "takes no kernel_id or kernel_name. Drop them, or use "
                              "scope=\"kernel\".",
                              "Bad scope");
        }
        return StartComputeMetricsFetch(context, *workload, nullptr, selectors,
                                        "Reading workload metric values...");
    }
    if(scope != "kernel")
    {
        return DoneResult("scope must be \"kernel\" or \"workload\".", "Bad scope");
    }

    bool              named  = false;
    const KernelInfo* kernel = ResolveKernel(context, *workload, args, named, error);
    if(kernel == nullptr)
    {
        return DoneResult(named ? error
                                : "get_metrics needs a kernel_id or kernel_name. Call "
                                  "list_kernels, or pass scope=\"workload\" for the "
                                  "workload's own values.",
                          "No kernel");
    }
    return StartComputeMetricsFetch(context, *workload, kernel, selectors,
                                    "Reading metric values...");
}

// One sampled instruction, summed over every sample state that names it.
struct PcInstructionSamples
{
    uint64_t                        instruction_uuid = 0;
    uint64_t                        total            = 0;
    uint64_t                        issued           = 0;
    uint64_t                        stalled          = 0;
    // False when any sample state for this instruction left its issue or stall
    // count unmeasured. issued, stalled and reasons then mean nothing: the
    // counts print as n/a and no reason is listed.
    bool                            progress_known = true;
    std::map<std::string, uint64_t> reasons;
};

// Stochastic profiles store an issued sample's unused stall reason as
// OTHER_WAIT. IsaDataBuilder drops that issued contribution when a state's
// reason rows cover every sample; this does the same, under the same names
// for OTHER_WAIT, so the two readings of one kernel agree.
bool
IsOtherWait(const std::string& reason)
{
    return IsaDataBuilder::ResolveStallReasonKind(reason) ==
           IsaDataBuilder::StallReasonKind::kOtherWait;
}

void
DropIssuedOtherWait(const PcSampleState& state, std::map<std::string, uint64_t>& reasons)
{
    if(!state.issue_count || !state.stall_count)
    {
        return;
    }
    const uint64_t issue_count = *state.issue_count;
    if(issue_count == 0 || issue_count > state.total_count ||
       *state.stall_count != state.total_count - issue_count)
    {
        return;
    }
    uint64_t reason_total = 0;
    for(const std::pair<const std::string, uint64_t>& reason : reasons)
    {
        reason_total += reason.second;
    }
    if(reason_total != state.total_count)
    {
        return;
    }
    uint64_t other_wait_total = 0;
    for(const std::pair<const std::string, uint64_t>& reason : reasons)
    {
        if(IsOtherWait(reason.first))
        {
            other_wait_total += reason.second;
        }
    }
    if(other_wait_total < issue_count)
    {
        return;
    }
    uint64_t remaining = issue_count;
    for(std::map<std::string, uint64_t>::iterator reason = reasons.begin();
        reason != reasons.end() && remaining > 0;)
    {
        if(!IsOtherWait(reason->first))
        {
            ++reason;
            continue;
        }
        const uint64_t removed = std::min(reason->second, remaining);
        reason->second -= removed;
        remaining -= removed;
        reason = reason->second == 0 ? reasons.erase(reason) : std::next(reason);
    }
}

// Matches the ISA View's stall tooltip, unnamed lookups included, so a reason
// the assistant cites is one the user can find there.
std::string
StallReasonName(const std::unordered_map<uint64_t, std::string>& names,
                uint64_t                                         lookup_uuid)
{
    auto name = names.find(lookup_uuid);
    if(name != names.end() && !name->second.empty())
    {
        return name->second;
    }
    return "Unknown stall reason (lookup ID " + std::to_string(lookup_uuid) + ")";
}

/*
 * Which layers this call has submitted a read for.
 *
 * The tool re-enters once per layer, and a layer that failed stays kFailed on
 * the kernel, where the ISA View's reads land too. Retrying a failed layer at
 * most once per call is what stops a lasting failure from being fetched again
 * on every re-entry until the wait times out. The panel clears this whenever a
 * call ends, through ResetAssistantPcRead, so the next call retries once more.
 */
struct PcReadAttempt
{
    const DataProvider* provider        = nullptr;
    uint32_t            workload_id     = 0;
    uint32_t            kernel_id       = 0;
    bool                open            = false;
    bool                stalls          = false;
    bool                isa             = false;
    bool                source          = false;
    bool                workload_source = false;
};

PcReadAttempt g_pc_read_attempt;

bool
PcReadContinuing(const DataProvider* provider, uint32_t workload_id, uint32_t kernel_id)
{
    PcReadAttempt& attempt = g_pc_read_attempt;
    if(attempt.open && attempt.provider == provider && attempt.workload_id == workload_id &&
       attempt.kernel_id == kernel_id)
    {
        return true;
    }
    attempt             = PcReadAttempt{};
    attempt.open        = true;
    attempt.provider    = provider;
    attempt.workload_id = workload_id;
    attempt.kernel_id   = kernel_id;
    return false;
}

bool
PcLayerAlreadyTried(PcSamplingLayer layer)
{
    switch(layer)
    {
        case PcSamplingLayer::kStalls: return g_pc_read_attempt.stalls;
        case PcSamplingLayer::kIsa: return g_pc_read_attempt.isa;
        case PcSamplingLayer::kSource: return g_pc_read_attempt.source;
    }
    return false;
}

void
MarkPcLayerTried(PcSamplingLayer layer)
{
    switch(layer)
    {
        case PcSamplingLayer::kStalls:
            g_pc_read_attempt.stalls = true;
            break;
        case PcSamplingLayer::kIsa:
            g_pc_read_attempt.isa = true;
            break;
        case PcSamplingLayer::kSource:
            g_pc_read_attempt.source = true;
            break;
    }
}

// A layer still to read: never read, or failed and not yet retried by this call.
bool
PcLayerOutstanding(PcSamplingLayerState state, PcSamplingLayer layer)
{
    if(state == PcSamplingLayerState::kNotRead)
    {
        return true;
    }
    return state == PcSamplingLayerState::kFailed && !PcLayerAlreadyTried(layer);
}

// The slot each layer is read through, shared with the ISA View.
uint64_t
PcSamplingRequestId(PcSamplingLayer layer)
{
    switch(layer)
    {
        case PcSamplingLayer::kSource:
            return DataProvider::FETCH_PC_SAMPLING_SOURCE_REQUEST_ID;
        case PcSamplingLayer::kStalls:
            return DataProvider::FETCH_PC_SAMPLING_STALLS_REQUEST_ID;
        case PcSamplingLayer::kIsa: break;
    }
    return DataProvider::FETCH_PC_SAMPLING_ISA_REQUEST_ID;
}

AssistantToolStartResult
WaitForPcSamplingRequest(uint64_t request_id)
{
    AssistantToolStartResult result;
    result.pending     = true;
    result.fetch.kind  = AssistantFetchKind::kPcSampling;
    result.status_line = "Reading PC samples...";
    result.request_ids.push_back(request_id);
    return result;
}

/*
 * Reads one layer of a kernel's PC samples, or waits for its slot to clear.
 *
 * The ISA View reads through the same slots, and starting a read while one of
 * its own is in flight would cancel the view's and leave it waiting on a reply
 * that never comes - so a busy slot is waited out, never taken. Either way the
 * wait is parked as someone else's fetch, which has the panel run the tool
 * again once the slot clears; that run picks up whatever landed and moves on to
 * the next layer it still needs. started_fetch therefore stays false: one
 * layer alone is nothing FinishAssistantFetch could format. Only a read this
 * call actually submitted counts as its retry: a wait behind the view's read,
 * which may be for another kernel, does not.
 */
AssistantToolStartResult
ReadPcSamplingLayer(const AssistantToolContext& context, const WorkloadInfo& workload,
                    const KernelInfo& kernel, PcSamplingLayer layer,
                    uint64_t source_file_uuid)
{
    const uint64_t request_id = PcSamplingRequestId(layer);
    if(context.data_provider->IsRequestPending(request_id))
    {
        return WaitForPcSamplingRequest(request_id);
    }
    // Every kernel owns a PC-sampling object, so a refusal here is never "this
    // trace has no samples": it is a submit that did not start.
    if(!context.data_provider->FetchPcSampling(
           PcSamplingRequestParams(layer, workload.id, kernel.id, source_file_uuid,
                                   ASSISTANT_PC_SAMPLING_GENERATION, 0)))
    {
        return DoneResult(layer == PcSamplingLayer::kStalls
                              ? "The PC samples for that kernel could not be read. That "
                                "is an error reading the trace, not a sign it has none."
                              : "The PC samples for that kernel could not be read in "
                                "full.",
                          "PC samples unreadable");
    }
    MarkPcLayerTried(layer);
    return WaitForPcSamplingRequest(request_id);
}

// Every sampled instruction, most-sampled first; ties keep the order the trace
// lists them in, so the ranking is the same from one call to the next.
std::vector<PcInstructionSamples>
RankPcSamples(const PcSamplingData& data)
{
    std::unordered_map<uint64_t, std::string> reason_names;
    reason_names.reserve(data.pc_sample_stall_reason_lookups.size());
    for(const PcSampleStallReasonLookup& lookup : data.pc_sample_stall_reason_lookups)
    {
        reason_names.emplace(lookup.pc_sample_stall_reason_lookup_uuid, lookup.text);
    }

    std::unordered_map<uint64_t, std::vector<const PcSampleStallReason*>>
        reasons_by_state;
    for(const PcSampleStallReason& reason : data.pc_sample_stall_reasons)
    {
        reasons_by_state[reason.pc_sample_state_uuid].push_back(&reason);
    }

    std::vector<PcInstructionSamples>    ranked;
    std::unordered_map<uint64_t, size_t> index_by_instruction;
    for(const PcSampleState& state : data.pc_sample_states)
    {
        auto found = index_by_instruction.find(state.instruction_uuid);
        if(found == index_by_instruction.end())
        {
            found =
                index_by_instruction.emplace(state.instruction_uuid, ranked.size()).first;
            ranked.emplace_back();
            ranked.back().instruction_uuid = state.instruction_uuid;
        }
        PcInstructionSamples& entry = ranked[found->second];
        entry.total += state.total_count;
        // One state without measured progress leaves the whole instruction
        // without a split, and the ISA View then shows neither its counts nor
        // its reasons, so neither is kept here.
        if(!entry.progress_known)
        {
            continue;
        }
        if(!state.issue_count || !state.stall_count)
        {
            entry.progress_known = false;
            entry.issued         = 0;
            entry.stalled        = 0;
            entry.reasons.clear();
            continue;
        }
        entry.issued += *state.issue_count;
        entry.stalled += *state.stall_count;

        std::map<std::string, uint64_t> state_reasons;
        auto reasons = reasons_by_state.find(state.pc_sample_state_uuid);
        if(reasons != reasons_by_state.end())
        {
            for(const PcSampleStallReason* reason : reasons->second)
            {
                state_reasons[StallReasonName(
                    reason_names, reason->pc_sample_stall_reason_lookup_uuid)] +=
                    reason->count;
            }
        }
        DropIssuedOtherWait(state, state_reasons);
        for(const std::pair<const std::string, uint64_t>& reason : state_reasons)
        {
            entry.reasons[reason.first] += reason.second;
        }
    }
    std::stable_sort(ranked.begin(), ranked.end(),
                     [](const PcInstructionSamples& a, const PcInstructionSamples& b) {
                         return a.total > b.total;
                     });
    return ranked;
}

// The first file the listed instructions map to whose line table has not been
// read yet, or zero once every one of them has.
uint64_t
NextSourceFileToRead(const PcSamplingData&                      data,
                     const WorkloadSourceSamplingData&          workload_data,
                     const std::vector<PcInstructionSamples>&   ranked,
                     const IsaDataBuilder::HighestSourceFrames& located, size_t shown)
{
    std::vector<uint64_t> files;
    for(size_t i = 0; i < shown && files.size() < ASSISTANT_PC_MAX_SOURCE_FILES; ++i)
    {
        auto found = located.find(ranked[i].instruction_uuid);
        // A frame with an unknown line has no text to read from its file.
        if(found == located.end() || found->second.source_file_uuid == 0 ||
           found->second.source_line_uuid == 0 ||
           std::find(files.begin(), files.end(), found->second.source_file_uuid) !=
               files.end())
        {
            continue;
        }
        files.push_back(found->second.source_file_uuid);
    }
    for(uint64_t file : files)
    {
        // A file that failed is settled for this call too, or the re-entry
        // after the failure would fetch it again until the wait timed out.
        // The next call clears source_files_failed and tries it once more.
        const SourceFile* cached_file = workload_data.FindSourceFile(file);
        if((!cached_file || !cached_file->source_lines_loaded) &&
           std::find(data.source_files_failed.begin(), data.source_files_failed.end(),
                     file) == data.source_files_failed.end())
        {
            return file;
        }
    }
    return 0;
}

// Reasons most common first, each against the samples it is a share of.
std::vector<std::pair<std::string, uint64_t>>
OrderedReasons(const std::map<std::string, uint64_t>& reasons)
{
    std::vector<std::pair<std::string, uint64_t>> ordered(reasons.begin(), reasons.end());
    std::stable_sort(
        ordered.begin(), ordered.end(),
        [](const std::pair<std::string, uint64_t>& a,
           const std::pair<std::string, uint64_t>& b) { return a.second > b.second; });
    return ordered;
}

// A path's last component, which is how rows name their file; the full paths
// are listed once underneath them.
std::string
FileName(const std::string& path)
{
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string
FormatPcSamples(const WorkloadInfo& workload, const KernelInfo& kernel,
                const std::vector<PcInstructionSamples>&   ranked,
                const IsaDataBuilder::HighestSourceFrames& located, size_t shown)
{
    const PcSamplingData& data = kernel.pc_sampling_data;

    std::unordered_map<uint64_t, const std::string*> isa_by_instruction;
    for(const CodeObjectStore& code_object : data.code_objects)
    {
        for(const KernelSymbol& symbol : code_object.kernel_symbols)
        {
            for(const InstructionLine& line : symbol.instruction_lines)
            {
                isa_by_instruction.emplace(line.instruction_uuid, &line.instruction);
            }
        }
    }
    std::unordered_map<uint64_t, const SourceFile*> files_by_uuid;
    std::unordered_map<uint64_t, const SourceLine*> lines_by_uuid;
    for(const SourceFile& kernel_file : data.source_files)
    {
        const SourceFile* file =
            workload.source_sampling_data.FindSourceFile(kernel_file.source_file_uuid);
        if(!file)
        {
            file = &kernel_file;
        }
        files_by_uuid.emplace(file->source_file_uuid, file);
        for(const SourceLine& line : file->source_lines)
        {
            lines_by_uuid.emplace(line.source_line_uuid, &line);
        }
    }

    uint64_t                        total            = 0;
    uint64_t                        issued           = 0;
    uint64_t                        stalled          = 0;
    uint64_t                        progress_samples = 0;
    bool                            any_progress     = false;
    bool                            all_progress     = true;
    std::map<std::string, uint64_t> reasons;
    for(const PcInstructionSamples& entry : ranked)
    {
        total += entry.total;
        if(entry.progress_known)
        {
            any_progress = true;
            issued += entry.issued;
            stalled += entry.stalled;
            progress_samples += entry.total;
        }
        else
        {
            all_progress = false;
        }
        for(const std::pair<const std::string, uint64_t>& reason : entry.reasons)
        {
            reasons[reason.first] += reason.second;
        }
    }

    std::ostringstream out;
    out << "workload_id: " << workload.id << "\n";
    out << "kernel_id: " << kernel.id << "\n";
    out << "kernel_name: " << ShortKernelName(kernel.name) << "\n";
    out << "samples_total: " << total << "\n";
    if(all_progress)
    {
        out << "samples_issued: " << issued << " (" << FormatPercentOf(issued, total)
            << "%)\n";
        out << "samples_stalled: " << stalled << " (" << FormatPercentOf(stalled, total)
            << "%)\n";
    }
    else if(!any_progress)
    {
        out << "samples_issued: n/a\n";
        out << "samples_stalled: n/a\n";
    }
    else
    {
        out << "samples_issued: " << issued << " ("
            << FormatPercentOf(issued, progress_samples)
            << "% of samples that recorded progress)\n";
        out << "samples_stalled: " << stalled << " ("
            << FormatPercentOf(stalled, progress_samples)
            << "% of samples that recorded progress)\n";
    }
    out << "sampled_instructions: " << ranked.size() << "\n";
    if(!reasons.empty())
    {
        out << "reasons_all_samples:\n";
        for(const std::pair<std::string, uint64_t>& reason : OrderedReasons(reasons))
        {
            out << "  " << reason.first << ": " << reason.second << " ("
                << FormatPercentOf(reason.second, total) << "%)\n";
        }
    }

    std::vector<const SourceFile*> files_named;
    uint64_t                       listed = 0;
    out << "top_instructions:\n";
    for(size_t i = 0; i < shown; ++i)
    {
        const PcInstructionSamples& entry = ranked[i];
        listed += entry.total;

        std::string at = "?";
        std::string code;
        auto        where = located.find(entry.instruction_uuid);
        if(where != located.end())
        {
            auto       file     = files_by_uuid.find(where->second.source_file_uuid);
            auto       line     = lines_by_uuid.find(where->second.source_line_uuid);
            const bool has_file = file != files_by_uuid.end();
            const bool has_line = line != lines_by_uuid.end();
            const bool numbered = has_line && line->second->line_number != 0;
            at =
                (has_file ? FileName(file->second->file_path) : std::string("?")) + ":" +
                (numbered ? std::to_string(line->second->line_number) : std::string("?"));
            if(has_file && std::find(files_named.begin(), files_named.end(),
                                     file->second) == files_named.end())
            {
                files_named.push_back(file->second);
            }
            if(has_line)
            {
                code = Core::String::trim_copy(line->second->content);
                if(code.size() > ASSISTANT_PC_MAX_CODE_CHARS)
                {
                    code.resize(
                        Core::String::utf8_floor(code, ASSISTANT_PC_MAX_CODE_CHARS));
                    code += "...";
                }
            }
        }
        auto isa = isa_by_instruction.find(entry.instruction_uuid);

        out << "  " << (i + 1) << ". samples=" << entry.total << " ("
            << FormatPercentOf(entry.total, total) << "%) issued="
            << (entry.progress_known ? std::to_string(entry.issued) : "n/a")
            << " stalled="
            << (entry.progress_known ? std::to_string(entry.stalled) : "n/a")
            << " at=" << at << " isa=\""
            << (isa != isa_by_instruction.end() ? *isa->second : std::string("?"))
            << "\"";
        const std::vector<std::pair<std::string, uint64_t>> own =
            OrderedReasons(entry.reasons);
        for(size_t r = 0; r < own.size() && r < ASSISTANT_PC_REASONS_PER_INSTRUCTION; ++r)
        {
            out << (r == 0 ? " reasons: " : " ") << own[r].first << "=" << own[r].second;
        }
        if(!code.empty())
        {
            out << " code=\"" << code << "\"";
        }
        out << "\n";
    }
    if(ranked.size() > shown)
    {
        out << "  ... " << (ranked.size() - shown) << " more sampled instructions hold "
            << (total - listed) << " samples\n";
    }
    if(!files_named.empty())
    {
        out << "source_files:\n";
        for(const SourceFile* file : files_named)
        {
            out << "  " << FileName(file->file_path) << " = " << file->file_path << "\n";
        }
    }
    if(!all_progress)
    {
        out << "note: issued and stalled counts were not recorded for every sampled "
               "instruction. Lines that lack them say n/a and list no stall reasons, "
               "as the ISA View shows them"
            << (any_progress ? ", and the totals above leave those instructions out.\n"
                             : ", so those totals are omitted.\n");
    }
    if(!data.stall_details_loaded)
    {
        out << "note: the stall reasons could not be read, so samples are counted but "
               "no reasons are listed. That is a failed read, not samples without a "
               "reason.\n";
    }
    if(data.isa_state != PcSamplingLayerState::kRead)
    {
        out << "note: the ISA text could not be read, so instructions show as ?.\n";
    }
    if(data.source_state != PcSamplingLayerState::kRead)
    {
        out << "note: the source mapping could not be read, so no lines are named.\n";
    }
    else
    {
        // Only the files a listed instruction sits in: a failure elsewhere,
        // the ISA View's included, changes nothing in this answer.
        std::vector<const SourceFile*> unread;
        for(const SourceFile* file : files_named)
        {
            if(!file->source_lines_loaded &&
               std::find(data.source_files_failed.begin(), data.source_files_failed.end(),
                         file->source_file_uuid) != data.source_files_failed.end())
            {
                unread.push_back(file);
            }
        }
        if(!unread.empty())
        {
            out << "note: the lines of";
            for(size_t i = 0; i < unread.size(); ++i)
            {
                out << (i == 0 ? " " : ", ") << FileName(unread[i]->file_path);
            }
            out << " could not be read, so instructions there show a line of ?. Say "
                   "so rather than guessing at the line.\n";
        }
    }
    out << "note: a sample is where one wave was when the profiler looked, so where "
           "samples pile up is where the kernel spends its time. Stalled samples on an "
           "s_waitcnt are waves waiting for memory operations issued before it; stalled "
           "samples on a load or store itself mean the memory pipeline was not taking "
           "new work. Samples say where the time went, not why memory was slow - "
           "coalescing and cache behaviour need the hardware counter capture.\n";
    return TrimComputeResult(out.str());
}

/*
 * Where one kernel's waves were when the profiler sampled them. PC sampling is
 * a capture of its own, so a trace either has it or it does not: this reads it
 * when it is there and says plainly when it is not.
 */
AssistantToolStartResult
ToolKernelPcSamples(const AssistantToolContext& context, const jt::Json& args,
                    const std::string&)
{
    std::string         error;
    const WorkloadInfo* workload = ResolveWorkload(context, args, error);
    if(workload == nullptr)
    {
        return DoneResult(error, "Unknown workload");
    }

    bool              named  = false;
    const KernelInfo* kernel = ResolveKernel(context, *workload, args, named, error);
    if(kernel == nullptr)
    {
        return DoneResult(named
                              ? error
                              : "kernel_pc_samples needs a kernel_id or kernel_name. "
                                "Call list_kernels for the ids.",
                          "No kernel");
    }

    // The counts come first: they are what says whether there is anything to
    // read at all, and a kernel without samples needs neither other layer.
    // A fresh call clears files a previous read failed on, so they are tried
    // again; a re-entry keeps them, or the failure would be fetched in a loop.
    KernelInfo* mutable_kernel =
        Model(context).GetKernelInfoMutable(workload->id, kernel->id);
    if(mutable_kernel == nullptr)
    {
        return DoneResult("That kernel is no longer loaded.", "No kernel");
    }
    PcSamplingData& data = mutable_kernel->pc_sampling_data;
    if(!PcReadContinuing(context.data_provider, workload->id, kernel->id))
    {
        data.source_files_failed.clear();
    }

    if(PcLayerOutstanding(data.stalls_state, PcSamplingLayer::kStalls))
    {
        return ReadPcSamplingLayer(context, *workload, *kernel, PcSamplingLayer::kStalls,
                                   0);
    }
    if(data.stalls_state == PcSamplingLayerState::kUnsupported)
    {
        return DoneResult(ASSISTANT_PC_SAMPLES_UNSUPPORTED, "No PC samples");
    }
    // A stalls read can fail after its sample counts landed; those stay
    // readable, so only a read that brought back no counts is a failure here.
    if(data.stalls_state == PcSamplingLayerState::kFailed && !data.sample_states_loaded)
    {
        return DoneResult(
            "The PC samples for that kernel could not be read. That is an error "
            "reading the trace, not a sign it has no samples - tell the user the "
            "read failed rather than that the capture has none.",
            "PC samples unreadable");
    }
    if(data.pc_sample_states.empty())
    {
        return DoneResult(ASSISTANT_NO_PC_SAMPLES, "No PC samples");
    }

    const uint64_t workload_request_id =
        DataProvider::WorkloadSourceSamplingRequestId(workload->id);
    const PcSamplingLayerState workload_state = workload->source_sampling_data.state;
    if(context.data_provider->IsRequestPending(workload_request_id))
    {
        return WaitForPcSamplingRequest(workload_request_id);
    }
    if(!g_pc_read_attempt.workload_source &&
       (workload_state == PcSamplingLayerState::kNotRead ||
        workload_state == PcSamplingLayerState::kFailed))
    {
        g_pc_read_attempt.workload_source = true;
        if(context.data_provider->FetchWorkloadSourceSampling(workload->id))
        {
            return WaitForPcSamplingRequest(workload_request_id);
        }
    }

    if(PcLayerOutstanding(data.isa_state, PcSamplingLayer::kIsa))
    {
        return ReadPcSamplingLayer(context, *workload, *kernel, PcSamplingLayer::kIsa, 0);
    }
    if(PcLayerOutstanding(data.source_state, PcSamplingLayer::kSource))
    {
        return ReadPcSamplingLayer(context, *workload, *kernel, PcSamplingLayer::kSource,
                                   0);
    }

    const int32_t requested = JsonUtils::GetInt(
        args, "limit", static_cast<int32_t>(ASSISTANT_PC_DEFAULT_INSTRUCTIONS));
    const size_t limit = requested <= 0 ? ASSISTANT_PC_DEFAULT_INSTRUCTIONS
                                        : std::min(static_cast<size_t>(requested),
                                                   ASSISTANT_PC_MAX_INSTRUCTIONS);

    const std::vector<PcInstructionSamples> ranked = RankPcSamples(data);
    const size_t                            shown  = std::min(ranked.size(), limit);
    const IsaDataBuilder::HighestSourceFrames located =
        IsaDataBuilder::BuildHighestSourceFrames(data);
    if(data.source_state == PcSamplingLayerState::kRead)
    {
        const uint64_t unread =
            NextSourceFileToRead(data, workload->source_sampling_data, ranked, located, shown);
        if(unread != 0)
        {
            return ReadPcSamplingLayer(context, *workload, *kernel,
                                       PcSamplingLayer::kSource, unread);
        }
    }

    return DoneResult(FormatPcSamples(*workload, *kernel, ranked, located, shown),
                      "Read the PC samples");
}

const AssistantToolEntry k_compute_tool_handlers[] = {
    { "compute_overview", ToolComputeOverview },
    { "list_kernels", ToolListKernels },
    { "kernel_summary", ToolKernelSummary },
    { "list_metrics", ToolListMetrics },
    { "kernel_roofline", ToolKernelRoofline },
    { "kernel_triage", ToolKernelTriage },
    { "get_metrics", ToolGetMetrics },
    { "kernel_pc_samples", ToolKernelPcSamples },
};

}  // namespace

void
ResetAssistantPcRead()
{
    g_pc_read_attempt = PcReadAttempt{};
}

// The compute half of the tool set, for StartAssistantTool to search.
AssistantToolTable
GetAssistantComputeToolHandlers()
{
    AssistantToolTable table;
    table.entries = k_compute_tool_handlers;
    table.count   = sizeof(k_compute_tool_handlers) / sizeof(k_compute_tool_handlers[0]);
    return table;
}

/*
 * Formats the metric values that just landed in the assistant's own store.
 *
 * Walks the catalogue rather than the store's own flat list so the output comes
 * out in category/table/entry order and carries each metric's name and unit.
 * The store was cleared before the fetch, so an entry with a value here is one
 * this call asked for.
 */
std::string
FinishAssistantComputeFetch(const AssistantToolContext& context,
                            const AssistantFetchState&  fetch)
{
    ComputeDataModel&   model    = context.data_provider->ComputeModel();
    const WorkloadInfo* workload = model.GetWorkload(fetch.workload_id);
    if(workload == nullptr)
    {
        return "That workload is no longer loaded.";
    }
    // A failed read leaves the store as empty as a read of metrics the trace
    // lacks, and the prompt tells the model to take an empty result as the
    // latter, so the two have to be told apart here.
    if(!context.data_provider->LastMetricsFetchSucceeded(
           DataProvider::ASSISTANT_CLIENT_ID))
    {
        return "The metric query failed, so nothing was read. That is an error reading "
               "the trace, not a sign it lacks these metrics - tell the user the read "
               "failed rather than drawing anything from the gap.";
    }

    const bool     workload_scope = fetch.kernel_id == ASSISTANT_COMPUTE_WORKLOAD_SCOPE;
    const uint64_t store_id       = DataProvider::ASSISTANT_CLIENT_ID;

    std::ostringstream out;
    out << "workload_id: " << workload->id << "\n";
    if(workload_scope)
    {
        out << "scope: workload\n";
    }
    else
    {
        const KernelInfo* kernel = model.GetKernelInfo(workload->id, fetch.kernel_id);
        out << "scope: kernel\n";
        out << "kernel_id: " << fetch.kernel_id << "\n";
        if(kernel != nullptr)
        {
            out << "kernel_name: " << ShortKernelName(kernel->name) << "\n";
        }
    }

    // The tables go to a stream of their own so the kernel_triage note about
    // empty ones can sit above them, where a long panel's trim cannot cut it.
    std::ostringstream       tables;
    std::vector<std::string> printed_tables;
    std::vector<std::string> empty_tables;
    size_t                   printed = 0;
    for(const AvailableMetrics::Category* category : workload->available_metrics
                                                         .ordered_categories)
    {
        if(category == nullptr)
        {
            continue;
        }
        for(const AvailableMetrics::Table* table : category->ordered_tables)
        {
            if(table == nullptr)
            {
                continue;
            }
            std::ostringstream table_out;
            bool               table_has_rows = false;

            for(const AvailableMetrics::Entry* entry : table->ordered_entries)
            {
                if(entry == nullptr)
                {
                    continue;
                }
                const std::shared_ptr<MetricValue> value =
                    workload_scope
                        ? model.GetWorkloadMetricValue(store_id, workload->id,
                                                       category->id, table->id, entry->id)
                        : model.GetKernelMetricValue(store_id, fetch.kernel_id,
                                                     category->id, table->id, entry->id);
                if(value == nullptr || value->values.empty())
                {
                    continue;
                }

                table_has_rows = true;
                ++printed;
                table_out << "    " << category->id << "." << table->id << "."
                          << entry->id << "  " << entry->name;
                if(!entry->unit.empty())
                {
                    table_out << " [" << entry->unit << "]";
                }
                table_out << ":";

                // Print in the table's own value-name order; MetricValue::values
                // is unordered, so iterating it directly would reorder the
                // columns from one answer to the next.
                bool any = false;
                for(const std::string& value_name : table->value_names)
                {
                    const std::unordered_map<std::string, double>::const_iterator found =
                        value->values.find(value_name);
                    if(found != value->values.end())
                    {
                        table_out << " " << value_name << "="
                                  << FormatMetricNumber(found->second);
                        any = true;
                    }
                }
                if(!any)
                {
                    for(const std::pair<const std::string, double>& pair : value->values)
                    {
                        table_out << " " << pair.first << "="
                                  << FormatMetricNumber(pair.second);
                    }
                }
                table_out << "\n";
            }

            if(table_has_rows)
            {
                tables << "  " << category->name << " / " << table->name << "\n";
                tables << table_out.str();
            }
            if(fetch.compute_triage)
            {
                (table_has_rows ? printed_tables : empty_tables)
                    .push_back(Core::String::to_lower_copy(table->name));
            }
        }
    }

    if(printed == 0)
    {
        return out.str() +
               "No values came back for those metric ids. The catalogue lists them, but "
               "this trace recorded no values for them at this scope - say so rather "
               "than retrying. Workload-scope values also need a newer compute schema "
               "than some traces carry.\n";
    }

    // Matched by name, as CollectTriageSelectors does: two tables sharing a
    // name count as read when either returned values.
    bool any_empty = false;
    for(const char* name : ASSISTANT_TRIAGE_TABLE_NAMES)
    {
        const std::string wanted = Core::String::to_lower_copy(name);
        if(std::find(empty_tables.begin(), empty_tables.end(), wanted) ==
               empty_tables.end() ||
           std::find(printed_tables.begin(), printed_tables.end(), wanted) !=
               printed_tables.end())
        {
            continue;
        }
        out << (any_empty ? ", \"" : "note: no values for this kernel in \"") << name
            << "\"";
        any_empty = true;
    }
    if(any_empty)
    {
        out << ". Those tables exist in this workload but returned nothing here - the "
               "kernel may not use that hardware or the counters were not collected. "
               "Not a measured zero and not a sign of health.\n";
    }

    out << tables.str();
    out << "metrics_returned: " << printed << "\n";
    return TrimComputeResult(out.str());
}

/*
 * The short compute description the model sees before it asks anything.
 *
 * Deliberately incomplete in the same way the system briefing is: it carries
 * the shape of the trace, but no kernel names and no metric values, so
 * answering from it alone is visibly guessing. The toolbar selection is left
 * out: the combo picks the first kernel on open whether or not the user did.
 */
std::string
BuildAssistantComputeBriefing(const AssistantToolContext& context)
{
    ComputeDataModel& model = context.data_provider->ComputeModel();

    std::ostringstream out;
    out << "trace_name: " << context.trace_name << "\n";
    out << "kind: compute_trace\n";

    const std::vector<const WorkloadInfo*>& workloads = model.GetWorkloadList();
    out << "workload_count: " << workloads.size() << "\n";
    if(workloads.size() > 1)
    {
        out << "workloads:\n";
        for(const WorkloadInfo* listed : workloads)
        {
            if(listed != nullptr)
            {
                out << "  workload_id=" << listed->id << " kernels="
                    << listed->ordered_kernels.size() << " name=\"" << listed->name
                    << "\"\n";
            }
        }
        out << "note: pass workload_id on every call. Kernel names and metric values "
               "are NOT in this briefing - compute_overview with a workload_id shows "
               "them.\n";
        return out.str();
    }

    const WorkloadInfo* workload = workloads.empty() ? nullptr : workloads.front();
    if(workload == nullptr)
    {
        out << "note: no workload is loaded yet.\n";
        return out.str();
    }

    out << "workload_id: " << workload->id << "\n";
    out << "workload_name: " << workload->name << "\n";
    out << "kernel_count: " << workload->ordered_kernels.size() << "\n";
    out << "metric_count: " << workload->available_metrics.list.size() << "\n";

    // The GPU decides which metrics exist at all, so it is worth the tokens
    // here even though compute_overview repeats it.
    if(workload->system_info.size() == 2 &&
       workload->system_info[0].size() == workload->system_info[1].size())
    {
        for(size_t i = 0; i < workload->system_info[0].size(); ++i)
        {
            const std::string key = Core::String::to_lower_copy(workload->system_info[0][i]);
            if(key.find("gpu") != std::string::npos ||
               key.find("arch") != std::string::npos ||
               key.find("cu") != std::string::npos)
            {
                out << "  " << workload->system_info[0][i] << ": "
                    << workload->system_info[1][i] << "\n";
            }
        }
    }

    out << "note: kernel names, dispatch statistics, and hardware metric values are "
           "NOT in this briefing. Call compute_overview, list_kernels, kernel_triage, "
           "and get_metrics to see them.\n";
    return out.str();
}

#else

// Compute support is not built in, so no compute tool reaches the model. The
// accessors still exist because the dispatcher, the briefing and the panel call
// them without knowing whether it is.
AssistantToolTable
GetAssistantComputeToolHandlers()
{
    AssistantToolTable table;
    return table;
}

std::string
FinishAssistantComputeFetch(const AssistantToolContext&, const AssistantFetchState&)
{
    return "This build of Ask Optiq does not read compute traces.";
}

std::string
BuildAssistantComputeBriefing(const AssistantToolContext& context)
{
    return "trace_name: " + context.trace_name +
           "\nkind: compute_trace\nnote: this build of Ask Optiq reads system traces "
           "only, so none of its tools can read this one. Tell the user to open a "
           "system trace to ask about it.\n";
}

void
ResetAssistantPcRead()
{}

#endif  // ROCPROFVIS_ENABLE_AGENTIC_COMPUTE

}  // namespace View
}  // namespace RocProfVis
