// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_db_profile.h"

#include <unordered_map>
#include <set>

namespace RocProfVis
{
namespace DataModel
{

// class for reading old schema Rocpd database
class RocpdDatabase : public ProfileDatabase
{
    // type of map array for string indexes remapping
    typedef std::unordered_map<uint64_t, uint32_t> string_index_map_t;
    typedef std::unordered_map<rocprofvis_dm_index_t, std::vector<rocprofvis_db_string_id_t>> string_id_map_t;

    typedef std::unordered_map<uint64_t, rocprofvis_dm_process_id> queue_pid_map_t;
    
public:
    // class constructor
    // @param path - database file path
    RocpdDatabase(rocprofvis_db_filename_t path) :
        ProfileDatabase(path), 
        m_metadata_version_control(this) {
        CreateDbNode(path);
    }
    // class destructor, not really required, unless declared as virtual
    ~RocpdDatabase()override{};
    // worker method to read trace metadata
    // @param object - future object providing asynchronous execution mechanism 
    // @return status of operation
    rocprofvis_dm_result_t  ReadTraceMetadata(
                                                Future* object) override;
    // worker method to read flow trace info
    // @param event_id - 60-bit event id and 4-bit operation type  
    // @param object - future object providing asynchronous execution mechanism 
    // @return status of operation
    rocprofvis_dm_result_t  ReadFlowTraceInfo(
                                                rocprofvis_dm_event_id_t event_id,
                                                Future* object) override;
    // worker method to read stack trace info
    // @param event_id - 60-bit event id and 4-bit operation type  
    // @param object - future object providing asynchronous execution mechanism 
    // @return status of operation
    rocprofvis_dm_result_t  ReadStackTraceInfo(
                                                rocprofvis_dm_event_id_t event_id,
                                                Future* object) override;
    // worker method to read extended info
    // @param event_id - 60-bit event id and 4-bit operation type  
    // @param object - future object providing asynchronous execution mechanism 
    // @return status of operation
    rocprofvis_dm_result_t  ReadExtEventInfo(
        rocprofvis_dm_event_id_t event_id, 
        Future* object) override;
    
    // get class memory usage
    // @return size of memory used by the class
    rocprofvis_dm_size_t GetMemoryFootprint(void) override;

    // trim database by provided start and end timestampt
    rocprofvis_dm_result_t SaveTrimmedData(rocprofvis_dm_timestamp_t start,
                                           rocprofvis_dm_timestamp_t end,
                                           rocprofvis_dm_charptr_t new_db_path,
                                           Future* future) override;

    

protected:

    // ---------------------------------- Helpers ----------------------------------------

    rocprofvis_dm_result_t RemapStringId(uint64_t id, rocprofvis_db_string_type_t type, uint32_t node, uint64_t & result) override;

    rocprofvis_dm_result_t BuildTableStringIdFilter(
                                    rocprofvis_dm_num_string_table_filters_t num_string_table_filters, 
                                    rocprofvis_dm_string_table_filters_t string_table_filters,
                                    bool include_substring,
                                    bool include_category,
                                    bool partial_matching,
                                    table_string_id_filter_map_t& filter) override;

    rocprofvis_dm_string_t GetEventOperationQuery(
        const rocprofvis_dm_event_operation_t operation) override;

    rocprofvis_dm_result_t StringIndexToId(
        rocprofvis_dm_index_t index, std::vector<rocprofvis_db_string_id_t>& id) override;

    int ProcessTrack(rocprofvis_dm_track_params_t& track_params, std::vector<rocprofvis_dm_string_t> &  newqueries) override;

    // method to remap string IDs. Main reason for remapping is older rocpd schema keeps duplicated symbols, one per GPU 
    // @param record - event record structure
    // @return status of operation
    rocprofvis_dm_result_t RemapStringIds(rocprofvis_db_record_data_t & record) override;
    rocprofvis_dm_result_t RemapStringIds(rocprofvis_db_flow_data_t& record) override;

    // method to remap single string ID. Main reason for remapping is older rocpd schema keeps duplicated symbols, one per GPU 
    // @param id - string id to be remapped
    // @return True if remapped
    const bool RemapStringIdHelper(uint64_t & id);

    std::string GetLevelSchemaHashStr();

    std::string GetCriteriaSubquery(rocprofvis_dm_query_criteria_ptr source_filter) override;

private:

    // ------------------------------SQL query callbacks--------------------------------------
    // @param data - pointer to callback caller argument
    // @param argc - number of columns in the query
    // @param argv - pointer to row values
    // @param azColName - pointer to column names  
    // @return SQLITE_OK if successful
    // 
    // sqlite3_exec callback to process string list query and add string object to Trace container
    static int CallBackAddString(void *data, int argc, sqlite3_stmt* stmt, char **azColName);
    // sqlite3_exec callback to collect Agent/Queue/Process dependency
    static int CallBackAgentToProcess(void* data, int argc, sqlite3_stmt* stmt, char** azColName);

