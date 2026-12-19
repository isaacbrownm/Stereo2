// world.c - a whole scene file used as the world (an interior, a courtyard, a city, a landscape), staged for a
// stereogram without being changed.
//
// An object array repeats one wedge of the world: every copy shows the same slice straight ahead, about one repeat
// wide, cut along surfaces of constant copy coordinate (joined, as terrain is).  The cuts are real surfaces in depth,
// the same for both eyes, so a world needs no seams that break fusion; it needs a good place to stand and a good way
// to face.  The stager looks at the world from many places and directions through that wedge (a small depth buffer
// of what the wedge would show) and picks the view with the most depth to show: the widest use of the depth budget
// and the most depth edges, with nothing cramped up against the eyes and no standing inside walls.  The nearest depth
// that view shows sets the stereo fit; whatever is nearer than most of it is cut away.
#include "sm.h"

typedef struct {
    int bw, bh, S;               // the depth buffer: the wedge's columns and the picture's rows
    float cell;                  // a cell's size in pixels
    float x0;                    // the picture column of its left edge
    float *z;                    // nearest depth per cell (0: nothing)
    unsigned char *back;         // that nearest surface faces away (the eye is inside something)
} Probe;

// one triangle, placed, into the probe (clipped at the eye's near plane first)
static void probe_tri(Probe *pb, const WView *v, V3 a, V3 b, V3 c) {
    const float zn = 0.05f;
    if (a.z < zn && b.z < zn && c.z < zn) return;
    V3 eye = v3(0, v->cam_h, 0);
    V3 n = cross(sub(b, a), sub(c, a));
    int back = dot(n, sub(a, eye)) > 0;
    V3 in[3] = {a, b, c}, poly[4];
    int np = 0;
    for (int e = 0; e < 3; e++) {
        V3 p = in[e], q = in[(e + 1) % 3];
        if (p.z >= zn) poly[np++] = p;
        if ((p.z >= zn) != (q.z >= zn) && np < 4) poly[np++] = lerp3(p, q, (zn - p.z) / (q.z - p.z));
    }
    if (np < 3) return;
    // into probe cells: x in cells from the wedge's left, y in cells from the top, and 1/z
    float sx[4], sy[4], iz[4];
    float xmn = 1e30f, xmx = -1e30f, ymn = 1e30f, ymx = -1e30f;
    for (int i = 0; i < np; i++) {
        float X = v->W * 0.5f + v->f * poly[i].x / poly[i].z, Y = v->hrow - v->f * (poly[i].y - v->cam_h) / poly[i].z;
        sx[i] = (X - pb->x0) / pb->cell; sy[i] = Y / pb->cell; iz[i] = 1 / poly[i].z;
        xmn = fminf(xmn, sx[i]); xmx = fmaxf(xmx, sx[i]); ymn = fminf(ymn, sy[i]); ymx = fmaxf(ymx, sy[i]);
    }
    if (xmx < 0 || xmn > pb->bw || ymx < 0 || ymn > pb->bh) return;
    for (int k = 1; k + 1 < np; k++) {
        float ax = sx[0], ay = sy[0], bx = sx[k], by = sy[k], cx = sx[k + 1], cy = sy[k + 1];
        float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
        if (fabsf(area) < 1e-9f) continue;
        int x0 = (int)fmaxf(0, floorf(fminf(ax, fminf(bx, cx)))), x1 = (int)fminf(pb->bw - 1, ceilf(fmaxf(ax, fmaxf(bx, cx))));
        int y0 = (int)fmaxf(0, floorf(fminf(ay, fminf(by, cy)))), y1 = (int)fminf(pb->bh - 1, ceilf(fmaxf(ay, fmaxf(by, cy))));
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) {
                float px = x + 0.5f, py = y + 0.5f;
                float w0 = ((bx - px) * (cy - py) - (by - py) * (cx - px)) / area;
                float w1 = ((cx - px) * (ay - py) - (cy - py) * (ax - px)) / area;
                float w2 = 1 - w0 - w1;
                if (w0 < 0 || w1 < 0 || w2 < 0) continue;
                float z = 1 / (w0 * iz[0] + w1 * iz[k] + w2 * iz[k + 1]);
                float *d = &pb->z[y * pb->bw + x];
                if (*d == 0 || z < *d) { *d = z; pb->back[y * pb->bw + x] = (unsigned char)back; }
            }
    }
}

typedef struct { float score, znear, spread, edges, cover, back; } View;

