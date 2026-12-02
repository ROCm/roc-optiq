// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_shared_types.h"

/*
* This interface header file cannot have any pre-compiler conditions to be successfully built by CFFI   
* Use CInterfaceTypes.h for C/C++ code
*/

#define TABLE_QUERY_PACK_OP_TYPE(rocprofvis_dm_event_operation_t_op_type) (rocprofvis_dm_event_operation_t_op_type << 28)
#define TABLE_QUERY_UNPACK_OP_TYPE(rocprofvis_dm_track_id_t_track_id) (rocprofvis_dm_track_id_t_track_id >> 28)
#define TABLE_QUERY_UNPACK_TRACK_ID(rocprofvis_dm_track_id_t_track_id) (rocprofvis_dm_track_id_t_track_id & 0x0FFFFFFF)

/*******************************Types******************************/

typedef 	void* 		                  rocprofvis_dm_handle_t;                       // Any data model object handle
typedef     rocprofvis_dm_handle_t        rocprofvis_dm_trace_t;                        // Trace object handle
typedef     rocprofvis_dm_handle_t        rocprofvis_dm_database_t;                     // Database object handle
typedef     rocprofvis_dm_handle_t        rocprofvis_dm_track_t;                        // Track object handle
typedef     rocprofvis_dm_handle_t        rocprofvis_dm_slice_t;                        // Time slice object handle
typedef     rocprofvis_dm_handle_t        rocprofvis_dm_flowtrace_t;                    // Flow trace object handle
typedef     rocprofvis_dm_handle_t        rocprofvis_dm_stacktrace_t;                   // Stack trace object handle
typedef     rocprofvis_dm_handle_t        rocprofvis_dm_extdata_t;                      // External data object handle
typedef     rocprofvis_dm_handle_t        rocprofvis_dm_table_t;                        // Table object handle
typedef     rocprofvis_dm_handle_t        rocprofvis_dm_table_row_t;                    // Table row object handle
typedef     rocprofvis_dm_handle_t        rocprofvis_dm_topology_node;                  // Topology node handle
typedef     rocprofvis_dm_handle_t        rocprofvis_dm_eventgroups_t;                  // Event groups object handle
typedef     uint32_t                      rocprofvis_dm_index_t;                        // Any data model array index, assuming array sizes will not exceed 32-bit value
typedef     uint64_t                      rocprofvis_dm_timestamp_t;                    // Timestamp
typedef     uint64_t                      rocprofvis_dm_hashed_timestamp;               // Hashed timestamp consisting of start and end timestamps plus user tag.
typedef     uint32_t                      rocprofvis_dm_property_t;                     // any property enumeration
typedef     uint64_t                      rocprofvis_dm_property_index_t;               // index of an indexed property
typedef     const char*                   rocprofvis_dm_json_blob_t;                    // json blob string
typedef     uint32_t                      rocprofvis_dm_track_id_t;                     // track id
typedef     uint64_t                      rocprofvis_dm_table_id_t;                     // table id
typedef     uint64_t                      rocprofvis_dm_event_groups_id_t;              // event groups object id


typedef     const char*                   rocprofvis_db_filename_t;                     // input file name
typedef     const char*                   rocprofvis_db_status_message_t;               // status message for progress report callback
typedef     uint16_t                      rocprofvis_db_progress_percent_t;             // percentage value of database request progress
typedef     uint64_t                      rocprofvis_db_future_id_t;                    // unique identifier for a database future
typedef     uint32_t*                     rocprofvis_db_track_selection_t;              // array of track IDs for time slice request
typedef     uint16_t                      rocprofvis_db_num_of_tracks_t;                // number of tracks in time slice request
typedef     void*                         rocprofvis_db_future_t;                       // future object for asynchronous communication
typedef     uint64_t                      rocprofvis_db_timeout_sec_t;                  // asynchronous call wait timeout (seconds)
typedef     const char*                   rocprofvis_dm_charptr_t;                      // pointer to string
typedef     uint64_t                      rocprofvis_dm_size_t;                         // size of array
typedef     uint8_t                       rocprofvis_dm_event_level_t;                  // event level, for stacking events
typedef     uint16_t                      rocprofvis_dm_num_string_table_filters_t;     // number of string table filters for table query
typedef     const char**                  rocprofvis_dm_string_table_filters_t;         // string table filters for table query
typedef     rocprofvis_dm_handle_t        rocprofvis_db_instance_t;                     // Instance handle
typedef     uint32_t                      rocprofvis_db_table_column_enum_t;            // database query column enumeration cast type
typedef     uint32_t                      rocprofvis_dm_process_id;                     // pid

/*******************************Enumerations******************************/

