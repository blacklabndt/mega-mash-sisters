/* Guarded offscreen AMD FSR 3.1 frame interpolation over DXVK (D3D11 on Vulkan).
 *
 * Takes pre-created ID3D11Texture2D inputs, records the unmodified
 * recordAmdFrame() (../amd-frame.hpp) into a private Vulkan command buffer and
 * submits it on DXVK's queue under the DXVK submission lock. Never presents.
 *
 *   scene   colour before HUD,  3840x2160, R8G8B8A8_UNORM or _TYPELESS
 *   color   final colour + HUD, 3840x2160, R8G8B8A8_UNORM or _TYPELESS
 *   motion  R16G16_FLOAT, 1920x1080, render-pixel vectors (FFX divides the
 *           scale by the render size, so pixel vectors usually take +-1)
 *   depth   R32_FLOAT, 1920x1080
 *   output  R8G8B8A8_UNORM/_TYPELESS with D3D11_BIND_UNORDERED_ACCESS, 3840x2160
 *
 * Threading: every call must come from the thread that owns the D3D11
 * immediate context (the bridge flushes it and records layout transitions on
 * it). One bridge per process.
 *
 * Ordering: after FSR31B_RECORDED the output is written by GPU work that is
 * queued ahead of any later D3D11 command, so the caller may copy/present the
 * output with ordinary D3D11 calls. No CPU wait is needed for that. */
#ifndef FSR31_BRIDGE_H
#define FSR31_BRIDGE_H

#include <stdint.h>
#include <vulkan/vulkan.h>
#include "fg-control.h"
#include "fsr31_coherence.h"

#ifdef __cplusplus
extern "C" {
#endif

struct ID3D11Device;
struct ID3D11Texture2D;
typedef struct Fsr31Bridge Fsr31Bridge;

typedef enum {
  FSR31B_DISABLED = -2, /* repeated AMD failures; destroy the bridge */
  FSR31B_ERROR    = -1, /* bad arguments or API failure; nothing submitted */
  FSR31B_NATIVE   = 0,  /* nothing submitted; show the real frame only */
  FSR31B_PRIMING  = 1,  /* submitted with reset; output is not presentable */
  FSR31B_RECORDED = 2   /* submitted; output holds the interpolated frame */
} Fsr31bStatus;

typedef enum {
  FSR31B_TRANSFER_SRGB = 0,
  FSR31B_TRANSFER_PQ,
  FSR31B_TRANSFER_SCRGB
} Fsr31bTransfer;

typedef struct {
  struct ID3D11Device* device;              /* DXVK device */
  PFN_vkGetInstanceProcAddr get_instance_proc_addr; /* DXVK's Vulkan loader */
  uint32_t gpu_timeout_ms;                  /* per-frame wait for previous
                                               submission; 0 = 50 ms */
} Fsr31bCreateInfo;

typedef struct {
  struct ID3D11Texture2D *scene, *color, *motion, *depth, *output;
  /* Describes exactly these textures: image[FC_SLOT_COLOR].alloc.handle ==
   * (uintptr_t)color, PREHUD == scene, DEPTH == depth, MOTION == motion,
   * output.handle == (uintptr_t)output. The bridge rewrites those handles to
   * VkImage handles before the recorder audits them. exclusive[] entries are
   * passed through unchanged (use Vulkan handles or memory ranges) and at
   * most FC_MAX_EXCLUSIVE-5 may be used. Prepare parameters (frame id, frame
   * time, near/far/fov, jitter, motion scale) are taken from this record. */
  const FcFrame* evidence;
  FgInputs gates;          /* amd_ready is ANDed with bridge readiness */
  float view_to_meters;    /* <= 0 means 1 */
  Fsr31bTransfer transfer;
  float min_nits, max_nits;/* SRGB: 0 and 100 are typical */
  const float* camera;     /* optional: position, up, right, forward (12 floats) */
  uint32_t prepare_flags;  /* FfxFrameInterpolationDispatchFlags, normally 0 */
} Fsr31bFrame;

/* NULL on failure; *why (optional) receives a static reason. */
Fsr31Bridge* fsr31b_create(const Fsr31bCreateInfo* info, const char** why);

/* control is the caller's FgState (for example &fg_state). On any status
 * other than PRIMING/RECORDED control->active is 0 and control->reason says
 * why. control->active is never set here; the presenter owns it. */
Fsr31bStatus fsr31b_dispatch(Fsr31Bridge* b, FgState* control,
                             const Fsr31bFrame* frame);

/* Drop interpolation history (resize, scene load, toggle). */
void fsr31b_reset_history(Fsr31Bridge* b);

/* Wait for the last submission. 1 = idle, 0 = timeout, -1 = device error. */
int fsr31b_wait(Fsr31Bridge* b, uint64_t timeout_ns);

/* Last bridge-level failure, never NULL. */
const char* fsr31b_last_error(const Fsr31Bridge* b);

/* Waits for GPU completion, then releases everything. If the GPU never
 * finishes, Vulkan objects and texture references are leaked deliberately
 * rather than freed while in use. Call before releasing the D3D11 device. */
void fsr31b_destroy(Fsr31Bridge* b);

#ifdef __cplusplus
}
#endif

#endif
