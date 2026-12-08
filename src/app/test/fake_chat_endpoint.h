// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <memory>
#include <string>

namespace RocProfVis
{
namespace View
{

// A chat endpoint on a free loopback port for UI tests, speaking enough of
// OpenAI Chat Completions to answer Ask Optiq: every request gets the reply set
// last, with a usage object and no tool calls. httplib stays in the source
// file, since it is one very large header.
class FakeChatEndpoint
{
public:
    FakeChatEndpoint();
    ~FakeChatEndpoint();
    FakeChatEndpoint(const FakeChatEndpoint&)            = delete;
    FakeChatEndpoint& operator=(const FakeChatEndpoint&) = delete;

    // False when no loopback port could be bound.
    bool IsRunning() const;
    // Plain http to loopback with no path, which the client sends to /v1.
    std::string Url() const;
    void        SetReply(const std::string& reply);
    int         RequestCount() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace View
}  // namespace RocProfVis