// Operation status
typedef enum rocprofvis_dm_result_t
{
    // Operation was successful
    kRocProfVisDmResultSuccess = 0,
    // Operation failed with a non-specific error
    kRocProfVisDmResultUnknownError = 1,
    // Operation failed due to a timeout
    kRocProfVisDmResultTimeout = 2,
    // Operation failed as the data was not yet loaded
    kRocProfVisDmResultNotLoaded = 3,
    // Operation failed due to resources allocation failure
    kRocProfVisDmResultAllocFailure = 4,
    // Operation failed due to invalid parameter passed
    kRocProfVisDmResultInvalidParameter = 5,
    // Operation failed due to database access problem
    kRocProfVisDmResultDbAccessFailed = 6,
    // Operation failed due to invalid property 
    kRocProfVisDmResultInvalidProperty = 7,
    // Operation failed due to unsupported property 
    kRocProfVisDmResultNotSupported = 8,
    // Operation failed due to busy status of resource 
    kRocProfVisDmResultResourceBusy = 9,
    // Operation failed due to busy status of resource
    kRocProfVisDmResultDbAbort = 10,
} rocprofvis_dm_result_t;

// Track category
typedef enum rocprofvis_dm_track_category_t {
    // Object is not track
    kRocProfVisDmNotATrack = 0,
    // Object is PMC track (performance counters track)
    kRocProfVisDmPmcTrack = 0x1,
    // Object is region track (HIP calls)
    kRocProfVisDmRegionTrack = 0x2,
    // Object is kernel track (kernel execution)
    kRocProfVisDmKernelDispatchTrack = 0x4,
    // Object is SQTT track
    kRocProfVisDmSQTTTrack = 0x8,
    // Object is NIC track
    kRocProfVisDmNICTrack = 0x10,
    // Object is memory allocation track
    kRocProfVisDmMemoryAllocationTrack = 0x20,
    // Object is memory copy track
    kRocProfVisDmMemoryCopyTrack = 0x40,
    // Object is stream track
    kRocProfVisDmStreamTrack = 0x80,
    // Object is region sample track
    kRocProfVisDmRegionMainTrack = 0x100,
    // Object is region sample track
    kRocProfVisDmRegionSampleTrack = 0x200,
    // Object is HIP event track
    kRocProfVisDmHipEventTrack = 0x400,

    kRocProfVisDmLaunchTrack = kRocProfVisDmRegionTrack | kRocProfVisDmRegionMainTrack | kRocProfVisDmRegionSampleTrack,
    kRocProfVisDmDispatchTrack = kRocProfVisDmKernelDispatchTrack | kRocProfVisDmMemoryAllocationTrack | kRocProfVisDmMemoryCopyTrack | kRocProfVisDmHipEventTrack,
    kRocProfVisDmEventTrack = kRocProfVisDmLaunchTrack | kRocProfVisDmDispatchTrack,
    kRocProfVisDmCounterTrack = kRocProfVisDmPmcTrack,
    kRocProfVisDmAgentTrack = kRocProfVisDmDispatchTrack | kRocProfVisDmCounterTrack,
    kRocProfVisDmProcessTrack = kRocProfVisDmEventTrack | kRocProfVisDmCounterTrack
} rocprofvis_dm_track_category_t;

//Event operation
typedef enum rocprofvis_dm_event_operation_t {
    // Event of unknown operation type
    kRocProfVisDmOperationNoOp = 0,
    // Launch event
    kRocProfVisDmOperationLaunch = 1,
    // Dispatch event
    kRocProfVisDmOperationDispatch = 2,
    // Memory allocation event
    kRocProfVisDmOperationMemoryAllocate = 3,
    // Memory copy event
    kRocProfVisDmOperationMemoryCopy = 4,
    // Launch sample event
    kRocProfVisDmOperationLaunchSample = 5,
    // Hip event
    kRocProfVisDmOperationHipEvent = 6,
    // Number of operations
    kRocProfVisDmNumOperation,
    kRocProfVisDmMultipleOperations,
} rocprofvis_dm_event_operation_t;

// Database type
typedef enum rocprofvis_db_type_t {
    // input file auto-detection
    kAutodetect = 0, 
    // old schema Rocpd database
	kRocpdSqlite = 1,
    // new schema Rocprof database
	kRocprofSqlite = 2,
    // new schema Rocprof multinode database
    kRocprofMultinodeSqlite = 3,
    // compute database
    kComputeSqlite = 4,
    // chrom trace or perfetto
    kChromeTrace = 5,
    kPerfettoTrace = 6,
    kGoogleSqlite = 7,
    // supported by profiler hub, detected only when built with ROCPROFVIS_ENABLE_PROFILER_HUB
    kProfilerHub = 8
} rocprofvis_db_type_t;

// Database query status, reported by database query progress callback
typedef enum rocprofvis_db_status_t {
    kRPVDbSuccess = 0,
    kRPVDbError = 1,
    kRPVDbBusy = 2
} rocprofvis_db_status_t;

