// sky.c - the sky: a physical atmosphere (Rayleigh, Mie and ozone, single scattering with a multiple-scattering
// term) precomputed for the scene's sun, and what a picture's sky carries on top of it: clouds, stars, the Milky Way
// and a moon.  The picture's sky repeats like everything else: it is laid out in the copy phase u (0..1 across a
// repeat) and the elevation, so it joins its own copies and every repeat shows the same sky.
#include "sm.h"

#define LE 96           // elevations
#define LA 64           // azimuths from the sun (0..pi)
static V3 LUT[LE][LA];
static V3 SUN_T;        // the sun's light after the atmosphere (at the eye)

static const float RE = 6360e3f, RA = 6420e3f;
static const V3 BR = {5.8e-6f, 13.5e-6f, 33.1e-6f};     // Rayleigh scattering
static const V3 BO = {0.65e-6f, 1.881e-6f, 0.085e-6f};  // ozone absorption
static float BM = 21e-6f;                               // Mie scattering (times turbidity)
static const float HR = 8000, HM = 1200, GM = 0.78f;
static const float ESUN = 22;                            // the sun's strength in the model

static inline float ray_sphere(V3 o, V3 d, float r) {   // far root, origin inside
    float b = dot(o, d), c = dot(o, o) - r * r, D = b * b - c;
    if (D < 0) return -1;
    return -b + sqrtf(D);
}
static inline float ray_ground(V3 o, V3 d) {
    float b = dot(o, d), c = dot(o, o) - RE * RE, D = b * b - c;
    if (D < 0 || b > 0) return -1;
    return -b - sqrtf(D);
}
static inline V3 extinct(float h) {
    float r = expf(-h / HR), m = expf(-h / HM), oz = fmaxf(0, 1 - fabsf(h - 25e3f) / 15e3f);
    return add(add(scl(BR, r), vs(BM * 1.11f * m)), scl(BO, oz));
}
static V3 optical_to_sun(V3 p, V3 s) {
    float t = ray_sphere(p, s, RA);
    if (ray_ground(p, s) > 0) return vs(1e9f);
    V3 od = vs(0);
    const int N = 10;
    for (int i = 0; i < N; i++) {
        V3 q = mad(p, s, t * (i + 0.5f) / N);
        od = add(od, scl(extinct(len(q) - RE), t / N));
    }
    return od;
}

static V3 scatter(V3 dir, V3 sun) {
    V3 o = v3(0, RE + 2, 0);
    float t = ray_sphere(o, dir, RA), tg = ray_ground(o, dir);
    if (tg > 0) t = tg;
    const int N = 28;
    V3 od = vs(0), Lr = vs(0), Lm = vs(0);
    float mu = dot(dir, sun);
    float pr = 3.0f / (16 * PI) * (1 + mu * mu);
    float pm = 3.0f / (8 * PI) * (1 - GM * GM) * (1 + mu * mu) / ((2 + GM * GM) * powf(1 + GM * GM - 2 * GM * mu, 1.5f));
    for (int i = 0; i < N; i++) {
        // more steps near the eye where the air is dense
        float a = (float)i / N, b = (float)(i + 1) / N;
        float t0 = t * a * a, t1 = t * b * b, dt = t1 - t0;
        V3 q = mad(o, dir, (t0 + t1) * 0.5f);
        float h = len(q) - RE;
        float r = expf(-h / HR), m = expf(-h / HM);
        od = add(od, scl(extinct(h), dt * 0.5f));
        V3 ods = optical_to_sun(q, sun);
        V3 tr = vexp(neg(add(od, ods)));
        od = add(od, scl(extinct(h), dt * 0.5f));
        Lr = add(Lr, scl(tr, r * dt));
        Lm = add(Lm, scl(tr, m * dt));
    }
    V3 L = add(scl(mul(Lr, BR), pr), scl(Lm, BM * pm));
    // multiple scattering, roughly: a share of the single scattering seen without the phase function's shape
    V3 ms = scl(add(scl(mul(Lr, BR), 1.0f / (4 * PI)), scl(Lm, BM / (4 * PI))), 0.6f);
    return scl(add(L, ms), ESUN);
}

static inline float elev_of(int i) { float s = (float)i / (LE - 1) * 2 - 1; return s * fabsf(s) * (PI / 2); }
static inline float idx_of_elev(float e) { float s = e / (PI / 2); s = s >= 0 ? sqrtf(s) : -sqrtf(-s); return (s + 1) * 0.5f * (LE - 1); }