    // map array for string indexes remapping. Main reason for remapping is older rocpd schema keeps duplicated symbols, one per GPU 
    string_index_map_t m_string_index_map; // id to index
    string_id_map_t m_string_id_map; // index to id
    queue_pid_map_t m_pid_map;
    RocpdMetadataVersionControl m_metadata_version_control;

    // ----------------------------------Query builders------------------------------------------

    rocprofvis_dm_string_t GetEventTrackQuery( const rocprofvis_dm_track_category_t category);
    rocprofvis_dm_string_t GetEventLevelQuery( const rocprofvis_dm_track_category_t category);
    rocprofvis_dm_string_t GetEventSliceQuery( const rocprofvis_dm_track_category_t category);

    // ---------------------------------- Helpers ----------------------------------------------

    const rocprofvis_event_data_category_map_t* GetCategoryEnumMap() override
    {
        return &s_rocpd_categorized_data;
    };
    rocprofvis_dm_track_category_t GetRegionTrackCategory() override 
    {
        return kRocProfVisDmRegionTrack;
    }
    MetadataVersionControl* GetMetadataVersionControl() override 
    { 
        return &m_metadata_version_control; 
    };
    rocprofvis_dm_result_t  Cleanup(Future* future, bool rebuild) override 
    {
        return m_metadata_version_control.CleanupDatabase(future, rebuild);
    };

    rocprofvis_dm_result_t CreateIndexes();

    // --------------------------------Null value handlers-------------------------------------- 
    const rocprofvis_null_data_exceptions_int* GetNullDataExceptionsInt() override
    {
        return &s_null_data_exception_int;
    }
    const rocprofvis_null_data_exceptions_string* GetNullDataExceptionsString() override
    {
        return &s_null_data_exception_string;
    }
    const rocprofvis_null_data_exceptions_skip* GetNullDataExceptionsSkip() override
    {
        return &s_null_data_exceptions_skip;
    }



        inline static const rocprofvis_event_data_category_map_t
            s_rocpd_categorized_data = {
                {
                    kRocProfVisDmOperationNoOp,
                    {
                        { "id", kRocProfVisEventEssentialDataId },
                        { "start", kRocProfVisEventEssentialDataStart },
                        { "end", kRocProfVisEventEssentialDataEnd },
                        { "duration", kRocProfVisEventEssentialDataDuration },
                        { "sequenceId", kRocProfVisEventEssentialDataInternal },
                        { "gridX", kRocProfVisEventWorkloadData },
                        { "gridY", kRocProfVisEventWorkloadData },
                        { "gridZ", kRocProfVisEventWorkloadData },
                        { "workgroupX", kRocProfVisEventWorkloadData },
                        { "workgroupY", kRocProfVisEventWorkloadData },
                        { "workgroupZ", kRocProfVisEventWorkloadData },
                        { "groupSegmentSize", kRocProfVisEventWorkloadData },
                        { "privateSegmentSize", kRocProfVisEventWorkloadData },
                        { "size", kRocProfVisEventWorkloadData },
                        { "width", kRocProfVisEventWorkloadData },
                        { "height", kRocProfVisEventWorkloadData },
                        { "kind", kRocProfVisEventWorkloadData },
                        { "src", kRocProfVisEventWorkloadData },
                        { "dst", kRocProfVisEventWorkloadData },
                        { "srcDevice", kRocProfVisEventWorkloadData },
                        { "dstDevice", kRocProfVisEventWorkloadData },
                        { "sync", kRocProfVisEventWorkloadData },
                        { "pinned", kRocProfVisEventWorkloadData },
                    },
                },
                {
                    kRocProfVisDmOperationLaunch,
                    {
                        { "apiName", kRocProfVisEventEssentialDataName },
                        { "pid", kRocProfVisEventEssentialDataProcess },
                        { "tid", kRocProfVisEventEssentialDataThread },
                        { "stream", kRocProfVisEventEssentialDataStream },
                    },
                },
                {
                    kRocProfVisDmOperationDispatch,
                    {
                        { "opType", kRocProfVisEventEssentialDataCategory },
                        { "description", kRocProfVisEventEssentialDataName },
                        { "agent_type", kRocProfVisEventEssentialDataAgentType },
                        { "gpuId", kRocProfVisEventEssentialDataAgentIndex },
                        { "queueId", kRocProfVisEventEssentialDataQueue },
                        { "stream", kRocProfVisEventEssentialDataStream },
                        // Same string as description.
                        { "kernelName", kRocProfVisEventEssentialDataInternal },
                    }
                }
            };

         inline static const rocprofvis_null_data_exceptions_skip
            s_null_data_exceptions_skip = {

            };

        inline static const rocprofvis_null_data_exceptions_int
            s_null_data_exception_int = {

            };
        inline static const rocprofvis_null_data_exceptions_string
            s_null_data_exception_string = {

            };

        inline static SQLInsertParams s_level_schema_params = { { "eid", "INTEGER PRIMARY KEY" }, { "level", "INTEGER" }, { "parent_id", "INTEGER" }, { "event_duration", "INTEGER" } };

        friend class RocpdMetadataVersionControl;

};

}  // namespace DataModel
}  // namespace RocProfVis