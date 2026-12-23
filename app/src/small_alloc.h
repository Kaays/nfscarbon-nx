// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

namespace nfscarbon::small_alloc {
// Takes the arena (nfscarbon_small_alloc_mb): once, when the settings are loaded and the heap is set up.
void Enable();
}  // namespace nfscarbon::small_alloc
