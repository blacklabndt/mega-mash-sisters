/* fsr31_reproject.c - CPU reference for camera-only FSR 3.1 motion vectors. See fsr31_reproject.h. */
#include "fsr31_reproject.h"

#include <math.h>
#include <string.h>

static int finite_n(const float* v, int n)
{
    for (int i = 0; i < n; i++)
        if (!isfinite(v[i]))
            return 0;
    return 1;
}

static void load(const float* m, Fsr31rLayout layout, double out[4][4])
{
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            out[i][j] = layout == FSR31R_COLS ? m[4 * j + i] : m[4 * i + j];
}

/* Gauss-Jordan with partial pivoting. Returns 0 when a pivot is negligible next to the largest entry. */
static int invert(const double in[4][4], double out[4][4])
{
    double a[4][8];
    double scale = 0;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            a[i][j] = in[i][j];
            a[i][4 + j] = i == j;
            if (fabs(in[i][j]) > scale)
                scale = fabs(in[i][j]);
        }
    if (!(scale > 0))
        return 0;
    for (int col = 0; col < 4; col++) {
        int pivot = col;
        for (int r = col + 1; r < 4; r++)
            if (fabs(a[r][col]) > fabs(a[pivot][col]))
                pivot = r;
        if (!(fabs(a[pivot][col]) > 1e-12 * scale))
            return 0;
        if (pivot != col)
            for (int j = 0; j < 8; j++) {
                double t = a[col][j];
                a[col][j] = a[pivot][j];
                a[pivot][j] = t;
            }
        double inv = 1.0 / a[col][col];
        for (int j = 0; j < 8; j++)
            a[col][j] *= inv;
        for (int r = 0; r < 4; r++) {
            if (r == col)
                continue;
            double f = a[r][col];
            for (int j = 0; j < 8; j++)
                a[r][j] -= f * a[col][j];
        }
    }
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            out[i][j] = a[i][4 + j];
    return 1;
}

Fsr31rFrameStatus fsr31r_setup(const Fsr31rFrame* f, Fsr31rConstants* c)
{
    memset(c, 0, sizeof *c);
    c->flags[0] = FSR31R_CB_RESET;
    if (!f || f->width == 0 || f->height == 0 || f->width > 16384 || f->height > 16384)
        return FSR31R_FRAME_INVALID;
    if ((f->layout != FSR31R_ROWS && f->layout != FSR31R_COLS) ||
        (f->y_origin != FSR31R_Y_TOP && f->y_origin != FSR31R_Y_BOTTOM) ||
        (f->ndc_z != FSR31R_Z_ZERO_ONE && f->ndc_z != FSR31R_Z_MINUS_ONE_ONE))
        return FSR31R_FRAME_INVALID;

    /* Size is valid from here, so reset and invalid frames still cover the whole image with zeros. */
    c->viewport[0] = (float)f->width;
    c->viewport[1] = (float)f->height;
    c->viewport[2] = 1.0f / (float)f->width;
    c->viewport[3] = 1.0f / (float)f->height;
    c->ndc[0] = f->ndc_z == FSR31R_Z_MINUS_ONE_ONE ? 2.0f : 1.0f;
    c->ndc[1] = f->ndc_z == FSR31R_Z_MINUS_ONE_ONE ? -1.0f : 0.0f;
    c->ndc[2] = f->y_origin == FSR31R_Y_BOTTOM ? -1.0f : 1.0f;
    c->ndc[3] = f->max_motion_px > 0 ? f->max_motion_px
                                     : (float)(f->width > f->height ? f->width : f->height);

    if (!finite_n(f->cur_view_proj, 16) || !finite_n(f->cur_jitter_px, 2) || !(f->max_motion_px >= 0) ||
        !isfinite(f->max_motion_px) || (f->fg_depth && !(f->fg_depth_value >= 0 && f->fg_depth_value <= 1)))
        return FSR31R_FRAME_INVALID;
    double cur[4][4], cur_inv[4][4];
    load(f->cur_view_proj, f->layout, cur);
    if (!invert(cur, cur_inv))
        return FSR31R_FRAME_INVALID;
    if (f->reset || !f->have_history)
        return FSR31R_FRAME_RESET;
    if (!finite_n(f->prev_view_proj, 16) || !finite_n(f->prev_jitter_px, 2))
        return FSR31R_FRAME_INVALID;

    double prev[4][4];
    load(f->prev_view_proj, f->layout, prev);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            double s = 0;
            for (int k = 0; k < 4; k++)
                s += prev[i][k] * cur_inv[k][j];
            c->reproject[4 * i + j] = (float)s;
        }
    if (!finite_n(c->reproject, 16)) {
        memset(c->reproject, 0, sizeof c->reproject);
        return FSR31R_FRAME_INVALID;
    }
    c->misc[0] = f->prev_jitter_px[0] - f->cur_jitter_px[0];
    c->misc[1] = f->prev_jitter_px[1] - f->cur_jitter_px[1];
    c->misc[2] = f->fg_depth_value;
    c->flags[0] = (f->reversed_z ? FSR31R_CB_REVERSED : 0) | (f->fg_depth ? FSR31R_CB_FG_DEPTH : 0) |
                  (f->fg_mask ? FSR31R_CB_FG_MASK : 0);
    return FSR31R_FRAME_OK;
}

