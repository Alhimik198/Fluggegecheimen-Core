// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "Geometry/Math3D.h"

namespace Fluggegecheimen::API
{
    // Exported as RequestPluginAPI (see include/FluggegecheimenAPI.h)
    void* GetInterface(std::uint32_t version);

    // Main thread: finds the first breakable object on the segment and breaks it there. Null if none broke.
    RE::TESObjectREFR* BreakAlongRayNow(const Geom::Vec3& a, const Geom::Vec3& b, float force, bool branch);
}
