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
// OpenAI Chat Completions to answer Ask Optiq: queued tool calls first, one per
// request, then the reply set last, each with a usage object. httplib stays in
// the source file, since it is one very large header.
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
    // Has the next unanswered request call this tool instead.
    void QueueToolCall(const std::string& name, const std::string& arguments);
    // While held, requests are counted but not answered.
    void Hold(bool held);
    int  RequestCount() const;
    // What was sent, by the order it came in.
    std::string RequestBody(int index) const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

}  // namespace View
}  // namespace RocProfVis