typedef enum rocprofvis_time_bucket_size {
    kRPVDbMicrosecond = 1000,
    kRPVDbMillisecond = 1000000,
    kRPVDbSecond = 1000000000,
} rocprofvis_time_bucket_size;

typedef enum rocprofvis_db_data_type_t
{
    kRPVDataTypeDefault = 0,
    kRPVDataTypeInt     = 1,
    kRPVDataTypeDouble  = 2,
    kRPVDataTypeString  = 3,
    kRPVDataTypeBlob    = 4,
    kRPVDataTypeNull    = 5
} rocprofvis_db_data_type_t;

// Trace properties
typedef enum  rocprofvis_dm_trace_property_t {
    // Trace start time
	kRPVDMStartTimeUInt64,
    // Trace end time
	kRPVDMEndTimeUInt64,
    // Number of track
	kRPVDMNumberOfTracksUInt64,
    // Number of tables
    kRPVDMNumberOfTablesUInt64,
    // Trace memory footprint
    kRPVDMTraceMemoryFootprintUInt64,
    // Track handle by specified index
    kRPVDMTrackHandleIndexed,
    // Flow trace handle by specified event id (60-bit event id and 4-bit operation type)
	kRPVDMFlowTraceHandleByEventID,
    // Stack trace handle by specified event id (60-bit event id and 4-bit operation type)
	kRPVDMStackTraceHandleByEventID,
    // Extended handle by specified event id (60-bit event id and 4-bit operation type)
    kRPVDMExtInfoHandleByEventID,
    // Handle of a SQL query result table, by specified index  
    kRPVDMTableHandleByID,
    // Database handle
	kRPVDMDatabaseHandle,
    // Number of buckets
    kRPVDMHistogramNumBuckets,
    // Size of histogram bucket
    kRPVDMHistogramBucketSize,
    // Number of nodes
    kRPVDMNumberOfNodesUint64,
    // Info table handlers
    kRPVDNodeInfoTableHandleIndexed,
    kRPVDAgentInfoTableHandleIndexed,
    kRPVDQueueInfoTableHandleIndexed,
    kRPVDProcessInfoTableHandleIndexed,
    kRPVDThreadInfoTableHandleIndexed,
    kRPVDStreamInfoTableHandleIndexed,
    kRPVDPmcInfoTableHandleIndexed,
    kRPVDAgentQueueMappingInfoTableHandleIndexed,
    kRPVDAgentStreamMappingInfoTableHandleIndexed,
    kRPVDStreamQueueMappingInfoTableHandleIndexed,
    // Topology handle
    kRPVDMTopologyHandle,
    // 1 when the track histograms share the trace time base, so a time range whose
    // buckets are all zero holds no events and its slice read can be skipped
    kRPVDMHistogramAlignedUInt64,
    // Number of event groups objects
    kRPVDMNumberOfEventGroupsObjectsUInt64,
    // Event groups object handle by id returned from rocprofvis_db_read_event_groups_async
    kRPVDMEventGroupsHandleByID,
} rocprofvis_dm_trace_property_t;

// Track properties
typedef enum rocprofvis_dm_track_property_t {
    // Track total number of records
    kRPVDMTrackNumRecordsUInt64,
    // Track minimum timestamp
    kRPVDMTrackMinimumTimestampUInt64,
    // Track maximum timestamp
    kRPVDMTrackMaximumTimestampUInt64,
    // Track category enumeration value
	kRPVDMTrackCategoryEnumUInt64,
    // Track category string value
    kRPVDMTrackCategoryEnumCharPtr,
    // Track ID 
    kRPVDMTrackIdUInt64,
    // Track Node ID
    kRPVDMTrackNodeIdUInt64,
    // Track main process string (PID, GPUID, etc)
    kRPVDMTrackMainProcessNameCharPtr,
    // Track sub process string (TID, QueueID, PMC name)
    kRPVDMTrackSubProcessNameCharPtr,
    // Number of slices in the track
    kRPVDMNumberOfSlicesUInt64,
    // Track memory footprint
    kRPVDMTrackMemoryFootprintUInt64,
    // Slice handle by specified index
	kRPVDMSliceHandleIndexed,	
    // Slice handle by specified time
    kRPVDMSliceHandleTimed,
    // Number of extended data records
    kRPVDMNumberOfTrackExtDataRecordsUInt64,
    // Extended data category by specified index
    kRPVDMTrackExtDataCategoryCharPtrIndexed,
    // Extended data name by specified index
	kRPVDMTrackExtDataNameCharPtrIndexed,
    // Extended data value by specified index
    kRPVDMTrackExtDataValueCharPtrIndexed,
    // Extended data in Json format
	kRPVDMTrackInfoJsonCharPtr, 
    // Database handle
	kRPVDMTrackDatabaseHandle,
    // Trace handle
    kRPVDMTrackTraceHandle,
    // Track minimum level or value
    kRPVDMTrackMinimumValueDouble,
    // Track maximum level or value
    kRPVDMTrackMaximumValueDouble,
    //EventDensity for event and counter tracks
    kRPVDMTrackHistogramBucketEventDensityUInt64Indexed,
    // Histogram bucket value. EventDensity for event tracks and average counter value for counter tracks
    kRPVDMTrackHistogramBucketValueDoubleIndexed,
    // Track Instance ID (Guid index)
    kRPVDMTrackInstanceIdUInt64,
    // Track process ID (PID or Agent ID)
    kRPVDMTrackProcessIdUInt64,
    // Track process ID (TID or Queue ID)
    kRPVDMTrackSubProcessIdUInt64,
    // Track File ID
    kRPVDMTrackFileIdUInt64,
    // Track Order Ranking ID
    kRPVDMTrackOrderRankingUInt64,
} rocprofvis_dm_track_property_t;

