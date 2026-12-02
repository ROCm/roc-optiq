// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_dm_event_groups.h"
#include "rocprofvis_dm_flow_trace.h"
#include "rocprofvis_dm_stack_trace.h"
#include "rocprofvis_dm_track_slice.h"
#include "rocprofvis_dm_ext_data.h"
#include "rocprofvis_dm_track.h"
#include "rocprofvis_dm_table.h"
#include "rocprofvis_dm_topology.h"
#include <deque>
#include <vector>
#include <memory>
#include <map>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

namespace RocProfVis
{
namespace DataModel
{

class RpvDatabase;

typedef std::map<uint64_t, uint32_t> event_level_map_t;

// Trace class is main data model class. It serves as a container of all other data model objects
// and dispatcher for most of the database component calls and external interface calls
class Trace : public DmBase{
    public:
        // class constructor
        Trace();
        // Trace class destructor, not required unless declared as virtual
        ~Trace(){}
        // Returns trace start time, as uint64_t timestamp
        rocprofvis_dm_timestamp_t                       StartTime() {return 0;}
        // Returns trace end time, as uint64_t timestamp
        rocprofvis_dm_timestamp_t                       EndTime() { return m_parameters.trace_duration; }
        // Return number of track objects
        rocprofvis_dm_size_t                            NumberOfTracks() {return m_tracks.size();}
        // Returns number table objects
        rocprofvis_dm_size_t                            NumberOfTables() {return m_tables.size();}
        // Returns pointer to database object
        rocprofvis_dm_database_t                        Database() { return m_db; }
        // Returns pointer to topology object
        rocprofvis_dm_topology_node                     Topology() { return &m_topology_root; }
        // Returns pointer to database binding structure 
        rocprofvis_dm_db_bind_struct*                   BindingInfo() {return &m_binding_info;}
        // Returns class mutex
        std::shared_mutex*                              Mutex() override { return &m_lock; }

        std::shared_mutex*                              EventPropertyMutex(rocprofvis_dm_event_property_type_t type){ return &m_event_property_lock[type];}

        rocprofvis_dm_size_t                            NumberOfHistogramBuckets() {return m_parameters.histogram_bucket_count;}
        rocprofvis_dm_size_t                            HistogramBucketsSize() {return m_parameters.histogram_bucket_size;}
        rocprofvis_dm_size_t                            NumberOfDbInstances() {return m_parameters.num_db_instances;}

        // Method to bind database object
        // @param db - pointer to database
        // @param bind_data - reference to pointer to bind data structure
        // @return status of operation 
        rocprofvis_dm_result_t                          BindDatabase(rocprofvis_dm_database_t db, rocprofvis_dm_db_bind_struct* &bind_data, rocprofvis_dm_string_t config_path);
        // Method to delete a time slice with provide start and stop timestamps
        // @param start - time slice start timestamp
        // @param stop - time slice stop timestamp
        // @return status of operation 
        rocprofvis_dm_result_t                          DeleteSliceAtTimeRange(rocprofvis_dm_timestamp_t start, rocprofvis_dm_timestamp_t end);
        // Method to delete a time slice with provided handle
        // param track - track id to delete slice from
        // @param slice - handle
        // @return status of operation
        rocprofvis_dm_result_t DeleteSliceByHandle(rocprofvis_dm_track_id_t track, rocprofvis_dm_handle_t   slice);
        // Method to delete all time slices
        // @return status of operation 
        rocprofvis_dm_result_t                          DeleteAllSlices();
        // Method to delete flowtrace, stacktrace and extended data property objects for event
        // @param type - property type (kEventFlowTrace, kEventStackTrace or kEventExtData)
        // @param event_id - 60-bit event id and 4-bit operation type
        // @return status of operation 
        rocprofvis_dm_result_t                          DeleteEventPropertyFor(rocprofvis_dm_event_property_type_t type, rocprofvis_dm_event_id_t event_id);
        // Method to delete flowtrace, stacktrace and extended data property objects for event
        // @param type - property type (kEventFlowTrace, kEventStackTrace or kEventExtData)
        // @param object reference
        // @return status of operation 
        rocprofvis_dm_result_t                          DeleteEventProperty(rocprofvis_dm_event_property_type_t type, rocprofvis_dm_handle_t object);
        // Method to delete flowtrace, stacktrace and extended data property objects for all events
        // @param type - property type (kEventFlowTrace, kEventStackTrace or kEventExtData)
        // @return status of operation 
        rocprofvis_dm_result_t                          DeleteAllEventPropertiesFor(rocprofvis_dm_event_property_type_t type);
        // Method to delete table object at provided index
        // @param index of table
        // @return status of operation 
        rocprofvis_dm_result_t                          DeleteTableAt(rocprofvis_dm_table_id_t id);
        // Method to delete all table objects
        // @return status of operation 
        rocprofvis_dm_result_t                          DeleteAllTables();
        // Method to delete event groups object with provided id
        // @param id of event groups object
        // @return status of operation
        rocprofvis_dm_result_t                          DeleteEventGroups(rocprofvis_dm_event_groups_id_t id);
        // Method to delete all event groups objects
        // @return status of operation
        rocprofvis_dm_result_t                          DeleteAllEventGroups();

