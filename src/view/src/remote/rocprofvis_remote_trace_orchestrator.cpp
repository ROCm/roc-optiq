// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_remote_trace_orchestrator.h"
#include "rocprofvis_ssh_uri.h"
#include "rocprofvis_events.h"
#include "rocprofvis_controller_enums.h"

#include <spdlog/spdlog.h>

namespace RocProfVis
{
namespace View
{

RemoteTraceOrchestrator::RemoteTraceOrchestrator(
    std::shared_ptr<RemoteUri> uri, std::function<void(const std::string&)> on_open_file)
: m_uri(std::move(uri))
, m_on_open_file(std::move(on_open_file))
, m_session(nullptr)
, m_status_token(EventManager::InvalidSubscriptionToken)
, m_phase(Phase::Idle)
, m_running(false)
, m_authenticated(false)
, m_status_message()
, m_local_path()
{
    m_status_token = EventManager::GetInstance()->Subscribe(
        static_cast<int>(RocEvents::kRemoteStatusChanged),
        [this](std::shared_ptr<RocEvent> event)
        {
            auto* status_event = dynamic_cast<RemoteStatusEvent*>(event.get());
            if(status_event == nullptr)
            {
                spdlog::warn("Received non-RemoteStatusEvent on RemoteTraceOrchestrator "
                             "subscriber");
                return;
            }
            // Only react to events from this orchestrator's session's current
            // in-flight phase.
            if(m_session &&
               status_event->GetOperationId() == m_session->GetActiveOperationId())
            {
                OnRemoteStatus(status_event->GetStatus(), status_event->GetResult());
            }
        });
}

RemoteTraceOrchestrator::~RemoteTraceOrchestrator()
{
    if(m_status_token != EventManager::InvalidSubscriptionToken)
    {
        EventManager::GetInstance()->Unsubscribe(
            static_cast<int>(RocEvents::kRemoteStatusChanged), m_status_token);
    }
}

bool
RemoteTraceOrchestrator::Start()
{
    if(m_running)
    {
        return false;
    }

    m_session = std::make_unique<SshSession>(m_uri);
    if(!m_session->IsConnected())
    {
        Fail("Failed to create SSH session.");
        return false;
    }

    m_authenticated  = false;
    m_status_message = "Connecting...";
    m_phase          = Phase::Connecting;
    m_running        = true;
    m_task           = Phase::Executing;

    if(m_session->StartConnect() == 0)
    {
        Fail("SSH connection could not be started.");
        return false;
    }
    return true;
}

bool
RemoteTraceOrchestrator::StartBrowsing()
{
    if(m_running)
    {
        return false;
    }

    m_session = std::make_unique<SshSession>(m_uri);
    if(!m_session->IsConnected())
    {
        Fail("Failed to create SSH session.");
        return false;
    }

    m_authenticated  = false;
    m_status_message = "Connecting...";
    m_phase          = Phase::Connecting;
    m_running        = true;
    m_task           = Phase::Browsing;

    if(m_session->StartConnect() == 0)
    {
        Fail("SSH connection could not be started.");
        return false;
    }
    return true;
}

bool
RemoteTraceOrchestrator::BrowsePath()
{
    if(m_running)
    {
        return false;
    }

    // Reuse an already connected + authenticated session: skip connect / auth
    // and browse directly on the live connection. This is the fast path for
    // folder-to-folder navigation.
    if(CanReuseSession())
    {
        m_running = true;
        m_task    = Phase::Browsing;
        Browse();
        return m_phase != Phase::Failed;
    }

    // No reusable session (first browse, the previous one was dropped, or it is
    // still finishing its last phase): run the full connect -> authenticate ->
    // browse pipeline.
    return StartBrowsing();
}

bool
RemoteTraceOrchestrator::SetSession(std::unique_ptr<SshSession> session)
{
    bool adopted = false;
    if(!m_running && session && session->IsAuthenticated() && session->IsIdle() &&
       session->IsReusable() && m_uri &&
       session->UsesConnection(m_uri->GetConnection()))
    {
        m_authenticated = true;
        m_session       = std::move(session);
        m_phase         = Phase::Idle;
        adopted         = true;
    }
    return adopted;
}

std::unique_ptr<SshSession>
RemoteTraceOrchestrator::TakeSession()
{
    std::unique_ptr<SshSession> session;
    // A cancelled phase never reported its final status, which may be an
    // unrecoverable failure.
    if(!m_running && m_session && m_session->IsIdle())
    {
        m_session->CheckRunResult();
    }
    if(!m_running && CanReuseSession())
    {
        session         = std::move(m_session);
        m_authenticated = false;
        m_phase         = Phase::Idle;
    }
    return session;
}

bool
RemoteTraceOrchestrator::DownloadPath()
{
    if(m_running)
    {
        return false;
    }

    if(CanReuseSession())
    {
        m_running = true;
        m_task    = Phase::Executing;
        AdvanceAfterExecute();
        return m_phase != Phase::Failed;
    }
    return Start();
}

void
RemoteTraceOrchestrator::Cancel()
{
    // A workflow that already ended (Done or Failed) keeps its outcome.
    if(m_running && m_session)
    {
        m_session->CancelActiveOperation();
        m_phase          = Phase::Idle;
        m_running        = false;
        m_status_message = "Cancelled.";
    }
}

bool
RemoteTraceOrchestrator::CanReuseSession()
{
    // A session whose last job still holds the connection is replaced rather
    // than shared, so two jobs never use the connection at once. A session for
    // another connection than m_uri's, or that is not reusable, is replaced
    // too.
    return m_session && m_authenticated && m_session->IsConnected() && m_session->IsIdle() &&
           m_session->IsReusable() && m_uri &&
           m_session->UsesConnection(m_uri->GetConnection());
}

void
RemoteTraceOrchestrator::OnRemoteStatus(uint64_t status, rocprofvis_result_t result)
{
    if(status == kRPVControllerSshFailedUnrecoverable)
    {
        Fail("Connection to the remote host was lost.");
        return;
    }

    if(status == kRPVControllerSshFailedRecoverable)
    {
        switch(m_phase)
        {
            case Phase::Connecting:    Fail("SSH connection failed."); break;
            case Phase::Authenticating: Fail("SSH authentication failed."); break;
            case Phase::Executing:
                Fail("CLI execution failed. Check remote command syntax and try again.");
                break;
            case Phase::Downloading:
                Fail("Result database download failed. Check profiler result path and try again.");
                break;
            case Phase::Browsing:
                Fail("Remote filesystem browsing failed.");
                break;
            default: Fail("SSH operation failed."); break;
        }
        return;
    }

    // Cancel() stops this operation's events before they arrive, so this is a
    // cancel from an external source, such as the connection's bridge. It ends
    // the workflow like Cancel() does.
    if(status == kRPVControllerSshCancelled)
    {
        m_phase          = Phase::Idle;
        m_running        = false;
        m_status_message = "Cancelled.";
        return;
    }

    if(status != kRPVControllerSshCompleted)
    {
        // Intermediate status (auth prompt, stdout, download progress). The
        // prompt / progress UI consumes session snapshots directly; nothing to
        // advance here.
        return;
    }

    switch(m_phase)
    {
        case Phase::Connecting:    AdvanceAfterConnect(); break;
        case Phase::Authenticating: AdvanceAfterAuthenticate(); break;
        case Phase::Executing:     AdvanceAfterExecute(); break;
        case Phase::Downloading:   AdvanceAfterDownload(); break;
        case Phase::Browsing:   AdvanceAfterBrowsing(); break;
        default: break;
    }
}

void
RemoteTraceOrchestrator::AdvanceAfterConnect()
{
    m_status_message = "Authenticating...";
    m_phase          = Phase::Authenticating;
    if(m_session->StartAuthenticate() == 0)
    {
        Fail("SSH authentication could not be started.");
    }
}

void
RemoteTraceOrchestrator::AdvanceAfterAuthenticate()
{
    // Authentication succeeded; the session's connection is now live and can be
    // reused by a subsequent BrowsePath() without reconnecting.
    m_authenticated = true;

    if (m_task == Phase::Executing)
    { 
        if(m_uri && !m_uri->GetRemoteCommandLineString().empty())
        {
            m_status_message =
                std::string("Executing command (") + m_uri->GetRemoteCommandLineString() + ")";
            m_phase = Phase::Executing;
            if(m_session->StartExecute() == 0)
            {
                Fail("CLI execution could not be started.");
            }
            return;
        }
        AdvanceAfterExecute();
    }
    else if (m_task == Phase::Browsing)
    {
        Browse();
    }
}

void
RemoteTraceOrchestrator::AdvanceAfterExecute()
{
    if(m_uri && !m_uri->GetRemoteResultPathString().empty())
    {
        m_status_message =
            std::string("Downloading (") + m_uri->GetRemoteResultPathString() + ")";
        m_phase = Phase::Downloading;
        m_local_path = m_uri->GetLocalResultPathString();
        if(m_session->StartDownload(m_uri->GetRemoteResultPathString().c_str(),
                                    m_local_path.c_str()) == 0)
        {
            Fail("Result database download could not be started.");
        }
        return;
    }
    // Nothing to download; the workflow is complete.
    m_phase          = Phase::Done;
    m_running        = false;
    m_status_message = "Done.";
}

void
RemoteTraceOrchestrator::AdvanceAfterDownload()
{
    m_phase          = Phase::Done;
    m_running        = false;
    m_status_message = "Done.";

    if(m_on_open_file)
    {
        m_on_open_file(m_local_path);
    }
}

void
RemoteTraceOrchestrator::AdvanceAfterBrowsing()
{
    m_phase          = Phase::Done;
    m_running        = false;
    m_status_message = "Done.";

    if(m_uri && m_on_open_file)
    {
        m_on_open_file(m_uri->GetRemoteBrowsingPathString());
    }
}

void
RemoteTraceOrchestrator::Browse()
{
    if(m_uri && !m_uri->GetRemoteBrowsingPathString().empty())
    {
        m_status_message =
            std::string("Browsing (") + m_uri->GetRemoteBrowsingPathString() + ")";
        m_phase = Phase::Browsing;
        if(m_session->StartBrowsing(m_uri->GetRemoteBrowsingPathString().c_str()) == 0)
        {
            Fail("Remote filesystem browsing cannot be started.");
        }
        return;
    }
    // Nothing to download; the workflow is complete.
    m_phase          = Phase::Done;
    m_running        = false;
    m_status_message = "Done.";
}

void
RemoteTraceOrchestrator::Fail(const std::string& message)
{
    spdlog::warn("[remote-trace] {}", message);
    // An operation that failed on its own, such as a missing file or folder,
    // leaves the connection usable, so the next phase reuses it instead of
    // reconnecting and asking for credentials again. Only an unrecoverable
    // failure forces the next phase to build a fresh session.
    if(m_session && !m_session->IsReusable())
    {
        m_authenticated = false;
    }
    m_status_message = message;
    m_phase          = Phase::Failed;
    m_running        = false;
}

}  // namespace View
}  // namespace RocProfVis