// Slice properties
typedef enum rocprofvis_dm_slice_property_t {
    // Convert timestamp to an index
	kRPVDMRecordIndexByTimestampUInt64,
    // Slice memory footprint
    kRPVDMSliceMemoryFootprintUInt64,
    // Number of records
	kRPVDMNumberOfRecordsUInt64,
    // Record timestamp
	kRPVDMTimestampUInt64Indexed,
    // PMC record value
	kRPVDMPmcValueDoubleIndexed,
    // Event ID
	kRPVDMEventIdUInt64Indexed,
    // Event operation enumeration (none, launch, dispatch, allocate, copy)
    kRPVDMEventIdOperationEnumIndexed,
    // Event operation string (none, launch, dispatch, allocate, copy) 
    kRPVDMEventIdOperationCharPtrIndexed,
    // Event duration. Can be negative. Negative has to be invalidated by controller 
	kRPVDMEventDurationInt64Indexed,
    // Event type string
	kRPVDMEventTypeStringCharPtrIndexed,
    // Event symbol string
	kRPVDMEventSymbolStringCharPtrIndexed,
    // Event level in graph
    kRPVDMEventLevelUInt64Indexed
} rocprofvis_dm_slice_property_t;

//Flow trace properties
typedef enum rocprofvis_dm_flowtrace_property_t {
    // Number of flow endpoints
	kRPVDMNumberOfEndpointsUInt64,
    // Flow endpoint track id
    kRPVDMEndpointTrackIDUInt64Indexed,
    // Flow endpoint event id
	kRPVDMEndpointIDUInt64Indexed,
    // Flow endpoint timestamp
	kRPVDMEndpointTimestampUInt64Indexed,
    // Flow endpoint end timestamp
    kRPVDMEndpointEndTimestampUInt64Indexed,
    // Flow endpoint category
    kRPVDMEndpointCategoryCharPtrIndexed,
    // Flow endpoint symbol
    kRPVDMEndpointSymbolCharPtrIndexed,
    // Flow endpoint level in track
    kRPVDMEndpointLevelUInt64Indexed
} rocprofvis_dm_flowtrace_property_t;

//Stack trace properties
typedef enum rocprofvis_dm_stacktrace_property_t {
    // Number of frames
	kRPVDMNumberOfFramesUInt64,
    // Stack frame region id by specified frame index
    kRPVDMFrameRegionIdUInt64Indexed,
    // Stack frame depth by specified frame index
	kRPVDMFrameDepthUInt64Indexed,
    // Stack frame symbol by specified frame index
    kRPVDMFrameSymbolCharPtrIndexed,
    // Stack frame arguments by specified frame index
    kRPVDMFrameArgsCharPtrIndexed,
    // Stack frame code line by specified frame index
    kRPVDMFrameCodeLineCharPtrIndexed,
} rocprofvis_dm_stacktrace_property_t;

// Extended data object properties
typedef enum rocprofvis_dm_extdata_property_t {
    // Number of extended data records
    kRPVDMNumberOfExtDataRecordsUInt64,
    // Extended data category by specified index
    kRPVDMExtDataCategoryCharPtrIndexed,
    // Extended data name by specified index
    kRPVDMExtDataNameCharPtrIndexed,
    // Extended data value by specified index
    kRPVDMExtDataValueCharPtrIndexed,
    // Extended data type
    kRPVDMExtDataTypeUint64Indexed,
    // Extended data category enumeration
    kRPVDMExtDataEnumUint64Indexed,
    // Number of argument records
    kRPVDMNumberOfArgumentRecordsUInt64,
    // Argument position
    kRPVDMArgumentPositionUint64Indexed,
    // Argument type
    kRPVDMArgumentTypeCharPtrIndexed,
    // Argument name
    kRPVDMArgumentNameCharPtrIndexed,
    // Argument value
    kRPVDMArgumentValueCharPtrIndexed,
} rocprofvis_dm_extdata_property_t;

