/* The window system part of DXVK 3.1.1 (github.com/doitsujin/dxvk) for the PS4 and the PS5, a file that the PS4 port of the game added
 * (src/wsi/ps4/wsi_platform_ps4.cpp in patches/dxvk-ps4.patch of github.com/iHaiDeeZ/SSBU), CHANGED for the PS5: takes the 3840x2160 mode at
 * 120 Hz, or at 60 Hz where there is none, and says which one it is.
 * Copyright (c) 2017 Philip Rebohle
 * Copyright (c) 2019 Joshua Ashton
 * Copyright (c) 2019 Robin Kertels
 * Copyright (c) 2023 Jeffrey Ellison
 * zlib/libpng license: the text is in THIRD-PARTY-NOTICES.md. */
static unsigned selectedRefresh; extern "C" unsigned fsr_display_rate(){return selectedRefresh;}
#if defined(DXVK_WSI_PS4)

// Both consoles expose one full-screen window. PS5 uses VK_KHR_display.
// On PS4 the headless surface bridge presents through VideoOut.

#include "../wsi_platform.h"
#include "../wsi_monitor.h"
#include "../wsi_window.h"

#include "../../util/util_error.h"
#include "../../util/util_string.h"
#include "../../util/log/log.h"

#include <algorithm>
#include <cstring>

namespace dxvk::wsi {

  namespace {
    constexpr uint32_t kWidth  = 3840;
    constexpr uint32_t kHeight = 2160;
    HMONITOR const kMonitor = reinterpret_cast<HMONITOR>(uintptr_t(1));

#if defined(__PROSPERO__) && !defined(SSBU_PS5_OFFSCREEN)
    template<typename T, typename F, typename... Args>
    VkResult enumerate(std::vector<T>& values, F query, Args... args) {
      VkResult result;
      do {
        uint32_t count = 0;
        result = query(args..., &count, nullptr);
        if (result != VK_SUCCESS)
          return result;
        values.resize(count);
        if (!count)
          return VK_SUCCESS;
        result = query(args..., &count, values.data());
        if (result == VK_SUCCESS)
          values.resize(count);
      } while (result == VK_INCOMPLETE);
      return result;
    }

