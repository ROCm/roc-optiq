// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#include "rocprofvis_ssh_session.h"
#include "rocprofvis_appmonitor.h"
#include "rocprofvis_controller.h"
#include "rocprofvis_core_assert.h"
#include "rocprofvis_events.h"
#include <algorithm>
#include <cfloat>
#include <filesystem>
#include <memory>
#include <system_error>
#include <vector>

namespace RocProfVis
{
namespace View
{

namespace
{
    // How long a connection may sit unused before a keepalive round trip. Short
    // enough for common NAT and firewall idle timeouts, and well inside sshd's
    // ClientAliveInterval * ClientAliveCountMax on hardened servers.
    constexpr std::chrono::seconds KEEPALIVE_INTERVAL(30);
    // How long a connection may sit unused before it is closed.
    constexpr std::chrono::minutes IDLE_TIMEOUT(2);
}  // namespace

    std::vector<SshSession*> SshSession::s_active_sessions;

    size_t SshSession::ActiveSessionCount()
    {
        size_t count = 0;
        for (SshSession* session : s_active_sessions)
        {
            if (session->IsConnectionOpen())
            {
                ++count;
            }
        }
        return count;
    }

    const std::vector<SshSession*>& SshSession::ActiveSessions()
    {
        return s_active_sessions;
    }

    void SshSession::UpdateIdleConnections()
    {
        for (SshSession* session : s_active_sessions)
        {
            session->UpdateIdleConnection();
        }
    }

    SshSession::SshSession(std::shared_ptr<RemoteUri> uri)
    : m_uri(std::move(uri))
    , m_connection_config(m_uri ? m_uri->GetConnection() : SshConnectionConfig())
    , m_connection(nullptr)
    , m_active_operation(SshOperation::None)
    , m_active_operation_id(0)
    , m_last_result(kRocProfVisResultSuccess)
    , m_auth_request_built(false)
    , m_authenticated(false)
    {
        s_active_sessions.push_back(this);
        if (m_uri)
        {
            AllocateConnection(m_connection_config.HostTrimmed().c_str(), m_connection_config.PortInt());
        }
       
    }

    SshSession::~SshSession() {
        std::vector<SshSession*>::iterator it =
            std::find(s_active_sessions.begin(), s_active_sessions.end(), this);
        if (it != s_active_sessions.end())
        {
            s_active_sessions.erase(it);
        }
        // A keepalive's or close's worker may still be using the connection, so
        // the monitor takes over its future, cancels the job and frees the
        // future once it has returned. A phase started during a keepalive only
        // gets the connection once the keepalive has let go of it, so when one
        // is in flight it outlives the keepalive and keeps the connection-free
        // (below). Otherwise the background job takes it.
        if (m_background_future)
        {
            bool const phase_in_flight =
                m_active_operation_id != 0 &&
                AppMonitor::GetInstance()->HasOperation(m_active_operation_id);
            rocprofvis_controller_future_t* future     = m_background_future;
            rocprofvis_handle_t*            connection = phase_in_flight ? nullptr : m_connection;
            AppMonitor::GetInstance()->AddTeardownOp(
                MonitorOperationType::SshConnection, future, nullptr,
                [future, connection]()
                {
                    rocprofvis_controller_future_free(future);
                    if (connection)
                    {
                        rocprofvis_controller_ssh_connection_free(connection);
                    }
                });
            m_background_future = nullptr;
            m_background_job    = BackgroundJob::None;
            if (!phase_in_flight)
            {
                m_connection = nullptr;
            }
        }
        // The last phase's worker may still be using the connection: while the
        // phase is in flight, and also after a failure, which is reported before
        // the worker lets go of the connection. Hand the connection-free to the
        // monitor so it runs only after the bound future resolves (deferred,
        // non-blocking). The closure captures the connection BY VALUE so it
        // stays valid after this session is gone. If AppendTeardown reports the
        // op was already reaped, the worker is done and we can free the
        // connection directly.
        bool connection_owned_by_monitor = false;
        if (m_active_operation_id != 0 && m_connection)
        {
            rocprofvis_handle_t* connection = m_connection;
            connection_owned_by_monitor = AppMonitor::GetInstance()->AppendTeardown(
                m_active_operation_id,
                [connection]() { rocprofvis_controller_ssh_connection_free(connection); });
            if (connection_owned_by_monitor)
            {
                m_connection = nullptr;
            }
        }

        // Requests cancel of the active op (non-blocking). The monitor reaps it
        // (freeing the future and, if transferred above, the connection) once
        // the worker resolves the future.
        CancelActiveOperation();

        // Free the connection directly only when the monitor did not take
        // ownership of it (no phase has run, or its op was already reaped).
        if (m_connection)
        {
            rocprofvis_controller_ssh_connection_free(m_connection);
            m_connection = nullptr;
        }
    }

