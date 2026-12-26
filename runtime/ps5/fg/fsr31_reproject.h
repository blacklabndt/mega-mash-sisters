/* fsr31_reproject.h - camera-only motion vectors for AMD FSR 3.1 frame interpolation.
 *
 * Reconstructs per-pixel motion from the depth buffer and two view-projection matrices
 * (current and previous frame). Self-contained C99, no renderer or game dependencies.
 * shaders/reduce.hlsl is the GPU twin of fsr31r_pixel(); keep the two in step.
 *
 * Conventions (every one is explicit, none is inferred):
 *
 *   Matrix   math M maps world p = (x, y, z, 1) to clip = M * p (column vectors).
 *            FSR31R_ROWS: m[4*i + j] = M[i][j]  (each stored vec4 is a row of M)
 *            FSR31R_COLS: m[4*i + j] = M[j][i]  (each stored vec4 is a column of M; also HLSL
 *                         column_major, GLSL default, and a row-vector "v * M" matrix stored row-major)
 *
 *   Viewport viewport == render target, width x height, origin (0, 0). Pixel (x, y) is sampled at its
 *            centre (x + 0.5, y + 0.5). Memory x runs right, memory y runs down.
 *            FSR31R_Y_TOP:    memory row 0 is NDC y = +1 (D3D, Vulkan with flipped viewport)
 *            FSR31R_Y_BOTTOM: memory row 0 is NDC y = -1 (GL lower-left origin)
 *
 *   Depth    d is the stored depth-buffer value in [0, 1].
 *            FSR31R_Z_ZERO_ONE:      NDC z = d          (D3D / Vulkan clip space)
 *            FSR31R_Z_MINUS_ONE_ONE: NDC z = 2 * d - 1  (GL clip space, glDepthRange(0, 1))
 *            reversed only says which end is near (1 = near when reversed). It is used for the
 *            foreground depth cutoff; the matrices already carry the reversal for reconstruction.
 *
 *   Jitter   pixels, the offset the projection added to rendered content in memory space
 *            (+x right, +y down). Removed from the output, as FSR requires.
 *
 *   Output   motion = previous position - current position, render pixels, memory space
 *            (+x right, +y down). R16G16_FLOAT surface, motionVectorScale = {1, 1};
 *            content moving 16 px right writes x = -16.
 *            Only the x sign was measured on hardware; y follows texture space.
 */
#ifndef FSR31_REPROJECT_H
#define FSR31_REPROJECT_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum { FSR31R_ROWS = 0, FSR31R_COLS = 1 } Fsr31rLayout;
typedef enum { FSR31R_Y_TOP = 0, FSR31R_Y_BOTTOM = 1 } Fsr31rYOrigin;
typedef enum { FSR31R_Z_ZERO_ONE = 0, FSR31R_Z_MINUS_ONE_ONE = 1 } Fsr31rNdcZ;

typedef struct Fsr31rFrame {
    float cur_view_proj[16];   /* world -> clip, this frame, as rendered (jitter included) */
    float prev_view_proj[16];  /* world -> clip, previous frame, as rendered */
    Fsr31rLayout layout;       /* storage of both matrices */
    Fsr31rYOrigin y_origin;
    Fsr31rNdcZ ndc_z;
    int reversed_z;            /* 1: d = 1 is near */
    uint32_t width, height;    /* render pixels */
    float cur_jitter_px[2];
    float prev_jitter_px[2];
    int reset;                 /* camera cut, scene load, menu transition */
    int have_history;          /* prev_view_proj is the frame immediately before this one */
    int fg_mask;               /* reject pixels whose mask value is non-zero (e.g. fighter stencil) */
    int fg_depth;              /* reject pixels nearer than fg_depth_value */
    float fg_depth_value;      /* stored depth units, same space as d */
    float max_motion_px;       /* |motion| above this is invalid; 0 selects max(width, height) */
} Fsr31rFrame;

/* Constant block, byte-for-byte the cbuffer in fsr31_reproject.hlsl (128 bytes). */
typedef struct Fsr31rConstants {
    float reproject[16];  /* R = prev * inverse(cur) on NDC, reproject[4*i + j] = R[i][j] (float4 rows) */
    float viewport[4];    /* width, height, 1 / width, 1 / height */
    float ndc[4];         /* z_scale, z_bias, y_sign, max_motion_px */
    float misc[4];        /* jitter delta x, jitter delta y (prev - cur), fg_depth_value, 0 */
    uint32_t flags[4];    /* FSR31R_CB_* in [0], rest 0 */
} Fsr31rConstants;

typedef char fsr31r_constants_are_128_bytes[sizeof(Fsr31rConstants) == 128 ? 1 : -1];

#define FSR31R_CB_RESET    1u  /* write zero motion and FSR31R_PX_RESET everywhere */
#define FSR31R_CB_REVERSED 2u
#define FSR31R_CB_FG_DEPTH 4u
#define FSR31R_CB_FG_MASK  8u

/* Smallest accepted previous-clip w / current-clip w. Below it the point is at or behind the
 * previous camera and has no previous screen position. */
#define FSR31R_MIN_W 1e-6f

typedef enum {
    FSR31R_FRAME_OK = 0,
    FSR31R_FRAME_RESET = 1,    /* reset requested or no history: zero motion, pass reset = true to FSR */
    FSR31R_FRAME_INVALID = 2   /* bad size, enum, non-finite or singular input: same handling as RESET */
} Fsr31rFrameStatus;

/* Per-pixel status, also written by the shader (R8_UINT). Motion is zero unless VALID. */
enum {
    FSR31R_PX_VALID = 0,
    FSR31R_PX_FOREGROUND = 1,  /* camera motion is wrong for independently moving objects */
    FSR31R_PX_INVALID = 2,     /* bad depth, behind previous camera, non-finite or over max motion */
    FSR31R_PX_RESET = 3
};

/* Builds the constant block. Always fills *out; anything but OK leaves FSR31R_CB_RESET set. */
Fsr31rFrameStatus fsr31r_setup(const Fsr31rFrame* frame, Fsr31rConstants* out);

/* Reference for one pixel. depth is the stored value, mask is ignored unless FSR31R_CB_FG_MASK. */
uint32_t fsr31r_pixel(const Fsr31rConstants* c, uint32_t x, uint32_t y, float depth, uint32_t mask,
                      float motion[2]);

/* Whole image: depth and mask are width * height row-major (mask may be NULL), motion is
 * 2 * width * height interleaved x, y, status is width * height. */
void fsr31r_image(const Fsr31rConstants* c, const float* depth, const uint8_t* mask, float* motion,
                  uint8_t* status);

#ifdef __cplusplus
}
#endif

#endif