        // Method to get pointer to a string at specified index. Used for event records category and symbol
        // @return pointer to a string 
        rocprofvis_dm_charptr_t                         GetStringAt(rocprofvis_dm_index_t index);

        // Method to read Trace object property as uint64
        // @param property - property enumeration rocprofvis_dm_trace_property_t
        // @param index - index of any indexed property
        // @param value - pointer reference to uint64_t return value
        // @return status of operation  
        rocprofvis_dm_result_t                          GetPropertyAsUint64(rocprofvis_dm_property_t property, rocprofvis_dm_property_index_t index, uint64_t* value) override;
        // Method to read Trace object property as handle rocprofvis_dm_handle_t (aka void*)
        // @param property - property enumeration rocprofvis_dm_trace_property_t
        // @param index - index of any indexed property
        // @param value - pointer reference to rocprofvis_dm_handle_t return value
        // @return status of operation 
        rocprofvis_dm_result_t                          GetPropertyAsHandle(rocprofvis_dm_property_t property, rocprofvis_dm_property_index_t index, rocprofvis_dm_handle_t* value) override;
#ifdef TEST
        // Method to get property symbol for testing/debugging
        // @param property - property enumeration rocprofvis_dm_trace_property_t
        // @return pointer to property symbol string 
        const char*                                     GetPropertySymbol(rocprofvis_dm_property_t property) override;
#endif

