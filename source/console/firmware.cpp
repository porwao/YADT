// SPDX-License-Identifier: GPL-3.0-or-later
#include "firmware.hpp"

#include "contents.hpp"

#include <algorithm>
#include <set>

namespace yadt::console {

std::string firmwareVersion()
{
    if (R_FAILED(setsysInitialize()))
        return "";
    SetSysFirmwareVersion version = {};
    const Result result = setsysGetFirmwareVersion(&version);
    setsysExit();
    return R_SUCCEEDED(result) ? version.display_version : "";
}

NodePtr firmwareFolder()
{
    Nodes files;
    std::set<std::string> known; // Titles can share a content.
    for (const auto& key : titlesIn(NcmStorageId_BuiltInSystem))
        for (const auto& file : encryptedFiles(NcmStorageId_BuiltInSystem, key, &known))
            files.push_back(file);
    std::sort(files.begin(), files.end(), [](const NodePtr& a, const NodePtr& b) { return a->name() < b->name(); });
    const std::string version = firmwareVersion();
    return Node::folder("Firmware" + (version.empty() ? "" : " " + version), files);
}

} // namespace yadt::console
