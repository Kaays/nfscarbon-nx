/*
 * nfscarbon-nx: the Switch build has no Vulkan driver (the deko3d renderer draws). Adapted from nfsmw-nx's file of the
 * same name (StevensND).
 *
 *   vk_icdNegotiateLoaderICDInterfaceVersion,   plume's Vulkan half (app/thirdparty/plume/plume_vulkan.cpp), which the
 *   vk_icdGetInstanceProcAddr                   renderer's sources still name and never start on the Switch: "no
 *                                               driver", and every lookup NULL. Every other Vulkan call goes through
 *                                               those lookups.
 *   posix_memalign                              FFmpeg's av_malloc uses it. devkitA64's newlib has memalign but not
 *                                               this; Mesa's library brought it while it was linked.
 */
#include <errno.h>
#include <malloc.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

typedef void (*VkVoidFunction)(void);

static void ReportOnce(void) {
  static int reported;
  if (!reported) {
    reported = 1;
    fprintf(stderr, "[vulkan] this build has no Vulkan driver (deko3d only)\n");
  }
}

int32_t vk_icdNegotiateLoaderICDInterfaceVersion(uint32_t* supported_version) {
  (void)supported_version;
  ReportOnce();
  return -9; /* VK_ERROR_INCOMPATIBLE_DRIVER */
}

VkVoidFunction vk_icdGetInstanceProcAddr(void* instance, const char* name) {
  (void)instance;
  (void)name;
  ReportOnce();
  return NULL;
}

int posix_memalign(void** result, size_t alignment, size_t size) {
  if (alignment == 0 || (alignment & (alignment - 1)) != 0 || alignment % sizeof(void*) != 0) {
    return EINVAL;
  }
  void* p = memalign(alignment, size);
  if (!p && size != 0) {
    return ENOMEM;
  }
  *result = p;
  return 0;
}
