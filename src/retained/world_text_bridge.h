// Copyright (c) 2026 Softik Inquisitor (https://t.me/softik_inquisitor). SPDX-License-Identifier: CC-BY-NC-SA-4.0 (see LICENSE).
#pragma once

#include <stdint.h>

namespace mc::gfx {
class ProxyD3D11Device9;
}

namespace mc::retained {

// Activates Tier-2 SA-MP 3D Text & Nametag GPU-reprojection + parallel PureStaticLosQuery (L5).
// Safe to call repeatedly (idempotent; defers cleanly until samp.dll is loaded).
bool TryActivateWorldTextL5(gfx::ProxyD3D11Device9 *dev);
void HandoffWorldTextExitCarry(gfx::ProxyD3D11Device9 *dev, int64_t evalQpc);
void PatchWorldTextHandoffUPrev(gfx::ProxyD3D11Device9 *dev, float uPrev);
void DetachWorldTextDevice();
void ShutdownWorldTextL5();

} // namespace mc::retained
