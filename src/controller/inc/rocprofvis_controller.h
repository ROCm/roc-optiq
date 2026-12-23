// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller_enums.h"
#include "rocprofvis_controller_types.h"

#ifdef __cplusplus
extern "C"
{
#endif

/*
* Create a controller for a given trace file.
* Future iterations may need a different mechanism, but for now we shall just assume everything is running on the same machine.
* @param filename File to open.
* @returns A valid controller, initialized to load the trace or nullptr on error.
*/
rocprofvis_controller_t* rocprofvis_controller_alloc(char const* const filename, char const* const config_path, bool use_profiler_hub=false);

/*
* TEMPORARY (trace compare): remove this guard when the feature graduates.
*/
#ifdef ROCPROFVIS_ENABLE_TRACE_COMPARE
/*
* Create a system controller that loads several trace files as one combined trace.
* Used by the Compare feature so two (or more) traces overlay on a single timeline; each
* file's tracks are tagged with its source instance index (see kRPVControllerTrackInstanceId).
* @param filenames Array of trace file paths.
* @param count Number of entries in filenames.
* @param config_path Application config directory passed to the trace. May be null.
* @param use_profiler_hub true to open the files with the profiler hub when it supports them all.
* @returns A valid controller, initialized to load the traces or nullptr on error.
*/
rocprofvis_controller_t* rocprofvis_controller_alloc_compare(char const* const* filenames,
                                                             uint64_t           count,
                                                             char const* const  config_path,
                                                             bool               use_profiler_hub = false);
#endif

/*
* Loads the file into the controller or returns an error.
* @param controller The controller to load into.
* @param future The object that tells you when the file has been loaded.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_load_async(rocprofvis_controller_t* controller, rocprofvis_controller_future_t* future);
/* JSON: CreateController
{
    file_path: String,
}
->
{
    controller: RPVController
}
*/

/*
* Allocate a future object for use in async. calls.
* @returns A valid future object, or nullptr.
*/
rocprofvis_controller_future_t* rocprofvis_controller_future_alloc(void);

/*
* Allocate an array with an initial size for members (it will grow if needed).
* @param initial_size Initial array size.
* @returns A valid array object, or nullptr.
*/
rocprofvis_controller_array_t* rocprofvis_controller_array_alloc(uint32_t initial_size);

rocprofvis_controller_arguments_t* rocprofvis_controller_arguments_alloc(void);

/*
* Allocate a summary metrics container.
* @returns A valid summary metrics container object, or nullptr.
*/
rocprofvis_controller_summary_metrics_t* rocprofvis_controller_summary_metrics_alloc(void);

/*
* Gets the property value from the provided object or returns an error.
* @param object The object to access.
* @param property The property to access.
* @param index The index to access.
* @param value Value to write to.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_get_uint64(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, uint64_t* value);

/*
* Gets the property value from the provided object or returns an error.
* @param object The object to access.
* @param property The property to access.
* @param index The index to access.
* @param value Value to write to.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_get_double(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, double* value);

/*
* Gets the property value from the provided object or returns an error.
* @param object The object to access.
* @param property The property to access.
* @param index The index to access.
* @param value Value to write to.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_get_object(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, rocprofvis_handle_t** value);

/*
* Gets the object type of the provided object or returns an error.
* @param object The object to access.
* @param type Output to write to.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_get_object_type(rocprofvis_handle_t* object, rocprofvis_controller_object_type_t* type);

/*
* Gets the property value from the provided object or returns an error.
* @param object The object to access.
* @param property The property to access.
* @param index The index to access.
* @param value Buffer to write the string to, or null to access the length of the string.
* @param length Pointer to integer that contains the length of the buffer or to write the length of the string to.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_get_string(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, char* value, uint32_t* length);

/*
* Waits on the future until it is completed or an error or timeout occurs.
* @param object The future to wait on.
* @param timeout The timeout to wait, 0.0f will not wait at all and FLT_MAX will wait infinitely.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_future_wait(rocprofvis_controller_future_t* object, float timeout);

/*
* Attempts to cancel the future. It is an error to assume operations can be cancelled.
* @param object The future to try to cancel.
* @returns kRocProfVisResultSuccess if cancelled or an error code if the operation could not be cancelled.
*/
rocprofvis_result_t rocprofvis_controller_future_cancel(rocprofvis_controller_future_t* object);

/*
* Creates an analysis view from the data - the args object contains the specification for what analysis to run.
* This will require further definition depending on what analysis needs to be generated.
* In an ideal world this would actually be performed using Python scripts.
* @param controller The controller to analyze.
* @param args The arguments for the analysis - the properties and behaviour of this will be defined as analysis functions are developed.
* @param result The future to wait on and return the results.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_create_analysis_view_async(rocprofvis_controller_t* controller, rocprofvis_controller_arguments_t* args, rocprofvis_controller_future_t* result);
/* JSON: CreateAnalysisView
{
    controller: Int,
    args: Object,
}
->
{
    view: RPVView
}
*/

/*
* Closes the view and frees any associated memory
* @param controller The controller.
* @param view The view.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_close_view(rocprofvis_controller_t* controller, rocprofvis_controller_view_t* view);
/* JSON: CloseView
{
    controller: Int,
    view: Int,
}
*/

/*
* Fetches more data for the track.
* Arrays have to be owned by the caller, not the controller as this is a better match to an RPC API.
* The track loading returns the raw data only - it can do so by time segment or indexed
* @param controller The controller.
* @param track The track to fetch data from
* @param start_time The start time for the results
* @param end_time The end time for the results
* @param result The future to wait on
* @param output The array to write to
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_track_fetch_async(rocprofvis_controller_t* controller, rocprofvis_controller_track_t* track, double start_time, double end_time, rocprofvis_controller_future_t* result, rocprofvis_controller_array_t* output);
/* JSON: TrackFetch
{
    track: Int,
    start_time: Double,
    end_time: Double,
}
->
{
    results: Array[RPVEvent/RPVSample],
    type: rocprofvis_controller_track_type_t
}
*/

/*
* Fetches more data for the graph, generating a LOD if needded.
* Arrays have to be owned by the caller, not the controller as this is a better match to an RPC API.
* For a graph the array contains samples or events as appropriate - they may be real or synthetic depending on zoom level
* @param controller The controller.
* @param graph The graph to fetch data from
* @param start_time The start time for the results
* @param end_time The end time for the results
* @param x_resolution The number of pixels that can be displayed on the horizontal axis
* @param result The future to wait on
* @param output The array to write to
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_graph_fetch_async(rocprofvis_controller_t* controller, rocprofvis_controller_graph_t* graph, double start_time, double end_time, uint32_t x_resolution, rocprofvis_controller_future_t* result, rocprofvis_controller_array_t* output);
/* JSON: GraphFetch
{
    graph: Int,
    start_time: Double,
    end_time: Double,
    x_resolution: Int,
}
->
{
    results: Array[RPVEvent/RPVSample],
    type: rocprofvis_controller_graph_type_t
}
*/

/*
* Setup the table based on the values in 'args' and fetch initial data.
* Arrays have to be owned by the caller, not the controller as this is a better match to an RPC API.
* Loading returns the formatted data for each row.
* The caller can load more data using rocprofvis_controller_get_indexed_property_async to load by row index.
* @param controller The controller.
* @param table The table to fetch data from
* @param args The arguments that setup the table
* @param result The future to wait on
* @param output The array to write to
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_table_fetch_async(rocprofvis_controller_t* controller, rocprofvis_controller_table_t* table, rocprofvis_controller_arguments_t* args, rocprofvis_controller_future_t* result, rocprofvis_controller_array_t* output);
/* JSON: TableFetch
{
    controller: Int,
    table: Int,
    args: Object,
}
->
{
    results: Array[Array[UInt64/Double/String]]
}
*/

/*
* Writes the results of a table query to a .CSV file.
* @param controller The controller
* @param table The table to fetch data from
* @param args The arguments that setup the table
* @param result The future to wait on
* @param path The path to write the .CSV
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_table_export_csv(rocprofvis_controller_t* controller, rocprofvis_controller_table_t* table, rocprofvis_controller_arguments_t* args, rocprofvis_controller_future_t* result, char const* path);

/*
* Allocate a metrics container used for carrying compute trace metric data.
* @returns A valid metrics container object, or nullptr.
*/
rocprofvis_controller_metrics_container_t* rocprofvis_controller_metrics_container_alloc(void);

/*
* Frees the provided metrics container object
* @param object The object to free.
*/
void rocprofvis_controller_metrics_container_free(rocprofvis_controller_metrics_container_t* object);

/*
* Fetch compute trace metrics values, populating the passed in metrics container object.
* @param controller The controller
* @param args The input arguments
* @param result The future to wait on
* @param output The metrics container object to write to
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_metric_fetch_async(rocprofvis_controller_t* controller, rocprofvis_controller_arguments_t* args, rocprofvis_controller_future_t* result, rocprofvis_controller_metrics_container_t* output);

/*
 * Fetch the PC sampling code objects, kernel symbols, and ISA lines needed to show
 * the ISA pane for a specific kernel asynchronously. The future's result is
 * kRocProfVisResultNotSupported when the trace's compute schema predates PC sampling.
 * @param controller The controller
 * @param args Input arguments (kernel id)
 * @param result The future to wait on
 * @param output The PC sampling handle to write to
 * @returns kRocProfVisResultSuccess or an error code.
 */
rocprofvis_result_t rocprofvis_controller_pc_sampling_fetch_isa_lines_async(rocprofvis_controller_t* controller, rocprofvis_controller_arguments_t* args, rocprofvis_controller_future_t* result, rocprofvis_handle_t* output);

/*
 * Fetch PC sampling source-file metadata, instruction/source mappings, and source
 * lines for a specific kernel and source file asynchronously. The future's result is
 * kRocProfVisResultNotSupported when the trace's compute schema predates PC sampling.
 * @param controller The controller
 * @param args Kernel ID, source file UUID, and optional workload ID. A zero source
 * file UUID selects the first kernel file, or the first workload file when the
 * kernel has no files. The supplied workload must own the kernel and output handle.
 * @param result The future to wait on
 * @param output The PC sampling handle to write to
 * @returns kRocProfVisResultSuccess or an error code.
 */
rocprofvis_result_t rocprofvis_controller_pc_sampling_fetch_source_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_arguments_t* args,
    rocprofvis_controller_future_t* result, rocprofvis_handle_t* output);

