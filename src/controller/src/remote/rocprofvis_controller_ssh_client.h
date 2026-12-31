// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller_handle.h"
#include "rocprofvis_controller_ssh_bridge.h"
#include "rocprofvis_controller_future.h"
#include <atomic>
#include <functional>
#include <string>
#include <vector>
#include <mutex>
#include "libssh2.h"
#ifdef _WIN32
#include <winsock2.h>
using socket_t                          = SOCKET;
constexpr socket_t kInvalidSocket       = INVALID_SOCKET;
#ifdef GetObject
#undef GetObject
#endif
#else
using socket_t                          = int;
constexpr socket_t kInvalidSocket       = -1;
#endif

namespace RocProfVis
{
namespace Controller
{

    class SshConnection : public Handle
    {
        public:
            SshConnection(std::string host, int port) : Handle(__kRPVControllerSshConnectionPropertiesFirst, __kRPVControllerSshConnectionPropertiesLast), 
                m_session(nullptr), m_socket(kInvalidSocket), m_host(host), m_port(port), m_connected(false) {};
            virtual ~SshConnection() {};
            rocprofvis_controller_object_type_t GetType(void) final;

            // Property handlers
            rocprofvis_result_t GetUInt64(rocprofvis_property_t property,
                uint64_t index,
                uint64_t* value) final;

            rocprofvis_result_t GetString(rocprofvis_property_t property,
                uint64_t index,
                char* value,
                uint32_t* length) final;

            SshBridge*           GetSshBridge() { return &m_net_bridge; }
            LIBSSH2_SESSION*     GetSession() { return m_session; }
            socket_t             GetSocket() { return m_socket; }
            std::string          GetHost() { return m_host; }
            int                  GetPort() { return m_port; }
            void                 SetSession(LIBSSH2_SESSION* session) { m_session = session; };
            void                 SetSocket(socket_t socket) { m_socket = socket; };
            void                 SetConnected() { m_connected = true; }
            // Cancels whatever is waiting on the bridge, then closes the transport.
            void                 Disconnect();
            bool                 IsConnected() { return m_connected; };
            bool                 IsValid() { return m_session != nullptr && m_socket != kInvalidSocket; };


        private:
            SshBridge            m_net_bridge;
            LIBSSH2_SESSION*     m_session;
            socket_t             m_socket;
            std::string          m_host;
            int                  m_port;
            // Read by the UI thread through kRPVControllerRemoteConnectionOpen.
            std::atomic<bool>    m_connected;
    };

    class SshClient
    {
    public:
        enum class Result
        {
            Success,
            SocketError,
            SessionError,
            HandshakeError,
            AuthError,
            ChannelError,
            SftpError,
            FileError,
            ReadError,
            WriteError,
            Cancelled,
            // Another job was still using the connection's SSH session.
            Busy
        };

        // Outcome of waiting on the session socket.
        enum class WaitResult
        {
            Ready,
            Timeout,
            Error
        };

        enum class KeyType {
            KEY_UNKNOWN,
            KEY_RSA,
            KEY_ECDSA,
            KEY_ED25519,
            KEY_DSA
        };

        // kbdint trampoline. The libssh2 callback signature gives us only an
        // `abstract` void**, which we set to the SshBridge before kicking auth.
        struct KbdintCtx
        {
            SshBridge*               bridge        = nullptr;
            bool                     was_cancelled = false;
        };


    public:
        SshClient();
        ~SshClient();

        // True only if libssh2 (and, on Windows, Winsock) initialized
        // successfully in the constructor. When false the client is unusable
        // and AllocateConnection returns nullptr.
        bool IsInitialized() const { return m_initialized; }

        SshConnection* AllocateConnection(
            const std::string& host,
            int port);
        void DeleteConnection(
            SshConnection* conn);

        static Result Connect(
            SshConnection* connection,
            Future* future);

        // All authentication methods use the supplied username on the verified session.
        static Result Authenticate(
            SshConnection * connection,
            const std::string& user, 
            const std::string& password, 
            const std::string& identity_file, 
            const std::string& passphrase, 
            Future* future);


