// director.c - THE DEPTH DIRECTOR: where the picture's depth budget goes.
//
// A stereogram has a fixed budget of depth: separations between the nearest that fuses (unear of infinity's) and
// infinity's.  Plain perspective spends it badly.  Separation is s = P u with u = 1 - z0 / z, so the first doubling of
// depth past the near limit takes half the budget, and everything beyond a few times the near depth (trees, a bridge,
// a forest, a model standing in the middle distance) is squeezed into a few pixels: layers of flat cardboard.
//
// The director moves every point of the canonical scene to a new depth, keeping its copy coordinate c and its picture
// row, so every repeat of the picture keeps its content and its look, and only the depth the picture holds changes:
//   1. Allocation.  A quick look at the scene (eye rays only) gives how much of the picture lies at each depth.  The
//      budget is shared out by that (histogram equalisation of u, mixed with plain perspective by `alloc`), so the
//      depths where things are get room, and the empty depths between them are closed up.
//   2. Roundness.  A thing seen for real, r metres deep from its front to its outline, is as many times its width
//      deep in disparity as the eyes' spacing is of twice the viewing distance (63 mm over 2 x 600 mm: 1/19).  Each
//      placed thing (a tree, a house, a model) gets that relief, `round` times, about the point where it stands on
//      the ground, so it stays standing; its outline is kept in front of what is behind it.
// The warp is used by eye rays alone (render.c); light, shadows and reflections are computed in the scene as built.
#include "assets.h"


static float u_of(float z) { return 1 - SC.st.z0 / fmaxf(z, 1e-4f); }
static float z_of(float u) { return SC.st.z0 / fmaxf(1 - u, 1e-7f); }

// the global remap, u -> u*: identity nearer than the near limit
static float table(const float *tab, float t) {
    if (t <= 0) return t;
    if (t >= 1) return 1;
    float x = t * DIR_N;
    int i = (int)x;
    if (i >= DIR_N) return tab[DIR_N];
    return tab[i] + (tab[i + 1] - tab[i]) * (x - i);
}
static float remap(float u) {
    const Director *D = &SC.dir;
    if (u <= D->unear) return u;
    return D->unear + (1 - D->unear) * table(D->map, (u - D->unear) / (1 - D->unear));
}
static float remap_inv(float u) {
    const Director *D = &SC.dir;
    if (u <= D->unear) return u;
    return D->unear + (1 - D->unear) * table(D->inv, (u - D->unear) / (1 - D->unear));
}

// a thing's gain at height y: its whole gain above the foot, none where it meets the ground (so it stays planted)
static float gain_at(int g, float y) {
    const Director *D = &SC.dir;
    if (D->gfloat[g]) return D->ggain[g];
    return 1 + (D->ggain[g] - 1) * sstep(0, 0.22f, (y - D->gy0[g]) / D->gyh[g]);
}
float dir_zw(int g, float z, float y) {
    if (!SC.dir.on || z <= SC.st.z0 * 1.0001f) return z;
    float u = remap(u_of(z));
    if (g >= 0 && g < SC.dir.ngroup) u = SC.dir.ganchor[g] + gain_at(g, y) * (u - SC.dir.ganchor[g]);
    return z_of(fminf(u, 0.9999f));
}
// back from a warped depth, for a point on picture row `row` = (y - cam_h) / z (the warp keeps it)
float dir_zinv(int g, float zw, float row) {
    if (!SC.dir.on || zw <= SC.st.z0 * 1.0001f) return zw;
    float u = u_of(zw);
    if (g < 0 || g >= SC.dir.ngroup) return z_of(fminf(remap_inv(u), 0.99999f));
    float ua = SC.dir.ganchor[g], z = z_of(fminf(remap_inv(ua + (u - ua) / SC.dir.ggain[g]), 0.99999f));
    for (int it = 0; it < 5; it++)            // the gain depends on the height, which depends on the depth
        z = z_of(fminf(remap_inv(ua + (u - ua) / gain_at(g, SC.st.cam_h + row * z)), 0.99999f));
    return z;
}
// keep c = x / (k (z - z0)) and the row (y - cam_h) / z
V3 dir_warp(int g, V3 p) {
    if (!SC.dir.on || p.z <= SC.st.z0 * 1.0001f) return p;
    float zw = dir_zw(g, p.z, p.y), c = copy_coord(p);
    return v3(c * SC.st.k * (zw - SC.st.z0), SC.st.cam_h + (p.y - SC.st.cam_h) * zw / p.z, zw);
}
V3 dir_unwarp(int g, V3 p) {
    if (!SC.dir.on || p.z <= SC.st.z0 * 1.0001f) return p;
    float row = (p.y - SC.st.cam_h) / p.z, z = dir_zinv(g, p.z, row), c = copy_coord(p);
    return v3(c * SC.st.k * (z - SC.st.z0), SC.st.cam_h + row * z, z);
}