    // Drives the active phase's check work each frame and returns the raw remote
    // status. Called by the AppMonitor via the registered status callback.
    uint64_t SshSession::Poll()
    {
        switch (m_active_operation)
        {
            case SshOperation::Connect:      m_last_result = CheckConnection(); break;
            case SshOperation::Authenticate: m_last_result = CheckAuthentication(); break;
            case SshOperation::Execute:      m_last_result = CheckExecution(); break;
            case SshOperation::Download:     m_last_result = CheckDownload(); break;
            case SshOperation::Browse:       m_last_result = CheckBrowsing(); break;
            case SshOperation::None:
            default:
                return kRPVControllerSshIdle;
        }

        uint64_t remote_status = kRPVControllerSshIdle;
        if (m_connection)
        {
            rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteStatus, 0, &remote_status);
        }

        if (IsTerminalStatus(remote_status))
        {
            if (m_active_operation == SshOperation::Authenticate &&
                remote_status == kRPVControllerSshCompleted)
            {
                m_authenticated = true;
            }
            else if (m_active_operation == SshOperation::Execute)
            {
                // Flush buffered stdout once an execute phase finishes, mirroring
                // the old blocking path's post-loop FinalizeExecution().
                FinalizeExecution();
            }
            // The monitor will remove this op (it waits on then frees the
            // future). Clear our in-flight markers so the next phase can start;
            // the monitor-owned future and operation id are no longer ours to
            // touch. The emitted event captured the id by value, so resetting it
            // here does not affect the terminal event being built this frame.
            m_active_operation = SshOperation::None;
            m_last_used        = std::chrono::steady_clock::now();
        }
        return remote_status;
    }

    bool SshSession::IsTerminalStatus(uint64_t status)
    {
        return status == kRPVControllerSshCompleted || status == kRPVControllerSshFailedRecoverable ||
               status == kRPVControllerSshCancelled || status == kRPVControllerSshFailedUnrecoverable;
    }

    uint64_t SshSession::BeginOperation(SshOperation operation, MonitorOperationType monitor_type,
            std::function<rocprofvis_result_t(rocprofvis_controller_future_t*)> start_fn)
    {
        return BeginOperation(operation, monitor_type, std::move(start_fn), nullptr);
    }

    uint64_t SshSession::BeginOperation(SshOperation operation, MonitorOperationType monitor_type,
            std::function<rocprofvis_result_t(rocprofvis_controller_future_t*)> start_fn,
            MonitorOperation::TeardownFn teardown_fn)
    {
        if (!m_connection)
        {
            return 0;
        }

        // Only one phase may be in flight per session. Callers must let the
        // active operation reach a terminal state (or explicitly cancel it)
        // before starting the next one.
        if (m_active_operation != SshOperation::None)
        {
            ROCPROFVIS_ASSERT_MSG(false, "SshSession: an operation is already in flight");
            return 0;
        }
        // A close also holds the connection, and owners check IsIdle() before
        // reusing a session, which covers it. A keepalive gives way instead:
        // the phase's job waits for the claim it lets go of once cancelled.
        if (m_background_job == BackgroundJob::Disconnect)
        {
            ROCPROFVIS_ASSERT_MSG(false, "SshSession: the connection is being closed");
            return 0;
        }
        CancelKeepAlive();

        rocprofvis_controller_future_t* future = rocprofvis_controller_future_alloc();
        ROCPROFVIS_ASSERT(future);

        // The previous phase's terminal status stays latched on the connection
        // until reset. Without this, the first poll of a reused connection can
        // read that stale Completed before the worker has started the new job.
        rocprofvis_controller_remote_reset(m_connection);

        rocprofvis_result_t result = start_fn(future);
        if (result != kRocProfVisResultSuccess)
        {
            rocprofvis_controller_future_free(future);
            return 0;
        }

        m_active_operation = operation;
        m_last_result      = kRocProfVisResultPending;
        // A quick phase can start and finish between two idle checks, so they
        // would never see it in flight.
        m_last_used        = std::chrono::steady_clock::now();

        // Holds the operation id captured by value into the event factory, so
        // emitted events carry the correct id even after Poll() clears the
        // in-flight markers on terminal status.
        auto id_holder = std::make_shared<uint64_t>(0);

        // Register with the monitor. The status callback drives Poll() each
        // frame; the factory emits a RemoteStatusEvent carrying this session's
        // operation id and the latest check result; the monitor reaps the op
        // (running the teardown to free the future) once it resolves. cancel_fn
        // signals the bridge so an in-flight phase can unblock and resolve its
        // future. The teardown captures the future BY VALUE so it remains valid
        // even if this session is destroyed before the worker finishes.
        rocprofvis_handle_t* connection = m_connection;
        m_active_operation_id = AppMonitor::GetInstance()->AddOperation(
            monitor_type,
            [this]() -> uint64_t { return Poll(); },
            [this, id_holder](uint64_t status) -> std::shared_ptr<RocEvent>
            {
                return std::make_shared<RemoteStatusEvent>(
                    *id_holder, static_cast<uint32_t>(status), m_last_result);
            },
            [](uint64_t status) -> bool { return IsTerminalStatus(status); },
            [connection]() { rocprofvis_controller_remote_cancel_prompt(connection); },
            future,
            [future, teardown_fn]()
            {
                rocprofvis_controller_future_free(future);
                if (teardown_fn)
                {
                    teardown_fn();
                }
            });

        *id_holder = m_active_operation_id;
        return m_active_operation_id;
    }