        // Executes `command` on the remote host, streaming stdout/stderr into
        // the connection's bridge. If `exit_code` is non-null, the remote
        // process's exit status (from libssh2_channel_get_exit_status) is written
        // to it; a process killed by a signal reports no status and is written
        // as a non-zero code instead. The returned Result reflects the SSH
        // transport outcome (Success/Cancelled/transport errors), NOT the remote
        // process exit code. The command may stay silent for any length of time:
        // only a socket error or cancellation ends it early.
        static Result ExecuteCommand(SshConnection* connection, const std::string& command, Future* future, int* exit_code = nullptr);
        static Result DownloadFile(SshConnection * connection, const std::string& remote_path, const std::string& local_path, Future* future);
        static Result BrowseRemoteDirectory(SshConnection * connection, const std::string& path, Future* future);

        // One round trip on an idle connection: opens a channel and closes it,
        // which also makes libssh2 read and answer anything the server sent
        // meanwhile, such as its keepalive requests. Returns Busy at once when
        // another job holds the connection, and lets go of it promptly once the
        // future is cancelled. A connection that does not answer is marked
        // unreusable; the bridge's status and error are left alone.
        static Result KeepAlive(SshConnection * connection, Future* future);
        // Closes an idle connection's session and socket without waiting on the
        // remote, and marks it unreusable. Returns Busy at once, leaving the
        // connection open, when another job holds it.
        static Result Disconnect(SshConnection * connection);
        static bool IsAlive(SshConnection * connection);
        // True for libssh2 errors that mean the connection itself is unusable,
        // as opposed to a protocol-level refusal such as a missing file.
        static bool IsConnectionError(int rc);
        // Publishes an operation's outcome as the bridge's terminal status and
        // returns the matching result code for the operation's future. A failure
        // whose connection failed with it, as recorded by SaveUnrecoverableError,
        // is published as kRPVControllerSshFailedUnrecoverable.
        static rocprofvis_result_t ReportResult(SshConnection * connection, Result result);
        // Saves err for an operation whose libssh2 call failed with rc, as an
        // unrecoverable error when IsConnectionError(rc).
        static void SaveFailure(SshConnection * connection, const std::string& err, int rc);
        // Close or free a channel on a non-blocking session. libssh2 only
        // finishes either once the remote's close has arrived, so with wait set
        // they keep reading, each wait bounded by WaitSocket; without it, or
        // once the connection is known to be dead, they try once. A wait that
        // gives up marks the connection unreusable.
        static void CloseChannel(SshConnection * connection, LIBSSH2_CHANNEL* channel, bool wait);
        static void FreeChannel(SshConnection * connection, LIBSSH2_CHANNEL* channel, bool wait);
        static bool IsCancelRequested(SshConnection * connection, Future* future);
        static void SetKeepAlive(SshConnection * connection, int interval_seconds);

        // Waits (bounded) for the session socket to be ready in the direction
        // libssh2 is blocked on. False on timeout or socket error.
        static bool WaitSocket(SshConnection* connection);
        static int RetryWhileBlocked(SshConnection * connection, const std::function<int()>& call, bool wait);

        // As WaitSocket, but waits up to `timeout_ms` and tells a timeout apart
        // from a socket error, for callers where silence is not a failure.
        // `inbound_only` waits for readability alone, whatever direction libssh2
        // reports, so Ready always means data arrived.
        static WaitResult WaitSocketFor(SshConnection* connection, int timeout_ms, bool inbound_only = false);

    private:

        static bool MethodListed(const char* methods, const char* needle);
        static std::string ExpandTilde(const std::string& p);
        static bool TryPublicKey(SshConnection* connection, const std::string& user,
            const std::string& priv_path_in, const std::string& passphrase);
        static bool TryAgent(SshConnection* connection, const std::string& user);
        static std::vector<std::string> DefaultKeyPaths();
        static void KbdIntCallback(
            const char* name, 
            int name_len,
            const char* instruction, int instruction_len,
            int num_prompts,
            const LIBSSH2_USERAUTH_KBDINT_PROMPT* prompts,
            LIBSSH2_USERAUTH_KBDINT_RESPONSE* responses,
            void** abstract);
        static KeyType DetectPubkeyType(const char* pubkey_path);

        // Connect() without claiming the connection, for Reconnect(), which runs
        // inside Authenticate() while that call already holds the claim.
        static Result ConnectSession(SshConnection* connection, Future* future);
        static bool Reconnect(SshConnection* connection, Future* future);
        static socket_t CreateTcpConnection(const std::string& host, int port);

        std::vector<std::unique_ptr<SshConnection>> m_connections;

        bool m_initialized = false;

    };
}
}
