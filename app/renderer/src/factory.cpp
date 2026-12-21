// Carbon native renderer: direct construction (see factory.h).

#include "factory.h"

#include "gpu_system.h"

namespace carbon::gpu {

std::unique_ptr<rex::system::IGraphicsSystem> CreateGpuSystem(bool guest_only) {
  return std::make_unique<GpuSystem>(guest_only);
}

}  // namespace carbon::gpu
