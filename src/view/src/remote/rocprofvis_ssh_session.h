// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller_enums.h"
#include "rocprofvis_controller_types.h"
#include "rocprofvis_ssh_uri.h"
#include "rocprofvis_ssh_fetch.h"
#include "rocprofvis_appmonitor.h"
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace RocProfVis
{
namespace View
{

    // The phase of work an SshSession is currently driving. A session owns one
    // live connection but runs phases sequentially; only one operation is in
    // flight at a time, which the AppMonitor polls each frame.
    enum class SshOperation
    {
        None,
        Connect,
        Authenticate,
        Execute,
        Download,
        Browse,
    };

    // Non-blocking SSH session. Each Start* method kicks off one phase against
    // the (decoupled) live connection, registers a MonitorOperation with the
    // AppMonitor, and returns the assigned operation id (0 on failure). The
    // monitor polls Poll() each frame and emits RemoteStatusEvents; a listener
    // (e.g. RemoteTraceOrchestrator) advances to the next phase on completion.
    // Prompt / host-key requests are still surfaced via the *Request accessors
    // and consumed by RenderSshAuthModal independent of the event stream.
    class SshSession
    {
    public:
        SshSession(std::shared_ptr<RemoteUri> uri);
        ~SshSession();

        // Number of sessions whose connection is open, including idle ones
        // between phases. Lets always-compiled UI surface open remote
        // connections without the generic AppMonitor knowing about SSH. Main
        // thread only (sessions are created/destroyed by UI code).
        static size_t ActiveSessionCount();

        // All live SshSession objects, in creation order. Backs the centralized
        // SSH auth-modal render path: AppWindow renders the blocking prompt /
        // host-key modal for every session each frame, so no session (including
        // one owned privately by a widget like the remote file browser) can
        // wedge its worker waiting on a prompt nobody draws. Main thread only.
        static const std::vector<SshSession*>& ActiveSessions();

        // Looks after every idle connection. One that has gone unused for
        // IDLE_TIMEOUT, or whose transport has failed, is closed; an
        // authenticated one is otherwise kept alive with a periodic round trip.
        // A closed or failed connection is unreusable, so its owner connects
        // afresh next time. Call once per frame. Main thread only.
        static void UpdateIdleConnections();

        // Phase starters. Return the monitor operation id, or 0 on failure.
        uint64_t StartConnect();
        uint64_t StartAuthenticate();
        uint64_t StartExecute(const char* command_line = nullptr);
        uint64_t StartDownload(const char* remote_path = nullptr, const char* local_path = nullptr);
        uint64_t StartBrowsing(const char* remote_path);

        // Cancels the in-flight phase (if any) and unregisters it from the
        // monitor. The connection stays alive for further phases.
        void CancelActiveOperation();

        bool IsConnected();
        // True once an authenticate phase on this session's connection has
        // completed. A connection the remote drops later is not detected here.
        bool IsAuthenticated() const { return m_authenticated; }
        // True once the last phase's job is done with the connection and no
        // close is in flight. A failure is reported before its job lets go of
        // the connection, so wait for this before starting another phase after
        // one. A keepalive does not count: starting a phase, or handing out the
        // connection through GetConnectionHandle(), cancels it.
        bool IsIdle() const;
        // True while a keepalive or close job holds the connection.
        bool HasBackgroundJob() const { return m_background_future != nullptr; }
        /*
         * False once the connection's transport has failed, however the last
         * operation on it ended. Read live from the controller, so it also
         * covers jobs that ran outside this session's phases, such as a remote
         * profiler run. Only meaningful once IsIdle().
         */
        bool IsReusable() const;
        /*
         * The connection this session was created for. Connect and authenticate
         * use it rather than the RemoteUri, whose connection can change later.
         */
        const SshConnectionConfig& GetConnectionConfig() const { return m_connection_config; }
        /*
         * True when connection names the same host, port and user this session
         * was created for. Credentials are not compared.
         * @param connection: the connection a new owner of this session runs against.
         */
        bool UsesConnection(const SshConnectionConfig& connection) const;
        SshOperation GetActiveOperation() const { return m_active_operation; }
        uint64_t GetActiveOperationId() const { return m_active_operation_id; }

        // Returns the underlying connection handle for use with controller ABIs
        // that operate on an existing connection (e.g.
        // rocprofvis_profiler_launch_remote_async). Only valid once the session
        // has connected + authenticated and while no SSH phase is in flight.
        // Counts as use, so the idle timeout cannot close the connection before
        // the borrower's job has claimed it, and cancels an in-flight keepalive
        // so that job gets the claim in time.
        rocprofvis_controller_connection_t* GetConnectionHandle() const;

        // When true, this session's auth prompt / host-key modal is rendered by
        // its owner nested inside the owner's own modal window (e.g. the remote
        // file browser, which is itself a BeginPopupModal). The centralized
        // RenderSshAuthModals path must then skip this session - opening a second
        // top-level modal for it would dismiss the owner's modal - and defer any
        // other session's prompt until the owning modal closes. Main thread only.
        void SetAuthModalSelfManaged(bool self_managed) { m_auth_modal_self_managed = self_managed; }
        bool IsAuthModalSelfManaged() const { return m_auth_modal_self_managed; }

        rocprofvis_result_t SubmitPromptResponses(std::vector<std::string>& responses);
        rocprofvis_result_t CancelRequest();
        rocprofvis_result_t SubmitHostKeyDecision(HostKeyDecision decision);
        PromptRequest* GetPromptRequest() { return &m_prompt_request; };
        HostKeyRequest* GetHostKeyRequest() { return &m_host_key_request; };
        ExecutionOutput* GetExecutionOutput() { return &m_stdout; };
        FileStat* GetFileStat() { return &m_file_stat; };
        RemoteDir* GetRemoteDir() { return &m_directory; };

    private:
        // Runs the check phase for the active operation (side effects: append
        // stdout, update progress, populate prompt/host-key requests) and
        // returns the raw remote status (rocprofvis_controller_remote_status_t).
        // The latest check result is stored in m_last_result.
        uint64_t Poll();

        // True for a remote status that ends a phase.
        static bool IsTerminalStatus(uint64_t status);

        // Common registration: allocates a future, calls start_fn, and on
        // success registers a MonitorOperation. Returns the operation id or 0.
        uint64_t BeginOperation(SshOperation operation, MonitorOperationType monitor_type,
                std::function<rocprofvis_result_t(rocprofvis_controller_future_t*)> start_fn);
        // As above, plus teardown_fn, which the monitor runs after the future is
        // freed once the operation's job has returned (or was never started).
        // teardown_fn must capture by value, never this session.
        uint64_t BeginOperation(SshOperation operation, MonitorOperationType monitor_type,
                std::function<rocprofvis_result_t(rocprofvis_controller_future_t*)> start_fn,
                MonitorOperation::TeardownFn teardown_fn);

        rocprofvis_result_t AllocateConnection(const char* host, int port);
        rocprofvis_result_t StartConnection(rocprofvis_controller_future_t* future);
        rocprofvis_result_t StartAuthentication(rocprofvis_controller_future_t* future);
        rocprofvis_result_t StartAuthentication(const char* user, const char* password, const char* identity_file, const char* passphrase, rocprofvis_controller_future_t* future);
        rocprofvis_result_t StartExecution(rocprofvis_controller_future_t* future);
        rocprofvis_result_t StartExecution(const char* command_line, rocprofvis_controller_future_t* future);
        rocprofvis_result_t StartDownloadOp(const char* remote_path, const char* local_path, rocprofvis_controller_future_t* future);
        rocprofvis_result_t StartBrowsingOp(const char* remote_path, rocprofvis_controller_future_t* future);
        rocprofvis_result_t CheckConnection();
        rocprofvis_result_t CheckAuthentication();
        rocprofvis_result_t CheckExecution();
        rocprofvis_result_t CheckDownload();
        rocprofvis_result_t CheckBrowsing();
        void FinalizeExecution();
        // One step of UpdateIdleConnections for this session: reaps a finished
        // background job, or starts a close or keepalive when one is due.
        void UpdateIdleConnection();
        enum class BackgroundJob
        {
            None,
            KeepAlive,
            Disconnect,
        };
        // Starts start_fn as this session's background job of the given kind.
        // Only one may be in flight at a time.
        void StartBackgroundJob(
                BackgroundJob job,
                rocprofvis_result_t (*start_fn)(rocprofvis_controller_future_t*,
                                                rocprofvis_controller_connection_t*));
        // Asks an in-flight keepalive to let go of the connection for a phase
        // or a borrower. Its future is still reaped by UpdateIdleConnection.
        void CancelKeepAlive() const;
        // True while a controller job holds the connection, including a remote
        // profiler run, which is not one of this session's phases.
        bool IsConnectionBusy() const;
        // True while the connection's socket and SSH session are open.
        bool IsConnectionOpen() const;
        rocprofvis_result_t GetString(rocprofvis_handle_t* handle, rocprofvis_property_t property,
                uint64_t index, std::string& out_string);

        std::shared_ptr<RemoteUri> m_uri;
        SshConnectionConfig m_connection_config;
        rocprofvis_handle_t* m_connection;
        PromptRequest m_prompt_request;
        HostKeyRequest m_host_key_request;
        ExecutionOutput m_stdout;
        FileStat m_file_stat;
        RemoteDir m_directory;

        SshOperation        m_active_operation;
        uint64_t            m_active_operation_id;
        rocprofvis_result_t m_last_result;
        // Tracks whether an auth prompt/host-key request has already been built
        // for the current AuthRequest. The remote status is now level-triggered
        // (it persists while a request is pending), so this guards against
        // rebuilding the request every frame.
        bool                m_auth_request_built;
        bool                m_authenticated;
        // See SetAuthModalSelfManaged: owner renders this session's auth modal
        // nested, so the centralized path skips it.
        bool                m_auth_modal_self_managed = false;
        // Pending command/paths captured for the active operation so the start
        // happens lazily inside BeginOperation's start_fn.
        std::string         m_pending_command;
        std::string         m_pending_remote_path;
        std::string         m_pending_local_path;
        // In-flight keepalive or close job, owned here rather than by the
        // monitor so it does not show as background work every interval.
        rocprofvis_controller_future_t* m_background_future = nullptr;
        BackgroundJob                   m_background_job    = BackgroundJob::None;
        // Last time the connection was seen in use or kept alive.
        std::chrono::steady_clock::time_point m_last_active = std::chrono::steady_clock::now();
        // Last time the connection was seen in use. Keepalives do not count.
        mutable std::chrono::steady_clock::time_point m_last_used = std::chrono::steady_clock::now();

        static std::vector<SshSession*> s_active_sessions;
    };


}  // namespace DataModel
}  // namespace RocProfVis
