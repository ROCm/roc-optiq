// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_ssh_session.h"
#include "rocprofvis_event_manager.h"

#include <functional>
#include <memory>
#include <string>
#include <utility>

namespace RocProfVis
{
namespace View
{

class RemoteUri;

// Drives the "open remote trace" workflow as a non-blocking state machine:
//
//   connect -> authenticate -> (execute if a command is set)
//           -> (download if a result path is set) -> on_open_file(local_path)
//
// The orchestrator owns one SshSession and subscribes to kRemoteStatusChanged.
// Each phase is started via the session (which registers a MonitorOperation);
// when the AppMonitor reports that phase completed, the orchestrator advances
// to the next one. All work happens on the main thread inside event dispatch -
// there is no worker thread.
//
// Prompt / host-key dialogs are unaffected: callers keep polling the session's
// PromptRequest / HostKeyRequest (e.g. via RenderSshAuthModal).
class RemoteTraceOrchestrator
{
public:
    // on_open_file is invoked with the local path once a trace has been
    // downloaded (or immediately if the workflow only executes a command).
    RemoteTraceOrchestrator(std::shared_ptr<RemoteUri> uri, std::function<void(const std::string&)> on_open_file);
    ~RemoteTraceOrchestrator();

    // Begins the workflow (connect phase). Returns false if the session could
    // not be created / connected.
    bool Start();
    bool StartBrowsing();

    // Browses the current m_uri browsing path. If this orchestrator already
    // owns a connected + authenticated session (e.g. from a previous browse),
    // it skips straight to the browse phase and reuses that session instead of
    // reconnecting and re-authenticating. Otherwise it falls back to the full
    // StartBrowsing() pipeline. This is what folder-to-folder navigation should
    // call so each click does not tear down and re-auth the SSH session.
    bool BrowsePath();

    // Downloads the m_uri result path over the authenticated session, like
    // BrowsePath(); without one it runs the full Start() pipeline.
    bool DownloadPath();

    void Cancel();

    /*
     * Takes over a session that has already authenticated on m_uri's connection,
     * so the next DownloadPath() or BrowsePath() reuses it instead of connecting
     * again. Returns false, and keeps nothing, while a phase is running or when
     * session is null, busy, has not authenticated, is not reusable, or is for
     * another connection.
     * @param session: an idle, authenticated session for m_uri.
     */
    bool SetSession(std::unique_ptr<SshSession> session);
    /*
     * Hands over the authenticated session so another workflow can reuse its
     * connection. Returns null while a phase is running or when there is no
     * idle, authenticated session for m_uri's connection.
     */
    std::unique_ptr<SshSession> TakeSession();
    // Replaces on_open_file, e.g. once a session has been taken over from the
    // remote file browser.
    void SetOnOpenFile(std::function<void(const std::string&)> on_open_file)
    {
        m_on_open_file = std::move(on_open_file);
    }

    // True while a phase is in flight or pending.
    bool IsRunning() const { return m_running; }
    // True only while the file transfer itself runs (not while connecting or
    // authenticating for it).
    bool IsDownloading() const { return m_phase == Phase::Downloading; }

    // True once the workflow ended in failure; GetStatusMessage() says why.
    bool HasFailed() const { return m_phase == Phase::Failed; }

    // True once the session has authenticated, until it fails unrecoverably or
    // the session is handed over through TakeSession().
    bool IsAuthenticated() const { return m_authenticated; }

    // True once the session's last phase is done with the connection. A failed
    // phase reports before then, so the next BrowsePath() after a failure only
    // reuses the session once this holds. A background keepalive or close is
    // not a phase, so it does not make the session look busy.
    bool IsSessionIdle() const
    {
        return !m_session || m_session->IsIdle() || m_session->HasBackgroundJob();
    }

    // Human-readable status for the open dialog.
    const std::string& GetStatusMessage() const { return m_status_message; }

    // Accessors used by the auth modal / progress dialogs.
    SshSession* GetSession() { return m_session.get(); }

private:
    enum class Phase
    {
        Idle,
        Connecting,
        Authenticating,
        Executing,
        Downloading,
        Browsing,
        Done,
        Failed,
    };

    void OnRemoteStatus(uint64_t status, rocprofvis_result_t result);
    void AdvanceAfterConnect();
    void AdvanceAfterAuthenticate();
    void AdvanceAfterExecute();
    void AdvanceAfterDownload();
    void AdvanceAfterBrowsing();
    void Browse();
    void Fail(const std::string& message);
    // An authenticated session whose last phase is done with the connection.
    bool CanReuseSession();

    std::shared_ptr<RemoteUri>               m_uri;
    std::function<void(const std::string&)>  m_on_open_file;
    std::unique_ptr<SshSession>              m_session;
    EventManager::SubscriptionToken          m_status_token;
    Phase                                    m_phase;
    Phase                                    m_task;
    bool                                     m_running;
    // True once the owned session has completed its authenticate phase, so a
    // subsequent BrowsePath() can reuse the live connection without redoing
    // connect + authenticate. Reset whenever a fresh session is started, and by
    // any failure other than a directory listing.
    bool                                     m_authenticated;
    std::string                              m_status_message;
    // Where the current download writes, fixed when it starts so a change to
    // the remote trace location setting mid-download does not move it.
    std::string                              m_local_path;
};

}  // namespace View
}  // namespace RocProfVis
