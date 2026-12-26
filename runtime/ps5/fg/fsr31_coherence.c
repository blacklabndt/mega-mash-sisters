/* Frame input consistency guard. See fsr31_coherence.h. */
#include "fsr31_coherence.h"

#include <float.h>
#include <math.h>
#include <string.h>

#define FC_PI 3.14159265358979323846

static const char* const k_reject_names[] = {
  "Invalid configuration", "Missing input", "Aliased resources",
  "Pending writes", "Stale input", "Future input", "Scene mismatch",
  "Unknown generation", "Size mismatch", "Viewport mismatch",
  "Invalid projection", "Invalid camera", "Invalid frame time"
};

static const char* const k_reset_names[] = {
  "Priming history", "Frame gap", "Scene cut", "Camera cut",
  "Resource recreated", "Resized", "Cut signalled"
};

static const char* const k_slot_names[] = {
  "color", "depth", "motion", "prehud", "camera", "frame"
};

static const char* bit_name(uint32_t bit, const char* const* names,
                            unsigned count) {
  unsigned i;
  for (i = 0; i < count; ++i)
    if (bit == (1u << i)) return names[i];
  return "Unknown";
}

const char* fc_reject_name(uint32_t bit) {
  return bit_name(bit, k_reject_names,
                  sizeof k_reject_names / sizeof k_reject_names[0]);
}

const char* fc_reset_name(uint32_t bit) {
  return bit_name(bit, k_reset_names,
                  sizeof k_reset_names / sizeof k_reset_names[0]);
}

const char* fc_slot_name(int slot) {
  if (slot < 0 || slot >= FC_SLOT_TOTAL) return "none";
  return k_slot_names[slot];
}

void fc_config_default(FcConfig* cfg) {
  if (!cfg) return;
  memset(cfg, 0, sizeof *cfg);
  cfg->max_translation = 0.0f;   /* scene-scale dependent: caller opts in */
  cfg->max_rotation = 0.35f;     /* ~20 degrees in one frame */
  cfg->max_fov_delta = 0.1f;
  cfg->max_jitter_px = 1.0f;
  cfg->min_frame_ms = 0.0f;
  cfg->max_frame_ms = 25.0f;     /* matches amd-frame.hpp frameTimeDelta gate */
  cfg->proj_tolerance = 0.01f;
}

void fc_history_reset(FcHistory* h) {
  if (h) memset(h, 0, sizeof *h);
}

/* ---- matrix helpers -------------------------------------------------- */

static int load_matrix(const float* s, int row_vector, double m[16]) {
  int r, c;
  for (r = 0; r < 4; ++r)
    for (c = 0; c < 4; ++c) {
      double v = row_vector ? s[c * 4 + r] : s[r * 4 + c];
      if (!isfinite(v)) return 0;
      m[r * 4 + c] = v;
    }
  return 1;
}

static int near_abs(double a, double b, double tol) {
  return fabs(a - b) <= tol;
}

static int near_rel(double a, double b, double tol) {
  return fabs(a - b) <= tol * fabs(b);
}

/* Camera world position and row-normalised rotation from a view matrix. */
static int view_pose(const double m[16], double pos[3], double rot[9]) {
  const double a = m[0], b = m[1], c = m[2];
  const double d = m[4], e = m[5], f = m[6];
  const double g = m[8], h = m[9], i = m[10];
  double inv[9], det;
  int r;
  if (!near_abs(m[12], 0, 1e-4) || !near_abs(m[13], 0, 1e-4) ||
      !near_abs(m[14], 0, 1e-4) || !near_abs(m[15], 1, 1e-4))
    return 0;
  det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
  if (!(fabs(det) > 1e-8) || !isfinite(det)) return 0;
  inv[0] = (e * i - f * h) / det; inv[1] = (c * h - b * i) / det;
  inv[2] = (b * f - c * e) / det; inv[3] = (f * g - d * i) / det;
  inv[4] = (a * i - c * g) / det; inv[5] = (c * d - a * f) / det;
  inv[6] = (d * h - e * g) / det; inv[7] = (b * g - a * h) / det;
  inv[8] = (a * e - b * d) / det;
  for (r = 0; r < 3; ++r)
    pos[r] = -(inv[r * 3 + 0] * m[3] + inv[r * 3 + 1] * m[7] +
               inv[r * 3 + 2] * m[11]);
  for (r = 0; r < 3; ++r) {
    const double* row = &m[r * 4];
    double n = sqrt(row[0] * row[0] + row[1] * row[1] + row[2] * row[2]);
    if (!(n > 1e-12)) return 0;
    rot[r * 3 + 0] = row[0] / n;
    rot[r * 3 + 1] = row[1] / n;
    rot[r * 3 + 2] = row[2] / n;
  }
  return 1;
}

