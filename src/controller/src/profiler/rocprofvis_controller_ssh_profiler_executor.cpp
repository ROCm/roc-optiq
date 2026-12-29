// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

// Windows: NOMINMAX before any header that drags in windows.h (via winsock2.h).
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#endif

// Include the SSH client header (which pulls winsock2.h) FIRST so the
// winsock2/windows include order is correct on Windows (profiler_process.h
// pulls windows.h, which would otherwise drag in the legacy winsock.h).
#include "remote/rocprofvis_controller_ssh_client.h"
#include "remote/rocprofvis_controller_ssh_bridge.h"

#include "rocprofvis_controller_ssh_profiler_executor.h"
#include "rocprofvis_controller_profiler_process.h"
#include "rocprofvis_controller_profiler_cmdline.h"

#include "spdlog/spdlog.h"

#include <vector>

namespace RocProfVis
{
namespace Controller
{

SshProfilerExecutor::SshProfilerExecutor(SshConnection* connection, Future* future)
    : m_connection(connection)
    , m_future(future)
    , m_is_running(false)
    , m_exit_code(-1)
{
}

SshProfilerExecutor::~SshProfilerExecutor()
{
    // The remote exec loop observes future cancellation; by the time we get
    // here the controller has already cancelled/joined the monitor job, but
    // join defensively so the worker thread never outlives this object.
    if (m_worker.joinable())
    {
        m_worker.join();
    }
}

bool SshProfilerExecutor::Start(const ProfilerConfig& config)
{
    if (m_connection == nullptr)
    {
        spdlog::error("SshProfilerExecutor::Start: null connection");
        return false;
    }

    m_is_running = true;
    m_exit_code  = -1;
    m_worker = std::thread([this, config = ProfilerConfig(config)]() mutable
    {
        m_exit_code = Run(config);
        m_is_running = false;
    });
    return true;
}

int SshProfilerExecutor::Run(ProfilerConfig& config)
{
    const auto report = [this](const char* message) {
        std::lock_guard<std::mutex> lock(m_output_mutex);
        m_diagnostics += message;
    };

    RemoteOs os = RemoteOs::kUnknown;
    report("[optiq] Detecting remote host OS...\n");
    SshClient::Result probe = SshClient::ProbeHost(m_connection, m_future, os);
    if (probe == SshClient::Result::Cancelled)
    {
        return -1;
    }
    if (probe == SshClient::Result::Timeout)
    {
        report("[optiq] Remote host OS detection timed out; the profiler was not started.\n");
        return -1;
    }
    if (probe != SshClient::Result::Success)
    {
        report("[optiq] SSH failed during remote host OS detection; the profiler was not started.\n");
        return -1;
    }

    switch (os)
    {
        case RemoteOs::kLinux:
            report("[optiq] Remote host OS: Linux.\n");
            break;
        case RemoteOs::kMacOS:
            report("[optiq] Remote host OS: macOS. Remote profiling requires Linux.\n");
            return -1;
        case RemoteOs::kWindows:
            report("[optiq] Remote host OS: Windows. Remote profiling requires Linux.\n");
            return -1;
        case RemoteOs::kOtherUnix:
            report("[optiq] Remote host OS: unsupported Unix. Remote profiling requires Linux.\n");
            return -1;
        case RemoteOs::kUnknown:
            report("[optiq] Could not identify the remote host OS. Remote profiling requires Linux.\n");
            return -1;
    }

    if (config.ResolveToolPathRemote() != kRocProfVisResultSuccess)
    {
        report("[optiq] Could not resolve the remote profiler tool. Check the tool and its directory.\n");
        return -1;
    }
    if (config.ValidatePythonEnvironment(true) != kRocProfVisResultSuccess)
    {
        report("[optiq] The remote Python environment must use an absolute Linux path.\n");
        return -1;
    }

    // Linux uses the canonical argv/env schema serialized for a POSIX shell.
    std::vector<std::string> argv = Cmdline::BuildArgv(config);
    std::vector<std::pair<std::string, std::string>> env = Cmdline::BuildEnv(config);
    std::string remote_cmd = Cmdline::ToPosixShellCommand(
        argv, env, config.GetWorkingDirectory(), config.GetPythonEnvironment());

    if (!config.GetWorkingDirectory().empty())
    {
        spdlog::info("SSH profiler working directory: {}", config.GetWorkingDirectory());
    }

    if (!config.GetPythonEnvironment().empty())
    {
        spdlog::info("SSH profiler Python environment: {}", config.GetPythonEnvironment());
    }

    spdlog::info("SSH profiler launch: {}", Cmdline::ToDisplayString(argv, env));

    // Stream output until the command exits or is cancelled. Only a
    // successful transport and a zero remote exit code count as success.
    int remote_exit = -1;
    SshClient::Result result =
        SshClient::ExecuteCommand(m_connection, remote_cmd, m_future, &remote_exit);
    return (result == SshClient::Result::Success || remote_exit != 0) ? remote_exit : 1;
}

bool SshProfilerExecutor::IsRunning()
{
    return m_is_running.load();
}

std::string SshProfilerExecutor::DrainBridgeOutput()
{
    if (m_connection == nullptr)
    {
        return "";
    }

    SshBridge* bridge = m_connection->GetSshBridge();
    if (bridge == nullptr)
    {
        return "";
    }

    uint32_t length = 0;
    bridge->GetString(kRPVControllerRemoteExecuteStdOut, 0, nullptr, &length);
    if (length == 0)
    {
        return "";
    }

    std::vector<char> buffer(length + 1, '\0');
    rocprofvis_result_t result =
        bridge->GetString(kRPVControllerRemoteExecuteStdOut, 0, buffer.data(), &length);
    if (result != kRocProfVisResultSuccess)
    {
        return "";
    }

    buffer[length] = '\0';
    return std::string(buffer.data());
}

std::string SshProfilerExecutor::ReadOutput()
{
    std::lock_guard<std::mutex> lock(m_output_mutex);
    std::string output;
    output.swap(m_diagnostics);
    output += DrainBridgeOutput();
    return output;
}

int SshProfilerExecutor::GetExitCode() const
{
    return m_exit_code.load();
}

CancelOutcome SshProfilerExecutor::Cancel()
{
    if (m_connection == nullptr)
    {
        return CancelOutcome::kNotRunning;
    }

    // Signal the exec loop (via the bridge) to stop. Do NOT clear m_is_running
    // here: the worker thread is still inside ExecuteCommand and owns that flag.
    // Reporting "not running" before the worker has actually unwound would let
    // the monitor/future report completion while the worker is still using the
    // borrowed connection, which races teardown (freeing the connection out from
    // under the worker) and deadlocks the join in the destructor. The worker
    // clears m_is_running when it truly exits.
    if (SshBridge* bridge = m_connection->GetSshBridge())
    {
        bridge->Cancel();
    }
    return CancelOutcome::kStopped;
}

} // namespace Controller
} // namespace RocProfVis