/*
 * Fetch PC sample states and stall reasons for a specific kernel asynchronously.
 * Instruction sample metadata is also fetched unless the optional
 * kRPVControllerPcSamplingArgsIncludeInstructionSamples argument is zero.
 * The future's result is kRocProfVisResultNotSupported when the trace's compute
 * schema predates PC sampling.
 * After sample states load, stall and instruction-sample groups are attempted
 * independently. Completion properties identify usable groups even when another
 * group fails. Retrying reuses completed groups and fetches incomplete groups.
 * @param controller The controller
 * @param args Input arguments (kernel id and optional instruction-sample flag)
 * @param result The future to wait on
 * @param output The PC sampling handle to write to
 * @returns kRocProfVisResultSuccess or an error code.
 */
rocprofvis_result_t rocprofvis_controller_pc_sampling_fetch_stalls_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_arguments_t* args,
    rocprofvis_controller_future_t* result, rocprofvis_handle_t* output);

/*
 * Fetch the workload's source files and stored source-line sample states, stall
 * reasons, and lookups. A trace with source files but no source-line sampling
 * completes successfully with empty sampling rows. Completed groups are cached.
 * Keep the controller, its workload-owned output handle, and the future valid
 * until the future completes. If cancelling, wait for completion before freeing
 * the controller or the future.
 * @param controller The compute controller.
 * @param args Input arguments containing kRPVControllerPcSamplingArgsWorkloadId.
 * @param result The future to wait on.
 * @param output The handle from kRPVControllerWorkloadSourceSampling for this workload.
 * @returns kRocProfVisResultSuccess or an error code.
 */
