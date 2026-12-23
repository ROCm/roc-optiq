// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller_enums.h"
#include "rocprofvis_events.h"
#include "rocprofvis_event_manager.h"
#include "rocprofvis_profiler_session.h"
// TEMPORARY (remote/SSH): the remote profiler session is only available when
// remote support is built. Remove this guard when the remote feature graduates.
#ifdef ROCPROFVIS_ENABLE_REMOTE
#include "rocprofvis_remote_profiler_session.h"
#endif
#include "rocprofvis_launch_shared_tabs.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

class AppWindow;
#ifdef ROCPROFVIS_ENABLE_REMOTE
class RemoteUri;  // TEMPORARY (remote/SSH)
class RemoteTraceOrchestrator;  // TEMPORARY (remote/SSH)
#endif

// View-layer orchestrator for a profiling run. Owns the local / remote profiler
// sessions and normalizes their two very different control flows (local is
// event-driven via kProfilerStatusChanged; remote is a polled phase machine)
// into a single run state, output stream, and trace path that the dialog can
// read without knowing which mechanism is active.
//
// Scope: this class is the "run engine" only. Config authoring, presets,
// command-preview, console-text composition (preamble/epilogue/ANSI strip), and
// all rendering remain in the ProfilerLauncherDialog. The dialog never touches
// the underlying sessions directly; it drives the orchestrator through Launch /
// Cancel / Close / Update and reads state back through the getters below.
class ProfilerLaunchOrchestrator
{
public:
    // Everything the orchestrator needs to start a run. The config/preset layer
    // (the dialog) assembles this from its LaunchConfig + execution cache.
    struct LaunchRequest
    {
        // What to run: binary, argv, env, working directory. Handed to the
        // session as-is.
        ProfilerLaunchSpec         spec;

        bool                       is_remote       = false;
        bool                       auto_load_trace = true;
        bool                       produces_trace  = true;

#ifdef ROCPROFVIS_ENABLE_REMOTE
        // Remote only: the connection/operation state for the SSH workflow.
        std::shared_ptr<RemoteUri> remote_uri;
        // Remote only: an authenticated session to run on instead of connecting
        // again. Dropped when it is for another connection.
        std::unique_ptr<SshSession> session;
#endif
    };

    explicit ProfilerLaunchOrchestrator(AppWindow* app_window);
    ~ProfilerLaunchOrchestrator();

    ProfilerLaunchOrchestrator(const ProfilerLaunchOrchestrator&)            = delete;
    ProfilerLaunchOrchestrator& operator=(const ProfilerLaunchOrchestrator&) = delete;

    // How a run ended, set once when it settles or fails to start. level is
    // kIdle until then and for a cancelled run; message is empty for a clean
    // success or a cancel.
    struct RunOutcome
    {
        ConsoleStatusLevel level = ConsoleStatusLevel::kIdle;
        std::string        message;
    };

    // Starts a run. Returns false on immediate failure (validation, allocation,
    // or could-not-start); GetOutcome() then carries the reason. Takes over
    // request.session.
    bool Launch(LaunchRequest& request);

    // Cancels the in-flight run (local process or remote workflow). No-op when
    // nothing is running. Returns false when the cancel request failed, in
    // which case the run keeps going.
    bool Cancel();

    // Tears down all run state (sessions, futures) and resets to Idle. The
    // orchestrator is reusable afterward. Hiding the launcher does not call
    // this: a finished run stays so the dialog can offer "View Last Run".
    void Close();

    // Per-frame pump. Drives the remote phase machine, pulls streamed output,
    // and normalizes the run state. AppWindow calls this every frame for as
    // long as the dialog object exists, including while the window is hidden,
    // so a capture that outlives the UI still settles and can auto-load.
    void Update();

    // --- Normalized, presentation-agnostic run state ------------------------

    rocprofvis_profiler_state_t GetState() const { return m_profiler_state; }
    bool                        IsRunning() const { return m_is_running; }
    bool                        IsRemote() const { return m_is_remote; }