/* Angle of the relative rotation cur * prev^T, via atan2 for stability. */
static double rotation_angle(const double cur[9], const double prev[9]) {
  double q[9], vx, vy, vz, tr;
  int i, j, k;
  for (i = 0; i < 3; ++i)
    for (j = 0; j < 3; ++j) {
      double s = 0;
      for (k = 0; k < 3; ++k) s += cur[i * 3 + k] * prev[j * 3 + k];
      q[i * 3 + j] = s;
    }
  vx = q[7] - q[5];
  vy = q[2] - q[6];
  vz = q[3] - q[1];
  tr = q[0] + q[4] + q[8];
  return atan2(sqrt(vx * vx + vy * vy + vz * vz), tr - 1.0);
}

/* ---- projection ------------------------------------------------------ */

int fc_check_projection(const FcCamera* c, float tolerance, const char** why) {
  double m[16], tol = tolerance, s, ys, aspect, dn, dfar;
  const char* dummy;
  if (!why) why = &dummy;
  *why = 0;
  if (!c) { *why = "no camera"; return 0; }
  if (!(tol > 0 && tol < 0.5)) { *why = "bad tolerance"; return 0; }
  if (!load_matrix(c->proj, c->row_vector, m)) {
    *why = "non-finite matrix"; return 0;
  }
  if (!(isfinite(c->near_z) && isfinite(c->far_z) && c->near_z > 0 &&
        c->far_z > c->near_z)) {
    *why = "bad near/far"; return 0;
  }
  if (!(c->fov_y > 0 && c->fov_y < FC_PI)) { *why = "bad fov"; return 0; }
  if (!c->render_w || !c->render_h) { *why = "no render size"; return 0; }

  /* Perspective w row: (0, 0, +-1, 0). */
  s = m[14];
  if (!near_abs(fabs(s), 1.0, tol) || !near_abs(m[12], 0, tol) ||
      !near_abs(m[13], 0, tol) || !near_abs(m[15], 0, tol)) {
    *why = "not a perspective projection"; return 0;
  }
  /* No shear between x and y, no translation in x/y. */
  if (!near_abs(m[1], 0, tol) || !near_abs(m[4], 0, tol) ||
      !near_abs(m[3], 0, tol) || !near_abs(m[7], 0, tol)) {
    *why = "sheared projection"; return 0;
  }
  ys = 1.0 / tan(0.5 * (double)c->fov_y);
  if (!near_rel(fabs(m[5]), ys, tol)) {
    *why = "matrix fov disagrees with fov_y"; return 0;
  }
  aspect = (double)c->render_w / (double)c->render_h;
  if (!near_rel(fabs(m[0]) * aspect, fabs(m[5]), tol)) {
    *why = "matrix aspect disagrees with render size"; return 0;
  }
  /* Depth: a view-space point at distance d along the view axis has
   * z_v = sign(s) * d and clip w = |s| * d, so ndc(d) = a + b / d.
   * The residual at an endpoint is compared against tol * |b| / d, which is
   * roughly a relative tolerance on the recovered distance, plus float slack
   * because standard-Z matrices barely encode far. */
  {
    static const double pairs[4][2] = {{0, 1}, {-1, 1}, {1, 0}, {1, -1}};
    const double sg = s < 0 ? -1.0 : 1.0;
    const double n = c->near_z, fz = c->far_z;
    const double a = m[10] * sg / fabs(s), b = m[11] / fabs(s);
    int k, ok = 0;
    if (!(fabs(b) > 0)) { *why = "degenerate depth mapping"; return 0; }
    for (k = 0; k < 4 && !ok; ++k) {
      const double slack_n = 4.0 * FLT_EPSILON * (fabs(a) + fabs(pairs[k][0]) + 1);
      const double slack_f = 4.0 * FLT_EPSILON * (fabs(a) + fabs(pairs[k][1]) + 1);
      dn = fabs(a + b / n - pairs[k][0]);
      dfar = fabs(a + b / fz - pairs[k][1]);
      ok = dn <= tol * fabs(b) / n + slack_n &&
           dfar <= tol * fabs(b) / fz + slack_f;
    }
    if (!ok) { *why = "depth range disagrees with near/far"; return 0; }
  }
  return 1;
}