    uint64_t SshSession::StartConnect()
    {
        return BeginOperation(SshOperation::Connect, MonitorOperationType::SshConnection,
            [this](rocprofvis_controller_future_t* future) { return StartConnection(future); });
    }

    uint64_t SshSession::StartAuthenticate()
    {
        if (!m_uri)
        {
            return 0;
        }
        return BeginOperation(SshOperation::Authenticate, MonitorOperationType::SshAuthentication,
            [this](rocprofvis_controller_future_t* future) { return StartAuthentication(future); });
    }

    // if command_line is omitted, the data will be taken from m_uri
    uint64_t SshSession::StartExecute(const char* command_line)
    {
        m_pending_command = command_line ? command_line : std::string();
        bool have_cmd = command_line != nullptr;
        return BeginOperation(SshOperation::Execute, MonitorOperationType::SshConnection,
            [this, have_cmd](rocprofvis_controller_future_t* future)
            {
                return have_cmd ? StartExecution(m_pending_command.c_str(), future)
                                : StartExecution(future);
            });
    }

    // if remote_path or local_path omitted, the data will be taken from m_uri
    uint64_t SshSession::StartDownload(const char* remote_path, const char* local_path)
    {
        uint64_t operation_id = 0;
        if (remote_path && local_path)
        {
            m_pending_remote_path = remote_path;
            m_pending_local_path  = local_path;
        }
        else if (m_uri)
        {
            m_pending_remote_path = m_uri->GetRemoteResultPathString();
            m_pending_local_path  = m_uri->GetLocalResultPathString();
        }
        else
        {
            m_pending_remote_path.clear();
            m_pending_local_path.clear();
        }

        if (!m_pending_local_path.empty())
        {
            // Unless the transfer completed, removes the download's folder if it
            // is empty, whether the download fails to start or its job ends;
            // the download itself removes a partial file and its sidecar. The
            // connection's status is final once the job has returned; Idle
            // means the job was cancelled before it started.
            rocprofvis_handle_t*  connection = m_connection;
            std::filesystem::path local_path = m_pending_local_path;
            operation_id = BeginOperation(SshOperation::Download, MonitorOperationType::FileTransfer,
                [this](rocprofvis_controller_future_t* future)
                {
                    return StartDownloadOp(m_pending_remote_path.c_str(), m_pending_local_path.c_str(), future);
                },
                [connection, local_path]()
                {
                    uint64_t status = kRPVControllerSshIdle;
                    if (rocprofvis_controller_get_uint64(connection, kRPVControllerRemoteStatus, 0, &status) ==
                            kRocProfVisResultSuccess &&
                        (status == kRPVControllerSshCancelled || status == kRPVControllerSshFailedRecoverable ||
                         status == kRPVControllerSshFailedUnrecoverable || status == kRPVControllerSshIdle))
                    {
                        // remove() only deletes a directory that is empty.
                        std::error_code ec;
                        std::filesystem::remove(local_path.parent_path(), ec);
                    }
                });
            if (operation_id == 0)
            {
                // The download never started, so nothing was written; only the
                // folder created for it can be left.
                std::error_code ec;
                std::filesystem::remove(local_path.parent_path(), ec);
            }
        }
        return operation_id;
    }

    // if remote_path , the data will be taken from m_uri
    uint64_t SshSession::StartBrowsing(const char* remote_path)
    {
        m_directory.Clear();
        m_pending_remote_path = remote_path;
        return BeginOperation(SshOperation::Browse, MonitorOperationType::DirectoryListing,
            [this](rocprofvis_controller_future_t* future)
            {
                return StartBrowsingOp(m_pending_remote_path.c_str(),  future);
            });
    }

    void SshSession::CancelActiveOperation()
    {
        // Only act while a phase is genuinely in flight. After a phase reaches a
        // terminal state, Poll() clears m_active_operation and the monitor has
        // already removed (and freed) the operation, so there is nothing to do.
        if (m_active_operation == SshOperation::None)
        {
            return;
        }

        if (m_active_operation == SshOperation::Execute)
        {
            FinalizeExecution();
        }

        // RemoveOperation signals the bridge (cancel_fn) and requests cancel.
        // It never blocks: the monitor reaps the op (freeing the future via the
        // registered teardown) once the worker resolves it. The id is kept so
        // IsIdle() stays false and the destructor still defers freeing the
        // connection until then.
        if (m_active_operation_id != 0)
        {
            AppMonitor::GetInstance()->RemoveOperation(m_active_operation_id);
        }

        m_active_operation = SshOperation::None;
    }

