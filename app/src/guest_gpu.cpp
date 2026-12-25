// SPDX-License-Identifier: GPL-3.0-or-later
// nfscarbon-nx: what the game's Direct3D needs of the Xbox 360's GPU besides drawing: the registers it writes and reads
// back, and the vblank interrupt, which its presentation counts frames with. The deko3d renderer (src/deko3d) takes the
// game's Direct3D calls themselves, so nobody reads the command ring and nothing is drawn here.
//
// The register values and the interrupt's contract come from nfs-carbon-recomp's renderer/src/gpu_system.cpp
// (Sampreeth004), whose Vulkan renderer this port drew with until v1.1.0.

#include "guest_gpu.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#include <rex/cvar.h>
#include <rex/kernel/xboxkrnl/video.h>
#include <rex/logging.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>
#include <rex/system/xvideo.h>

// Both keep the names they had with the first renderer, so an older nfscarbon.toml goes on working.
REXCVAR_DEFINE_INT32(carbon_gpu_fps_cap, 30, "CarbonGPU",
                     "Frame rate cap applied when the game presents (0 = none); held by src/deko3d/carbon_d3d_ring.cpp")
    .range(0, 240);

// Off by default: the game waits for a vblank after each frame, so at 60 Hz a frame of 17-20 ms was held to 33.3 ms and
// one of 34 ms to 50 ms. At 1 kHz the wait ends at once and the frame rate is set by carbon_gpu_fps_cap alone. The
// game's clock does not count vblanks (1000 a second did not speed it up).
REXCVAR_DEFINE_BOOL(carbon_gpu_vsync, false, "CarbonGPU",
                    "Pace guest vblank interrupts at the video mode refresh rate (60 Hz). false = "
                    "1 kHz: no vblank wait, frame rate set by carbon_gpu_fps_cap");

namespace nfscarbon {
namespace {

using rex::X_STATUS;

constexpr uint32_t kRegisterCount = 0x5003;

class GuestGpu final : public rex::system::IGraphicsSystem {
 public:
  X_STATUS SetupPresentation(rex::ui::WindowedAppContext*) override {
    return X_STATUS_SUCCESS;  // no presenter: ReXApp takes the app's own drawer (OnCreateImmediateDrawer)
  }

  X_STATUS SetupGuestGpu(rex::runtime::FunctionDispatcher* function_dispatcher,
                         rex::system::KernelState* kernel_state) override {
    function_dispatcher_ = function_dispatcher;
    registers_ = std::make_unique<uint32_t[]>(kRegisterCount);
    // GPU registers: 0x7FC80000-0x7FCFFFFF.
    function_dispatcher->memory()->AddVirtualMappedRange(
        0x7FC80000, 0xFFFF0000, 0x0000FFFF, this,
        reinterpret_cast<rex::runtime::MMIOReadCallback>(ReadRegisterThunk),
        reinterpret_cast<rex::runtime::MMIOWriteCallback>(WriteRegisterThunk));
    vblank_running_ = true;
    vblank_thread_ = rex::system::object_ref<rex::system::XHostThread>(
        new rex::system::XHostThread(kernel_state, 128 * 1024, 0, [this]() {
          VblankThreadMain();
          return 0;
        }));
    vblank_thread_->set_name("GPU VSync");
    vblank_thread_->Create();
    REXGPU_INFO("[guest-gpu] registers and vblank ready (the deko3d renderer draws)");
    return X_STATUS_SUCCESS;
  }

  bool has_presentation() const override { return false; }

  void SetInterruptCallback(uint32_t callback, uint32_t user_data) override {
    interrupt_callback_ = callback;
    interrupt_callback_data_ = user_data;
    REXGPU_INFO("[guest-gpu] SetInterruptCallback({:08X}, {:08X})", callback, user_data);
  }

  void Shutdown() override {
    if (vblank_thread_) {
      vblank_running_ = false;
      vblank_thread_->Wait(0, 0, 0, nullptr);
      vblank_thread_.reset();
    }
  }

