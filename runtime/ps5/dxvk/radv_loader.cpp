// SPDX-License-Identifier: GPL-3.0-or-later
// Gives DXVK the Vulkan driver that is linked into the program (the hook is in the DXVK patch of tools/rebuild5/patches).
#include <vulkan/vulkan.h>

// DXVK's static-loader hook is named by the upstream SSBU patch.
// The PS5 version dispatches directly to its PS5 RADV archive.
extern "C" VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vk_icdGetInstanceProcAddr(VkInstance instance, const char* name);

extern "C" PFN_vkGetInstanceProcAddr dxvk_ps4_vk_get_instance_proc_addr() {
    return vk_icdGetInstanceProcAddr;
}
