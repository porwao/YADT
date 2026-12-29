// SPDX-License-Identifier: GPL-3.0-or-later
#include "firmware.hpp"

#include "contents.hpp"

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

NodePtr firmwareFolder(const Job& job)
{
    const std::string version = firmwareVersion();
    return Node::folder("Firmware" + (version.empty() ? "" : " " + version), encryptedFiles(NcmStorageId_BuiltInSystem, job));
}

} // namespace yadt::console