 private:
  void VblankThreadMain() {
    rex::system::X_VIDEO_MODE video_mode;
    rex::kernel::xboxkrnl::VdQueryVideoMode(&video_mode);
    double refresh_hz = std::max(1.0, double(float(video_mode.refresh_rate)));
    if (refresh_hz < 20.0) {
      refresh_hz = 60.0;
    }
    REXGPU_INFO("[guest-gpu] vblank thread started: {:.2f} Hz video mode, carbon_gpu_vsync {}", refresh_hz,
                REXCVAR_GET(carbon_gpu_vsync));
    using clock = std::chrono::steady_clock;
    auto next = clock::now();
    while (vblank_running_) {
      const auto interval = REXCVAR_GET(carbon_gpu_vsync) ? std::chrono::nanoseconds(int64_t(1e9 / refresh_hz))
                                                          : std::chrono::nanoseconds(1000000);
      next += interval;
      const auto now = clock::now();
      if (next > now) {
        std::this_thread::sleep_for(next - now);
      } else if (now - next > interval * 4) {
        // Fell far behind (debugger, hitch): start over from now instead of bursting.
        next = now;
      }
      if (!vblank_running_) {
        break;
      }
      DispatchVblank();
    }
  }

  // The game's interrupt callback, on this XThread as processor 2.
  void DispatchVblank() {
    if (!interrupt_callback_) {
      return;
    }
    auto* thread = rex::system::XThread::GetCurrentThread();
    if (!thread) {
      return;
    }
    thread->SetActiveCpu(uint8_t(2));
    uint64_t args[] = {0 /* source: vblank */, interrupt_callback_data_};
    function_dispatcher_->ExecuteInterrupt(thread->thread_state(), interrupt_callback_, args, 2);
  }

  static uint32_t ReadRegisterThunk(void*, GuestGpu* gpu, uint32_t addr) { return gpu->ReadRegister(addr); }
  static void WriteRegisterThunk(void*, GuestGpu* gpu, uint32_t addr, uint32_t value) {
    gpu->WriteRegister(addr, value);
  }

  uint32_t ReadRegister(uint32_t addr) const {
    const uint32_t r = (addr & 0xFFFF) / 4;
    switch (r) {
      case 0x0F00:  // RB_EDRAM_TIMING
        return 0x08100748;
      case 0x0F01:  // RB_BC_CONTROL
        return 0x0000200E;
      case 0x194C: {  // R500_D1MODE_V_COUNTER
        rex::system::X_VIDEO_MODE video_mode;
        rex::kernel::xboxkrnl::VdQueryVideoMode(&video_mode);
        return std::min(uint32_t(video_mode.display_height), uint32_t(0x0FFF));
      }
      case 0x1951:  // Interrupt status: vblank.
        return 1;
      case 0x1961: {  // AVIVO_D1MODE_VIEWPORT_SIZE
        rex::system::X_VIDEO_MODE video_mode;
        rex::kernel::xboxkrnl::VdQueryVideoMode(&video_mode);
        const uint32_t w = std::min(uint32_t(video_mode.display_width), uint32_t(0x0FFF));
        const uint32_t h = std::min(uint32_t(video_mode.display_height), uint32_t(0x0FFF));
        return (w << 16) | h;
      }
      default:
        return r < kRegisterCount ? registers_[r] : 0;
    }
  }

  void WriteRegister(uint32_t addr, uint32_t value) {
    const uint32_t r = (addr & 0xFFFF) / 4;
    if (r < kRegisterCount) {
      registers_[r] = value;  // kept for reading back, the ring's write pointer included
    }
  }

  rex::runtime::FunctionDispatcher* function_dispatcher_ = nullptr;
  uint32_t interrupt_callback_ = 0;
  uint32_t interrupt_callback_data_ = 0;
  std::unique_ptr<uint32_t[]> registers_;
  std::atomic<bool> vblank_running_{false};
  rex::system::object_ref<rex::system::XHostThread> vblank_thread_;
};

}  // namespace

std::unique_ptr<rex::system::IGraphicsSystem> CreateGuestGpu() { return std::make_unique<GuestGpu>(); }

}  // namespace nfscarbon