    private:
        // Method to get handle to a Track object at provided index
        // @param index - index of track object
        // @param track - reference to track handle
        // @return status of operation 
        rocprofvis_dm_result_t                          GetTrackAtIndex(rocprofvis_dm_property_index_t index, rocprofvis_dm_track_t & track);
        // Method to get flow trace handle for specified event id  
        // @param event_id - 60-bit event id and 4-bit operation type 
        // @param flowtrace - reference to flowtrace handle
        // @return status of operation         
        rocprofvis_dm_result_t                          GetFlowTraceHandle(rocprofvis_dm_event_id_t event_id, rocprofvis_dm_flowtrace_t & flowtrace);
        // Method to get stack trace handle for specified event id  
        // @param event_id - 60-bit event id and 4-bit operation type 
        // @param stacktrace - reference to stacktrace handle
        // @return status of operation  
        rocprofvis_dm_result_t                          GetStackTraceHandle(rocprofvis_dm_event_id_t event_id, rocprofvis_dm_stacktrace_t & stacktrace);
        // Method to get extended info handle for specified event id  
        // @param event_id - 60-bit event id and 4-bit operation type 
        // @param extinfo - reference to extended info handle
        // @return status of operation  
        rocprofvis_dm_result_t                          GetExtInfoHandle(rocprofvis_dm_event_id_t event_id, rocprofvis_dm_extdata_t & extinfo);
        // Method to get queried table handle at specified index  
        // @param id - id of queried table
        // @param extinfo - reference to table handle
        // @return status of operation  
        rocprofvis_dm_result_t                          GetTableHandle(rocprofvis_dm_table_id_t id, rocprofvis_dm_table_t & table);
        // Method to get event groups handle with specified id
        // @param id - id of event groups object
        // @param event_groups - reference to event groups handle
        // @return status of operation
        rocprofvis_dm_result_t                          GetEventGroupsHandle(rocprofvis_dm_event_groups_id_t id, rocprofvis_dm_eventgroups_t & event_groups);
        // Method to get queried table handle at specified index  
        // @param name - info table name
        // @param index - node index
        // @param table - reference to info table handle
        // @return status of operation 
        rocprofvis_dm_result_t                          GetInfoTableHandle(const char* name, rocprofvis_dm_index_t index, rocprofvis_dm_table_t& table);
        // Method to get amount of memory used by Trace object, includes memory footprint of all other data model objects
        // @return used memory size        
        rocprofvis_dm_size_t                            GetMemoryFootprint();
        // Method to get the string ids of strings inside string table that match the passed in target strings
        // @param num - number of strings to search for
        // @param targets - array of strings to search for
        // @param include_substring - when true a string matches if it contains the targets, when false it has to equal the targets.
        // @param partial_matching - when true a string matches if it matches any of the targets, when false it has to match all of them.
        // @param indices - output array of string table indices
        // @return status of operation
        rocprofvis_dm_result_t                          SearchStringIndices(rocprofvis_dm_num_string_table_filters_t num, rocprofvis_dm_string_table_filters_t targets, bool include_substring, bool partial_matching, std::vector<rocprofvis_dm_index_t>& indices);
        // Static method to add track object. Used by database component via binding interface
        // @param object - trace object handle to add new track to
        // @param params - pointer to track parameters structure (shared with database component) 
        // @return status of operation 
        static rocprofvis_dm_result_t                   AddTrack(const rocprofvis_dm_trace_t object, rocprofvis_dm_track_params_t * params);
        // Static method to create and add slice object to a track. Used by database component via binding interface
        // @param object - trace object handle to add new track to
        // @param track_id - id of track the slice to be added to
        // @param start - start timestamp of the slice
        // @param end - end timestamp of the track 
        // @return status of operation 
        static rocprofvis_dm_slice_t                    AddSlice(const rocprofvis_dm_trace_t object, const rocprofvis_dm_track_id_t track_id, const rocprofvis_dm_timestamp_t start, const rocprofvis_dm_timestamp_t end, const rocprofvis_dm_hashed_timestamp_tag_t tag);
        // Static method to  add new record to a slice object. Used by database component via binding interface
        // @param object - slice object handle to add new record to
        // @param data - reference to a new record parameters structure
        // @return status of operation         
        static rocprofvis_dm_result_t                   AddRecord(const rocprofvis_dm_slice_t object, rocprofvis_db_record_data_t & data);      
        // Static method to  add new string to list of strings. Used by database component via binding interface
        // @param object - trace object handle to add new string to
        // @param string_value - pointer to string
        // @return status of operation
        static rocprofvis_dm_index_t                    AddString(const rocprofvis_dm_trace_t object,  const char* stringValue);
        // Static method to  get string from string array by index
        // @param object - trace object handle to add new string to
        // @param index - index to string
        // @return status of operation
        static const char*                              GetString(const rocprofvis_dm_trace_t object, uint32_t index);
        // Static method to add event flow trace. Used by database component via binding interface
        // @param object - trace object handle to add flowtrace object to.
        // @param event_id - 60-bit event id and 4-bit operation type
        // @return status of operation
        static rocprofvis_dm_flowtrace_t                AddFlowTrace(const rocprofvis_dm_trace_t object, const rocprofvis_dm_event_id_t event_id);
        // Static method to add flow record to event flow trace. Used by database component via binding interface
        // @param object - flowtrace object handle to add new flow record to.
        // @param data - reference to a new record parameters structure
        // @return status of operation
        static rocprofvis_dm_result_t                   AddFlow(const rocprofvis_dm_flowtrace_t object, rocprofvis_db_flow_data_t & data);
        // Static method to add event stack trace. Used by database component via binding interface
        // @param object - trace object handle to add stacktrace object to.
        // @param event_id - 60-bit event id and 4-bit operation type
        // @return status of operation
        static rocprofvis_dm_stacktrace_t               AddStackTrace(const rocprofvis_dm_trace_t object, const rocprofvis_dm_event_id_t event_id);
        // Static method to add stack frame to event stack trace. Used by database component via binding interface
        // @param object - stacktrace object handle to add new stack frame record to.
        // @param data - reference to a new record parameters structure
        // @return status of operation       
        static rocprofvis_dm_result_t                   AddStackFrame(const rocprofvis_dm_stacktrace_t object, rocprofvis_db_stack_data_t & data);
        // Static method to add event extended data. Used by database component via binding interface
        // @param object - trace object handle to add extended data object to.
        // @param event_id - 60-bit event id and 4-bit operation type
        // @return status of operation        
        static rocprofvis_dm_flowtrace_t                AddExtData(const rocprofvis_dm_trace_t object, const rocprofvis_dm_event_id_t event_id);
        // Static method to add new record to extended data object. Used by database component via binding interface
        // @param object - extended data object handle to add new record to.
        // @param data - reference to a new record parameters structure
        // @return status of operation      
        static rocprofvis_dm_result_t                   AddExtDataRecord(const rocprofvis_dm_extdata_t object, rocprofvis_db_ext_data_t & data);
        // Static method to add new record to argument data object. Used by database component via binding interface
        // @param object - extended data object handle to add new record to.
        // @param data - reference to a new record parameters structure
        // @return status of operation      
        static rocprofvis_dm_result_t                   AddArgDataRecord(const rocprofvis_dm_extdata_t object, rocprofvis_db_argument_data_t & data);
        // Static method to add new event groups object. Used by database component via binding interface
        // @param object - trace object handle to add event groups object to.
        // @param id - id of new event groups object
        // @param data - groups and members, moved into the new object
        // @return handle of new event groups object
        static rocprofvis_dm_eventgroups_t              AddEventGroups(const rocprofvis_dm_trace_t object, rocprofvis_dm_event_groups_id_t id, rocprofvis_db_event_groups_data_t & data);
        // Static method to add new table. Used by database component via binding interface
        // @param object - trace object handle to add table object to.
        // @param query - pointer to table query string
        // @param description - pointer to table description string
        // @return status of operation           
        static rocprofvis_dm_table_t                    AddTable(const rocprofvis_dm_trace_t object, rocprofvis_dm_charptr_t query, rocprofvis_dm_charptr_t description);
        // Static method to remove existing table. Used by database component via binding interface
        // @param object - trace object handle to remove table object from.
        // @param query - pointer to table query string
        // @return status of operation        
        static rocprofvis_dm_result_t                   RemoveTable(const rocprofvis_dm_trace_t object, rocprofvis_dm_charptr_t query);
        // Static method to add new table. Used by database component via binding interface
        // @param object - trace object handle to add table object to.
        // @param node - node index
        // @param name - name of the table
        // @param handle - handle to the table
        // @return status of operation  
        static rocprofvis_dm_table_t                    AddInfoTable(const rocprofvis_dm_trace_t object, rocprofvis_dm_node_id_t node, rocprofvis_dm_charptr_t name, rocprofvis_dm_table_t handle);
        // Static method to add new empty row to table object. Used by database component via binding interface
        // @param object - table object handle to add new row to.
        // @return status of operation  
        static rocprofvis_dm_table_row_t                AddTableRow(const rocprofvis_dm_table_t object);
        // Static method to add new column name to table object. Used by database component via binding interface
        // @param object - table object handle to add new column to.
        // @param column_name - name of new column
        // @return status of operation  
        static rocprofvis_dm_result_t                   AddTableColumn(const rocprofvis_dm_table_t object, rocprofvis_dm_charptr_t column_name);
        // Static method to add new column enumeration to table object. Used by database component via binding interface
        // @param object - table object handle to add new column to.
        // @param column_enum - enumeration constant of new column
        // @return status of operation 
        static rocprofvis_dm_result_t                   AddTableColumnEnum(const rocprofvis_dm_table_t object, rocprofvis_db_table_column_enum_t column_enum);
        // Static method to add new column type to table object. Used by database component via binding interface
        // @param object - table object handle to add new column to.
        // @param column_type - type constant of new column
        // @return status of operation 
        static rocprofvis_dm_result_t                   AddTableColumnType(const rocprofvis_dm_table_t object, rocprofvis_db_data_type_t column_type);
        // Static method to add new cell to table row object. Used by database component via binding interface
        // @param object - table row object handle to add new cell to.
        // @param cell_value - pointer to table value string
        // @return status of operation  
        static rocprofvis_dm_result_t                   AddTableRowCell(const rocprofvis_dm_table_row_t object, rocprofvis_dm_charptr_t cell_value);
        // Static method to  add event level to a map array. Used by database component via binding interface
        // @param object - trace object handle to add new string to
        // @param event_id - 60-bit event id and 4-bit operation type
        // @param level - event level in graph
        // @return status of operation
        static rocprofvis_dm_result_t                   AddEventLevel(const rocprofvis_dm_trace_t object,  const rocprofvis_dm_event_id_t event_id, rocprofvis_dm_event_level_t level);
        // Static method to add topology node. Used by database component via binding interface
        // @param object - trace object handle to add table object to.
        // @param track_indentifiers - structure with track identifiers
        // @param description - pointer to table description string
        // @return status of operation           
        static rocprofvis_dm_result_t                   AddTopologyNode(const rocprofvis_dm_trace_t object, rocprofvis_dm_track_identifiers_t * track_indentifiers);
        static rocprofvis_dm_result_t                   AddTopologyNodeProperty(const rocprofvis_dm_trace_t object, rocprofvis_dm_track_identifiers_t * track_identifiers, rocprofvis_db_topology_data_type_t type, const char* table, const char* name, void* value);

