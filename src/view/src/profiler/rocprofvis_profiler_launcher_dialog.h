// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller_enums.h"
#include "rocprofvis_events.h"
#include "rocprofvis_event_manager.h"
#include "rocprofvis_profiler_launch_orchestrator.h"
#include "rocprofvis_launch_config.h"
#include "rocprofvis_profiler_backend.h"
#include "rocprofvis_launch_preset_manager.h"
#include "rocprofvis_launch_shared_tabs.h"
#include "rocprofvis_profiles_document.h"
// TEMPORARY (remote/SSH): the SSH connection authoring UI is only available
// when remote support is built. Remove this guard when the remote feature
// graduates.
#ifdef ROCPROFVIS_ENABLE_REMOTE
#    include "remote/rocprofvis_remote_file_browser.h"
#    include "remote/rocprofvis_remote_trace_orchestrator.h"
#    include "remote/rocprofvis_ssh_connection_store.h"
#    include "remote/rocprofvis_ssh_fetch.h"
#    include "remote/rocprofvis_ssh_settings_dialog.h"
#include "remote/rocprofvis_ssh_uri.h"
#    ifdef ROCPROFVIS_ENABLE_AGENTIC_PROFILING
#        include "widgets/rocprofvis_dialog.h"
#    endif
#endif
#include <memory>
#include <string>
#include <vector>
#include <utility>

namespace RocProfVis
{
namespace View
{

class AppWindow;
class HSplitContainer;
class SettingsManager;
class VFixedContainer;

class ProfilerLauncherDialog
{
public:
    ProfilerLauncherDialog(AppWindow* app_window);
    ~ProfilerLauncherDialog();

    void Show();
    void Render();
    void Update();

#if defined(ROCPROFVIS_ENABLE_REMOTE) && defined(ROCPROFVIS_ENABLE_AGENTIC_PROFILING)
    // A profile Ask Optiq sets up. Empty fields keep the saved profile's values,
    // or the defaults for a new run.
    struct AssistantProfileRequest
    {
        std::string profile;
        // For a new run: "rocprofv3", the default, for a timeline trace, or
        // "rocprof-compute" for one kernel's hardware counters.
        std::string profiler;
        // A new rocprof-compute run without one reuses the program, arguments
        // and machine of the run set up last.
        std::string executable;
        std::string arguments;
        std::string output_directory;
        std::string connection_name;
        std::string tools_directory;
        std::string save_as;
        // rocprof-compute only: the kernel to collect counters for.
        std::string kernel;
    };

    // Ask Optiq's access to profiling. None of it carries a secret: the user
    // types passwords into the connection form, which keeps them in the system
    // credential store. Only an unchanged launch profile the user saved runs
    // without their confirming the command.
    // The methods that return a string return the reason they refused, or empty.
    std::string DescribeAssistantSetup();
    std::string AddAssistantConnection(const SshConnectionConfig& draft);
    std::string PrepareAssistantProfile(const AssistantProfileRequest& request,
                                        std::string&                   summary_out);
    // Connects and logs in, running nothing. An empty name means the
    // launcher's connection, or the only saved one.
    std::string TestAssistantConnection(const std::string& connection_name);
    std::string RequestAssistantRun();
    // True while the connection form, a connection test, or a run waits on the
    // user or is still going.
    bool AssistantActionPending() const;
    // What that wait is doing now, for Ask Optiq's status line. Empty when idle.
    std::string AssistantActionStatus() const;
    // What the user decided, or how the run went. A run whose trace opened sets
    // opened_trace_out to that tab's project id. Cleared once read.
    std::string TakeAssistantActionResult(std::string& opened_trace_out);
#endif

private:
    struct ExecutionCache
    {
        std::vector<std::pair<std::string, std::string>> curated_env_vars;
        std::vector<std::pair<std::string, std::string>> env_vars;
        // Complete argument list for the profiler process, as emitted by the
        // backend. Both the launch and the command preview read this, so what
        // is shown is what runs.
        std::vector<std::string>                         argv;
        rocprofvis_profiler_tool_t                       tool = kRPVProfilerToolNone;
        // argv[0] as the run will see it: for a local run the absolute path
        // resolved on this machine, for a remote one what the remote will resolve
        // (<tool_directory>/<name>, or the bare name for its $PATH). Display only
        // - the launch passes the tool enum and the controller resolves it again.
        std::string                                      argv0;
        // Why local resolution failed, if it did. Always empty for a remote run:
        // the tool lives on a filesystem this machine cannot search, so this
        // machine's answer would be about the wrong host.
        std::string                                      resolve_error;
        std::string                                      command_preview;
    };