/* ---- frame checks ---------------------------------------------------- */

static void flag(FcResult* r, int slot, uint32_t bit) {
  r->reject |= bit;
  r->slot_reject[slot] |= bit;
}

static int rect_is(FcRect v, uint32_t w, uint32_t h) {
  return v.x == 0 && v.y == 0 && v.w == w && v.h == h;
}

static void check_image(const FcFrame* f, int slot, uint32_t ew, uint32_t eh,
                        FcResult* r) {
  const FcImage* im = &f->image[slot];
  if (!im->alloc.handle) { flag(r, slot, FC_REJ_MISSING); return; }
  if (!im->generation) flag(r, slot, FC_REJ_GENERATION);
  if (im->frame < f->frame) flag(r, slot, FC_REJ_STALE);
  else if (im->frame > f->frame) flag(r, slot, FC_REJ_FUTURE);
  if (!im->last_write_seq) flag(r, slot, FC_REJ_STALE);
  if (im->pending_writes || im->last_write_seq > f->consume_seq)
    flag(r, slot, FC_REJ_PENDING);
  if (!im->scene || im->scene != f->camera.scene)
    flag(r, slot, FC_REJ_SCENE);
  if (ew && eh) {
    if (im->content_w != ew || im->content_h != eh ||
        im->width < im->content_w || im->height < im->content_h)
      flag(r, slot, FC_REJ_DIMENSIONS);
    if (!rect_is(im->viewport, ew, eh))
      flag(r, slot, FC_REJ_VIEWPORT);
  }
}

static int ranges_overlap(const FcAlloc* a, const FcAlloc* b) {
  if (!a->mem_size || !b->mem_size) return 0;
  return a->mem_base <= b->mem_base ? b->mem_base - a->mem_base < a->mem_size
                                    : a->mem_base - b->mem_base < b->mem_size;
}

typedef struct { const FcAlloc* a; int slot; uint64_t gen; } AliasEntry;

static void check_alias(const FcFrame* f, FcResult* r) {
  AliasEntry e[FC_SLOT_COUNT + 1 + FC_MAX_EXCLUSIVE];
  unsigned n = 0, i, j;
  for (i = 0; i < (unsigned)FC_SLOT_COUNT; ++i)
    if (f->image[i].alloc.handle) {
      e[n].a = &f->image[i].alloc; e[n].slot = (int)i;
      e[n].gen = f->image[i].generation; ++n;
    }
  if (f->output.handle) {
    e[n].a = &f->output; e[n].slot = FC_SLOT_FRAME; e[n].gen = 0; ++n;
  }
  for (i = 0; i < f->exclusive_count; ++i)
    if (f->exclusive[i].handle) {
      e[n].a = &f->exclusive[i]; e[n].slot = FC_SLOT_FRAME; e[n].gen = 0; ++n;
    }
  for (i = 0; i < n; ++i)
    for (j = i + 1; j < n; ++j) {
      int bad;
      if (e[i].a->handle == e[j].a->handle) {
        /* Colour doubling as pre-HUD is legal: it only means no HUD split. */
        const int hudless_pair =
            (e[i].slot == FC_SLOT_COLOR && e[j].slot == FC_SLOT_PREHUD) ||
            (e[i].slot == FC_SLOT_PREHUD && e[j].slot == FC_SLOT_COLOR);
        bad = !hudless_pair || e[i].gen != e[j].gen ||
              e[i].a->mem_base != e[j].a->mem_base ||
              e[i].a->mem_size != e[j].a->mem_size;
      } else {
        bad = ranges_overlap(e[i].a, e[j].a);
      }
      if (bad) {
        flag(r, e[i].slot, FC_REJ_ALIAS);
        flag(r, e[j].slot, FC_REJ_ALIAS);
      }
    }
}