static int cmpf(const void *a, const void *b) { float x = *(const float *)a, y = *(const float *)b; return x < y ? -1 : x > y; }

// what the wedge shows from the eye placed by X, and how good a stereogram it would make
static View look_from(const Xf *X, const WView *v, int S) {
    Probe pb;
    // cells of a fixed share of the picture (S per 960 columns), so a preview and the final picture choose alike
    float cs = S * v->W / 960.0f;
    pb.S = 1; pb.cell = cs;
    pb.bw = (int)(v->wedge / cs) + 1; pb.bh = (int)(v->H / cs) + 1;
    pb.x0 = v->W * 0.5f - v->wedge * 0.5f;
    size_t n = (size_t)pb.bw * pb.bh;
    pb.z = calloc(n, sizeof(float)); pb.back = calloc(n, 1);
    int nt = world_ntri();
    for (int t = 0; t < nt; t++) {
        V3 a, b, c;
        world_tri(t, &a, &b, &c);
        probe_tri(&pb, v, xf_p(X, a), xf_p(X, b), xf_p(X, c));
    }
    View r = {0};
    float *zs = malloc(sizeof(float) * n);
    int nz = 0, nb = 0;
    for (size_t i = 0; i < n; i++) if (pb.z[i] > 0) { zs[nz++] = pb.z[i]; nb += pb.back[i]; }
    r.cover = (float)nz / n;
    r.back = nz ? (float)nb / nz : 0;
    if (nz < 16) { free(zs); free(pb.z); free(pb.back); r.score = -1; return r; }
    qsort(zs, nz, sizeof(float), cmpf);
    r.znear = zs[nz * 3 / 100];
    // the depth budget it would use (u = 1 - z0/z, z0 a fifth of the nearest depth) and its depth edges
    float z0 = 0.2f * r.znear;
    size_t i5 = n * 5 / 100, i95 = n * 95 / 100;             // over all cells: open sky counts as infinity
    float u5 = i5 < (size_t)nz ? 1 - z0 / zs[i5] : 1, u95 = i95 < (size_t)nz ? 1 - z0 / zs[i95] : 1;
    r.spread = (u95 - u5) / 0.2f;
    int ne = 0;
    for (int y = 0; y < pb.bh; y++)
        for (int x = 0; x + 1 < pb.bw; x++) {
            float za = pb.z[y * pb.bw + x], zb = pb.z[y * pb.bw + x + 1];
            float ua = za > 0 ? 1 - z0 / za : 1, ub = zb > 0 ? 1 - z0 / zb : 1;
            ne += fabsf(ua - ub) >= 0.004f;                      // a step of about half a pixel at 1920 wide
        }
    r.edges = (float)ne / n;
    float cramp = fminf(1, r.znear / 1.2f);                  // a wall at arm's length leaves nothing to look into
    float inside = r.back > 0.12f ? 0.05f : 1;               // standing inside a wall or a column
    float open = r.cover < 0.25f ? r.cover / 0.25f : 1;      // mostly sky through the wedge
    r.score = (0.3f + r.spread) * (0.01f + r.edges) * cramp * inside * open;
    free(zs); free(pb.z); free(pb.back);
    return r;
}

static Xf place_eye(V3 eye, float yaw, float scale, float cam_h) {
    return xf_mul(xf_trs(v3(0, cam_h, 0), yaw, 1), xf_trs(neg(scl(eye, scale)), 0, scale));
}