    rocprofvis_result_t SshSession::AllocateConnection(const char* host, int port)
    {
        rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
        if (host && port > 0 && port < 65536)
        {
            uint64_t prop_count = 0;
            rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
            ROCPROFVIS_ASSERT(args != nullptr);
            rocprofvis_controller_array_t* output = rocprofvis_controller_array_alloc(1);
            ROCPROFVIS_ASSERT(output != nullptr);

            result = rocprofvis_controller_set_string(args, kRPVControllerRemoteTypeHost, 0, host);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_set_uint64(args, kRPVControllerRemoteTypePort, 0, port);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            if (result == kRocProfVisResultSuccess)
            {
                result = rocprofvis_controller_ssh_connection_alloc(args, output);
                if (result == kRocProfVisResultSuccess)
                {
                    result = rocprofvis_controller_get_uint64(
                        output, kRPVControllerArrayNumEntries, 0, &prop_count);
                    if (prop_count != 1 ||
                        kRocProfVisResultSuccess != (result = rocprofvis_controller_get_object(output,
                            kRPVControllerArrayEntryIndexed,
                            0, &m_connection)))
                    {
                        result = kRocProfVisResultFailedSshCommunication;
                    }
                }
            }
            rocprofvis_controller_array_free(output);
            rocprofvis_controller_arguments_free(args);
        }
        return result;
    }

    rocprofvis_result_t SshSession::StartConnection(rocprofvis_controller_future_t* future)
    {
        if (m_connection && future)
        {
            return rocprofvis_controller_remote_connect_async(future, m_connection);
        }
        return kRocProfVisResultInvalidArgument;
    }

