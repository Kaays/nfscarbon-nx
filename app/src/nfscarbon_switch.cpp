// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: platform settings of the Switch port.
//
// The nvdrv transfer memory size is adapted from nfsmw-nx/app/src/nfsmw_entorno_mesa.cpp, and the clock/overlay calls
// from nfsmw-nx/app/src/nfsmw_ajustes_graficos.cpp (StevensND, GPL-3.0). The SDK functions they call (RexSwitch*) live
// in sdk/src/ui/switch_*.cpp.

#include "nfscarbon_switch.h"

#include <cstdint>
#include <cstdlib>
#include <string>

#include <rex/cvar.h>
#include <rex/logging.h>

// libnx gives nvdrv 8 MB of transfer memory, where the bookkeeping of every GPU
// allocation lives. NFSMW died with error 0x235C (SharedMemoryTooSmall) at about
// 4,000 live allocations; the released MW build uses 32.
REXCVAR_DEFINE_INT32(nfscarbon_switch_nvmap_mb, 32, "Carbon",
                     "Switch: MB of the area libnx shares with nvdrv for GPU allocation bookkeeping "
                     "(libnx default 8; 0 = leave it)")
    .range(0, 256)
    .lifecycle(rex::cvar::Lifecycle::kInitOnly);
REXCVAR_DEFINE_INT32(nfscarbon_switch_gpu_mhz, 460, "Carbon",
                     "Switch: GPU MHz asked from the system in handheld mode (0 = leave it, 384, 460). "
                     "460.8 MHz is an official Horizon profile, not an overclock")
    .range(0, 1000);
REXCVAR_DEFINE_BOOL(nfscarbon_switch_ram_1600, false, "Carbon",
                    "Switch: allow the 1600 MHz memory profile in handheld mode");
REXCVAR_DEFINE_BOOL(nfscarbon_switch_saltynx, true, "Carbon",
                    "Switch: publish FPS and resolution for the console overlays (SaltyNX)");
REXCVAR_DEFINE_BOOL(nfscarbon_switch_reverse_clocks, false, "Carbon",
                    "Switch: let the clocks follow Reverse-NX when it fakes docked/handheld");

REXCVAR_DEFINE_BOOL(nfscarbon_log_clocks, false, "Carbon",
                    "Switch: the CPU, GPU and memory clocks in rex_perfil.log with a clock sysmodule (sys-clk, Horizon OC) "
                    "too. The console's clock service takes few connections: with one too many it takes the console down, so "
                    "with such a module they are read only when asked for, for a measurement");

extern "C" uint32_t __nx_nv_transfermem_size;  // libnx, weak, 8 MB by default
extern "C" void RexSwitchPerfResolution(unsigned width, unsigned height);
extern "C" void RexSwitchPerfRelojesSiempre(int always);
extern "C" void RexSwitchSaltyNxHabilitar(int enabled);
extern "C" void RexSwitchRelojesReverseHabilitar(int enabled);
extern "C" void RexSwitchApmPedirGpuMhz(int mhz);
extern "C" void RexSwitchApmPermitirRam1600(int allow);
extern "C" void RexSwitchApmAplicar(void);

namespace nfscarbon::switch_port {
namespace {

void ApplySwitchSystemSettings() {
  const int32_t nvmap_mb = REXCVAR_GET(nfscarbon_switch_nvmap_mb);
  if (nvmap_mb > 0) {
    const uint32_t before = __nx_nv_transfermem_size;
    __nx_nv_transfermem_size = uint32_t(nvmap_mb) << 20;
    REXLOG_INFO("[switch] nvdrv transfer memory {} MB -> {} MB", before >> 20, nvmap_mb);
  }
  RexSwitchPerfRelojesSiempre(REXCVAR_GET(nfscarbon_log_clocks) ? 1 : 0);
  RexSwitchSaltyNxHabilitar(REXCVAR_GET(nfscarbon_switch_saltynx) ? 1 : 0);
  RexSwitchRelojesReverseHabilitar(REXCVAR_GET(nfscarbon_switch_reverse_clocks) ? 1 : 0);
  RexSwitchApmPedirGpuMhz(REXCVAR_GET(nfscarbon_switch_gpu_mhz));
  RexSwitchApmPermitirRam1600(REXCVAR_GET(nfscarbon_switch_ram_1600) ? 1 : 0);
  RexSwitchApmAplicar();

  // Resolution shown by the overlays: the game's video mode.
  const unsigned width = unsigned(std::strtoul(rex::cvar::GetFlagByName("video_mode_width").c_str(), nullptr, 10));
  const unsigned height = unsigned(std::strtoul(rex::cvar::GetFlagByName("video_mode_height").c_str(), nullptr, 10));
  if (width && height) {
    RexSwitchPerfResolution(width, height);
  }
}

}  // namespace

// Always the deko3d renderer. The layer's hooks (src/deko3d) still ask, and so keep the shape the recorded PGO profile
// knows them by: the question, and the way round it in each hook, go with the next recording.
bool Deko3dRendererActive() { return true; }

void ApplyEarlySettings() { ApplySwitchSystemSettings(); }

}  // namespace nfscarbon::switch_port