V3 sun_transmit(float elev) {
    V3 o = v3(0, RE + 2, 0), s = v3(cosf(elev), sinf(elev), 0);
    return vexp(neg(optical_to_sun(o, s)));
}

static V3 lut(float e, float az) {
    float fi = clampf(idx_of_elev(e), 0, LE - 1.001f), fa = clampf(az / PI * (LA - 1), 0, LA - 1.001f);
    int i = (int)fi, a = (int)fa;
    float ti = fi - i, ta = fa - a;
    V3 r0 = lerp3(LUT[i][a], LUT[i][a + 1], ta), r1 = lerp3(LUT[i + 1][a], LUT[i + 1][a + 1], ta);
    return lerp3(r0, r1, ti);
}

// NIGHT_U: at night every light of the sky (the moonlit atmosphere, stars, the moon's disc, the clouds) is drawn
// in proportion to the moonlight, so that a night scene is a day scene's light scaled down, and the picture's
// exposure sets how dark it reads.
static float NIGHT_U = 1;
void sky_setup(void) {
    Sky *S = &SC.sky;
    NIGHT_U = S->night && maxc(S->sun_rad) > 0 ? lum(S->sun_rad) / (ESUN * 0.8f) : 1;
    if (S->night && S->atmo_gain <= 0) { S->atmo_sun = S->sun_dir; S->atmo_gain = 0.45f * NIGHT_U; }   // the eye sees a moonlit sky darker than a day's
    // the moon: by default two thirds of the way up the sky the picture shows
    if (S->moon > 0 && S->moon_e <= 0 && SC.st.f > 0) S->moon_e = 0.68f * atanf(SC.st.hrow / SC.st.f);
    BM = 21e-6f * fmaxf(S->turbidity, 0.5f) / 2.5f;
    if (dot(S->atmo_sun, S->atmo_sun) < 0.5f) S->atmo_sun = S->sun_dir;
    if (S->atmo_gain <= 0) S->atmo_gain = 1;
    V3 as = norm(S->atmo_sun);
    float se = asinf(clampf(as.y, -1, 1));
    // the LUT in a frame where the sun lies at azimuth 0
    V3 sun = v3(cosf(se), sinf(se), 0);
#pragma omp parallel for collapse(2) schedule(dynamic, 8)
    for (int i = 0; i < LE; i++)
        for (int a = 0; a < LA; a++) {
            float e = elev_of(i), az = PI * a / (LA - 1);
            V3 d = v3(cosf(e) * cosf(az), sinf(e), cosf(e) * sinf(az));
            V3 L = scatter(d, sun);
            LUT[i][a] = L;
        }
    SUN_T = sun_transmit(se);
    if (maxc(S->sun_rad) <= 0) S->sun_rad = scl(SUN_T, ESUN * sstep(-0.04f, 0.02f, se));
    // the sky's irradiance (for fog and as a check)
    V3 E = vs(0);
    int n = 0;
    for (int i = 0; i < 16; i++)
        for (int j = 0; j < 32; j++) {
            float e = asinf(sqrtf((i + 0.5f) / 16)), az = TAU * (j + 0.5f) / 32;
            E = add(E, sky_radiance(v3(cosf(e) * sinf(az), sinf(e), cosf(e) * cosf(az))));
            n++;
        }
    S->ambient = scl(E, 1.0f / n);
    if (dot(S->ground_col, S->ground_col) <= 0) S->ground_col = mul(S->ambient, v3(0.18f, 0.2f, 0.14f));
    S->lut_ok = 1;
}

// The sky toward a frame direction d (unit): no sun disc.
V3 sky_radiance(V3 d) {
    const Sky *S = &SC.sky;
    V3 as = norm(S->atmo_sun);
    float e = asinf(clampf(d.y, -1, 1));
    // azimuth from the sun, in the horizontal plane
    float az = 0;
    float hx = d.x, hz = d.z, sx = as.x, sz = as.z;
    float hl = sqrtf(hx * hx + hz * hz), sl = sqrtf(sx * sx + sz * sz);
    if (hl > 1e-5f && sl > 1e-5f) az = acosf(clampf((hx * sx + hz * sz) / (hl * sl), -1, 1));
    V3 L;
    if (e >= -0.02f) L = lut(e, az);
    else {
        V3 h = lut(-0.02f, az);
        L = lerp3(h, S->ground_col, sstep(-0.02f, -0.15f, e));
    }
    L = scl(mul(L, S->tint), S->sky_gain * S->atmo_gain);
    if (S->glow > 0) {        // an extra warm band along the horizon (sunset and dusk looks)
        float g = expf(-fabsf(e) * 9) * S->glow;
        float toward = 0.5f + 0.5f * cosf(az);
        L = add(L, scl(v3(1.0f, 0.45f, 0.2f), g * (0.4f + 0.6f * toward) * lum(SUN_T) * 0.6f));
    }
    return L;
}