rocprofvis_result_t rocprofvis_controller_pc_sampling_fetch_workload_source_async(
    rocprofvis_controller_t* controller, rocprofvis_controller_arguments_t* args,
    rocprofvis_controller_future_t* result, rocprofvis_handle_t* output);

/*
* Get indexed properties from an object.
* @param controller The controller.
* @param object The event or sample to fetch data from
* @param property The property to access
* @param index The index to start at
* @param count The count of elements to get
* @param result The future to wait on
* @param output The array to write to
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_get_indexed_property_async(rocprofvis_controller_t* controller, rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, uint32_t count, rocprofvis_controller_future_t* result, rocprofvis_controller_array_t* output);
/* JSON: GetIndexedProperty
{
    controller: Int,
    object: Int,
    property: rocprofvis_property_t,
    start: Int,
    count: Int,
}
->
{
    results: Array[RPVEvent],
    type: rocprofvis_controller_object_type_t
}
*/

/*
* TEMPORARY (remote/SSH): remote connection C ABI. Remove this guard when the
* remote feature graduates.
*/
#ifdef ROCPROFVIS_ENABLE_REMOTE
/*
* Allocates ssh connection object using host and port parameters stored in arguments.
* @param args contains host name and port number
* @param output contains connection handler
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_ssh_connection_alloc(
    rocprofvis_controller_arguments_t* args,
    rocprofvis_controller_array_t* output);

/*
* Free libssh2 connection.
* @param connection libssh2 connection to disconnect
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_ssh_connection_free(
    rocprofvis_controller_connection_t* connection);

/*
* Connects to remote openssh system using connection object.
* @param connection libssh2 connection to authenticate
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_remote_connect_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection);

/*
* Exchanges one round trip with the remote host over an idle, authenticated
* connection. This keeps it open through NAT and firewall idle timeouts and
* answers the server's own keepalive requests. Does nothing while another job is
* using the connection; cancel the future to have it let go of the connection
* quickly for another operation. A connection that does not answer is marked unreusable
* (kRPVControllerRemoteConnectionReusable). Does not change
* kRPVControllerRemoteStatus, so it never disturbs another operation's outcome.
* @param future resolves once the round trip has finished or been skipped
* @param connection authenticated connection to keep alive
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_remote_keepalive_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection);

/*
* Closes an idle connection's SSH session and socket and marks it unreusable,
* without waiting on the remote host. The connection object stays valid, so
* anything still holding it can read its properties until it is freed. Does
* nothing while another job is using the connection; read
* kRPVControllerRemoteConnectionOpen once the future resolves to tell.
* @param future resolves once the connection has been closed or was found busy
* @param connection connection to close
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_remote_disconnect_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection);

/*
* Authenticates  connection to remote openssh system .
* @param connection libssh2 connection to authenticate
* @param args contains user name, password, path to public key
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_remote_authenticate_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection,
    rocprofvis_controller_arguments_t* args);

/*
* Execute command remotely over ssh.
* @param connection libssh2 connection for command execution
* @param args contains command line
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_remote_execute_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection,
    rocprofvis_controller_arguments_t* args
);

/*
* Execute command remotely over ssh. Currently supports download only
* @param connection libssh2 connection for file transfer
* @param args contains source and destination path 
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_remote_transfer_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection,
    rocprofvis_controller_arguments_t* args
);

/*
* Browse remote direcrory over ssh. 
* @param connection libssh2 connection for reading directory
* @param args contains remote path 
* @returns kRocProfVisResultSuccess or an error code.
*/

