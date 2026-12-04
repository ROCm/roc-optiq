// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#ifdef ROCPROFVIS_PROFILER_HUB_ENABLED

// #include "rocprofvis_db_profiler_hub_client.h"
#include "rocprofvis_db_systems.h"
// #include "profiler_hub_lib_interface.h"
#include "rocprofvis_db_profiler_hub_ext.h"
#include "rocprofvis_db_table_processor.h"
#include <profiler-hub/c/profiler_hub.h>
#include <profiler-hub/c/profiler_hub_types.h>
#include <mutex>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace DataModel
{
typedef std::unordered_map<rocprofvis_db_string_id_t, rocprofvis_dm_index_t,
                           rocprofvis_db_string_id_hash_t>
    string_index_map_t;

typedef struct ProfilerHubTableHandler
{
    rocprofvis_dm_table_t           handle;
    uint32_t                        chunk;
    Future*                         dm_future;
    ph_future_t                     ph_future;
    rocprofvis_dm_event_operation_t op;
    DbInstance*                     instance;
} ProfilerHubTableHandler;

class ProfilerHub : public SystemDatabase
{
public:
    // Database constructor
    // @param path - full path to database file
    ProfilerHub(rocprofvis_db_filename_t path)
    : SystemDatabase(path)
    , m_ph_trace(nullptr)
    , m_table_processor{ TableProcessor(this), TableProcessor(this),
                         TableProcessor(this) }
    {}
    // Database constructor for several files opened on the same timeline
    // @param path - path reported as the trace path, normally the first of @p files
    // @param files - files chosen to be opened together. Each one is probed, and only
    //                the files the profiler hub supports are kept as source files.
    //                Duplicates are ignored. Open() fails when none is supported.
    ProfilerHub(rocprofvis_db_filename_t path, const std::vector<std::string>& files);
    // True when the profiler hub can open every one of @p files as a trace.
    static bool CanOpenAll(const std::vector<std::string>& files);
    // ProfilerHub destructor, must be defined as virtual to free resources of derived
    // classes
    virtual ~ProfilerHub() { Close(); }
    // Method to open sqlite database
    // @return status of operation
    rocprofvis_dm_result_t Open() override;
    bool IsSourceFile(rocprofvis_dm_charptr_t path) override;
    // Method to close sqlite database
    // @return status of operation
    rocprofvis_dm_result_t      Close() override;
    void                        InterruptQuery(void* connection) override {};
    static rocprofvis_db_type_t Detect(rocprofvis_db_filename_t filename);

protected:
    rocprofvis_dm_result_t BuildTableQuery(
        rocprofvis_dm_table_use_case_enum_t use_case, rocprofvis_dm_timestamp_t start,
        rocprofvis_dm_timestamp_t end, rocprofvis_db_num_of_tracks_t num,
        rocprofvis_db_track_selection_t  tracks,
        rocprofvis_dm_query_criteria_ptr source_filter, rocprofvis_dm_charptr_t filter,
        rocprofvis_dm_charptr_t group, rocprofvis_dm_charptr_t group_cols,
        rocprofvis_dm_charptr_t sort_column, rocprofvis_dm_sort_order_t sort_order,
        uint64_t max_count, uint64_t offset, bool count_only,
        rocprofvis_dm_string_t& query) override;

    rocprofvis_dm_result_t BuildEventSearchQuery(
        rocprofvis_dm_timestamp_t start, rocprofvis_dm_timestamp_t end,
        rocprofvis_db_num_of_tracks_t num, rocprofvis_db_track_selection_t ops,
        rocprofvis_dm_query_criteria_ptr         source_filter,
        rocprofvis_dm_charptr_t filter,
        rocprofvis_dm_num_string_table_filters_t num_string_table_filters,
        rocprofvis_dm_string_table_filters_t string_table_filters, bool include_substring,
        bool include_category, bool partial_matching, rocprofvis_dm_charptr_t sort_column,
        rocprofvis_dm_sort_order_t sort_order, uint64_t max_count, uint64_t offset,
        bool count_only, rocprofvis_dm_string_t& query) override;

    rocprofvis_dm_result_t SaveTrimmedData(rocprofvis_dm_timestamp_t start,
                                           rocprofvis_dm_timestamp_t end,
                                           rocprofvis_dm_charptr_t   new_db_path,
                                           Future*                   future) override;

    rocprofvis_dm_result_t ReadTraceMetadata(Future* object) override;

    rocprofvis_dm_result_t Cleanup(Future* future, bool rebuild) override;

    rocprofvis_dm_result_t ReadFlowTraceInfo(rocprofvis_dm_event_id_t event_id,
                                             Future*                  object) override;

    rocprofvis_dm_result_t ReadStackTraceInfo(rocprofvis_dm_event_id_t event_id,
                                              Future*                  object) override;

    rocprofvis_dm_result_t ReadExtEventInfo(rocprofvis_dm_event_id_t event_id,
                                            Future*                  object) override;

    rocprofvis_dm_result_t ReadTraceSlice(rocprofvis_dm_timestamp_t            start,
                                          rocprofvis_dm_timestamp_t            end,
                                          rocprofvis_dm_hashed_timestamp_tag_t tag,
                                          rocprofvis_db_num_of_tracks_t        num,
                                          rocprofvis_db_track_selection_t      tracks,
                                          Future* object) override;

    rocprofvis_dm_result_t ReadTracePMCSlice(rocprofvis_dm_timestamp_t            start,
                                             rocprofvis_dm_timestamp_t            end,
                                             rocprofvis_dm_hashed_timestamp_tag_t tag,
                                             rocprofvis_db_track_selection_t      track,
                                             bool left_neighbor, bool right_neighbor,
                                             Future* object) override;

    rocprofvis_dm_result_t GetEventTablesAsync(
        std::vector<std::pair<DbInstance*, std::string>>& queries, Future* parent,
        rocprofvis_dm_handle_t handle, RpvCallback callback) override;

    rocprofvis_dm_result_t SummarizeNameDurations(
        const std::vector<rocprofvis_db_duration_summary_query_t>& queries,
        Future* future, std::vector<rocprofvis_db_name_duration_t>& rows) override;

    bool EventSummaryInSqlite() const override { return true; }

    bool ReuseSearchQueryRows() const override { return true; }

    rocprofvis_dm_result_t RemapStringId(uint64_t id, rocprofvis_db_string_type_t type,
                                         uint32_t node, uint64_t& result) override;

    void GetTrackIdentifierIndices(
        int column_index, char** azColName,
        rocprofvis_db_track_descriptor_t& track_ids_indices) override;

    bool FindTrack(rocprofvis_dm_track_category_t category, uint64_t id_process,
                   uint64_t id_subprocess, uint32_t db_instance,
                   uint32_t& out_track) override;

    StringTable& DbFiles() { return m_db_files; }

    // @param order_id - position of the track on the timeline
    rocprofvis_dm_result_t AddTrack(ph_track_t& track, DbInstance* db_instance,
                                    uint32_t order_id);
    rocprofvis_dm_result_t ProcessTrack(rocprofvis_dm_track_params_t& track_params);

    //--------------------------------------Table
    // accessors-----------------------------------------------------------------
    std::string TableColumnText(void* func, void* handle, char** azColName,
                                int index) override;
    int TableColumnInt(void* func, void* handle, char** azColName, int index) override;
    int64_t TableColumnInt64(void* func, void* handle, char** azColName,
                             int index) override;
    double  TableColumnDouble(void* func, void* handle, char** azColName,
                              int index) override;

private:
    // Reads a yaml manifest and returns the trace files it lists. Returns false when
    // @p filename is not a usable manifest. Parses the file on every call, so
    // instance code should use SourceFiles() instead.
    static bool HubYamlFiles(const std::string& filename, std::vector<std::string>& files);
    // The trace files of this database: the files listed by the yaml manifest, or the
    // opened path itself when it is not a manifest. Resolved once on first use.
    // Thread safe. The reference stays valid for the life of the object.
    const std::vector<std::string>& SourceFiles();
    void IdentificatorNamesUpdate(rocprofvis_dm_track_params_t& track_params);
    static bool RegionTracks(rocprofvis_dm_track_category_t category);
    static bool GpuTracks(rocprofvis_dm_track_category_t category);
    static bool GpuAndPMCTracks(rocprofvis_dm_track_category_t category);
    void LoadInformationCatalog(const ph_node_t& node, uint32_t source_index);
    rocprofvis_dm_result_t LoadStringCatalog(uint32_t node);
    static void ImportCatalogText(uint64_t id, const char* text, void* user_data);
    rocprofvis_dm_result_t BuildHistogram(Future* future);

    std::string BuildSemanticSourceFilter(rocprofvis_dm_timestamp_t        start,
                                          rocprofvis_dm_timestamp_t        end,
                                          rocprofvis_db_num_of_tracks_t    num,
                                          rocprofvis_db_track_selection_t  tracks,
                                          rocprofvis_dm_query_criteria_ptr source_filter);

    std::string BuildSemanticSourceFilter(
        rocprofvis_dm_timestamp_t start, rocprofvis_dm_timestamp_t end,
        rocprofvis_db_num_of_tracks_t num, rocprofvis_db_track_selection_t tracks,
        rocprofvis_dm_query_criteria_ptr         source_filter,
        rocprofvis_dm_num_string_table_filters_t num_string_table_filters,
        rocprofvis_dm_string_table_filters_t string_table_filters, bool include_substring,
        bool include_category, bool partial_matching);

    rocprofvis_dm_result_t PopulateStreamToHardwareFlowProperties(
        uint32_t stream_track_index, uint32_t db_instance);
    rocprofvis_dm_result_t PopulateUnusedAgents(uint32_t db_instance);

    rocprofvis_dm_track_category_t GetRegionTrackCategory() override
    {
        return kRocProfVisDmRegionMainTrack;
    }

    ph_ctx*            m_ph_trace;
    std::once_flag           m_source_files_once;
    std::vector<std::string> m_source_files;
    TableProcessor     m_table_processor[kRPVTableDataTypesNum];
    StringTable        m_db_files;
    string_index_map_t m_string_index_map;
    // ProfilerHubTableRowArray m_table_rows_cache;

    inline static const rocprofvis_event_data_category_map_t
        s_rocprof_categorized_data = {
            {
                kRocProfVisDmOperationNoOp,
                {
                    { "id", kRocProfVisEventEssentialDataId },
                    { "category", kRocProfVisEventEssentialDataCategory },
                    { "name", kRocProfVisEventEssentialDataName },
                    { "start", kRocProfVisEventEssentialDataStart },
                    { "end", kRocProfVisEventEssentialDataEnd },
                    { "duration", kRocProfVisEventEssentialDataDuration },
                    { "nid", kRocProfVisEventEssentialDataNode },
                    { "pid", kRocProfVisEventEssentialDataProcess },
                    { "tid", kRocProfVisEventEssentialDataThread },
                    { "queue_name", kRocProfVisEventEssentialDataQueue },
                    { "stream_name", kRocProfVisEventEssentialDataStream },
                    { "stack_id", kRocProfVisEventEssentialDataInternal },
                    { "parent_stack_id", kRocProfVisEventEssentialDataInternal },
                    { "corr_id", kRocProfVisEventEssentialDataInternal },
                    { "stream_id", kRocProfVisEventEssentialDataInternal },
                    { "queue_id", kRocProfVisEventEssentialDataInternal },
                },
            },
            {
                kRocProfVisDmOperationDispatch,
                {
                    { "agent_type", kRocProfVisEventEssentialDataAgentType },
                    { "agent_type_index", kRocProfVisEventEssentialDataAgentIndex },
                },
            },
            {
                kRocProfVisDmOperationMemoryAllocate,
                {
                    { "agent_type", kRocProfVisEventEssentialDataAgentType },
                    { "agent_type_index", kRocProfVisEventEssentialDataAgentIndex },
                    { "type", kRocProfVisEventEssentialDataName },
                },
            },
            { kRocProfVisDmOperationMemoryCopy,
              {
                  { "dst_agent_type", kRocProfVisEventEssentialDataAgentType },
                  { "dst_agent_type_index", kRocProfVisEventEssentialDataAgentIndex },
              } }
        };

    friend class ProfilerHubClientMethods;

private:
    // A track published from the hub source stored in an event's node field.
    // Correlation, call stack, and details use it to open that file.
    uint32_t TrackOnSource(uint32_t source_index);

    // The tracks the event is drawn on, with its level on each. Empty when the event
    // is not found. start_ts is the event start in hub time.
    std::vector<ProfilerHubExtData::placement_t> EventPlacements(const ph_event_t& event,
                                                                 uint64_t start_ts,
                                                                 uint32_t db_instance,
                                                                 Future*  future);

    // Node, agent, process, and thread ids are catalog row ids local to one
    // trace. The event tables store the same row ids in their nid, pid, and tid
    // columns, so a filter id belongs to a trace only if that trace has it.
    enum class trace_identifier_t { node, agent, process, thread };
    struct source_filter_ids
    {
        bool     has_node    = false;
        bool     has_agent   = false;
        bool     has_process = false;
        bool     has_thread  = false;
        uint64_t node        = 0;
        uint64_t agent       = 0;
        uint64_t process_id  = 0;
        uint64_t thread_id   = 0;
    };
    bool IdentifierOnSource(DbInstance* instance, trace_identifier_t kind, uint64_t id);
    const char* CatalogTextAnywhere(const char* table, uint64_t row_id, const char* column);
    void RemapFilterIds(DbInstance* instance, source_filter_ids& filter);
    // Rewrite ids to this trace. A node that belongs to another trace is left
    // out so its rows stay with that trace's own summary.
    std::vector<source_filter_ids> FiltersForSource(DbInstance*              instance,
                                                    const source_filter_ids& filter);
};

}  // namespace DataModel
}  // namespace RocProfVis

#endif  // ROCPROFVIS_PROFILER_HUB_ENABLED