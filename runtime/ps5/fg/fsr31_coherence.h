/* Frame input consistency guard for frame interpolation (FSR 3.1 style).
 *
 * Standalone C99. No graphics API, no allocation, no globals. The caller
 * describes the colour, depth, motion and pre-HUD images plus the camera that
 * it intends to hand to frame interpolation for one real frame; the guard
 * decides whether those inputs describe one coherent frame.
 *
 *   FC_ACCEPT  inputs are coherent and continue the previous accepted frame:
 *              interpolation may run against history.
 *   FC_PRIME   inputs are coherent but history is broken (first frame, cut,
 *              frame gap, resize, recreated resource). Do not present an
 *              interpolated frame; at most prime history with reset=true.
 *   FC_REJECT  inputs are not coherent (stale, mismatched, invalid, pending,
 *              aliased). Render natively; history is dropped.
 *
 * Matrix convention: 4x4 float, row-major storage m[row*4+col], column-vector
 * form clip = P * view * v. Set FcCamera.row_vector for v * M style matrices
 * (HLSL row_major + mul(v, M)); the guard transposes internally.
 * Only perspective projections are accepted. Depth mappings [0,1], [-1,1]
 * and reversed [1,0] / [1,-1], right- or left-handed, are all recognised.
 */
#ifndef FSR31_COHERENCE_H
#define FSR31_COHERENCE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  FC_SLOT_COLOR = 0,  /* final colour, HUD included, display size */
  FC_SLOT_DEPTH,      /* scene depth, render size */
  FC_SLOT_MOTION,     /* scene motion vectors, render size */
  FC_SLOT_PREHUD,     /* colour before HUD composite, display size */
  FC_SLOT_COUNT,
  FC_SLOT_CAMERA = FC_SLOT_COUNT, /* camera / projection data */
  FC_SLOT_FRAME,                  /* frame-level: config, timing, output */
  FC_SLOT_TOTAL
} FcSlot;

enum { FC_MAX_EXCLUSIVE = 8 };

/* Rejection reasons. Lower bit = higher priority for FcResult.reason. */
enum {
  FC_REJ_CONFIG     = 1u << 0,  /* null/invalid config or frame fields */
  FC_REJ_MISSING    = 1u << 1,  /* no resource handle */
  FC_REJ_ALIAS      = 1u << 2,  /* roles share a resource or memory */
  FC_REJ_PENDING    = 1u << 3,  /* writes not yet ordered before consumer */
  FC_REJ_STALE      = 1u << 4,  /* content from an older frame / never written */
  FC_REJ_FUTURE     = 1u << 5,  /* content tagged with a newer frame */
  FC_REJ_SCENE      = 1u << 6,  /* scene identity differs from camera / unknown */
  FC_REJ_GENERATION = 1u << 7,  /* unknown (zero) resource generation */
  FC_REJ_DIMENSIONS = 1u << 8,  /* allocation / content / render size mismatch */
  FC_REJ_VIEWPORT   = 1u << 9,  /* viewport not origin-anchored or wrong size */
  FC_REJ_PROJECTION = 1u << 10, /* projection matrix or parameters invalid */
  FC_REJ_CAMERA     = 1u << 11, /* view matrix, jitter or motion scale invalid */
  FC_REJ_TIMING     = 1u << 12  /* frame time delta out of range */
};

/* History reset reasons (verdict FC_PRIME). */
enum {
  FC_RESET_UNPRIMED  = 1u << 0, /* no accepted previous frame */
  FC_RESET_FRAME_GAP = 1u << 1, /* frame != previous + 1 */
  FC_RESET_SCENE_CUT = 1u << 2, /* scene identity changed */
  FC_RESET_CAMERA_CUT= 1u << 3, /* camera jumped (translation/rotation/fov) */
  FC_RESET_RECREATED = 1u << 4, /* a resource generation changed */
  FC_RESET_RESIZED   = 1u << 5, /* display or render size changed */
  FC_RESET_CUT_HINT  = 1u << 6  /* producer signalled a cut */
};

typedef enum { FC_ACCEPT = 0, FC_PRIME, FC_REJECT } FcVerdict;