int world_stage(float scale, const V3 *eye_given, float yaw_given, int pick, const WView *v, WStage *out) {
    int nt = world_ntri();
    if (!nt) return -1;
    if (!(scale > 0)) scale = 1;
    // bounds, and the floor: the level with the most upward-facing area in the lower half
    V3 mn = vs(1e30f), mx = vs(-1e30f);
    for (int t = 0; t < nt; t++) {
        V3 p[3];
        world_tri(t, &p[0], &p[1], &p[2]);
        for (int i = 0; i < 3; i++) {
            mn = v3(fminf(mn.x, p[i].x), fminf(mn.y, p[i].y), fminf(mn.z, p[i].z));
            mx = v3(fmaxf(mx.x, p[i].x), fmaxf(mx.y, p[i].y), fmaxf(mx.z, p[i].z));
        }
    }
    float hgt = mx.y - mn.y, bin = fmaxf(hgt / 200, 0.05f / scale);
    int nbin = (int)(hgt / bin) + 1;
    float *area = calloc(nbin, sizeof(float));
    for (int t = 0; t < nt; t++) {
        V3 a, b, c;
        world_tri(t, &a, &b, &c);
        V3 n = cross(sub(b, a), sub(c, a));
        float l = len(n);
        if (l <= 0 || fabsf(n.y) < 0.85f * l) continue;
        float y = (a.y + b.y + c.y) / 3;
        if (y > mn.y + 0.5f * hgt) continue;
        area[(int)((y - mn.y) / bin)] += 0.5f * l;
    }
    int fb = 0;
    for (int i = 1; i < nbin; i++) if (area[i] > area[fb]) fb = i;
    float floor_y = area[fb] > 0 ? mn.y + (fb + 0.5f) * bin : mn.y;
    free(area);
    float eye_up = v->cam_h / scale;                            // the camera's height above the floor, in model units
    // the places and directions to try
    V3 cand[64];
    int nc = 0;
    if (eye_given) cand[nc++] = *eye_given;
    else
        for (int i = 0; i < 7; i++)
            for (int j = 0; j < 7; j++)
                cand[nc++] = v3(mn.x + (mx.x - mn.x) * (0.08f + 0.84f * i / 6), floor_y + eye_up, mn.z + (mx.z - mn.z) * (0.08f + 0.84f * j / 6));
    int ny = yaw_given == yaw_given ? 1 : 16;
    int nv = nc * ny;
    View *res = calloc(nv, sizeof(View));
    // a coarse look at every candidate, then a sharper one at the best few
#pragma omp parallel for schedule(dynamic)
    for (int k = 0; k < nv; k++) {
        float yaw = ny == 1 ? yaw_given : 2 * PI * (k % ny) / ny;
        Xf X = place_eye(cand[k / ny], yaw, scale, v->cam_h);
        res[k] = look_from(&X, v, 8);
    }
    // the best few views that differ (another place, or another way), for a program or a person to choose among
    int *ord = malloc(sizeof(int) * nv);
    for (int k = 0; k < nv; k++) ord[k] = k;
    for (int a = 1; a < nv; a++) { int t = ord[a], b = a; while (b > 0 && res[ord[b - 1]].score < res[t].score) { ord[b] = ord[b - 1]; b--; } ord[b] = t; }
    float apart = 0.2f * fmaxf(mx.x - mn.x, mx.z - mn.z);
    out->nviews = 0;
    for (int a = 0; a < nv && out->nviews < WORLD_VIEWS; a++) {
        int k = ord[a];
        if (res[k].score <= 0) break;
        V3 e = cand[k / ny];
        float yw = ny == 1 ? yaw_given : 2 * PI * (k % ny) / ny;
        int same = 0;
        for (int b = 0; b < out->nviews; b++) {
            V3 d = sub(e, out->views[b].eye);
            float dy = fabsf(remainderf(yw - out->views[b].yaw, 2 * PI));
            if (sqrtf(d.x * d.x + d.z * d.z) < apart && dy < PI / 3) same = 1;
        }
        if (same) continue;
        WorldView *w = &out->views[out->nviews++];
        w->eye = e; w->yaw = yw; w->score = res[k].score; w->znear = res[k].znear; w->spread = res[k].spread;
    }
    free(ord);
    if (pick < 0 || pick >= out->nviews) pick = 0;
    out->pick = pick;
    float yaw = out->nviews ? out->views[pick].yaw : (ny == 1 ? yaw_given : 0);
    V3 eye = out->nviews ? out->views[pick].eye : cand[0];
    if (ny > 1) {                                               // refine the direction
        float bs = -1, by = yaw;
        for (int d = -2; d <= 2; d++) {
            float y2 = yaw + d * (2 * PI / ny) / 4;
            Xf X = place_eye(eye, y2, scale, v->cam_h);
            View r = look_from(&X, v, 4);
            if (r.score > bs) { bs = r.score; by = y2; }
        }
        yaw = by;
    }
    Xf X = place_eye(eye, yaw, scale, v->cam_h);
    View r = look_from(&X, v, 3);
    free(res);
    out->X = X; out->eye = eye; out->yaw = yaw; out->floor = floor_y; out->scale = scale;
    out->znear = fmaxf(r.znear, 0.3f); out->score = r.score; out->spread = r.spread; out->edges = r.edges; out->back = r.back;
    out->size = sub(mx, mn);
    out->tried = nv;
    return 0;
}