rocprofvis_result_t rocprofvis_controller_remote_browser_async(
    rocprofvis_controller_future_t* future,
    rocprofvis_controller_connection_t* connection,
    rocprofvis_controller_arguments_t* args
);

/*
* Reports host authentication decision 
* @param connection libssh2 connection to report to
* @param decision trust or reject connection
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_remote_submit_hostkey_decision(
    rocprofvis_controller_connection_t* connection,
    uint64_t decision);

/*
* Reports responses requested by interractive authentication callback 
* @param connection libssh2 connection to report to
* @param args contains array of responses
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_remote_submit_responses(
    rocprofvis_controller_connection_t* connection,
    rocprofvis_controller_arguments_t* args);

/*
* Cancels back end wait for prompt response
* @param connection libssh2 to cancel prompt
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_remote_cancel_prompt(
    rocprofvis_controller_connection_t* connection);

/*
* Resets the connection's SSH bridge cancellation/prompt state so the same
* live connection can be reused for further operations after a cancel. Clears
* the latched cancelled flag and any pending prompt/host-key state.
* @param connection The connection whose bridge state should be reset.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_remote_reset(
    rocprofvis_controller_connection_t* connection);
#endif // ROCPROFVIS_ENABLE_REMOTE

/*
* Frees the provided summary metrics container object
* @param object The object to free.
*/
void rocprofvis_controller_summary_metric_free(rocprofvis_controller_summary_metrics_t* object);

void rocprofvis_controller_arguments_free(rocprofvis_controller_arguments_t* args);

/*
* Frees the provided array
* @param object The object to free.
*/
void rocprofvis_controller_array_free(rocprofvis_controller_array_t* object);

