// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_profiler_launch_orchestrator.h"
#include "rocprofvis_appwindow.h"
// TEMPORARY (remote/SSH): remove guard when remote graduates.
#ifdef ROCPROFVIS_ENABLE_REMOTE
#    include "remote/rocprofvis_remote_trace_orchestrator.h"
#include "remote/rocprofvis_ssh_uri.h"
#endif

#include <spdlog/spdlog.h>
#include <utility>

namespace RocProfVis
{
namespace View
{

ProfilerLaunchOrchestrator::ProfilerLaunchOrchestrator(AppWindow* app_window)
: m_app_window(app_window)
, m_profiler_session()
#ifdef ROCPROFVIS_ENABLE_REMOTE
, m_remote_session(nullptr)
#endif
, m_profiler_status_token(EventManager::InvalidSubscriptionToken)
#ifdef ROCPROFVIS_ENABLE_REMOTE
, m_remote_uri(nullptr)
, m_download_orchestrator(nullptr)
#endif
, m_profiler_state(kRPVProfilerStateIdle)
, m_is_running(false)
, m_is_remote(false)
, m_download_trace(true)
, m_raw_output()
, m_output_dirty(false)
, m_trace_path()
, m_outcome()
{
    // Listen for profiler state transitions surfaced by the AppMonitor. Filter
    // to events belonging to this orchestrator's LOCAL session by operation id
    // (the remote session manages its own profiler op internally).
    m_profiler_status_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kProfilerStatusChanged),
        [this](std::shared_ptr<RocEvent> event)
        {
            auto* status_event = dynamic_cast<ProfilerStatusEvent*>(event.get());
            if(status_event == nullptr)
            {
                spdlog::warn("Received non-ProfilerStatusEvent on ProfilerLaunchOrchestrator "
                             "subscriber");
                return;
            }
            if(status_event->GetOperationId() == m_profiler_session.GetOperationId())
            {
                OnProfilerStateChanged(status_event->GetState());
            }
        });
}

ProfilerLaunchOrchestrator::~ProfilerLaunchOrchestrator()
{
#ifdef ROCPROFVIS_ENABLE_REMOTE
    // Destroy the remote session (which owns the monitored SshSession) before
    // releasing our shared RemoteUri reference. The orchestrator holds its own
    // shared_ptr, so the deferred SSH teardown stays valid regardless of the
    // owning dialog's lifetime.
    m_download_orchestrator.reset();
    m_remote_session.reset();
#endif

    if(m_profiler_status_token != EventManager::InvalidSubscriptionToken)
    {
        EventManager::GetInstance()->Unsubscribe(
            static_cast<int>(RocEvents::kProfilerStatusChanged), m_profiler_status_token);
    }
}

bool ProfilerLaunchOrchestrator::Launch(LaunchRequest& request)
{
    // Fresh run: drop any prior remote session and reset normalized state /
    // output so stale data from a previous launch does not leak through.
#ifdef ROCPROFVIS_ENABLE_REMOTE
    m_download_orchestrator.reset();
    m_remote_session.reset();
#endif
    m_raw_output.clear();
    m_output_dirty   = false;
    m_trace_path.clear();
    m_outcome        = RunOutcome();
    m_profiler_state = kRPVProfilerStateIdle;
    m_is_running     = false;

    m_is_remote       = request.is_remote;
    m_download_trace  = request.auto_load_trace;

#ifdef ROCPROFVIS_ENABLE_REMOTE
    m_remote_uri =
        request.remote_uri ? std::make_shared<RemoteUri>(*request.remote_uri) : nullptr;
    if(request.is_remote)
    {
        return LaunchRemote(request);
    }
#endif
    return LaunchLocal(request);
}

bool ProfilerLaunchOrchestrator::LaunchLocal(const LaunchRequest& request)
{
    bool success = m_profiler_session.Launch(request.spec);

    if(!success)
    {
        m_outcome        = { ConsoleStatusLevel::kError, "Failed to launch profiler" };
        m_profiler_state = kRPVProfilerStateFailed;
        return false;
    }

    m_is_running     = true;
    m_profiler_state = kRPVProfilerStateRunning;
    return true;
}