// ------------------------------------------------------------------------------------- what the picture's sky shows
static float star_layer(float u, float e, float cells_u, float cells_e, float dens, float size_px, V3 *col) {
    // u is periodic: cells_u must be a whole number
    float x = u * cells_u, y = e * cells_e;
    int ix = (int)floorf(x), iy = (int)floorf(y);
    float best = 0;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            int cx = ix + dx, cy = iy + dy;
            int wx = ((cx % (int)cells_u) + (int)cells_u) % (int)cells_u;
            uint32_t h = hash3i(wx, cy, 911);
            if (h01(h) > dens) continue;
            float px = cx + 0.15f + 0.7f * h01(hash32(h + 1)), py = cy + 0.15f + 0.7f * h01(hash32(h + 2));
            // distance in picture pixels
            float ddx = (x - px) / cells_u * SC.st.period_px, ddy = (y - py) / cells_e * SC.st.f;
            float mag = powf(h01(hash32(h + 3)), 6);
            float r = size_px * (0.6f + 1.8f * mag);
            float v = expf(-(ddx * ddx + ddy * ddy) / (r * r)) * (0.15f + 3.5f * mag);
            if (v > best) {
                best = v;
                float t = h01(hash32(h + 4));
                *col = t < 0.3f ? v3(0.75f, 0.85f, 1.0f) : t < 0.8f ? v3(1, 1, 1) : v3(1.0f, 0.85f, 0.65f);
            }
        }
    return best;
}

// clouds on a deck: x across (periodic in u), y the distance on the deck (1 / tan e)