        static rocprofvis_dm_result_t                   CheckSliceExists(const rocprofvis_dm_trace_t object, const rocprofvis_dm_timestamp_t start, const rocprofvis_dm_timestamp_t end, const rocprofvis_dm_hashed_timestamp_tag_t tag, const rocprofvis_db_num_of_tracks_t num, const rocprofvis_db_track_selection_t tracks);
        static rocprofvis_dm_result_t                   CheckEventPropertyExists(const rocprofvis_dm_trace_t object, const rocprofvis_dm_event_property_type_t type, const rocprofvis_dm_event_id_t event_id);
        static rocprofvis_dm_result_t                   CheckTableExists(const rocprofvis_dm_trace_t object, const rocprofvis_dm_table_id_t table_id);
        static rocprofvis_dm_result_t                   CompleteSlice(const rocprofvis_dm_slice_t object);
        static rocprofvis_dm_result_t                   RemoveSlice(const rocprofvis_dm_trace_t trace, const rocprofvis_dm_track_id_t track_id, const rocprofvis_dm_slice_t object);

        void                                            BuildStringsOrderArray();
        static void                                     MetadataLoaded(const rocprofvis_dm_trace_t object);
        static const size_t                             GetStringOrder(const rocprofvis_dm_trace_t object, uint32_t index);
        static rocprofvis_dm_result_t                   GetStringIndices(const rocprofvis_dm_trace_t object, rocprofvis_dm_num_string_table_filters_t num, rocprofvis_dm_string_table_filters_t substrings, bool include_substring, bool partial_matching, std::vector<rocprofvis_dm_index_t>& indices);