#ifdef ROCPROFVIS_ENABLE_REMOTE
bool ProfilerLaunchOrchestrator::LaunchRemote(LaunchRequest& request)
{
    if(!request.remote_uri)
    {
        m_outcome        = { ConsoleStatusLevel::kError, "No SSH connection configured." };
        m_profiler_state = kRPVProfilerStateFailed;
        return false;
    }

    // Spawn a RemoteProfilerSession that drives connect -> auth -> remote launch.
    // Auth prompts surface via the SSH popups rendered by the dialog. The trace
    // download is not part of the run: it goes through a downloader shared with
    // the launcher's Open Trace, which takes over the run's connection. A
    // request session on the same connection skips connect -> auth; one for
    // another connection is dropped.
    m_remote_session =
        std::make_unique<RemoteProfilerSession>(m_remote_uri, request.produces_trace);
    m_remote_session->SetSession(std::move(request.session));
    m_download_orchestrator = std::make_shared<RemoteTraceOrchestrator>(
        m_remote_uri, [this](const std::string& local_path) {
            if(m_app_window && !local_path.empty())
            {
                m_app_window->OpenFile(local_path);
            }
        });

    bool success = m_remote_session->Launch(request.spec);

    if(!success)
    {
        m_outcome = { ConsoleStatusLevel::kError,
                      "Failed to start remote profiler: " +
                          (m_remote_session ? m_remote_session->GetStatusMessage()
                                            : std::string()) };
        m_profiler_state = kRPVProfilerStateFailed;
        m_remote_session.reset();
        m_download_orchestrator.reset();
        return false;
    }

    m_is_running     = true;
    m_profiler_state = kRPVProfilerStateRunning;
    return true;
}
#endif  // ROCPROFVIS_ENABLE_REMOTE

bool ProfilerLaunchOrchestrator::Cancel()
{
    bool result = false;
#ifdef ROCPROFVIS_ENABLE_REMOTE
    if(m_remote_session && m_remote_session->GetPhase() == RemoteProfilerSession::Phase::Profiling)
    {
        // Stopping only the profiler keeps the authenticated session: Update()
        // settles the run as cancelled and TakeSession() hands the session on
        // once the worker lets go of it. NotSupported means the run finished
        // first, which Update() reports.
        rocprofvis_result_t const cancelled = m_remote_session->Cancel();
        result = cancelled == kRocProfVisResultSuccess || cancelled == kRocProfVisResultNotSupported;
    }
    else if(m_remote_session)
    {
        // Tearing down the remote session cancels the in-flight connect or
        // authenticate phase via the AppMonitor's deferred teardown.
        m_remote_session.reset();
        m_profiler_state = kRPVProfilerStateCancelled;
        m_is_running     = false;
        result           = true;
    }
    else
#endif
    {
        rocprofvis_result_t const cancelled = m_profiler_session.Cancel();
        if(cancelled == kRocProfVisResultSuccess)
        {
            m_profiler_state = kRPVProfilerStateCancelled;
            m_is_running     = false;
        }
        // NotSupported: the run finished between the click and the call, so
        // there was nothing to stop. Reporting a failure there would be wrong,
        // and forcing the state to Cancelled would overwrite the real outcome;
        // Update() reports it on the next poll.
        result = cancelled == kRocProfVisResultSuccess || cancelled == kRocProfVisResultNotSupported;
    }
    return result;
}

void ProfilerLaunchOrchestrator::Close()
{
#ifdef ROCPROFVIS_ENABLE_REMOTE
    m_download_orchestrator.reset();
    m_remote_session.reset();
#endif
    m_profiler_session.Close();
    m_is_running     = false;
    m_profiler_state = kRPVProfilerStateIdle;
}

