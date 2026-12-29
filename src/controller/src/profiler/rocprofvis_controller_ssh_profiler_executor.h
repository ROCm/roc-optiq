// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include "rocprofvis_controller_profiler_executor.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace RocProfVis
{
namespace Controller
{

class ProfilerConfig;
class SshConnection;
class Future;

/*
 * SshProfilerExecutor - Runs the profiler command on a remote host over an
 * already-connected, authenticated SSH connection (owned by the View). Streams
 * stdout/stderr back through the connection's SshBridge and reports running
 * state + exit code. The connection is BORROWED; this executor never frees it.
 *
 * Only the remote exec phase lives here; downloading the produced trace back is
 * driven by the View (so it can show progress / prompt on overwrite).
 *
 * This class lives in its own translation unit so the libssh2 / winsock headers
 * pulled in by the SSH client stay isolated from the profiler process code.
 *
 * The worker probes the authenticated session before selecting how to launch.
 * Only Linux launches are implemented: they use POSIX paths and shell syntax.
 * Supporting another platform also requires matching path handling and a
 * command preview consistent with the new shell syntax.
 */
class SshProfilerExecutor : public IProfilerExecutor
{
public:
    // connection and future are both borrowed (owned by the View / ABI caller).
    // future is observed by the remote exec loop for cancellation; may be null.
    SshProfilerExecutor(SshConnection* connection, Future* future);
    ~SshProfilerExecutor() override;

    bool Start(const ProfilerConfig& config) override;
    bool IsRunning() override;
    std::string ReadOutput() override;
    int GetExitCode() const override;
    CancelOutcome Cancel() override;
    // HasPendingTeardown() is deliberately not overridden: the default,
    // IsRunning(), is exactly right here. The worker thread is still inside
    // ExecuteCommand on a borrowed connection, and the future must not resolve
    // until it has unwound.

private:
    /// Detects the host, resolves its launch configuration, and runs the tool.
    int Run(ProfilerConfig& config);

    // Pulls any newly-streamed stdout out of the connection's SshBridge.
    std::string DrainBridgeOutput();

    SshConnection*    m_connection;   // borrowed; not owned
    Future*           m_future;       // borrowed; cancellation source (may be null)
    std::thread       m_worker;
    std::atomic<bool> m_is_running;
    std::atomic<int>  m_exit_code;
    // Protects diagnostics and serialises the bridge drain.
    std::mutex        m_output_mutex;
    std::string       m_diagnostics;
};

} // namespace Controller
} // namespace RocProfVis