// Event groups object properties
typedef enum rocprofvis_dm_eventgroups_property_t {
    // Event groups object id
    kRPVDMEventGroupsIdUInt64,
    // Number of groups
    kRPVDMNumberOfEventGroupsUInt64,
    // Number of groups that matched the request before max_groups was applied
    kRPVDMNumberOfMatchedEventGroupsUInt64,
    // Group id by specified group index. Unique only together with the group node
    kRPVDMEventGroupIdUInt64Indexed,
    // Node index of the group by specified group index
    kRPVDMEventGroupNodeUInt64Indexed,
    // Index of the first member of the group by specified group index
    kRPVDMEventGroupFirstMemberUInt64Indexed,
    // Number of members of the group by specified group index
    kRPVDMEventGroupNumMembersUInt64Indexed,
    // Number of members of all groups
    kRPVDMNumberOfEventGroupMembersUInt64,
    // Member event id (52-bit event id, 8-bit node and 4-bit operation type) by specified member index
    kRPVDMEventGroupMemberIdUInt64Indexed,
    // Member track id by specified member index
    kRPVDMEventGroupMemberTrackIdUInt64Indexed,
    // Member start timestamp by specified member index
    kRPVDMEventGroupMemberTimestampUInt64Indexed,
    // Member end timestamp by specified member index
    kRPVDMEventGroupMemberEndTimestampUInt64Indexed,
    // Member level in track by specified member index
    kRPVDMEventGroupMemberLevelUInt64Indexed,
    // Index of the member group by specified member index
    kRPVDMEventGroupMemberGroupIndexUInt64Indexed,
    // Member flags (rocprofvis_dm_event_group_member_flags_t bits) by specified member index
    kRPVDMEventGroupMemberFlagsUInt64Indexed,
    // Member symbol by specified member index
    kRPVDMEventGroupMemberSymbolCharPtrIndexed,
} rocprofvis_dm_eventgroups_property_t;

// Table object properties
typedef enum rocprofvis_dm_table_property_t {
    // Table id
    kRPVDMNumberOfTableIdUInt64,
    // Number of columns
    kRPVDMNumberOfTableColumnsUInt64,
    // Number of rows
    kRPVDMNumberOfTableRowsUInt64,
    // Table description string
    kRPVDMExtTableDescriptionCharPtr,
    // Table query string
    kRPVDMExtTableQueryCharPtr,
    // Column name by specified index
    kRPVDMExtTableColumnNameCharPtrIndexed,
    // Row handle by specified index
    kRPVDMExtTableRowHandleIndexed,
    // Column enum constant by specified index
    kRPVDMExtTableColumnEnumUInt64Indexed,
    // Column type constant by specified index
    kRPVDMExtTableColumnTypeUInt64Indexed
} rocprofvis_dm_table_property_t;

// Table row object properties
typedef enum rocprofvis_dm_table_row_property_t {
    // Number of cells
    kRPVDMNumberOfTableRowCellsUInt64,
    // Row cell value by specified index
    kRPVDMExtTableRowCellValueCharPtrIndexed
} rocprofvis_dm_table_row_property_t;

// Table use cases
typedef enum rocprofvis_dm_table_use_case_enum_t {
    kRPVDMTableUseCaseEventTrackTable,
    kRPVDMTableUseCaseSampleTrackTable,
    kRPVDMTableUseCaseEventSearch,
    kRPVDMTableNumUsecases,
} rocprofvis_dm_table_use_case_enum_t;

// Type of data can be requested per event
typedef enum rocprofvis_dm_event_property_type_t {
    // Flow trace
    kRPVDMEventFlowTrace,
    // Stack trace
    kRPVDMEventStackTrace,
    // Extended data
    kRPVDMEventExtData,
    // Number of event property types
    kRPVDMNumEventPropertyTypes,
} rocprofvis_dm_event_property_type_t;

// Type for sort order
typedef enum rocprofvis_dm_sort_order_t {
    // Ascending sort order
    kRPVDMSortOrderAsc,
    // Descending sort order
    kRPVDMSortOrderDesc,
} rocprofvis_dm_sort_order_t;

// C version of std::optional
typedef struct c_optional_uint64_t
{
    uint64_t value = 0;
    bool has_value = false;
    c_optional_uint64_t() = default;
    c_optional_uint64_t(uint64_t v) : value(v), has_value(true) {}
} c_optional_uint64_t;

// Former WHERE parameter to all table query methods
// Contains variables for firtering primary source by essential identifiers
typedef struct rocprofvis_dm_query_criteria_t
{
    c_optional_uint64_t node_id;
    c_optional_uint64_t agent_id;
    c_optional_uint64_t process_id;
    c_optional_uint64_t thread_id;

} rocprofvis_dm_query_criteria_t,  * rocprofvis_dm_query_criteria_ptr;