void ProfilerLaunchOrchestrator::Update()
{
#ifdef ROCPROFVIS_ENABLE_REMOTE
    if(m_remote_session)
    {
        // The remote session owns the connect -> auth -> profile phase machine.
        // The orchestrator stays "running" until it finishes, then settles to
        // the run's terminal result. The transient Idle state is never mirrored
        // back (it would regress the badge to [Idle]).
        m_remote_session->Update();
        rocprofvis_profiler_state_t remote_state = m_remote_session->GetProfilerState();

        std::string remote_out = m_remote_session->GetOutput();
        if(!remote_out.empty() && remote_out != m_raw_output)
        {
            m_raw_output   = std::move(remote_out);
            m_output_dirty = true;
        }

        if(m_remote_session->IsRunning())
        {
            m_is_running     = true;
            m_profiler_state = kRPVProfilerStateRunning;
        }
        else
        {
            m_is_running = false;

            if(remote_state == kRPVProfilerStateCompleted)
            {
                // Decided once, on the transition: the run's trace path is final
                // by then.
                if(m_profiler_state != kRPVProfilerStateCompleted)
                {
                    m_profiler_state = kRPVProfilerStateCompleted;
                    m_outcome        = { ConsoleStatusLevel::kSuccess, std::string() };
                    m_trace_path     = m_remote_uri ? m_remote_uri->GetRemoteResultPathString()
                                                    : std::string();
                    if(!m_trace_path.empty())
                    {
                        // With auto-open, the trace is downloaded once the run
                        // has produced a file.
                        if(m_download_trace && m_download_orchestrator)
                        {
                            m_download_orchestrator->SetSession(m_remote_session->TakeSession());
                            m_download_orchestrator->DownloadPath();
                        }
                    }
                    else if(m_download_trace && m_remote_session->GetTracePathResult() !=
                                                    kRocProfVisResultNotSupported)
                    {
                        // As for a local run: no guessing, tell the user where to
                        // look.
                        spdlog::warn("ProfilerLaunchOrchestrator: could not determine remote "
                                     "trace path from profiler output");
                        m_outcome = { ConsoleStatusLevel::kWarning,
                                      "The trace file could not be located in the profiler "
                                      "output. Open it from the remote output directory with "
                                      "File > Open Remote." };
                    }
                }
            }
            else if(remote_state == kRPVProfilerStateCancelled)
            {
                m_profiler_state = kRPVProfilerStateCancelled;
            }
            else if(m_profiler_state != kRPVProfilerStateFailed)
            {
                m_profiler_state = kRPVProfilerStateFailed;
                // The session's reason, e.g. "SSH authentication failed."
                std::string const reason = m_remote_session->GetStatusMessage();
                m_outcome = { ConsoleStatusLevel::kError,
                              reason.empty() ? std::string("Remote profiler failed.") : reason };
            }
        }
        return;
    }
#endif  // ROCPROFVIS_ENABLE_REMOTE

    // Local: profiler state transitions arrive via kProfilerStatusChanged events
    // (see OnProfilerStateChanged). Always pull output while there's an active
    // session, even after completion (output may arrive asynchronously).
    if(m_profiler_state == kRPVProfilerStateRunning ||
       m_profiler_state == kRPVProfilerStateCompleted ||
       m_profiler_state == kRPVProfilerStateFailed)
    {
        std::string new_raw = m_profiler_session.GetOutput();
        if(new_raw != m_raw_output)
        {
            m_raw_output   = std::move(new_raw);
            m_output_dirty = true;
        }
    }
}

void ProfilerLaunchOrchestrator::OnProfilerStateChanged(rocprofvis_profiler_state_t new_state)
{
    if(new_state == m_profiler_state)
    {
        return;
    }

    m_profiler_state = new_state;

    // Remote runs settle in Update(); local trace resolution happens here.
#ifdef ROCPROFVIS_ENABLE_REMOTE
    if(m_remote_session)
    {
        if(new_state == kRPVProfilerStateFailed)
        {
            m_is_running = false;
        }
        return;
    }
#endif

    if(new_state == kRPVProfilerStateCompleted)
    {
        m_is_running = false;
        m_outcome    = { ConsoleStatusLevel::kSuccess, std::string() };
        rocprofvis_result_t const trace = ResolveLocalTracePath();
        if(!m_trace_path.empty() && m_download_trace && m_app_window)
        {
            m_app_window->OpenFile(m_trace_path);
        }
        else if(m_trace_path.empty() && m_download_trace &&
                trace != kRocProfVisResultNotSupported)
        {
            // No filesystem fallback by design (a newest-*.db guess can open a
            // stale/unrelated trace). Fail safe and tell the user where to look.
            spdlog::warn("ProfilerLaunchOrchestrator: could not determine trace path from "
                         "profiler output");
            m_outcome = { ConsoleStatusLevel::kWarning,
                          "The trace file could not be located in the profiler output. "
                          "Open it manually from the output directory." };
        }
    }
    else if(new_state == kRPVProfilerStateFailed)
    {
        m_is_running = false;
        m_outcome    = { ConsoleStatusLevel::kError, LocalFailureMessage() };
    }
    else if(new_state == kRPVProfilerStateCancelled)
    {
        m_is_running = false;
    }
}