// ------------------------------------------------------------------------------------------------ the cloud layer
// A slab of cumulus between CL0 and CL1 metres up, marched along the view.  Across the view its coordinate is the
// copy phase u (so the clouds repeat exactly with the picture, as anything at infinity must); along it, distance
// and height in metres.  Density: a coverage-thresholded fractal with a flat base and a rounded top; light: a short
// march toward the sun (Beer and powder), the sky's light from above, a silver lining toward the sun.
#define CL0 1400.0f
#define CL1 2700.0f
static float cloud_dens(float X, float y, float z, int cells, float cover) {
    float h = (y - CL0) / (CL1 - CL0);
    if (h <= 0 || h >= 1) return 0;
    const float Ls = 420;
    // the shape: big rounded masses (a low fractal) eroded by billows at the edges
    float n = 0.5f + 0.5f * fbm3_px(v3(X, z / Ls, y / Ls * 0.8f + 1.7f), 4, cells);
    float base = sstep(0.0f, 0.12f, h), top = sstep(1.0f, 0.35f, h);
    // the cloud thins with height: mass needed to reach up
    float d = (n - (1 - cover)) * 3 - (1 - base) - (1 - top) - 0.3f * h;
    if (d <= -0.15f) return 0;
    float er = fabsf(fbm3_px(v3(X * 4, z / Ls * 4, y / Ls * 4), 3, cells * 4));
    d -= 0.12f * er * (1 - sat(d * 4));
    return sat(d * 4);
}
static V3 cloud_march(V3 d, float u, V3 bg) {
    const Sky *S = &SC.sky;
    if (d.y < 0.012f) return bg;
    float t0 = CL0 / d.y, t1 = fminf(CL1 / d.y, 30000);
    if (t0 > 30000) return bg;
    const int cells = 2, N = 40;
    float cover = clampf(S->cloud_cover, 0, 1) * 0.5f + 0.22f;
    float X = u * cells;
    V3 sd = norm(S->atmo_sun.y < -0.5f ? S->sun_dir : S->sun_dir);
    float mu = dot(d, sd);
    // phase: forward lobe (silver lining) + broad back scatter
    float ph = 0.6f * (1 - 0.64f) / powf(1 + 0.64f - 1.6f * mu, 1.5f) + 0.4f * (1 - 0.04f) / powf(1.04f + 0.4f * mu, 1.5f);
    ph /= 4 * PI;
    V3 sunc = scl(S->sun_rad, S->night ? 0.3f : 1);   // moonlit clouds stay quiet beside the stars
    V3 skyup = add(S->ambient, scl(S->ambient, 0.3f));          // light from the sky above
    V3 skydn = scl(S->ground_col, 1.2f);                         // and from the land below
    // the low sun's glow on the undersides
    float se = asinf(clampf(norm(S->atmo_sun).y, -1, 1));
    float glow = sstep(0.2f, -0.06f, se) * (S->night ? 0.2f : 1);
    V3 glowc = scl(mul(SUN_T, v3(1, 0.5f, 0.3f)), ESUN * 0.04f * glow * S->atmo_gain);
    float dt = (t1 - t0) / N, jit = h01(hash32((uint32_t)(u * 4096) * 7919u + (uint32_t)(d.y * 65536)));
    float T = 1;
    V3 acc = vs(0);
    const float sigma = 0.004f * fmaxf(S->clouds, 0.05f) + 0.004f;
    for (int i = 0; i < N && T > 0.01f; i++) {
        float t = t0 + (i + jit) * dt;
        float y = d.y * t, z = d.z * t;
        float rho = cloud_dens(X, y, z, cells, cover);
        if (rho <= 0) continue;
        // toward the sun: three steps
        float od = 0;
        for (int k = 1; k <= 3; k++) {
            float s = 120.0f * k * k;
            float ys = y + sd.y * s, zs = z + sd.z * s;
            float Xs = X + sd.x * s / fmaxf(SC.st.k * fmaxf(z, 1), 1) * cells;
            od += cloud_dens(Xs, ys, zs, cells, cover) * sigma * 120.0f * (2 * k - 1);
        }
        float h = (y - CL0) / (CL1 - CL0);
        float beer = expf(-od) , powder = 1 - expf(-od * 2 - 0.3f);
        // single scattering, and the light scattered many times inside (a softer, deeper lobe)
        float ms = expf(-od * 0.22f) * 0.55f;
        V3 Ls = add(scl(sunc, (ph * beer * (0.35f + 0.65f * powder) * 4 * PI * 0.9f + ms * 0.5f)),
                    add(scl(skyup, 0.55f + 0.45f * h), scl(skydn, 1 - h)));
        Ls = add(Ls, scl(glowc, (1 - h) * (1 - h)));
        float a = 1 - expf(-rho * sigma * dt);
        acc = add(acc, scl(Ls, T * a));
        T *= 1 - a;
    }
    if (dot(S->cloud_col, S->cloud_col) > 0) acc = mul(acc, S->cloud_col);
    // far clouds fade into the haze of the sky behind them
    float fade = sstep(0.045f, 0.16f, d.y);
    return lerp3(bg, add(scl(bg, T), acc), fade);
}