    // Memoized argv[0]. Resolving it is a controller call that searches the
    // filesystem, so it is not redone for edits that cannot affect it.
    struct ToolPathCache
    {
        rocprofvis_profiler_tool_t tool = kRPVProfilerToolNone;
        std::string                directory;
        std::string                python_environment;
        bool                       ssh       = false;
        bool                       populated = false;

        std::string argv0;
        std::string error;
    };

    void OnLaunchClicked();
    void OnCancelClicked();
    // The form error from the last Launch click, else the run's error outcome
    // message; empty when there is neither.
    std::string LastRunError() const;
    // Hides the window without tearing down an in-flight or finished run, so
    // "View Last Run" still works on reopen. The session is replaced only by a
    // new Launch, or destroyed with the dialog.
    void Hide();
    // Reacts to run-state edges reported by the orchestrator: appends the
    // completion/failure/cancel epilogue lines and, while the window is
    // hidden, the settle notification.
    void HandleStateTransition(rocprofvis_profiler_state_t new_state);
    void RebuildComposedOutput();
    void RefreshExecutionCache();
    // The process spec for `cache`: what a launch runs and what the command
    // preview shows, so the two cannot differ.
    void BuildLaunchSpec(ExecutionCache const& cache, ProfilerLaunchSpec& spec) const;
    void RefreshToolPath(bool force);

    bool IsSshMode() const
    {
#ifdef ROCPROFVIS_ENABLE_REMOTE
        return m_config.connection == ConnectionType::kSsh;
#else
        // Remote support not built: always local, regardless of loaded config.
        return false;
#endif
    }
    // Loads the active run destination's tools folder and Python environment
    // into m_config. Call whenever the destination changes; closes the
    // Environment window so unsaved edits cannot land on another destination.
    void ApplyLaunchEnvironment();
    // Forces m_config.tool to be one the current backend actually offers, falling
    // back to its first tool. Call after anything that can change either side of
    // that pairing - a backend switch, or loading a profile that may name a tool
    // this backend does not have (or none at all). Without it the combo could
    // display one tool while the launch ran another.
    void SyncToolWithBackend();
    // Display name of the currently selected tool, for the combo and the title.
    std::string CurrentToolDisplayName() const;

    void RenderToolbar();

    // Top-level view routing: the dialog is either in "configure" mode (author
    // the launch) or "run" mode (a focused output console shown once a run has
    // been launched). m_show_run_view selects which is rendered.
    void RenderContent();
    void RenderConfigureOptions();
    void RenderConfigureCMD();
    void RenderMessages();
    void RenderStatusBar();

    // Under "Where to run": why the tool could not be resolved, or that a
    // configured tool directory is deciding which build runs.
    void RenderToolResolutionNotice();
    // Deeper, less-common backend settings, shown in a separate floating window
    // opened from the Profiling Options card's Advanced button.
    void RenderAdvancedWindow();
    // Where the profiler tools and their Python environment live, shown in a
    // separate floating window opened from the "Where to run" card's Advanced
    // button. Applies to every backend.
    void RenderToolLocationsWindow();
    // Combined "Arguments & Environment" card on the main launcher form:
    // command-line args (one edit box, added as pills) lead, environment
    // variables (name/value, added as pills) grow below. Clicking a pill pulls
    // it back into the editor to edit/remove.
    void RenderArgsEnvPanel();
    // One-line "what is being run" summary of the current configuration,
    // captured into m_run_summary at launch for the run view.
    std::string BuildRunSummary() const;
#ifdef ROCPROFVIS_ENABLE_REMOTE
    // TEMPORARY (remote/SSH): SSH connection selector + popups.
    void RenderRemoteSection();
    void RenderRemotePopups();
#endif

