// Copyright Advanced Micro Devices, Inc.
// SPDX-License-Identifier: MIT

#pragma once

#include <string>

namespace RocProfVis
{
namespace View
{

// The endpoint URL as it may be saved and shown: without userinfo, a fragment,
// or any query parameter but an API version, any of which may be a pasted key.
// In every build, because every build reads and writes the settings file.
std::string AssistantStorableUrl(const std::string& url);

// True when the two URLs would not be saved as the same endpoint, so a key
// saved for one must not be kept for the other. Compared the way they are
// saved: whitespace, a fragment, and query parameters other than an API
// version do not count as a change.
bool AssistantUrlChanged(const std::string& saved, const std::string& edited);

}  // namespace View
}  // namespace RocProfVis