static V3 sky_picture_raw(V3 d, float u) {
    const Sky *S = &SC.sky;
    V3 L = sky_radiance(d);
    float e = asinf(clampf(d.y, -1, 1));
    if (e < 0) return L;
    // stars and the Milky Way (behind everything, dimmed by the bright sky)
    const float U = NIGHT_U;
    float dark = sstep(2.5f * U, 0.1f * U, lum(L));
    if (S->stars > 0 && dark > 0) {
        V3 sc = vs(1);
        float st = star_layer(u, e, 14, 14 * SC.st.f / SC.st.period_px, 0.35f * S->stars, 0.55f, &sc);
        float st2 = star_layer(u, e, 40, 40 * SC.st.f / SC.st.period_px, 0.25f * S->stars, 0.4f, &sc);
        L = add(L, scl(sc, (st + st2 * 0.5f) * dark * 0.6f * (S->night ? 14 * U : 1)));
    }
    if (S->milky > 0 && dark > 0) {
        // a band across the sky the picture shows, its noise square in pixels (u's cells over a repeat, e's over f)
        float top = SC.st.f > 0 ? atanf(SC.st.hrow / SC.st.f) : 0.5f, asp = SC.st.f / fmaxf(SC.st.period_px, 1);
        float band = expf(-sq((e - top * (0.62f + 0.18f * sinf(u * TAU))) / (0.22f * top)));
        float n = fbm3_px(v3(u * 2, e * 2 * asp, 1.7f), 5, 2), dust = fbm3_px(v3(u * 4, e * 4 * asp, 4.1f), 4, 4);
        float m = band * sat(0.5f + n) * (1 - 0.7f * sstep(0.1f, 0.5f, dust));
        L = add(L, scl(v3(0.55f, 0.6f, 0.75f), m * S->milky * 0.05f * dark * (S->night ? 14 * U : 1)));
    }
    // the moon (one in every repeat)
    if (S->moon > 0) {
        float du = (u - S->moon_u);
        du -= roundf(du);
        float dx = du * SC.st.period_px, dy = (e - S->moon_e) * SC.st.f;
        float r = S->moon_size * SC.st.f, dd = sqrtf(dx * dx + dy * dy);
        float disc = sstep(r, r - 1.2f, dd);
        if (disc > 0) {
            float maria = fbm3(v3(dx / r * 1.5f, dy / r * 1.5f, 3), 4);
            float limb = sqrtf(fmaxf(0, 1 - sq(dd / r)));
            V3 mc = scl(v3(1.0f, 0.97f, 0.9f), (0.75f + 0.25f * limb) * (0.85f - 0.25f * sstep(0.0f, 0.4f, maria)));
            L = lerp3(L, scl(mc, S->moon * 2.5f * (S->night ? 30 * U : 1)), disc);
        }
        float halo = expf(-dd / (r * 3.5f)) * 0.25f + expf(-dd / (r * 1.3f)) * 0.3f;
        L = add(L, scl(v3(0.75f, 0.82f, 1.0f), halo * S->moon * 0.12f * (S->night ? 30 * U : 1) * (1 - disc)));
    }
    // the sun's disc (one in every repeat), when asked for
    if (S->sun_disc > 0) {
        V3 as = norm(S->atmo_sun);
        float se = asinf(as.y);
        float du = u - 0.5f;
        du -= roundf(du);
        float dx = du * SC.st.period_px, dy = (e - se) * SC.st.f;
        float r = S->sun_size * SC.st.f * 2.5f, dd = sqrtf(dx * dx + dy * dy);
        L = add(L, scl(SUN_T, (sstep(r, r - 1.5f, dd) * 40 + expf(-dd / (r * 2)) * 2.5f) * S->sun_disc));
    }
    // clouds: a lit, volumetric layer (one in every repeat: its across-coordinate is the copy phase u)
    if (S->clouds > 0) L = cloud_march(d, u, L);
    return L;
}

// ------------------------------------------------------------------------------------------------- the sky, baked
// What the picture's sky shows depends only on the elevation and the copy phase, so it is computed once, on a grid
// twice as fine as the picture's pixels (stars stay sharp), and looked up.  Directions outside it are computed.
static V3 *TAB;
static int TU, TE;
static float TE0, TE1;
void sky_bake(void) {
    free(TAB); TAB = 0;
    const Stereo *st = &SC.st;
    if (st->f <= 0 || st->period_px <= 0) return;
    float top = atanf(st->hrow / st->f), bot = atanf((st->H - st->hrow) / st->f);
    TE0 = -0.03f; TE1 = fmaxf(top, bot) + 0.06f;
    TU = (int)ceilf(st->period_px * 2);
    TE = (int)ceilf((TE1 - TE0) * st->f * 2) + 2;
    if ((long)TU * TE > 40000000L) return;
    TAB = malloc(sizeof(V3) * TU * TE);
#pragma omp parallel for schedule(dynamic, 4)
    for (int j = 0; j < TE; j++) {
        float e = TE0 + (TE1 - TE0) * j / (TE - 1);
        for (int i = 0; i < TU; i++) {
            float u = (float)i / TU;
            // the frame direction with this elevation, toward the middle of the view
            V3 d = v3(0, sinf(e), cosf(e));
            TAB[j * TU + i] = sky_picture_raw(d, u);
        }
    }
}
V3 sky_picture(V3 d, float u) {
    float e = asinf(clampf(d.y, -1, 1));
    if (!TAB || e < TE0 || e > TE1) return sky_picture_raw(d, u);
    float fu = (u - floorf(u)) * TU, fe = (e - TE0) / (TE1 - TE0) * (TE - 1);
    int i0 = (int)floorf(fu), j0 = (int)floorf(fe);
    float tu = fu - i0, te = fe - j0;
    i0 %= TU; int i1 = (i0 + 1) % TU;
    if (j0 >= TE - 1) { j0 = TE - 2; te = 1; }
    V3 a = lerp3(TAB[j0 * TU + i0], TAB[j0 * TU + i1], tu), b = lerp3(TAB[(j0 + 1) * TU + i0], TAB[(j0 + 1) * TU + i1], tu);
    return lerp3(a, b, te);
}