    // Collapses the local profiler state and the remote workflow phase into a
    // single console status badge (label + semantic level) plus an optional
    // detail line (e.g. the remote download path).
    void ComputeConsoleStatus(std::string& out_label, ConsoleStatusLevel& out_level,
                              std::string& out_detail) const;

    void SwitchBackend(int index);
    void LoadFromSettings();
    void SaveToSettings();
#ifdef ROCPROFVIS_ENABLE_REMOTE
    void ApplySelectedConnection();  // TEMPORARY (remote/SSH)
    // Reloads the connection store and selects the first connection when the
    // selected one has been deleted (from any dialog's store).
    void ValidateSelectedConnection();
    // True when the bound connection has the host and user needed to connect.
    bool HasRemoteConnection() const;
    bool DownloadBusy() const;
    // Lazily constructs m_remote_file_browser (bound to the shared RemoteUri).
    void EnsureRemoteFileBrowser();
#endif
    // Browse handler for path fields: the local file/path picker, or in SSH mode
    // the shared remote file browser. Writes the pick into the field and marks
    // the execution cache dirty. Empty in SSH mode until a connection is set up,
    // which disables Browse there.
    TargetBrowseFn MakeBrowseFn();
    // Moves `path` to the front of `recents` (a ProfilerSettings recent list)
    // and saves the profiler settings.
    void AddRecentPath(std::vector<std::string>& recents, std::string const& path);

    AppWindow* m_app_window;

    // Run engine: owns the local / remote sessions and the normalized run state.
    // The dialog drives it (Launch/Cancel/Update) and reads state back via its
    // getters; it never touches the underlying sessions directly. Hide() does
    // not Close() it, so a last run remains viewable after the window is closed.
    ProfilerLaunchOrchestrator m_profile_orchestrator;

#ifdef ROCPROFVIS_ENABLE_REMOTE
    // TEMPORARY (remote/SSH): SSH connection authoring. The connection config is
    // owned here as a shared RemoteUri (edited via the on-demand
    // SshSettingsDialog) and handed to the orchestrator at launch, mirroring the
    // SshFileDialog pattern.
    std::shared_ptr<RemoteUri>             m_remote_uri;
    SshConnectionStore                     m_connection_store;
    std::string                            m_selected_connection_id;
    std::unique_ptr<SshSettingsDialog>     m_ssh_settings_dialog;
    // Shared remote file/directory picker for the Target section's Browse
    // buttons; created lazily on first remote browse (see EnsureRemoteFileBrowser).
    std::unique_ptr<RemoteFileBrowser>     m_remote_file_browser;
    // The current remote run's trace downloader, shared with the run (which
    // starts the auto-open download on it). Open Trace downloads on it too.
    std::shared_ptr<RemoteTraceOrchestrator> m_download_orchestrator;
    // Whether the downloader's current failure has been shown, so each failed
    // download is reported once.
    bool                                   m_download_failure_reported;
    bool                                   m_remote_show_progress_popup;
    FileStat::Snapshot                     m_remote_last_progress;
#    ifdef ROCPROFVIS_ENABLE_AGENTIC_PROFILING
    enum class AssistantAction : uint8_t
    {
        kNone,
        kConnectionForm,
        kConnectionTest,
        kRunConfirmation,
        // Confirmed, and until the run ends and its trace has downloaded.
        kRunning
    };
    std::string AssistantBusyReason() const;
    std::string AssistantDraftSummary();
    // The saved connection named name into id_out, or the reason there is
    // none. An empty name leaves id_out empty.
    std::string FindAssistantConnection(const std::string& name, std::string& id_out);
    // Settles a connection test or a run once it has an answer.
    void UpdateAssistantAction();
    // The launcher's settings as one string, for telling whether they changed.
    std::string AssistantDraftSnapshot();
    // True when the launcher holds a launch profile the user saved, exactly as
    // they saved it, so it runs without a confirmation.
    bool AssistantRunsAsSaved();
    void StartAssistantRun();
    // True for a rocprof-compute capture, whose workload Optiq cannot open
    // until rocprof-compute analyze has turned it into a database.
    bool DraftIsComputeCapture() const;
    // Runs that analyze on the workload the finished capture reported. Returns
    // why it could not, or empty.
    std::string StartAssistantAnalyze();