#ifdef __cplusplus
inline bool operator==(const c_optional_uint64_t& lhs, const c_optional_uint64_t& rhs)
{
    if(lhs.has_value != rhs.has_value)
        return false;
    if(!lhs.has_value)
        return true;  
    return lhs.value == rhs.value;
}

inline bool operator==(const rocprofvis_dm_query_criteria_t& lhs, 
    const rocprofvis_dm_query_criteria_t& rhs)
{
    return lhs.node_id == rhs.node_id &&
        lhs.agent_id == rhs.agent_id &&
        lhs.process_id == rhs.process_id &&
        lhs.thread_id == rhs.thread_id;
}
#endif

// Tags for hrocprofvis_dm_hashed_timestamp
typedef enum rocprofvis_dm_hashed_timestamp_tag_t
{
    // Timeline track slice fetches
    kRocProfVisDmHashedTimestampTagTrackSlice = 0,
    // Controller analysis fetches
    kRocProfVisDmHashedTimestampTagAnalysis = 1,
    // Controller summary fetches
    kRocProfVisDmHashedTimestampTagSummary = 2,
} rocprofvis_dm_hashed_timestamp_tag_t;

// Event id structure
typedef union { 
    struct {
        // Event ID from database
        uint64_t    event_id:52;
        // Node index
        uint64_t    event_node:8;
        // Event operation type
        uint64_t    event_op:4;
    } bitfield;
    uint64_t        value;
} rocprofvis_dm_event_id_t;

// What answers an event groups request. Both return the same groups
typedef enum rocprofvis_dm_event_group_source_t {
    // Group index built when the trace is loaded. Reads the database when the index is not available
    kRPVDMEventGroupSourceIndex = 0,
    // Database queries at request time
    kRPVDMEventGroupSourceDatabase = 1,
} rocprofvis_dm_event_group_source_t;

// Bits of event group member flags
typedef enum rocprofvis_dm_event_group_member_flags_t {
    // First member of the group in start order
    kRPVDMEventGroupMemberSource = 0x1,
    // Member overlaps the requested time window. Set on every member when the request has no window
    kRPVDMEventGroupMemberInWindow = 0x2,
    // Member selected its group: it is one of the requested events, or it matched the window, tracks and operations
    kRPVDMEventGroupMemberRequested = 0x4,
} rocprofvis_dm_event_group_member_flags_t;

// Selects the groups returned by rocprofvis_db_read_event_groups_async.
// Related events share a non-zero stack id. Every returned group holds all its members,
// including members outside the window, on other tracks or of other operations.
// With num_events non-zero, the groups of those events are returned. The window only sets
// kRPVDMEventGroupMemberInWindow and tracks and operations are ignored.
// Otherwise a group is returned when one of its members overlaps the window (when has_window),
// is on one of the tracks (when num_tracks) and has one of the operations (when num_operations).
// Arrays are copied by rocprofvis_db_read_event_groups_async.
typedef struct rocprofvis_dm_event_group_request_t {
    // Window start, in trace timestamps
    rocprofvis_dm_timestamp_t start;
    // Window end, in trace timestamps
    rocprofvis_dm_timestamp_t end;
    // Non-zero when start and end are set
    uint32_t has_window;
    // Number of track ids
    uint32_t num_tracks;
    // Track ids
    const rocprofvis_dm_track_id_t* tracks;
    // Number of operations
    uint32_t num_operations;
    // Operations
    const rocprofvis_dm_event_operation_t* operations;
    // Number of event ids
    uint32_t num_events;
    // Event ids, as reported by time slice records
    const rocprofvis_dm_event_id_t* events;
    // Maximum number of whole groups to return, 0 returns every matching group
    uint32_t max_groups;
    // What answers the request
    rocprofvis_dm_event_group_source_t source;
} rocprofvis_dm_event_group_request_t;

/*******************************Callbacks******************************/

// Database request progress callback
typedef void ( *rocprofvis_db_progress_callback_t)(
		        rocprofvis_db_filename_t,
                rocprofvis_db_future_id_t,
                rocprofvis_db_progress_percent_t, 
                rocprofvis_db_status_t, 
                rocprofvis_db_status_message_t,
                void*
);

/*******************************Compute******************************/