typedef struct { uint32_t x, y, w, h; } FcRect;

/* Resource identity. mem_size == 0 means "memory range unknown"; only the
 * handle is then used for alias detection. */
typedef struct {
  uint64_t handle;    /* opaque, 0 = absent */
  uint64_t mem_base;
  uint64_t mem_size;
} FcAlloc;

typedef struct {
  FcAlloc alloc;
  uint64_t generation;     /* bumps on (re)creation; 0 = unknown */
  uint64_t frame;          /* frame index the content was produced for */
  uint64_t scene;          /* scene/camera identity that produced it; 0 = unknown */
  uint32_t width, height;  /* allocation size */
  uint32_t content_w, content_h; /* written region */
  FcRect viewport;         /* rasteriser/compute viewport used to write it */
  uint32_t pending_writes; /* writes recorded but not yet visible to consumer */
  uint64_t last_write_seq; /* submission sequence of last write; 0 = never */
} FcImage;

typedef struct {
  uint64_t frame;
  uint64_t scene;          /* identity of the logical camera/scene; stable
                              across frames unless the content cuts */
  float view[16];
  float proj[16];
  int row_vector;          /* matrices are in v * M form */
  float near_z, far_z;     /* positive finite distances, far > near */
  float fov_y;             /* vertical field of view, radians */
  float jitter_x, jitter_y;/* sub-pixel jitter, render pixels */
  float mv_scale_x, mv_scale_y;
  uint32_t render_w, render_h;
  FcRect viewport;
  int cut_hint;            /* producer-signalled cut this frame */
} FcCamera;

typedef struct {
  uint64_t frame;          /* real frame being evaluated */
  uint64_t consume_seq;    /* submission sequence at which inputs are consumed */
  float frame_time_ms;
  FcImage image[FC_SLOT_COUNT];
  FcCamera camera;
  FcAlloc output;          /* interpolation target; handle 0 = not checked */
  FcAlloc exclusive[FC_MAX_EXCLUSIVE]; /* history/scratch owned by consumer */
  uint32_t exclusive_count;
} FcFrame;

typedef struct {
  uint32_t display_w, display_h; /* 0 = derive from colour content size */
  uint32_t render_w, render_h;   /* 0 = derive from camera render size */
  float max_translation;  /* world units per frame; <= 0 disables */
  float max_rotation;     /* radians per frame; <= 0 disables */
  float max_fov_delta;    /* radians per frame; <= 0 disables */
  float max_jitter_px;    /* |jitter| bound per axis */
  float min_frame_ms, max_frame_ms; /* exclusive bounds */
  float proj_tolerance;   /* relative/absolute tolerance for projection */
} FcConfig;

typedef struct {
  int primed;
  uint64_t frame, scene;
  uint64_t generation[FC_SLOT_COUNT];
  uint32_t display_w, display_h, render_w, render_h;
  double pos[3];
  double rot[9];
  double fov_y;
} FcHistory;

typedef struct {
  FcVerdict verdict;
  uint32_t reject;                   /* union of FC_REJ_* */
  uint32_t reset;                    /* union of FC_RESET_* */
  uint32_t slot_reject[FC_SLOT_TOTAL];
  int hud_separated;                 /* pre-HUD is a distinct resource */
  int slot;                          /* slot of primary reason, -1 if none */
  const char* reason;                /* primary reason, never NULL */
} FcResult;

void fc_config_default(FcConfig* cfg);
void fc_history_reset(FcHistory* h);

/* Evaluate one frame. cfg may be NULL (defaults). h is updated: cleared on
 * FC_REJECT, replaced by this frame on FC_ACCEPT / FC_PRIME. */
FcVerdict fc_check(const FcConfig* cfg, FcHistory* h, const FcFrame* f,
                   FcResult* r);

/* Projection validation used by fc_check; exposed for tests and tools.
 * Returns 1 if valid, else 0 with *why (optional) set. */
int fc_check_projection(const FcCamera* c, float tolerance, const char** why);

const char* fc_reject_name(uint32_t bit);
const char* fc_reset_name(uint32_t bit);
const char* fc_slot_name(int slot);

#ifdef __cplusplus
}
#endif

#endif