    rocprofvis_result_t SshSession::CheckConnection()
    {
        rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
        if (m_connection)
        {
            result = kRocProfVisResultPending;
            uint64_t remote_status;
            rocprofvis_result_t remote_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteStatus, 0, &remote_status);
            if(remote_result == kRocProfVisResultSuccess)
            {
                if (remote_status == kRPVControllerSshCompleted)
                {
                    result = kRocProfVisResultSuccess;
                }
                else if (remote_status == kRPVControllerSshFailedRecoverable)
                {
                    result = kRocProfVisResultFailedSshCommunication;
                }
            }
        }
        return result;
    }

    rocprofvis_result_t SshSession::StartAuthentication(rocprofvis_controller_future_t* future)
    {
        if (m_connection && m_uri && future)
        {
            return StartAuthentication(
                m_connection_config.UserTrimmed().c_str(),
                m_connection_config.PasswordTrimmed().c_str(),
                m_connection_config.IdentityFileTrimmed().c_str(),
                m_connection_config.PassphraseTrimmed().c_str(),
                future);
        }
        else
        {
            return kRocProfVisResultInvalidArgument;
        }

    }

    rocprofvis_result_t SshSession::StartAuthentication(const char* user, const char* password, const char* identity_file, const char* passphrase, rocprofvis_controller_future_t* future)
    {
        rocprofvis_result_t result = kRocProfVisResultUnknownError;
        rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
        ROCPROFVIS_ASSERT(args != nullptr);

        // Populate user/password and SSH key material used by remote authentication.
        result = rocprofvis_controller_set_string(args, kRPVControllerRemoteTypeUser, 0, user);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        result = rocprofvis_controller_set_string(args, kRPVControllerRemoteTypePassword, 0, password);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        result = rocprofvis_controller_set_string(args, kRPVControllerRemoteTypeKeyPath, 0, identity_file);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        result = rocprofvis_controller_set_string(args, kRPVControllerRemoteTypeKeyPassphrase, 0, passphrase);
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        if (result == kRocProfVisResultSuccess)
        {
            result = rocprofvis_controller_remote_authenticate_async(future, m_connection, args);
        }
        rocprofvis_controller_arguments_free(args);
        return result;
    }

    rocprofvis_result_t SshSession::CheckAuthentication()
    {
        auto Failure = [&]()
            {
                rocprofvis_controller_remote_cancel_prompt(m_connection);
                return kRocProfVisResultFailedSshCommunication;
            };
        uint64_t remote_status;
        rocprofvis_result_t remote_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteStatus, 0, &remote_status);
        if (kRocProfVisResultSuccess == remote_result)
        {
            if (remote_status == kRPVControllerSshCompleted)
            {
                return kRocProfVisResultSuccess;
            }
            else if (remote_status == kRPVControllerSshFailedRecoverable)
            {
                return kRocProfVisResultFailedSshCommunication;
            } else
            if (kRPVControllerSshAuthRequest == remote_status)
            {
                // The remote status is level-triggered (it persists while the
                // request is pending), so build the prompt/host-key request only
                // once per AuthRequest rather than every frame.
                if (m_auth_request_built)
                {
                    return kRocProfVisResultPending;
                }
                m_auth_request_built = true;

                uint64_t prompt_type = 0;
                rocprofvis_result_t prompt_result = rocprofvis_controller_get_uint64(
                    m_connection, kRPVControllerRemoteUserPromptType, 0, &prompt_type);
                if (kRocProfVisResultSuccess == prompt_result)
                {
                    if (prompt_type == kRPVControllerUserPromptTypeGeneric)
                    {
                        std::string name;
                        std::string instruction;
                        uint64_t num_prompts = 0;
                        std::vector<PromptItem> prompts;
                        prompt_result = GetString(m_connection, kRPVControllerRemoteUserGenericPromptName, 0, name);
                        if (kRocProfVisResultSuccess != prompt_result)
                        {
                            return Failure();
                        }
                        prompt_result = GetString(m_connection, kRPVControllerRemoteUserGenericPromptInstruction, 0, instruction);
                        if (kRocProfVisResultSuccess != prompt_result)
                        {
                            return Failure();
                        }
                        prompt_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteUserGenericNumPrompts, 0, &num_prompts);
                        if (kRocProfVisResultSuccess != prompt_result)
                        {
                            return Failure();
                        }
                        for (int i = 0; i < num_prompts; i++)
                        {
                            std::string prompt;
                            prompt_result = GetString(m_connection, kRPVControllerRemoteUserGenericPromptTextIndexed, i, prompt);
                            if (kRocProfVisResultSuccess != prompt_result)
                            {
                                return Failure();
                            }
                            uint64_t echo = 0;
                            prompt_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteUserGenericPromptEchoIndexed, i, &echo);
                            if (kRocProfVisResultSuccess != prompt_result)
                            {
                                return Failure();
                            }
                            prompts.push_back({ prompt,(bool)echo });
                        }
                            
                        m_prompt_request.Update(name, instruction, prompts);
                            
                    }
                    else
                    if (prompt_type == kRPVControllerUserPromptTypeHostKey)
                    {
                        std::string host;
                        uint64_t port, state;
                        std::string fingerprint_sha256_b64;
                        std::string key_type;
                        prompt_result = GetString(m_connection, kRPVControllerRemoteUserHostKeyPromptHost, 0, host);
                        if (kRocProfVisResultSuccess != prompt_result)
                        {
                            return Failure();
                        }
                        prompt_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteUserHostKeyPromptPort, 0, &port);
                        if (kRocProfVisResultSuccess != prompt_result)
                        {
                            return Failure();
                        }
                        prompt_result = GetString(m_connection, kRPVControllerRemoteUserHostKeyPromptFinderprint, 0, fingerprint_sha256_b64);
                        if (kRocProfVisResultSuccess != prompt_result)
                        {
                            return Failure();
                        }
                        prompt_result = GetString(m_connection, kRPVControllerRemoteUserHostKeyPromptEncryptType, 0, key_type);
                        if (kRocProfVisResultSuccess != prompt_result)
                        {
                            return Failure();
                        }
                        prompt_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteUserHostKeyPromptState, 0, &state);
                        if (kRocProfVisResultSuccess != prompt_result)
                        {
                            return Failure();
                        }
                        else
                        {
                            m_host_key_request.Update(host, port, fingerprint_sha256_b64, key_type, (HostKeyState)state);
                        }
                    }
                }
            }
            else
            {
                // Left the AuthRequest state (e.g. back to Authenticating after a
                // prompt was serviced); allow the next request to rebuild.
                m_auth_request_built = false;
            }
        }
        return kRocProfVisResultPending;
    }
    
    rocprofvis_result_t SshSession::StartExecution(rocprofvis_controller_future_t* future)
    {
        if (m_connection && m_uri && future && !m_uri->GetRemoteCommandLineString().empty())
        {
            return StartExecution(m_uri->GetRemoteCommandLineString().c_str(), future);
        }
        else
        {
            return kRocProfVisResultInvalidArgument;
        }
    }

    rocprofvis_result_t SshSession::StartExecution(const char* command_line, rocprofvis_controller_future_t* future)
    {
        rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
        if (m_connection && command_line && future)
        {
            m_stdout.ClearUpdated();

            rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
            ROCPROFVIS_ASSERT(args != nullptr);

            result = rocprofvis_controller_set_string(args, kRPVControllerRemoteTypeCommand, 0, command_line);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            if (result == kRocProfVisResultSuccess)
            {
                result = rocprofvis_controller_remote_execute_async(future, m_connection, args);
            }
            rocprofvis_controller_arguments_free(args);
        }
        return result;
    }

    rocprofvis_result_t SshSession::CheckExecution()
    {
        rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
        if (m_connection)
        {
            uint64_t remote_status;
            rocprofvis_result_t remote_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteStatus, 0, (uint64_t*)&remote_status);
            if (kRocProfVisResultSuccess == remote_result)
            {
                if (remote_status == kRPVControllerSshCompleted)
                {
                    result = kRocProfVisResultSuccess;
                }
                else if (remote_status == kRPVControllerSshFailedRecoverable)
                {
                    result = kRocProfVisResultFailedSshCommunication;
                } else
                if (remote_status == kRPVControllerSshExecuteStdOut)
                {
                    std::string out;
                    rocprofvis_result_t stdout_result = GetString(m_connection, kRPVControllerRemoteExecuteStdOut, 0, out);
                    if (kRocProfVisResultSuccess != stdout_result)
                    {
                        result = kRocProfVisResultFailedSshCommunication;
                    }
                    else
                    {
                        m_stdout.Append(out);
                        result = kRocProfVisResultPending;
                    }
                }
            }
        }
        return result;
    }

    void SshSession::FinalizeExecution() 
    {
        m_stdout.Finish();
    }


    rocprofvis_result_t SshSession::StartDownloadOp(const char* remote_path, const char* local_path, rocprofvis_controller_future_t* future)
    {
        rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
        if (m_connection)
        {
            rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
            ROCPROFVIS_ASSERT(args != nullptr);

            result = rocprofvis_controller_set_string(args, kRPVControllerRemoteTypeFilePathSrc, 0, remote_path);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            result = rocprofvis_controller_set_string(args, kRPVControllerRemoteTypeFilePathDst, 0, local_path);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            uint64_t direction = 0; //download

            result = rocprofvis_controller_set_uint64(args, kRPVControllerRemoteTypeDirection, 0, direction);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            if (result == kRocProfVisResultSuccess)
            {
                result = rocprofvis_controller_remote_transfer_async(future, m_connection, args);
            }
            rocprofvis_controller_arguments_free(args);
        }
        return result;
    }

    rocprofvis_result_t SshSession::CheckDownload()
    {
        rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
        if (m_connection)
        {
            uint64_t remote_status;
            rocprofvis_result_t remote_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteStatus, 0, &remote_status);
            if (kRocProfVisResultSuccess == remote_result)
            {
                if (remote_status == kRPVControllerSshCompleted)
                {
                    // Publish the final stat so the progress bar reaches 100% and
                    // the popup closes (covers the "already up-to-date" path where
                    // the status jumps straight to Completed without progress).
                    std::string name;
                    uint64_t size, time, downloaded_bytes;
                    if (kRocProfVisResultSuccess == GetString(m_connection, kRPVControllerRemoteFileName, 0, name) &&
                        kRocProfVisResultSuccess == rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteFileSize, 0, &size) &&
                        kRocProfVisResultSuccess == rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteFileTime, 0, &time) &&
                        kRocProfVisResultSuccess == rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteDownloaded, 0, &downloaded_bytes))
                    {
                        m_file_stat.Update(name, size, time, downloaded_bytes);
                    }
                    result = kRocProfVisResultSuccess;
                }
                else if (remote_status == kRPVControllerSshFailedRecoverable)
                {
                    result = kRocProfVisResultFailedSshCommunication;
                }
                else if (remote_status == kRPVControllerSshCancelled)
                {
                    result = kRocProfVisResultCancelled;
                } else
                if (remote_status == kRPVControllerSshDownloading)
                {
                    // Progress is re-derived from the file stat each poll (the
                    // status is level-triggered). name/size/time are published
                    // once by SetFileStat at download start and persist; the
                    // downloaded count is incremented as bytes arrive. The stat
                    // may not be published yet on the first Downloading poll, in
                    // which case the getters return InvalidArgument and we simply
                    // wait for the next poll.
                    std::string name;
                    uint64_t size, time, downloaded_bytes;
                    rocprofvis_result_t progress_result = GetString(m_connection, kRPVControllerRemoteFileName, 0, name);
                    if (kRocProfVisResultSuccess != progress_result)
                    {
                        return progress_result == kRocProfVisResultInvalidArgument
                                   ? kRocProfVisResultPending
                                   : kRocProfVisResultFailedSshCommunication;
                    }
                    progress_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteFileSize, 0, &size);
                    if (kRocProfVisResultSuccess != progress_result)
                    {
                        return kRocProfVisResultFailedSshCommunication;
                    }
                    progress_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteFileTime, 0, &time);
                    if (kRocProfVisResultSuccess != progress_result)
                    {
                        return kRocProfVisResultFailedSshCommunication;
                    }
                    progress_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteDownloaded, 0, &downloaded_bytes);
                    if (kRocProfVisResultSuccess != progress_result)
                    {
                        return kRocProfVisResultFailedSshCommunication;
                    }
                    m_file_stat.Update(name, size, time, downloaded_bytes);
                    result = kRocProfVisResultPending;
                }
            }
        }
        return result;
    }


    rocprofvis_result_t SshSession::StartBrowsingOp(const char* remote_path, rocprofvis_controller_future_t* future)
    {
        rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
        if (m_connection)
        {
            rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
            ROCPROFVIS_ASSERT(args != nullptr);

            result = rocprofvis_controller_set_string(args, kRPVControllerRemoteTypeFilePathDst, 0, remote_path);
            ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

            if (result == kRocProfVisResultSuccess)
            {
                result = rocprofvis_controller_remote_browser_async(future, m_connection, args);
            }
            rocprofvis_controller_arguments_free(args);
        }
        return result;
    }

    rocprofvis_result_t SshSession::CheckBrowsing()
    {
        rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
        if (m_connection)
        {
            uint64_t remote_status;
            rocprofvis_result_t remote_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteStatus, 0, &remote_status);
            if (kRocProfVisResultSuccess == remote_result)
            {
                if (remote_status == kRPVControllerSshFailedRecoverable)
                {
                    result = kRocProfVisResultFailedSshCommunication;
                }
                else if (remote_status == kRPVControllerSshCompleted)
                {
                    // The directory listing accumulates losslessly on the bridge
                    // and is read in one pass once browsing completes. Reading
                    // kRPVControllerRemoteDirNumFiles moves the accumulated
                    // entries into the indexed buffer; rebuild m_directory fresh.
                    m_directory.Clear();

                    uint64_t num = 0;
                    rocprofvis_result_t entry_result =
                        rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteDirNumFiles, 0, &num);
                    if (kRocProfVisResultSuccess != entry_result)
                    {
                        return kRocProfVisResultFailedSshCommunication;
                    }

                    for (uint64_t i = 0; i < num; i++)
                    {
                        std::string name;
                        uint64_t size, time, permissions;
                        entry_result = GetString(m_connection, kRPVControllerRemoteFileName, i, name);
                        if (kRocProfVisResultSuccess != entry_result)
                        {
                            return kRocProfVisResultFailedSshCommunication;
                        }
                        entry_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteFileSize, i, &size);
                        if (kRocProfVisResultSuccess != entry_result)
                        {
                            return kRocProfVisResultFailedSshCommunication;
                        }
                        entry_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteFileTime, i, &time);
                        if (kRocProfVisResultSuccess != entry_result)
                        {
                            return kRocProfVisResultFailedSshCommunication;
                        }
                        entry_result = rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteFileAttrs, i, &permissions);
                        if (kRocProfVisResultSuccess != entry_result)
                        {
                            return kRocProfVisResultFailedSshCommunication;
                        }
                        m_directory.Update(name, size, time, permissions);
                    }

                    // Best-effort: attach the server-resolved absolute path so the
                    // UI can show a meaningful location instead of a relative ".".
                    std::string resolved_path;
                    rocprofvis_result_t path_result =
                        GetString(m_connection, kRPVControllerRemoteResolvedPath, 0, resolved_path);
                    if(path_result == kRocProfVisResultSuccess && !resolved_path.empty())
                    {
                        m_directory.SetPath(resolved_path);
                    }
                    else
                    {
                        m_directory.SetPath(m_pending_remote_path);
                    }

                    result = kRocProfVisResultSuccess;
                }
            }
        }
        return result;
    }

    bool SshSession::IsConnected()
    {
        return m_connection != nullptr;
    }

    bool SshSession::UsesConnection(const SshConnectionConfig& connection) const
    {
        return m_connection_config.HostTrimmed() == connection.HostTrimmed() &&
               m_connection_config.PortTrimmed() == connection.PortTrimmed() &&
               m_connection_config.UserTrimmed() == connection.UserTrimmed();
    }

    void SshSession::UpdateIdleConnection()
    {
        std::chrono::steady_clock::time_point const now = std::chrono::steady_clock::now();
        if (m_background_future)
        {
            if (rocprofvis_controller_future_wait(m_background_future, 0) == kRocProfVisResultTimeout)
            {
                return;
            }
            // The job leaves its outcome in the connection's properties.
            rocprofvis_controller_future_free(m_background_future);
            m_background_future = nullptr;
            m_background_job    = BackgroundJob::None;
            m_last_active       = now;
            return;
        }

        if (!IsConnectionOpen())
        {
            return;
        }
        if (!IsIdle() || IsConnectionBusy())
        {
            m_last_active = now;
            m_last_used   = now;
            return;
        }

        if (!IsReusable() || now - m_last_used >= IDLE_TIMEOUT)
        {
            StartBackgroundJob(BackgroundJob::Disconnect, rocprofvis_controller_remote_disconnect_async);
        }
        else if (m_authenticated && now - m_last_active >= KEEPALIVE_INTERVAL)
        {
            StartBackgroundJob(BackgroundJob::KeepAlive, rocprofvis_controller_remote_keepalive_async);
        }
    }

    void SshSession::StartBackgroundJob(
            BackgroundJob job,
            rocprofvis_result_t (*start_fn)(rocprofvis_controller_future_t*,
                                            rocprofvis_controller_connection_t*))
    {
        if (m_background_future)
        {
            ROCPROFVIS_ASSERT_MSG(false, "SshSession: a background job is already in flight");
            return;
        }
        m_last_active       = std::chrono::steady_clock::now();
        m_background_future = rocprofvis_controller_future_alloc();
        if (m_background_future &&
            start_fn(m_background_future, m_connection) != kRocProfVisResultSuccess)
        {
            rocprofvis_controller_future_free(m_background_future);
            m_background_future = nullptr;
        }
        m_background_job = m_background_future ? job : BackgroundJob::None;
    }

    void SshSession::CancelKeepAlive() const
    {
        if (m_background_job == BackgroundJob::KeepAlive)
        {
            rocprofvis_controller_future_cancel(m_background_future);
        }
    }

    rocprofvis_controller_connection_t* SshSession::GetConnectionHandle() const
    {
        m_last_used = std::chrono::steady_clock::now();
        CancelKeepAlive();
        return reinterpret_cast<rocprofvis_controller_connection_t*>(m_connection);
    }

    bool SshSession::IsConnectionBusy() const
    {
        uint64_t busy = 0;
        return m_connection &&
               rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteConnectionBusy, 0, &busy) ==
                   kRocProfVisResultSuccess &&
               busy != 0;
    }

    bool SshSession::IsConnectionOpen() const
    {
        uint64_t open = 0;
        return m_connection &&
               rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteConnectionOpen, 0, &open) ==
                   kRocProfVisResultSuccess &&
               open != 0;
    }

    bool SshSession::IsReusable() const
    {
        uint64_t reusable = 0;
        return m_connection &&
               rocprofvis_controller_get_uint64(m_connection, kRPVControllerRemoteConnectionReusable, 0, &reusable) ==
                   kRocProfVisResultSuccess &&
               reusable != 0;
    }

    bool SshSession::IsIdle() const
    {
        // The monitor reaps an operation only once its future has resolved.
        return m_background_job != BackgroundJob::Disconnect && m_active_operation == SshOperation::None &&
               (m_active_operation_id == 0 ||
                !AppMonitor::GetInstance()->HasOperation(m_active_operation_id));
    }

    rocprofvis_result_t SshSession::SubmitPromptResponses(std::vector<std::string>& responses)
    {
        rocprofvis_result_t result = kRocProfVisResultInvalidArgument;
        rocprofvis_controller_arguments_t* args = rocprofvis_controller_arguments_alloc();
        ROCPROFVIS_ASSERT(args != nullptr);

        result = rocprofvis_controller_set_uint64(args, kRPVControllerUserNumResponses, 0, responses.size());
        ROCPROFVIS_ASSERT(result == kRocProfVisResultSuccess);

        if (result == kRocProfVisResultSuccess)
        {
            for (size_t i = 0; i < responses.size(); i++)
            {
                result = rocprofvis_controller_set_string(args, kRPVControllerUserResponseIndexed, i, responses[i].c_str());
                ROCPROFVIS_ASSERT_MSG_BREAK(result == kRocProfVisResultSuccess, "Failed setting response argument");
            }

            result = rocprofvis_controller_remote_submit_responses(m_connection, args);
        }

        rocprofvis_controller_arguments_free(args);

        return result;
    }

    rocprofvis_result_t SshSession::CancelRequest() 
    {
        return rocprofvis_controller_remote_cancel_prompt(m_connection);
    }

    rocprofvis_result_t SshSession::SubmitHostKeyDecision(HostKeyDecision decision) 
    {
        return rocprofvis_controller_remote_submit_hostkey_decision(m_connection, (uint64_t)decision);
    }

    rocprofvis_result_t
        SshSession::GetString(rocprofvis_handle_t* handle, rocprofvis_property_t property,
            uint64_t index, std::string& out_string)
    {
        uint32_t length = 0;
        out_string.clear();

        rocprofvis_result_t result =
            rocprofvis_controller_get_string(handle, property, index, nullptr, &length);
        if(result != kRocProfVisResultSuccess || length == 0)
        {
            return result;
        }

        out_string.resize(length);
        result = rocprofvis_controller_get_string(
            handle, property, index, const_cast<char*>(out_string.c_str()), &length);
        return result;
    }

}  // namespace DataModel
}  // namespace RocProfVis