static int config_valid(const FcConfig* c) {
  return isfinite(c->proj_tolerance) && c->proj_tolerance > 0 &&
         c->proj_tolerance < 0.5f && isfinite(c->max_jitter_px) &&
         c->max_jitter_px > 0 && isfinite(c->min_frame_ms) &&
         isfinite(c->max_frame_ms) && c->min_frame_ms >= 0 &&
         c->max_frame_ms > c->min_frame_ms &&
         !isnan(c->max_translation) && !isnan(c->max_rotation) &&
         !isnan(c->max_fov_delta);
}

static void check_camera(const FcConfig* cfg, const FcFrame* f, uint32_t rw,
                         uint32_t rh, double pos[3], double rot[9],
                         FcResult* r) {
  const FcCamera* c = &f->camera;
  double view[16];
  if (c->frame < f->frame) flag(r, FC_SLOT_CAMERA, FC_REJ_STALE);
  else if (c->frame > f->frame) flag(r, FC_SLOT_CAMERA, FC_REJ_FUTURE);
  if (!c->scene) flag(r, FC_SLOT_CAMERA, FC_REJ_SCENE);
  if (!rw || !rh || c->render_w != rw || c->render_h != rh)
    flag(r, FC_SLOT_CAMERA, FC_REJ_DIMENSIONS);
  if (!rect_is(c->viewport, rw, rh)) flag(r, FC_SLOT_CAMERA, FC_REJ_VIEWPORT);
  if (!fc_check_projection(c, cfg->proj_tolerance, 0))
    flag(r, FC_SLOT_CAMERA, FC_REJ_PROJECTION);
  if (!load_matrix(c->view, c->row_vector, view) || !view_pose(view, pos, rot))
    flag(r, FC_SLOT_CAMERA, FC_REJ_CAMERA);
  if (!(fabs(c->jitter_x) <= cfg->max_jitter_px) ||
      !(fabs(c->jitter_y) <= cfg->max_jitter_px))
    flag(r, FC_SLOT_CAMERA, FC_REJ_CAMERA);
  if (!isfinite(c->mv_scale_x) || !isfinite(c->mv_scale_y) ||
      c->mv_scale_x == 0 || c->mv_scale_y == 0)
    flag(r, FC_SLOT_CAMERA, FC_REJ_CAMERA);
}

static void finish_reason(FcResult* r) {
  uint32_t mask = r->reject ? r->reject : r->reset, bit;
  int s;
  r->slot = -1;
  if (!mask) { r->reason = "Coherent"; return; }
  bit = mask & (~mask + 1u);
  r->reason = r->reject ? fc_reject_name(bit) : fc_reset_name(bit);
  if (r->reject)
    for (s = 0; s < FC_SLOT_TOTAL; ++s)
      if (r->slot_reject[s] & bit) { r->slot = s; break; }
}