// Compute database query result items enumeration
typedef enum rocprofvis_db_compute_column_enum_t
{
    kRPVComputeColumnWorkloadId,
    kRPVComputeColumnWorkloadName,
    kRPVComputeColumnWorkloadSubName,
    kRPVComputeColumnWorkloadSysInfo,
    kRPVComputeColumnWorkloadProfileConfig,
    kRPVComputeColumnWorkloadMemoryChart,

    kRPVComputeColumnWorkloadRooflineBenchBlob,
    kRPVComputeColumnWorkloadRooflineBenchHBMBw,
    kRPVComputeColumnWorkloadRooflineBenchL2Bw,
    kRPVComputeColumnWorkloadRooflineBenchL1Bw,
    kRPVComputeColumnWorkloadRooflineBenchLDSBw,
    kRPVComputeColumnWorkloadRooflineBenchMFMAF4Flops,
    kRPVComputeColumnWorkloadRooflineBenchMFMAF6Flops,
    kRPVComputeColumnWorkloadRooflineBenchMFMAF8Flops,
    kRPVComputeColumnWorkloadRooflineBenchFP16Flops,
    kRPVComputeColumnWorkloadRooflineBenchMFMAF16Flops,
    kRPVComputeColumnWorkloadRooflineBenchMFMABF16Flops,
    kRPVComputeColumnWorkloadRooflineBenchFP32Flops,
    kRPVComputeColumnWorkloadRooflineBenchMFMAF32Flops,
    kRPVComputeColumnWorkloadRooflineBenchFP64Flops,
    kRPVComputeColumnWorkloadRooflineBenchMFMAF64Flops,
    kRPVComputeColumnWorkloadRooflineBenchI8Ops,
    kRPVComputeColumnWorkloadRooflineBenchMFMAI8Ops,
    kRPVComputeColumnWorkloadRooflineBenchI32Ops,
    kRPVComputeColumnWorkloadRooflineBenchI64Ops,

    kRPVComputeColumnKernelUUID,
    kRPVComputeColumnKernelName,
    kRPVComputeColumnKernelsCount,
    kRPVComputeColumnKernelDurationsSum,
    kRPVComputeColumnKernelDurationsAvg,
    kRPVComputeColumnKernelDurationsMedian,
    kRPVComputeColumnKernelDurationsMin,
    kRPVComputeColumnKernelDurationsMax,
    // kRPVComputeColumnKernelHasIsaLines is appended below to preserve the
    // numeric values of this public enum.

    kRPVComputeColumnRooflineTotalFlops,
    kRPVComputeColumnRooflineL1CacheData,
    kRPVComputeColumnRooflineL2CacheData,
    kRPVComputeColumnRooflineHBMCacheData,
    kRPVComputeColumnRooflineLDSCacheData,

    kRPVComputeColumnMetricId,
    kRPVComputeColumnTableId,
    kRPVComputeColumnSubTableId,
    kRPVComputeColumnEntryId,
    kRPVComputeColumnMetricTableName,
    kRPVComputeColumnMetricSubTableName,

    kRPVComputeColumnMetricName,
    kRPVComputeColumnMetricDescription,
    kRPVComputeColumnMetricUnit,

    kRPVComputeColumnMetricValueName,
    kRPVComputeColumnMetricValue,

    kRPVComputeColumnDynamicMetricValue,
    kRPVComputeColumnDynamicKernelUUID,

    kRPVComputeColumnPcSamplingSourceFileUuid,
    kRPVComputeColumnPcSamplingSourceFileWorkloadId,
    kRPVComputeColumnPcSamplingSourceFilePath,
    kRPVComputeColumnPcSamplingSourceFileMd5Checksum,
    kRPVComputeColumnPcSamplingSourceLineUuid,
    kRPVComputeColumnPcSamplingSourceLineSourceFileUuid,
    kRPVComputeColumnPcSamplingSourceLineNumber,
    kRPVComputeColumnPcSamplingSourceLineContent,
    kRPVComputeColumnPcSamplingCodeObjectUuid,
    kRPVComputeColumnPcSamplingCodeObjectWorkloadId,
    kRPVComputeColumnPcSamplingCodeObjectPid,
    kRPVComputeColumnPcSamplingCodeObjectId,
    kRPVComputeColumnPcSamplingCodeObjectLoadBase,
    kRPVComputeColumnPcSampleStateUuid,
    kRPVComputeColumnPcSampleStateInstructionUuid,
    kRPVComputeColumnPcSampleStateTotalCount,
    kRPVComputeColumnPcSampleStateIssueCount,
    kRPVComputeColumnPcSampleStateStallCount,
    kRPVComputeColumnPcSampleStateActiveThreadPercent,
    kRPVComputeColumnPcSampleStateWaveOccupancyPercent,
    kRPVComputeColumnPcSampleStateDispatchUuid,
    kRPVComputeColumnPcSampleStallReasonUuid,
    kRPVComputeColumnPcSampleStallReasonStateUuid,
    kRPVComputeColumnPcSampleStallReasonLookupUuid,
    kRPVComputeColumnPcSampleStallReasonCount,
    kRPVComputeColumnPcSampleStallReasonLookupRecordUuid,
    kRPVComputeColumnPcSampleStallReasonLookupText,
    kRPVComputeColumnPcSamplingKernelSymbolUuid,
    kRPVComputeColumnPcSamplingKernelSymbolCodeObjectUuid,
    kRPVComputeColumnPcSamplingKernelSymbolKernelUuid,
    kRPVComputeColumnPcSamplingKernelSymbolCodeObjectOffset,
    kRPVComputeColumnPcSamplingInstructionLineUuid,
    kRPVComputeColumnPcSamplingInstructionLineKernelSymbolUuid,
    kRPVComputeColumnPcSamplingInstructionLineInstructionTypeUuid,
    kRPVComputeColumnPcSamplingInstructionLineCodeObjectOffset,
    kRPVComputeColumnPcSamplingInstructionLineInstruction,
    kRPVComputeColumnPcSamplingInstructionSourceLineUuid,
    kRPVComputeColumnPcSamplingInstructionSourceLineInstructionUuid,
    kRPVComputeColumnPcSamplingInstructionSourceLineSourceLineUuid,
    kRPVComputeColumnPcSamplingInstructionSourceLineFrameIndex,
    kRPVComputeColumnPcSamplingInstructionTypeLookupUuid,
    kRPVComputeColumnPcSamplingInstructionTypeLookupText,
    kRPVComputeColumnPcSamplingInstructionSampleUuid,
    kRPVComputeColumnPcSamplingInstructionSampleStateUuid,
    kRPVComputeColumnPcSamplingInstructionSampleLookupUuid,
    kRPVComputeColumnPcSamplingInstructionSampleCount,
    kRPVComputeColumnPcSamplingInstructionSampleLookupRecordUuid,
    kRPVComputeColumnPcSamplingInstructionSampleLookupText,
    kRPVComputeColumnPcSamplingInstructionSourceLineSourceFileUuid,

    kRPVComputeColumnKernelHasIsaLines,

    kRPVComputeColumnMetadataComputeVersion,
    kRPVComputeColumnMetadataGitVersion,
    kRPVComputeColumnMetadataSchemaVersion,
    kRPVComputeColumnPcSamplingInstructionLineInstructionType,
} rocprofvis_db_compute_column_enum_t;