    VkResult createPs5Surface(PFN_vkGetInstanceProcAddr getProc, VkInstance instance, VkSurfaceKHR* surface) {
      *surface = VK_NULL_HANDLE;
#define LOAD_PROC(name) auto name = reinterpret_cast<PFN_##name>(getProc(instance, #name))
      LOAD_PROC(vkEnumeratePhysicalDevices);
      LOAD_PROC(vkGetPhysicalDeviceDisplayPropertiesKHR);
      LOAD_PROC(vkGetPhysicalDeviceDisplayPlanePropertiesKHR);
      LOAD_PROC(vkGetDisplayPlaneSupportedDisplaysKHR);
      LOAD_PROC(vkGetDisplayModePropertiesKHR);
      LOAD_PROC(vkGetDisplayPlaneCapabilitiesKHR);
      LOAD_PROC(vkCreateDisplayPlaneSurfaceKHR);
#undef LOAD_PROC
      if (!vkEnumeratePhysicalDevices || !vkGetPhysicalDeviceDisplayPropertiesKHR
       || !vkGetPhysicalDeviceDisplayPlanePropertiesKHR || !vkGetDisplayPlaneSupportedDisplaysKHR
       || !vkGetDisplayModePropertiesKHR || !vkGetDisplayPlaneCapabilitiesKHR || !vkCreateDisplayPlaneSurfaceKHR) {
        Logger::err("PS5 WSI: missing VK_KHR_display entry points");
        return VK_ERROR_EXTENSION_NOT_PRESENT;
      }

      std::vector<VkPhysicalDevice> devices;
      VkResult result = enumerate(devices, vkEnumeratePhysicalDevices, instance);
      if (result != VK_SUCCESS)
        return result;

      for (VkPhysicalDevice device : devices) {
        std::vector<VkDisplayPropertiesKHR> displays;
        result = enumerate(displays, vkGetPhysicalDeviceDisplayPropertiesKHR, device);
        if (result != VK_SUCCESS)
          return result;
        std::vector<VkDisplayPlanePropertiesKHR> planes;
        result = enumerate(planes, vkGetPhysicalDeviceDisplayPlanePropertiesKHR, device);
        if (result != VK_SUCCESS)
          return result;

        for (uint32_t plane = 0; plane < planes.size(); ++plane) {
          std::vector<VkDisplayKHR> supported;
          result = enumerate(supported, vkGetDisplayPlaneSupportedDisplaysKHR, device, plane);
          if (result != VK_SUCCESS)
            return result;
          for (const auto& display : displays) {
            if ((planes[plane].currentDisplay && planes[plane].currentDisplay != display.display)
             || !(display.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
             || std::find(supported.begin(), supported.end(), display.display) == supported.end())
              continue;

            std::vector<VkDisplayModePropertiesKHR> modes;
            result = enumerate(modes, vkGetDisplayModePropertiesKHR, device, display.display);
            if (result != VK_SUCCESS)
              return result;
            for (const auto& m : modes)
              Logger::info(str::format("[output-probe] plane=",plane," width=",m.parameters.visibleRegion.width,
                " height=",m.parameters.visibleRegion.height," millihertz=",m.parameters.refreshRate));
            // The DXGI monitor advertises 2160p60. Accept the fractional 59.94 Hz mode too.
            for (int high = 1; high >= 0; --high)
            for (const auto& mode : modes) {
              const auto& params = mode.parameters;
              if (params.visibleRegion.width != kWidth || params.visibleRegion.height != kHeight
               || (high ? (params.refreshRate < 119700 || params.refreshRate > 120100)
                        : (params.refreshRate < 59900 || params.refreshRate > 60100)))
                continue;
              VkDisplayPlaneCapabilitiesKHR caps;
              result = vkGetDisplayPlaneCapabilitiesKHR(device, mode.displayMode, plane, &caps);
              if (result != VK_SUCCESS)
                return result;
              if (!caps.supportedAlpha
               || caps.minSrcExtent.width > kWidth || caps.maxSrcExtent.width < kWidth
               || caps.minSrcExtent.height > kHeight || caps.maxSrcExtent.height < kHeight
               || caps.minDstExtent.width > kWidth || caps.maxDstExtent.width < kWidth
               || caps.minDstExtent.height > kHeight || caps.maxDstExtent.height < kHeight)
                continue;

              VkDisplaySurfaceCreateInfoKHR info = { VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR };
              info.displayMode = mode.displayMode;
              info.planeIndex = plane;
              info.planeStackIndex = planes[plane].currentStackIndex;
              info.transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
              info.globalAlpha = 1.0f;
              // Prefer opaque, the least significant defined alpha-mode bit.
              info.alphaMode = static_cast<VkDisplayPlaneAlphaFlagBitsKHR>(caps.supportedAlpha & -caps.supportedAlpha);
              info.imageExtent = params.visibleRegion;
              result = vkCreateDisplayPlaneSurfaceKHR(instance, &info, nullptr, surface);
              if (result == VK_SUCCESS)
                { selectedRefresh=params.refreshRate; Logger::info(str::format("[presentation] surface millihertz=", params.refreshRate)); }
              else if (high && result == VK_ERROR_INITIALIZATION_FAILED)
                continue;
              return result;
            }
          }
        }
      }
      Logger::err("PS5 WSI: no compatible 2160p60 display plane");
      return VK_ERROR_INITIALIZATION_FAILED;
    }
#endif

    void screenMode(WsiMode* pMode) {
      pMode->width        = kWidth;
      pMode->height       = kHeight;
      pMode->refreshRate  = WsiRational { 60, 1 };
      pMode->bitsPerPixel = 32;
      pMode->interlaced   = false;
    }
  }

  class Ps4WsiDriver : public WsiDriver {
  public:
    std::vector<const char *> getInstanceExtensions() override {
#if defined(SSBU_PS5_OFFSCREEN)
      return { VK_KHR_SURFACE_EXTENSION_NAME };
#elif defined(__PROSPERO__)
      return { VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_DISPLAY_EXTENSION_NAME };
#else
      return { VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_HEADLESS_SURFACE_EXTENSION_NAME };
#endif
    }

    HMONITOR getDefaultMonitor() override { return kMonitor; }

    HMONITOR enumMonitors(uint32_t index) override { return index == 0 ? kMonitor : nullptr; }