FcVerdict fc_check(const FcConfig* cfg_in, FcHistory* h, const FcFrame* f,
                   FcResult* r) {
  FcConfig cfg;
  uint32_t dw, dh, rw, rh;
  double pos[3] = {0, 0, 0}, rot[9] = {0};
  int i;
  if (!r) return FC_REJECT;
  memset(r, 0, sizeof *r);
  if (cfg_in) cfg = *cfg_in; else fc_config_default(&cfg);
  if (!h || !f || !config_valid(&cfg) || !f->consume_seq ||
      f->exclusive_count > FC_MAX_EXCLUSIVE) {
    flag(r, FC_SLOT_FRAME, FC_REJ_CONFIG);
    r->verdict = FC_REJECT;
    fc_history_reset(h);
    finish_reason(r);
    return r->verdict;
  }

  dw = cfg.display_w ? cfg.display_w : f->image[FC_SLOT_COLOR].content_w;
  dh = cfg.display_h ? cfg.display_h : f->image[FC_SLOT_COLOR].content_h;
  rw = cfg.render_w ? cfg.render_w : f->camera.render_w;
  rh = cfg.render_h ? cfg.render_h : f->camera.render_h;
  if ((!dw || !dh) && f->image[FC_SLOT_COLOR].alloc.handle)
    flag(r, FC_SLOT_COLOR, FC_REJ_DIMENSIONS);
  if (rw > dw || rh > dh) flag(r, FC_SLOT_CAMERA, FC_REJ_DIMENSIONS);

  check_image(f, FC_SLOT_COLOR, dw, dh, r);
  check_image(f, FC_SLOT_PREHUD, dw, dh, r);
  check_image(f, FC_SLOT_DEPTH, rw, rh, r);
  check_image(f, FC_SLOT_MOTION, rw, rh, r);
  check_camera(&cfg, f, rw, rh, pos, rot, r);
  check_alias(f, r);
  if (!(f->frame_time_ms > cfg.min_frame_ms &&
        f->frame_time_ms < cfg.max_frame_ms))
    flag(r, FC_SLOT_FRAME, FC_REJ_TIMING);

  r->hud_separated =
      f->image[FC_SLOT_PREHUD].alloc.handle &&
      f->image[FC_SLOT_PREHUD].alloc.handle !=
          f->image[FC_SLOT_COLOR].alloc.handle &&
      !r->slot_reject[FC_SLOT_PREHUD] && !r->slot_reject[FC_SLOT_COLOR];

  if (r->reject) {
    r->verdict = FC_REJECT;
    fc_history_reset(h);
    finish_reason(r);
    return r->verdict;
  }

  if (!h->primed) {
    r->reset |= FC_RESET_UNPRIMED;
  } else {
    if (f->frame != h->frame + 1) r->reset |= FC_RESET_FRAME_GAP;
    if (f->camera.scene != h->scene) r->reset |= FC_RESET_SCENE_CUT;
    for (i = 0; i < FC_SLOT_COUNT; ++i)
      if (f->image[i].generation != h->generation[i])
        r->reset |= FC_RESET_RECREATED;
    if (dw != h->display_w || dh != h->display_h || rw != h->render_w ||
        rh != h->render_h)
      r->reset |= FC_RESET_RESIZED;
    {
      const double dx = pos[0] - h->pos[0], dy = pos[1] - h->pos[1],
                   dz = pos[2] - h->pos[2];
      const double dist = sqrt(dx * dx + dy * dy + dz * dz);
      if ((cfg.max_translation > 0 && dist > cfg.max_translation) ||
          (cfg.max_rotation > 0 &&
           rotation_angle(rot, h->rot) > cfg.max_rotation) ||
          (cfg.max_fov_delta > 0 &&
           fabs((double)f->camera.fov_y - h->fov_y) > cfg.max_fov_delta))
        r->reset |= FC_RESET_CAMERA_CUT;
    }
  }
  if (f->camera.cut_hint) r->reset |= FC_RESET_CUT_HINT;

  h->primed = 1;
  h->frame = f->frame;
  h->scene = f->camera.scene;
  for (i = 0; i < FC_SLOT_COUNT; ++i) h->generation[i] = f->image[i].generation;
  h->display_w = dw; h->display_h = dh;
  h->render_w = rw; h->render_h = rh;
  memcpy(h->pos, pos, sizeof pos);
  memcpy(h->rot, rot, sizeof rot);
  h->fov_y = f->camera.fov_y;

  r->verdict = r->reset ? FC_PRIME : FC_ACCEPT;
  finish_reason(r);
  return r->verdict;
}