/* Mirrors Reproject() in fsr31_reproject.hlsl line for line. Build without -ffast-math: the
 * negated comparisons are the NaN guards. */
uint32_t fsr31r_pixel(const Fsr31rConstants* c, uint32_t x, uint32_t y, float d, uint32_t mask,
                      float motion[2])
{
    const float* r = c->reproject;
    uint32_t flags = c->flags[0];
    motion[0] = motion[1] = 0;
    if (flags & FSR31R_CB_RESET)
        return FSR31R_PX_RESET;
    if (!(d >= 0.0f && d <= 1.0f))
        return FSR31R_PX_INVALID;
    if ((flags & FSR31R_CB_FG_MASK) && mask != 0)
        return FSR31R_PX_FOREGROUND;
    if (flags & FSR31R_CB_FG_DEPTH) {
        float cut = c->misc[2];
        if ((flags & FSR31R_CB_REVERSED) ? d > cut : d < cut)
            return FSR31R_PX_FOREGROUND;
    }

    float px = (float)x + 0.5f, py = (float)y + 0.5f;
    float ysign = c->ndc[2];
    float nx = px * 2.0f * c->viewport[2] - 1.0f;
    float ny = ysign * (1.0f - py * 2.0f * c->viewport[3]);
    float nz = d * c->ndc[0] + c->ndc[1];

    float hx = r[0] * nx + r[1] * ny + r[2] * nz + r[3];
    float hy = r[4] * nx + r[5] * ny + r[6] * nz + r[7];
    float hw = r[12] * nx + r[13] * ny + r[14] * nz + r[15];
    if (!(hw > FSR31R_MIN_W))
        return FSR31R_PX_INVALID;

    float qx = (hx / hw * 0.5f + 0.5f) * c->viewport[0];
    float qy = (0.5f - ysign * hy / hw * 0.5f) * c->viewport[1];
    float mx = qx - px - c->misc[0];
    float my = qy - py - c->misc[1];
    float limit = c->ndc[3];
    if (!(fabsf(mx) <= limit && fabsf(my) <= limit))
        return FSR31R_PX_INVALID;
    motion[0] = mx;
    motion[1] = my;
    return FSR31R_PX_VALID;
}

void fsr31r_image(const Fsr31rConstants* c, const float* depth, const uint8_t* mask, float* motion,
                  uint8_t* status)
{
    uint32_t w = (uint32_t)c->viewport[0], h = (uint32_t)c->viewport[1];
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            status[i] = (uint8_t)fsr31r_pixel(c, x, y, depth[i], mask ? mask[i] : 0, motion + 2 * i);
        }
}