// Compute database query use case enumerations
typedef enum rocprofvis_db_compute_use_case_enum_t
{
    kRPVComputeFetchListOfWorkloads,
    kRPVComputeFetchWorkloadRooflineCeiling,
    kRPVComputeFetchWorkloadTopKernels,
    kRPVComputeFetchWorkloadKernelsList,
    kRPVComputeFetchWorkloadMetricsDefinition,
    kRPVComputeFetchKernelRooflineIntensities,
    kRPVComputeFetchKernelMetricCategoriesList,
    kRPVComputeFetchMetricCategoryTablesList,
    kRPVComputeFetchMetricValues,
    kRPVComputeFetchKernelMetricsMatrix,
    kRPVComputeFetchWorkloadMetricValueNames,
    kRPVComputeFetchMetricValuesByWorkload,
    kRPVComputeFetchKernelSourceFiles,
    kRPVComputeFetchSourceFileSourceLines,
    kRPVComputeFetchKernelCodeObjects,
    kRPVComputeFetchKernelInstructionLines,
    kRPVComputeFetchKernelInstructionSourceLines,
    kRPVComputeFetchKernelPcSampleStates,
    kRPVComputeFetchKernelPcSampleStallReasons,
    kRPVComputeFetchKernelPcSampleStallReasonLookups,
    kRPVComputeFetchKernelSymbols,
    kRPVComputeFetchKernelInstructionTypeLookups,
    kRPVComputeFetchKernelInstructionSamples,
    kRPVComputeFetchKernelInstructionSampleLookups,
    kRPVComputeFetchMetadata,
} rocprofvis_db_compute_use_case_enum_t;

// Compute database query parameter enumeration
typedef enum rocprofvis_db_compute_param_enum_t
{
    kRPVComputeParamWorkloadId,
    kRPVComputeParamKernelId,
    kRPVComputeParamSourceFileUuid,
    kRPVComputeParamMetricId,
    kRPVComputeParamMetricSelector,
    kRPVComputeParamSortColumnIndex,
    kRPVComputeParamSortColumnOrder,
    kRPVComputeParamFilterColumnIndex,   // Column index to filter (0-based)
    kRPVComputeParamFilterExpression,    // Filter expression for that column
} rocprofvis_db_compute_param_enum_t;

// Compute database query input parameter structure
typedef struct rocprofvis_db_compute_param_t
{
    rocprofvis_db_compute_param_enum_t param_type;
    const char* param_str;
} rocprofvis_db_compute_param_t;

typedef rocprofvis_db_compute_param_t* rocprofvis_db_compute_params_t;
typedef uint32_t rocprofvis_db_num_of_params_t;