// ---------------------------------------------------------------------------------------------------- planning
typedef struct {
    float zf, zb, zs, za;       // front, back, outline and anchor depths
    float ymin, ymax, clo, chi;
    int n;
    float ubg, ufg;             // the remapped u of the nearest thing seen behind its outline / farthest in front
    int floating;
} Group;

void director_plan(void) {
    Director *D = &SC.dir;
    const Stereo *st = &SC.st;
    if (D->alloc <= 0 && D->round <= 0) { D->on = 0; return; }
    D->unear = u_of(st->zmin_fit);
    // 1. a quick look: depth and owner at every third pixel
    const int S = 3, PW = st->W / S, PH = st->H / S;
    float *pu = malloc(sizeof(float) * PW * PH);
    int *po = malloc(sizeof(int) * PW * PH);
#pragma omp parallel for schedule(dynamic, 4)
    for (int y = 0; y < PH; y++)
        for (int x = 0; x < PW; x++) {
            float z;
            int o;
            int hit = render_probe(x * S + S * 0.5f, y * S + S * 0.5f, &z, &o);
            pu[y * PW + x] = hit ? u_of(z) : 2;
            po[y * PW + x] = hit ? o : -2;
        }
    // 2. the budget, shared by where the picture is
    // The budget is a slope a_b over bins of u (summing to 1).  What the eyes read is the steps: wherever one thing
    // stands in front of another, the step across that edge is the budget of the bins between them.  The bins are
    // chosen to maximise the sum, over every edge, of the log of its step (proportional fairness: a step too small to
    // read gains first, a big one gives a little), which the EM iteration for mixture weights solves exactly.  Each
    // placed thing adds its own front-to-outline span, so its relief asks for room too.  Steps cannot reorder: the
    // map only stretches and squeezes depth.
    enum { NB = 128 };
    typedef struct { float t0, t1, c; } Edge;              // the span, in bins (fractional), and its weight
    int ne = 0, cap = 4096;
    Edge *E = malloc(sizeof(Edge) * cap);
    double tot = 0, nedge = 0;
#define TB(u) fminf(fmaxf(((u) - D->unear) / (1 - D->unear) * NB, 0), NB - 0.001f)
#define PUSH(a_, b_, c_) do { if (ne == cap) E = realloc(E, sizeof(Edge) * (cap *= 2)); E[ne].t0 = (a_); E[ne].t1 = (b_); E[ne].c = (c_); ne++; nedge += (c_); } while (0)
    for (int y = 0; y + 1 < PH; y++)
        for (int x = 0; x + 1 < PW; x++) {
            float u0 = pu[y * PW + x];
            if (u0 > 1.5f) continue;
            tot += 1;
            for (int k = 0; k < 2; k++) {
                float u1 = pu[(y + k) * PW + x + !k];
                if (u1 > 1.5f || fabsf(u1 - u0) * st->period_px < 0.5f) continue;
                float t0 = TB(fminf(u0, u1)), t1 = TB(fmaxf(u0, u1));
                if (t1 > t0 + 1e-4f) PUSH(t0, t1, 1);
            }
        }
    // each placed thing's span from its front to its outline, as much as its looks
    {
        int NGp = D->ngroup;
        float *gf = malloc(sizeof(float) * (NGp + 1)), *gb = malloc(sizeof(float) * (NGp + 1));
        int *gn = calloc((size_t)NGp + 1, sizeof(int));
        for (int g = 0; g < NGp; g++) { gf[g] = 2; gb[g] = -2; }
        for (int i = 0; i < PW * PH; i++) {
            int o = po[i], g = o >= 0 ? SC.obj[o].group : -1;
            if (g < 0 || g >= NGp) continue;
            gf[g] = fminf(gf[g], pu[i]); gb[g] = fmaxf(gb[g], pu[i]); gn[g]++;
        }
        for (int g = 0; g < NGp; g++)
            if (gn[g] > 4 && gb[g] > gf[g]) { float t0 = TB(gf[g]), t1 = TB(0.5f * (gf[g] + gb[g])); if (t1 > t0 + 1e-4f) PUSH(t0, t1, 0.25f * gn[g]); }
        free(gf); free(gb); free(gn);
    }
#undef TB
#undef PUSH
    // EM with exact shares of each bin an edge spans, and a pull toward plain perspective (lambda) so no depth range is
    // squeezed flat: the optimum without it piles the budget into a few depths
    double w[NB], r[NB], cum[NB + 1];
    const double lambda = 0.35;
    for (int b = 0; b < NB; b++) w[b] = 1.0 / NB;
    for (int it = 0; it < 60 && nedge > 0; it++) {
        for (int b = 0; b < NB; b++) r[b] = 0;
        for (int e = 0; e < ne; e++) {
            int b0 = (int)E[e].t0, b1 = (int)E[e].t1;
            double step = 0;
            for (int b = b0; b <= b1; b++) step += w[b] * (fmin(E[e].t1, b + 1) - fmax(E[e].t0, b));
            if (step <= 0) continue;
            double k = E[e].c / step;
            for (int b = b0; b <= b1; b++) r[b] += k * w[b] * (fmin(E[e].t1, b + 1) - fmax(E[e].t0, b));
        }
        double sum = 0;
        for (int b = 0; b < NB; b++) { w[b] = (1 - lambda) * r[b] / nedge + lambda / NB; sum += w[b]; }
        for (int b = 0; b < NB; b++) w[b] /= sum;
    }
    free(E);
    cum[0] = 0;
    for (int b = 0; b < NB; b++) cum[b + 1] = cum[b] + w[b];
    float a = nedge > 0 ? D->alloc : 0;
    for (int i = 0; i <= DIR_N; i++) {
        float t = (float)i / DIR_N, x = t * NB;
        int b = (int)x;
        double c = b >= NB ? 1 : cum[b] + (cum[b + 1] - cum[b]) * (x - b);
        D->map[i] = (1 - a) * t + a * (float)c;
    }
    D->map[0] = 0; D->map[DIR_N] = 1;
    // its inverse (the map rises strictly: the plain part keeps a slope of at least 1 - alloc)
    for (int i = 0, j = 0; i <= DIR_N; i++) {
        float t = (float)i / DIR_N;
        while (j < DIR_N - 1 && D->map[j + 1] < t) j++;
        float m0 = D->map[j], m1 = D->map[j + 1];
        D->inv[i] = (j + (m1 > m0 ? sat((t - m0) / (m1 - m0)) : 0)) / DIR_N;
    }
    D->inv[0] = 0; D->inv[DIR_N] = 1;
    D->on = 1;
    say("note", "director: depth budget shared %.0f%% by the %.0f steps the picture shows (%d of %d looks hit something)", a * 100, nedge, (int)tot, PW * PH);

    // 3. each placed thing: its extent, from its vertices that the picture shows
    int NG = D->ngroup;
    size_t ng1 = NG > 0 ? (size_t)NG : 1;
    D->ganchor = calloc(ng1, sizeof(float)); D->ggain = calloc(ng1, sizeof(float));
    D->gy0 = calloc(ng1, sizeof(float)); D->gyh = calloc(ng1, sizeof(float)); D->gfloat = calloc(ng1, sizeof(int));
    D->gwpx = calloc(ng1, sizeof(float)); D->grel = calloc(ng1, sizeof(float)); D->gwhy = calloc(ng1, sizeof(char *));
    for (int g = 0; g < NG; g++) { D->ggain[g] = 1; D->gyh[g] = 1; D->gwhy[g] = "not seen"; }
    if (NG == 0 || D->round <= 0) { free(pu); free(po); return; }
    Group *G = calloc(ng1, sizeof(Group));
    for (int g = 0; g < NG; g++) {
        G[g].zf = G[g].ymin = G[g].clo = 1e30f; G[g].zb = G[g].ymax = G[g].chi = -1e30f; G[g].ubg = 2; G[g].ufg = -2;
    }
    float up = st->hrow / st->f, dn = (st->H - st->hrow) / st->f;
    double *zsum = calloc(ng1, sizeof(double));
    for (int o = 0; o < SC.nobj; o++) {
        const Object *ob = &SC.obj[o];
        int g = ob->group;
        if (g < 0 || g >= NG) continue;
        for (int t = ob->t0; t < ob->t1; t++)
            for (int k = 0; k < 3; k++) {
                V3 p = SC.vert[SC.tri[t * 3 + k]].p;
                if (p.z <= st->z0 * 1.05f) continue;
                if (p.y > st->cam_h + p.z * up || p.y < st->cam_h - p.z * dn) continue;
                Group *q = &G[g];
                q->zf = fminf(q->zf, p.z); q->zb = fmaxf(q->zb, p.z);
                q->ymin = fminf(q->ymin, p.y); q->ymax = fmaxf(q->ymax, p.y);
                float c = copy_coord(p);
                q->clo = fminf(q->clo, c); q->chi = fmaxf(q->chi, c);
                zsum[g] += p.z; q->n++;
            }
    }
    // the anchor: its outline (shaping turns about it, so the outline stays where the picture puts it against what is
    // behind); a thing that stands on the ground keeps its foot where it is, its gain rising over its lowest fifth
    for (int g = 0; g < NG; g++) {
        Group *q = &G[g];
        if (!q->n) continue;
        q->zs = clampf((float)(zsum[g] / q->n), q->zf, q->zb);
        q->za = q->zs;
        float ground = terrain_h(0.5f * (q->clo + q->chi) * period_m(q->zs), q->zs);
        q->floating = q->ymin > ground + 0.25f * fmaxf(q->ymax - q->ymin, 0.4f);
        D->gy0[g] = q->ymin; D->gyh[g] = fmaxf(q->ymax - q->ymin, 1e-3f); D->gfloat[g] = q->floating;
    }
    free(zsum);
    // what is seen around each thing's outline.  Where it meets something farther, its own surface there must stay in
    // front of that once shaped; where something nearer meets it, behind that.  Per pixel, so a foot that touches the
    // ground just behind it (at its own anchor depth, which shaping does not move) sets no limit.
    const float P = st->period_px, m = 1.5f / P, tol = 0.3f / P;  // keep its outline a pixel and a half clear (a
    // third of a pixel's shift is allowed whatever is around)
    // what the look sees of each: its lowest point in sight (where its foot is planted) and the depth of its outline
    // (the mean over its looks next to something farther): the outline is what it turns about
    double *osum = calloc(ng1, sizeof(double));
    int *ocnt = calloc(ng1, sizeof(int));
    float *vy0 = malloc(sizeof(float) * ng1);
    for (int g = 0; g < NG; g++) vy0[g] = 1e30f;
    for (int y = 0; y < PH; y++)
        for (int x = 0; x < PW; x++) {
            int o = po[y * PW + x], g = o >= 0 ? SC.obj[o].group : -1;
            if (g < 0 || g >= NG || !G[g].n) continue;
            float u0 = pu[y * PW + x], zz = z_of(u0), row = (st->hrow - (y * S + S * 0.5f)) / st->f;
            vy0[g] = fminf(vy0[g], st->cam_h + row * zz);
            for (int k = 0; k < 4; k++) {
                int xx = x + (k == 0) - (k == 1), yy = y + (k == 2) - (k == 3);
                if (xx < 0 || yy < 0 || xx >= PW || yy >= PH) continue;
                int o2 = po[yy * PW + xx];
                if ((o2 >= 0 ? SC.obj[o2].group : -1) != g && pu[yy * PW + xx] > u0) { osum[g] += remap(u0); ocnt[g]++; break; }
            }
        }
    for (int g = 0; g < NG; g++) {
        G[g].ubg = 1e30f; G[g].ufg = 1e30f;
        if (!G[g].n) continue;
        D->ganchor[g] = ocnt[g] ? (float)(osum[g] / ocnt[g]) : remap(u_of(G[g].za));
        G[g].za = z_of(remap_inv(D->ganchor[g]));
        if (vy0[g] < 1e29f && !G[g].floating) { G[g].ymin = fmaxf(G[g].ymin, vy0[g]); D->gy0[g] = G[g].ymin; D->gyh[g] = fmaxf(G[g].ymax - G[g].ymin, 1e-3f); }
    }
    free(osum); free(ocnt); free(vy0);
    for (int y = 0; y < PH; y++)
        for (int x = 0; x < PW; x++) {
            int o = po[y * PW + x];
            int g = o >= 0 ? SC.obj[o].group : -1;
            if (g < 0 || g >= NG || !G[g].n) continue;
            float r0 = remap(pu[y * PW + x]), ua = D->ganchor[g];
            // the height of this look's point, for its share of the gain
            float tau;
            {
                float zz = SC.st.z0 / fmaxf(1 - pu[y * PW + x], 1e-6f), row = (st->hrow - (y * S + S * 0.5f)) / st->f;
                float yy = st->cam_h + row * zz;
                tau = G[g].floating ? 1 : sstep(0, 0.22f, (yy - G[g].ymin) / fmaxf(G[g].ymax - G[g].ymin, 1e-3f));
            }
            if (tau < 0.02f) continue;
            for (int k = 0; k < 4; k++) {
                int xx = x + (k == 0) - (k == 1), yy = y + (k == 2) - (k == 3);
                if (xx < 0 || yy < 0 || xx >= PW || yy >= PH) continue;
                int o2 = po[yy * PW + xx];
                int g2 = o2 >= 0 ? SC.obj[o2].group : -1;
                if (g2 == g) continue;
                float u2 = pu[yy * PW + xx];
                if (u2 > 1.5f) continue;                       // the sky is at infinity: nothing to keep in front of
                float r2 = remap(u2);
                if (r2 > r0 && r0 > ua + 1e-6f) {
                    float lim = 1 + (fmaxf(r2 - m - r0, 0) + tol) / (tau * (r0 - ua));
                    G[g].ubg = fminf(G[g].ubg, lim);
                }
                if (r2 < r0 && r0 < ua - 1e-6f) {
                    float lim = 1 + (fmaxf(r0 - r2 - m, 0) + tol) / (tau * (ua - r0));
                    G[g].ufg = fminf(G[g].ufg, lim);
                }
            }
        }
    // 4. the gain of each: the relief it would have for real, within what is around it
    int shaped = 0;
    for (int g = 0; g < NG; g++) {
        Group *q = &G[g];
        if (!q->n || q->zf > 1e29f) continue;
        float ua = D->ganchor[g], us = ua, uf = remap(u_of(q->zf)), ub = remap(u_of(q->zb));
        float wpx = (q->chi - q->clo) * sep_at(q->zs);
        // relief now, from the front to the outline
        float rel = P * (us - uf);
        float want = D->round * st->ipd / (2 * st->view) * wpx;
        if (rel < 0.02f || wpx < 3) { D->gwpx[g] = wpx; D->grel[g] = rel; D->gwhy[g] = "too small or flat to shape"; continue; }
        float gain = clampf(want / rel, 1, D->gmax);
        const char *why = gain >= D->gmax ? "the most allowed" : "as seen for real";
        if (q->ubg < gain) { gain = fmaxf(q->ubg, 1); why = "kept in front of what is behind it"; }
        if (q->ufg < gain) { gain = fmaxf(q->ufg, 1); why = "kept behind what is in front of it"; }
        // its back stays short of infinity
        if (ub > ua) gain = fminf(gain, fmaxf((0.998f - ua) / (ub - ua), 1));
        D->ggain[g] = gain;
        D->gwpx[g] = wpx; D->grel[g] = rel; D->gwhy[g] = why;
        if (gain > 1.05f) shaped++;
        if (g < 12) say("note", "director: thing %d at %.1f m, %.0f px wide: relief %.1f -> %.1f px (x%.1f, %s)", g, q->za, wpx, rel,
            rel * gain, gain, why);
    }
    say("note", "director: %d of %d things given more roundness", shaped, NG);
    free(G); free(pu); free(po);
}