        // trace parameters structure
        rocprofvis_dm_trace_params_t                    m_parameters;
        // binding info structure
        rocprofvis_dm_db_bind_struct                    m_binding_info;
        // pointer to database object
        rocprofvis_dm_database_t                        m_db;
        // vector array of Track objects
        std::vector<std::unique_ptr<Track>>             m_tracks;
        // vector array of Flow trace objects
        std::vector<std::shared_ptr<FlowTrace>>         m_flow_traces;
        // vector array of Stack trace objects
        std::vector<std::shared_ptr<StackTrace>>        m_stack_traces;
        // vector array of Extended data objects
        std::vector<std::shared_ptr<ExtData>>           m_ext_data;
        // vector array of Table objects
        std::vector<std::shared_ptr<Table>>             m_tables;
        // vector array of Event groups objects
        std::vector<std::shared_ptr<EventGroups>>       m_event_groups;
        // vector array of Table objects
        std::vector<std::unique_ptr<InfoTable>>         m_info_tables;
        // Strings in insertion order. deque keeps existing string pointers valid
        // when a later slice interns another name.
        std::deque<std::string>                         m_strings;
        // Text to the index in m_strings. Existing text is not inserted again.
        std::unordered_map<std::string, uint32_t>       m_string_to_index;
        // Rank of each string index in lexicographic order. Rebuilt when a
        // sort asks for a rank and new strings have been interned since.
        std::vector<uint32_t>                           m_sorted_strings_lookup_array;
        mutable std::shared_mutex                       m_string_lock;
        // map of every event level in graph
        event_level_map_t                               m_event_level_map;
        // object mutex, for shared access
        mutable std::shared_mutex                       m_lock;
        // object mutex, for shared access
        mutable std::shared_mutex                       m_event_property_lock[kRPVDMNumEventPropertyTypes];

        TopologyNodeRoot                                m_topology_root;
};


}  // namespace DataModel
}  // namespace RocProfVis