    bool                                     m_assistant_remote_draft = false;
    AssistantAction                          m_assistant_action = AssistantAction::kNone;
    std::string                              m_assistant_result;
    std::string                              m_assistant_where;
    // AssistantDraftSnapshot() of an unchanged user profile Ask Optiq loaded, or
    // empty.
    std::string                              m_assistant_as_saved;
    // The running capture is analyzed once it ends, so its result can open.
    bool                                     m_assistant_analyze_capture = false;
    // How long that capture took, once it has ended. Zero for any other run.
    double                                   m_assistant_capture_seconds = 0.0;
    std::string                              m_assistant_opened_trace;
    std::unique_ptr<RemoteTraceOrchestrator> m_assistant_test;
    ConfirmationDialog                       m_run_confirmation;
#    endif
#endif

    bool m_should_open;
    bool m_show_window;
    // Once a run is launched the dialog swaps to a focused output view; the
    // user returns to configuration via "Back to Configuration". Hide() and
    // Show() put this back to the configure screen so "View Last Run" is
    // visible; they do not discard the run.
    bool m_show_run_view;
    // Whether the separate "Advanced Options" window is open.
    bool m_show_advanced_window;
    // Whether the separate "Tool Locations" window is open.
    bool m_show_tool_locations_window;
    // The Environment window's fields while it is open. Applied to m_config and
    // saved for the active run destination only on OK.
    LaunchEnvironment m_environment_edit;
    // "Add" edit-box buffers for the Arguments & Environment panel.
    std::string m_arg_input;
    std::string m_env_name_input;
    std::string m_env_value_input;
    // Wall-clock timing for the run view's elapsed readout. Start is set on
    // launch; end is frozen when the run finishes (0 while still running).
    double m_run_start_time;
    double m_run_end_time;
    // Last run state the dialog has reacted to, so Update() can detect edges and
    // append epilogue text once per transition.
    rocprofvis_profiler_state_t m_last_seen_state;

    // Backend system
    std::vector<std::unique_ptr<IProfilerBackend>> m_backends;
    int m_backend_index;

    // Config
    LaunchConfig m_config;
    ExecutionCache m_execution_cache;
    ToolPathCache  m_tool_path;
    // Rebuild m_execution_cache (SaveSettings/flatten/preview - all allocating)
    // only when a control reported an actual change, not every frame. Also set
    // on open / backend switch / preset load.
    bool m_execution_cache_dirty = true;

    // Presets
    LaunchPresetManager m_preset_manager;
    std::string m_current_preset_name;

    // Composed console output. The run state itself lives in the orchestrator;
    // these are the view-owned text pieces assembled for display.
    std::string m_output_text;
    std::string m_output_preamble;
    std::string m_output_epilogue;
    // BuildRunSummary() as of the last launch, so the run view describes the
    // run rather than whatever the configuration has been edited to since.
    std::string m_run_summary;
    std::string m_process_output_raw;
    std::string m_process_output_stripped;
    // Why the last Launch click was rejected before a run started. Run
    // failures are the orchestrator's outcome instead.
    std::string m_error_message;

    std::vector<WarningMessage> m_messages;

    // UI state
    bool m_auto_scroll_output;
    bool m_bring_to_front_on_focus;

    std::unique_ptr<VFixedContainer> m_container;
    std::unique_ptr<HSplitContainer> m_configure_container;

    SettingsManager& m_settings;
};

}  // namespace View
}  // namespace RocProfVis