std::string ProfilerLaunchOrchestrator::LocalFailureMessage() const
{
    int32_t const exit_code = m_profiler_session.GetExitCode();
    if(exit_code == 127)
    {
        return "Profiler executable not found or could not be started (exit code 127)";
    }
    return "Profiler execution failed (exit code " + std::to_string(exit_code) + ")";
}

rocprofvis_result_t ProfilerLaunchOrchestrator::ResolveLocalTracePath()
{
    // Pull the freshest output directly from the session. The completion event is
    // dispatched before Update() refreshes m_raw_output this frame, so the
    // console would otherwise keep a stale snapshot. The path itself comes from
    // the controller, which scraped it as the output arrived.
    std::string latest = m_profiler_session.GetOutput();
    if(!latest.empty() && latest != m_raw_output)
    {
        m_raw_output   = std::move(latest);
        m_output_dirty = true;
    }

    std::string             path;
    rocprofvis_result_t const result = m_profiler_session.GetTraceFilePath(path);
    if(result == kRocProfVisResultSuccess)
    {
        m_trace_path = std::move(path);
    }
    else
    {
        m_trace_path.clear();
    }
    return result;
}

int32_t ProfilerLaunchOrchestrator::GetExitCode() const
{
    return m_profiler_session.GetExitCode();
}

#ifdef ROCPROFVIS_ENABLE_REMOTE
SshSession* ProfilerLaunchOrchestrator::GetRemoteSshSession() const
{
    return m_remote_session ? m_remote_session->GetSession() : nullptr;
}

std::unique_ptr<SshSession> ProfilerLaunchOrchestrator::TakeSession()
{
    std::unique_ptr<SshSession> session;
    if(m_download_orchestrator)
    {
        session = m_download_orchestrator->TakeSession();
    }
    // A finished run keeps its session unless auto-open passed it to the
    // downloader.
    if(!session && m_remote_session)
    {
        session = m_remote_session->TakeSession();
    }
    return session;
}
#endif  // ROCPROFVIS_ENABLE_REMOTE

bool ProfilerLaunchOrchestrator::ConsumeOutputDirty()
{
    bool dirty     = m_output_dirty;
    m_output_dirty = false;
    return dirty;
}

#ifdef ROCPROFVIS_ENABLE_REMOTE
bool ProfilerLaunchOrchestrator::GetRemotePhaseBadge(std::string&        out_label,
                                                     ConsoleStatusLevel& out_level,
                                                     std::string&        out_detail) const
{
    if(!m_remote_session)
    {
        return false;
    }

    // The badge reflects the workflow phase, not just the profiler state, so the
    // user sees connect/auth/profile progress. The label says it all
    // for those phases; only a failure or a warning carries a detail.
    out_detail.clear();
    switch(m_remote_session->GetPhase())
    {
        case RemoteProfilerSession::Phase::Connecting:
            out_label = "Connecting";
            out_level = ConsoleStatusLevel::kRunning;
            break;
        case RemoteProfilerSession::Phase::Authenticating:
            out_label = "Authenticating";
            out_level = ConsoleStatusLevel::kRunning;
            break;
        case RemoteProfilerSession::Phase::Profiling:
            out_label = "Profiling";
            out_level = ConsoleStatusLevel::kRunning;
            break;
        case RemoteProfilerSession::Phase::Done:
            out_label = "Completed";
            out_level = ConsoleStatusLevel::kSuccess;
            if(m_outcome.level == ConsoleStatusLevel::kWarning)
            {
                out_level  = ConsoleStatusLevel::kWarning;
                out_detail = m_outcome.message;
            }
            break;
        case RemoteProfilerSession::Phase::Failed:
            out_label  = "Failed";
            out_level  = ConsoleStatusLevel::kError;
            out_detail = m_remote_session->GetStatusMessage();
            break;
        case RemoteProfilerSession::Phase::Idle:
        default:
            out_label = "Idle";
            out_level = ConsoleStatusLevel::kIdle;
            break;
    }
    return true;
}
#endif  // ROCPROFVIS_ENABLE_REMOTE

}  // namespace View
}  // namespace RocProfVis