    // Latest accumulated profiler stdout (raw, including ANSI). The view strips
    // and composes for display.
    std::string GetRawOutput() const { return m_raw_output; }

    // Returns true exactly once after the raw output changed, so the view knows
    // to re-strip / recompose. Clears the dirty flag.
    bool ConsumeOutputDirty();

    // Trace path the controller scraped, once the run has finished (local: the
    // path to open; remote: the trace's path on the remote host).
    std::string GetTracePath() const { return m_trace_path; }

    // Exit code of the most recent local run (valid after a failed local run).
    int32_t GetExitCode() const;

    // The current run's outcome; see RunOutcome.
    const RunOutcome& GetOutcome() const { return m_outcome; }

    // --- Remote-specific accessors for the download popup / auth modal ------
    // TEMPORARY (remote/SSH): remove these guards when remote graduates.
#ifdef ROCPROFVIS_ENABLE_REMOTE
    SshSession* GetRemoteSshSession() const;

    /*
     * The run's own copy of the launcher's RemoteUri: its connection and, once
     * profiling completes, the remote trace path. Null before a remote launch.
     */
    std::shared_ptr<RemoteUri> GetRemoteUri() const { return m_remote_uri; }

    /*
     * The run's trace downloader, shared with the launcher's Open Trace. It
     * takes over the run's connection once profiling is done, and runs the
     * auto-open download. Its downloads are not part of the run's state. Null
     * before a remote launch.
     */
    std::shared_ptr<RemoteTraceOrchestrator> GetDownloadOrchestrator() const
    {
        return m_download_orchestrator;
    }

    /*
     * Hands over the last run's authenticated session once the run has
     * finished and no download is using it. Returns null when there is none.
     */
    std::unique_ptr<SshSession> TakeSession();

    // True while the last remote run's worker still holds its session after a
    // failure or cancel.
    bool IsReleasingSession() const
    {
        return m_remote_session && m_remote_session->IsReleasingSession();
    }

    // Fills the status badge for a remote run (label + level + phase detail).
    // Returns false when no remote run is active (caller maps local state).
    bool GetRemotePhaseBadge(std::string& out_label, ConsoleStatusLevel& out_level,
                             std::string& out_detail) const;
#endif

private:
    void OnProfilerStateChanged(rocprofvis_profiler_state_t new_state);
    bool LaunchLocal(const LaunchRequest& request);
#ifdef ROCPROFVIS_ENABLE_REMOTE
    bool LaunchRemote(LaunchRequest& request);
#endif
    // Reads the controller's trace path into m_trace_path. NotSupported means
    // this run produces no trace file; anything else with an empty path means
    // a file was expected and could not be read.
    rocprofvis_result_t ResolveLocalTracePath();
    // The error outcome message for a local run that failed with exit code
    // m_profiler_session.GetExitCode().
    std::string LocalFailureMessage() const;

    AppWindow*                              m_app_window;
    ProfilerSession                         m_profiler_session;
#ifdef ROCPROFVIS_ENABLE_REMOTE
    std::unique_ptr<RemoteProfilerSession>  m_remote_session;
#endif
    EventManager::SubscriptionToken         m_profiler_status_token;

#ifdef ROCPROFVIS_ENABLE_REMOTE
    // The run's own copy of the launcher's RemoteUri, so the connection and the
    // parsed remote trace path stay with the run when the launcher's selection
    // changes.
    std::shared_ptr<RemoteUri>              m_remote_uri;
    // Remote trace download...
    std::shared_ptr<RemoteTraceOrchestrator> m_download_orchestrator;
#endif

    rocprofvis_profiler_state_t m_profiler_state;
    bool                        m_is_running;
    bool                        m_is_remote;
    bool                        m_download_trace;

    std::string m_raw_output;
    bool        m_output_dirty;
    std::string m_trace_path;
    RunOutcome  m_outcome;
};

}  // namespace View
}  // namespace RocProfVis
