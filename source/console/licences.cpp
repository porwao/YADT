// SPDX-License-Identifier: GPL-3.0-or-later
//
// Which calls of the system's licence service load a licence is known from KaiDump.
#include "licences.hpp"

#include "../core/log.hpp"

#include <algorithm>
#include <cstring>
#include <mutex>

namespace yadt::console {

static Result load(Service& service, const NcmRightsId& rights)
{
    const u32 generation = rights.key_generation;
    return serviceDispatch(&service, 503,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In, SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { &rights.rights_id, sizeof(rights.rights_id) }, { &generation, sizeof(generation) } },
    );
}

/// The service wants to know first for which title and which users the licence is.
static bool needsContext(Result result) { return (result & 0x3fffff) == 0x1491 || (result & 0x3fffff) == 0x691; }

static Result choose(Service& service, Service& context, u64 title)
{
    if (!serviceIsActive(&context)) {
        const Result result = serviceDispatch(&service, 2001, .out_num_objects = 1, .out_objects = &context);
        if (R_FAILED(result))
            return result;
    }
    Result result = serviceDispatch(&context, 2,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { &title, sizeof(title) } },
    );
    if (R_FAILED(result))
        return result;
    const u8 allUsers = 1;
    const u64 noUser = 0;
    result = serviceDispatchIn(&context, 17, allUsers,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In, SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { &title, sizeof(title) }, { &noUser, sizeof(noUser) } },
    );
    return R_FAILED(result) ? result : serviceDispatch(&context, 3);
}

bool loadLicence(const NcmRightsId& rights, u64 application)
{
    static std::mutex mutex;
    static Service contexts[2]; // Kept open: the licences stay loaded for as long as these exist.
    const std::lock_guard<std::mutex> lock(mutex);
    u8 id[16];
    std::memcpy(id, &rights.rights_id, sizeof(id));
    if (std::all_of(id, id + sizeof(id), [](u8 byte) { return !byte; }))
        return false; // It is not encrypted for one console only, so it needs none.

    Service service = {};
    Result result = smGetServiceWrapper(&service, smEncodeName("es"));
    if (R_FAILED(result)) {
        logLine("The licence service is not available: " + resultText(result));
        return false;
    }
    result = load(service, rights);
    if (needsContext(result)) {
        u64 title = 0; // The ID starts with that of the game, update or add-on.
        for (int i = 0; i < 8; i++)
            title = title << 8 | id[i];
        for (int i = 0; i < (application == title ? 1 : 2); i++) {
            result = choose(service, contexts[i], i ? application : title);
            if (R_SUCCEEDED(result))
                result = load(service, rights);
            if (R_SUCCEEDED(result)) {
                result = serviceDispatch(&contexts[i], 102);
                break;
            }
        }
    }
    serviceClose(&service);
    logLine("Licence " + hex(id, sizeof(id)) + ": " + (R_SUCCEEDED(result) ? "loaded" : resultText(result)));
    return R_SUCCEEDED(result);
}

} // namespace yadt::console