/*
* Frees the provided future and any result it contains
* @param object The object to free.
*/
void rocprofvis_controller_future_free(rocprofvis_controller_future_t* object);

/*
* Frees the provided controller and all sub-objects
* @param object The object to free.
*/
void rocprofvis_controller_free(rocprofvis_controller_t* object);
/* JSON: FreeController
{
    controller: Int
}
*/

#ifdef __cplusplus
}
#endif

// The below would only be exposed to perform analysis - should be exposed to Python
#ifdef __cplusplus
extern "C"
{
#endif

/*
* Allocates a track
* @returns The track or nullptr
*/
rocprofvis_controller_track_t* rocprofvis_controller_track_alloc(void);

/*
* Allocates a graph
* @param track The owning track or nullptr
* @returns The graph or nullptr
*/
rocprofvis_controller_graph_t* rocprofvis_controller_graph_alloc(rocprofvis_controller_track_t* track);

/*
* Allocates a private query table (SystemTable) that is not the UI
* Event Table / Sample Table singleton. Tracks belong in fetch args,
* not on the alloc.
* @returns The table or nullptr
*/
rocprofvis_controller_table_t* rocprofvis_controller_table_alloc(void);

/*
* Allocates a private search-results table, the shape event search and the
* summary kernel-instance table use. Like table_alloc, this is not the
* controller's own singleton, so fetching through it does not overwrite what
* another reader is showing.
* @returns The table or nullptr
*/
rocprofvis_controller_table_t* rocprofvis_controller_search_table_alloc(void);

/*
* Allocates a sample
* @param track The owning track or nullptr
* @returns The sample or nullptr
*/
rocprofvis_controller_sample_t* rocprofvis_controller_sample_alloc(rocprofvis_controller_track_t* track);

/*
* Allocates an event
* @param track The owning track or nullptr
* @returns The event or nullptr
*/
rocprofvis_controller_event_t* rocprofvis_controller_event_alloc(rocprofvis_controller_track_t* track);

/*
* Allocates a flow-control entry
* @returns The flow-control or nullptr
*/
rocprofvis_controller_flow_control_t* rocprofvis_controller_flow_control_alloc(void);

/*
* Sets the property value from the provided object or returns an error.
* @param object The object to set.
* @param property The property to set.
* @param index The index to set.
* @param value Value to write.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_set_uint64(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, uint64_t value);

/*
* Sets the property value from the provided object or returns an error.
* @param object The object to set.
* @param property The property to set.
* @param index The index to set.
* @param value Value to write.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_set_double(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, double value);

/*
* Sets the property value from the provided object or returns an error.
* @param object The object to set.
* @param property The property to set.
* @param index The index to set.
* @param value Value to write.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_set_object(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, rocprofvis_handle_t* value);

/*
* Sets the property value from the provided object or returns an error.
* @param object The object to set.
* @param property The property to set.
* @param index The index to set.
* @param value Value to write.
* @param length Length of string to write.
* @returns kRocProfVisResultSuccess or an error code.
*/
rocprofvis_result_t rocprofvis_controller_set_string(rocprofvis_handle_t* object, rocprofvis_property_t property, uint64_t index, char const* value);

rocprofvis_result_t rocprofvis_controller_save_trimmed_trace(rocprofvis_handle_t* object, double start, double end, char const* path, rocprofvis_controller_future_t* future);

rocprofvis_result_t rocprofvis_controller_cleanup_trace_database(rocprofvis_handle_t* object, bool rebuild, rocprofvis_controller_future_t* future);

/*
* Frees the provided track
* @param track The track
*/
void rocprofvis_controller_track_free(rocprofvis_controller_track_t* track);

/*
* Frees the provided graph
* @param graph The graph
*/
void rocprofvis_controller_graph_free(rocprofvis_controller_graph_t* graph);

/*
* Frees the provided table
* @param table The table
*/
void rocprofvis_controller_table_free(rocprofvis_controller_table_t* table);

/*
* Frees the provided sample
* @param sample The sample
*/
void rocprofvis_controller_sample_free(rocprofvis_controller_sample_t* sample);

/*
* Frees the provided event
* @param event The event
*/
void rocprofvis_controller_event_free(rocprofvis_controller_event_t* event);

/*
* Frees the provided flow-control
* @param flow_control The flow-control
*/
void rocprofvis_controller_flow_control_free(rocprofvis_controller_flow_control_t* flow_control);

#ifdef __cplusplus
}
#endif
