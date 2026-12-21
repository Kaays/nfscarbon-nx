#pragma once
/**
 * @file        sys_counters.h
 * @brief       The Switch profiler's counters for the deko3d renderer's code (app/renut): its SDK (nfsmw-nx, banjo-nx)
 *              has a larger header of the same name with census counters this SDK does not keep. Here only what the
 *              renderer uses: RexSwitchPerfAdd (src/ui/switch_perf.cpp; the ids are the report's: 5 draws, 7
 *              submissions, 9 resolves, 14 textures loaded, 15 bytes uploaded, 16 pipelines created).
 */

#include <cstdint>

#if defined(__SWITCH__)
extern "C" void RexSwitchPerfAdd(unsigned id, uint64_t value);
#else
inline void RexSwitchPerfAdd(unsigned, uint64_t) {}
#endif