    HMONITOR enumMonitors(const LUID *adapterLUID[], uint32_t numLUIDs, uint32_t index) override {
      return enumMonitors(index);
    }

    bool getDisplayName(HMONITOR hMonitor, WCHAR (&Name)[32]) override {
      if (hMonitor != kMonitor)
        return false;
      static const WCHAR name[] = L"\\\\.\\DISPLAY1";
      std::memset(Name, 0, sizeof(Name));
      std::memcpy(Name, name, sizeof(name));
      return true;
    }

    bool getDesktopCoordinates(HMONITOR hMonitor, RECT* pRect) override {
      if (hMonitor != kMonitor)
        return false;
      pRect->left = 0;
      pRect->top = 0;
      pRect->right = LONG(kWidth);
      pRect->bottom = LONG(kHeight);
      return true;
    }

    bool getDisplayMode(HMONITOR hMonitor, uint32_t modeNumber, WsiMode* pMode) override {
      if (hMonitor != kMonitor || modeNumber != 0)
        return false;
      screenMode(pMode);
      return true;
    }

    bool getCurrentDisplayMode(HMONITOR hMonitor, WsiMode* pMode) override {
      return getDisplayMode(hMonitor, 0, pMode);
    }

    bool getDesktopDisplayMode(HMONITOR hMonitor, WsiMode* pMode) override {
      return getDisplayMode(hMonitor, 0, pMode);
    }

    WsiEdidData getMonitorEdid(HMONITOR hMonitor) override { return {}; }

    void getWindowSize(HWND hWindow, uint32_t* pWidth, uint32_t* pHeight) override {
      if (pWidth)
        *pWidth = kWidth;
      if (pHeight)
        *pHeight = kHeight;
    }

    void resizeWindow(HWND hWindow, DxvkWindowState* pState, uint32_t width, uint32_t height) override { }

    void saveWindowState(HWND hWindow, DxvkWindowState* pState, bool saveStyle) override { }

    void restoreWindowState(HWND hWindow, DxvkWindowState* pState, bool restoreCoordinates) override { }

    bool setWindowMode(HMONITOR hMonitor, HWND hWindow, DxvkWindowState* pState, const WsiMode& mode) override {
      return hMonitor == kMonitor;
    }

    bool enterFullscreenMode(HMONITOR hMonitor, HWND hWindow, DxvkWindowState* pState, bool modeSwitch) override {
      return hMonitor == kMonitor;
    }

    bool leaveFullscreenMode(HWND hWindow, DxvkWindowState* pState) override { return true; }

    bool restoreDisplayMode() override { return true; }

    HMONITOR getWindowMonitor(HWND hWindow) override { return kMonitor; }

    bool isWindow(HWND hWindow) override { return hWindow != nullptr; }

    bool isMinimized(HWND hWindow) override { return false; }

    bool isOccluded(HWND hWindow) override { return false; }

    void updateFullscreenWindow(HMONITOR hMonitor, HWND hWindow, bool forceTopmost) override { }

    VkResult createSurface(
            HWND                      hWindow,
            PFN_vkGetInstanceProcAddr pfnVkGetInstanceProcAddr,
            VkInstance                instance,
            VkSurfaceKHR*             pSurface) override {
#if defined(SSBU_PS5_OFFSCREEN)
      *pSurface = VK_NULL_HANDLE;
      return VK_ERROR_EXTENSION_NOT_PRESENT;
#elif defined(__PROSPERO__)
      return createPs5Surface(pfnVkGetInstanceProcAddr, instance, pSurface);
#else
      auto create = reinterpret_cast<PFN_vkCreateHeadlessSurfaceEXT>(
        pfnVkGetInstanceProcAddr(instance, "vkCreateHeadlessSurfaceEXT"));
      if (!create) {
        Logger::err("PS4 WSI: vkCreateHeadlessSurfaceEXT not found");
        return VK_ERROR_EXTENSION_NOT_PRESENT;
      }
      VkHeadlessSurfaceCreateInfoEXT info = { VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT };
      return create(instance, &info, nullptr, pSurface);
#endif
    }
  };

  static bool createPs4WsiDriver(WsiDriver **driver) {
    *driver = new Ps4WsiDriver();
    return true;
  }

  WsiBootstrap Ps4WSI = {
    "PS4",
    createPs4WsiDriver
  };

}

#endif
