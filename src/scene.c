// scene.c - A SCENE AS TEXT: one thing per line, in metres and plain words.  The scene is read twice: first the
// settings (picture, camera, light, stereo) and the depths things stand at, so the stereo fit is known; then every
// thing is built.  A line that cannot be read is reported with its number and skipped: one mistake never costs the
// whole picture.  docs/scenes.md lists every word.
#include "assets.h"
#include <ctype.h>
#include <strings.h>

#define MAXKV 32
typedef struct {
    char word[32];
    int nkv;
    char key[MAXKV][24], val[MAXKV][128];
    char plain[4][64];
    int nplain;
    int line;
    int used[MAXKV];
} Line;

static int LINE_NO;
static const char *FILE_DIR = "";

// ----------------------------------------------------------------------------------------------------- parsing
static void lower(char *s) { for (; *s; s++) *s = (char)tolower((unsigned char)*s); }
static int parse_line(char *s, Line *L) {
    memset(L, 0, sizeof *L);
    // comments: '#' at the start of a word
    for (char *p = s; *p; p++)
        if (*p == '#' && (p == s || isspace((unsigned char)p[-1]))) { *p = 0; break; }
    char *tok = strtok(s, " \t\r\n");
    if (!tok) return 0;
    snprintf(L->word, sizeof L->word, "%s", tok);
    lower(L->word);
    while ((tok = strtok(0, " \t\r\n"))) {
        char *eq = strchr(tok, '=');
        if (eq && L->nkv < MAXKV) {
            *eq = 0;
            snprintf(L->key[L->nkv], 24, "%s", tok);
            lower(L->key[L->nkv]);
            snprintf(L->val[L->nkv], 128, "%s", eq + 1);
            L->nkv++;
        } else if (L->nplain < 4) {
            snprintf(L->plain[L->nplain++], 64, "%s", tok);
        }
    }
    return 1;
}
static const char *get(Line *L, const char *k) {
    for (int i = 0; i < L->nkv; i++) if (!strcmp(L->key[i], k)) { L->used[i] = 1; return L->val[i]; }
    return 0;
}
// a length with an optional unit (cm, m, km); also plain numbers and fractions like 1/7.5
static float num(const char *s, int *ok) {
    char *e;
    float v = strtof(s, &e);
    if (e == s) { if (ok) *ok = 0; return 0; }
    if (*e == '/') { float d = strtof(e + 1, &e); v = d != 0 ? v / d : v; }
    if (!strcasecmp(e, "cm")) v *= 0.01f;
    else if (!strcasecmp(e, "mm")) v *= 0.001f;
    else if (!strcasecmp(e, "km")) v *= 1000;
    else if (!strcasecmp(e, "in") || !strcmp(e, "\"")) v *= 0.0254f;
    else if (!strcasecmp(e, "m") || !strcasecmp(e, "deg") || !strcasecmp(e, "%") || !*e) { if (*e == '%') v *= 0.01f; }
    else { if (ok) *ok = 0; return v; }
    if (ok) *ok = 1;
    return v;
}
static float getf(Line *L, const char *k, float def) {
    const char *v = get(L, k);
    if (!v) return def;
    int ok;
    float x = num(v, &ok);
    if (!ok) { say("error", "line %d: %s=%s is not a number; %g used", L->line, k, v, def); return def; }
    return x;
}
static int geti(Line *L, const char *k, int def) { return (int)lroundf(getf(L, k, (float)def)); }
// up to 3 numbers separated by commas
static int getv(Line *L, const char *k, float *out, int n) {
    const char *v = get(L, k);
    if (!v) return 0;
    char buf[128];
    snprintf(buf, sizeof buf, "%s", v);
    int m = 0;
    for (char *t = strtok(buf, ","); t && m < n; t = strtok(0, ",")) out[m++] = num(t, 0);
    return m;
}

typedef struct { const char *name; uint32_t hex; } NamedColour;
static const NamedColour COLOURS[] = {
    {"white", 0xffffff}, {"black", 0x000000}, {"grey", 0x808080}, {"gray", 0x808080}, {"red", 0xc8202a},
    {"crimson", 0x9a1030}, {"orange", 0xf08020}, {"amber", 0xffb030}, {"yellow", 0xf5d03a}, {"gold", 0xffcf70},
    {"lime", 0x9ad040}, {"green", 0x3a8a30}, {"olive", 0x707a30}, {"teal", 0x208080}, {"cyan", 0x40c8e0},
    {"sky", 0x80b8f0}, {"blue", 0x3050c0}, {"navy", 0x1a2a60}, {"purple", 0x7030a0}, {"violet", 0x9a60e0},
    {"pink", 0xf0a0c0}, {"magenta", 0xd030a0}, {"brown", 0x6a4628}, {"tan", 0xc8a878}, {"cream", 0xf2e8cc},
    {"ivory", 0xfff8e8}, {"silver", 0xd0d0d0}, {"copper", 0xd08050}, {"bronze", 0xb08850}, {"warm", 0xffc080},
    {"cool", 0xc0d8ff}, {"candle", 0xffa040}, {"moon", 0xc8d8ff}, {"firefly", 0xd0ff60},
};
static int colour(const char *s, V3 *c) {
    if (!s) return 0;
    if (s[0] == '#' && strlen(s) == 7) {
        uint32_t h = (uint32_t)strtoul(s + 1, 0, 16);
        *c = v3(powf(((h >> 16) & 255) / 255.f, 2.2f), powf(((h >> 8) & 255) / 255.f, 2.2f), powf((h & 255) / 255.f, 2.2f));
        return 1;
    }
    float r, g, b;
    if (sscanf(s, "%f,%f,%f", &r, &g, &b) == 3) { *c = v3(r, g, b); return 1; }
    for (size_t i = 0; i < sizeof COLOURS / sizeof *COLOURS; i++)
        if (!strcasecmp(s, COLOURS[i].name)) {
            uint32_t h = COLOURS[i].hex;
            *c = v3(powf(((h >> 16) & 255) / 255.f, 2.2f), powf(((h >> 8) & 255) / 255.f, 2.2f), powf((h & 255) / 255.f, 2.2f));
            return 1;
        }
    return 0;
}
static V3 getc_(Line *L, const char *k, V3 def) {
    const char *v = get(L, k);
    V3 c;
    if (!v) return def;
    if (colour(v, &c)) return c;
    say("error", "line %d: %s=%s is not a colour; the default used", L->line, k, v);
    return def;
}
// a material by name, or a coloured variant of it
static int getmat(Line *L, const char *def) {
    const char *v = get(L, "material");
    int m = -1;
    if (v) {
        m = mat_find(v);
        if (m < 0) {
            const char *s = mat_suggest(v);
            say("error", "line %d: no material \"%s\"%s%s%s; %s used", L->line, v, s ? " (did you mean \"" : "", s ? s : "", s ? "\"?)" : "", def ? def : "the default");
        }
    }
    if (m < 0 && def) m = mat_find(def);
    if (m < 0) m = 0;
    const char *cs = get(L, "color");
    if (!cs) cs = get(L, "colour");
    V3 c;
    if (cs && colour(cs, &c)) {
        char nm[40];
        snprintf(nm, sizeof nm, "%.20s %s", SC.mat[m].name, cs);
        int k = mat_find(nm);
        if (k < 0) {
            Material mm = SC.mat[m];
            snprintf(mm.name, sizeof mm.name, "%.31s", nm);
            mm.color = c; mm.color2 = scl(c, 0.6f);
            if (maxc(mm.emit) > 0) mm.emit = scl(c, maxc(mm.emit));
            k = mat_add(&mm);
        }
        m = k;
    }
    return m;
}
static void unused(Line *L) {
    for (int i = 0; i < L->nkv; i++)
        if (!L->used[i]) say("error", "line %d: \"%s\" does not know %s=; left out", L->line, L->word, L->key[i]);
}

// ------------------------------------------------------------------------------------------------- the settings
typedef struct {
    int W, H, spp, quality_set;
    float cam_h, fov, horizon;
    float period, depth;        // infinity's repeat (share of the width), near / far separation ratio
    int period_set;
    float disp_w, view, ipd;    // the display: picture width as shown, viewing distance, eye spacing (metres)
    float znear;                // nearest depth that must fuse (0: found)
    float zthing;               // the nearest thing
    int ground;
} Settings;
static Settings ST;

static V3 sun_from(float az_deg, float el_deg) {
    float az = az_deg * PI / 180, el = el_deg * PI / 180;
    return norm(v3(sinf(az) * cosf(el), sinf(el), -cosf(az) * cosf(el)));
}

static void mood(const char *m) {
    Sky *S = &SC.sky;
    Fog *F = &SC.fog;
    Look *K = &SC.look;
    S->clouds = 0.5f; S->cloud_cover = 0.4f; S->stars = 0; S->milky = 0; S->moon = 0; S->night = 0; S->glow = 0;
    S->atmo_sun = vs(0); S->atmo_gain = 1; S->sun_rad = vs(0); S->tint = vs(1); S->turbidity = 2.5f;
    F->density = 0.0015f; F->height = 40; F->mist = 0; F->color = vs(1); F->anisotropy = 0.6f; F->shafts = 1;
    K->warmth = 0; K->bloom = 0.04f; K->contrast = 1; K->saturation = 1; K->exposure = 0; K->punch = 0.8f; K->lamps = 1;
    if (!strcasecmp(m, "day")) {
        S->sun_dir = sun_from(35, 48); S->clouds = 0.7f; S->cloud_cover = 0.35f; F->density = 0.0006f;
    } else if (!strcasecmp(m, "golden")) {
        S->sun_dir = sun_from(160, 9); S->turbidity = 3.5f; F->density = 0.004f; F->height = 30;
        F->color = v3(1, 0.84f, 0.62f); K->warmth = 0.4f; K->bloom = 0.06f; S->clouds = 0.4f; S->cloud_cover = 0.25f;
    } else if (!strcasecmp(m, "sunset")) {
        S->sun_dir = sun_from(172, 3); S->turbidity = 4; S->glow = 0.6f; S->clouds = 0.8f; S->cloud_cover = 0.3f;
        F->density = 0.003f; F->color = v3(1, 0.85f, 0.7f); K->warmth = 0.45f; K->bloom = 0.07f; K->saturation = 1.08f;
    } else if (!strcasecmp(m, "dusk")) {
        S->atmo_sun = sun_from(185, -3.5f); S->atmo_gain = 1.5f; S->sun_dir = sun_from(30, 28);
        S->sun_rad = v3(0.25f, 0.22f, 0.45f); S->stars = 0.5f; S->clouds = 0.8f; S->cloud_cover = 0.4f; S->glow = 0.3f;
        F->density = 0.002f; F->color = v3(0.85f, 0.8f, 1.0f); K->bloom = 0.08f; K->saturation = 1.05f; K->lamps = 0.3f;
        S->night = 1;
    } else if (!strcasecmp(m, "night")) {
        S->atmo_sun = vs(0); S->atmo_gain = 0; S->tint = v3(0.7f, 0.85f, 1.25f); K->exposure = -2.0f;
        S->sun_dir = sun_from(25, 38); S->sun_rad = v3(0.05f, 0.065f, 0.11f);
        S->stars = 1; S->milky = 0.6f; S->moon = 1; S->moon_u = 0.5f; S->moon_e = 0; S->moon_size = 0.011f;
        S->clouds = 0.35f; S->cloud_cover = 0.3f; S->night = 1;
        F->density = 0.0015f; F->color = v3(0.7f, 0.8f, 1.0f); K->bloom = 0.09f; K->contrast = 1.03f; K->punch = 0.9f; K->saturation = 0.85f; K->warmth = -0.3f; K->lamps = 0.08f;
    } else if (!strcasecmp(m, "mist")) {
        S->sun_dir = sun_from(150, 20); S->turbidity = 6; F->density = 0.02f; F->height = 15; F->mist = 0.04f; F->mist_h = 1.5f;
        S->clouds = 0.9f; S->cloud_cover = 0.7f; K->punch = 0.5f; K->saturation = 0.9f;
    } else if (!strcasecmp(m, "storybook")) {
        // the blue hour of a storybook: a deep sky full of stars, a last glow low over the land, moonlight from behind
        S->atmo_sun = sun_from(180, -5.5f); S->atmo_gain = 0.55f; S->sun_dir = sun_from(25, 32);
        S->sun_rad = v3(0.1f, 0.11f, 0.2f); S->clouds = 0.6f; S->cloud_cover = 0.3f; S->cloud_height = 0.3f;
        S->stars = 1; S->milky = 0.8f; S->moon = 1; S->moon_u = 0.5f; S->moon_e = 0; S->moon_size = 0.013f;
        S->glow = 0.4f; S->night = 1; S->tint = v3(0.8f, 0.88f, 1.3f);
        F->density = 0.0015f; F->color = v3(0.8f, 0.85f, 1.0f); K->bloom = 0.1f; K->saturation = 1.15f; K->lamps = 0.2f;
        K->exposure = -1.0f; K->punch = 0.9f;
    } else if (!strcasecmp(m, "studio")) {
        // a soft key from the front left, the sky as fill, no haze: for showing one thing
        S->sun_dir = sun_from(-40, 42); S->clouds = 0; S->cloud_cover = 0; S->turbidity = 6; S->tint = v3(1.0f, 0.98f, 0.95f);
        F->density = 0; F->shafts = 0; K->punch = 0.6f; K->bloom = 0.03f; S->sun_size = 0.05f;
    } else say("error", "line %d: no look \"%s\" (day, golden, sunset, dusk, night, mist, storybook, studio); golden used", LINE_NO, m);
}

static void quality(const char *q) {
    if (!strcasecmp(q, "draft")) ST.spp = 8;
    else if (!strcasecmp(q, "good")) ST.spp = 32;
    else if (!strcasecmp(q, "best")) ST.spp = 128;
    else { int ok; float v = num(q, &ok); if (ok && v >= 1) ST.spp = (int)v; else say("error", "line %d: quality is draft, good, best or a number of samples", LINE_NO); }
    ST.quality_set = 1;
}

// the depth a thing at=x,z (or x,y,z) stands at
static int at_of(Line *L, V3 *p, int *has_y) {
    float a[3];
    int n = getv(L, "at", a, 3);
    *has_y = 0;
    if (n == 2) { *p = v3(a[0], 0, a[1]); return 1; }
    if (n == 3) { *p = v3(a[0], a[1], a[2]); *has_y = 1; return 1; }
    *p = v3(0, 0, 10);
    return 0;
}

static int is_thing(const char *w) {
    static const char *T[] = {"tree", "bush", "rock", "house", "lantern", "lamp", "sphere", "box", "cylinder", "cone",
                              "fern", "flower", "mushroom", "boulder", "model", 0};
    for (int i = 0; T[i]; i++) if (!strcmp(w, T[i])) return 1;
    return 0;
}

// pass 1: settings, and the nearest depth anything stands at
static void pass1(Line *L) {
    const char *w = L->word;
    if (!strcmp(w, "picture")) {
        if (L->nplain >= 2) { ST.W = atoi(L->plain[0]); ST.H = atoi(L->plain[1]); }
        ST.W = geti(L, "width", ST.W); ST.H = geti(L, "height", ST.H);
    } else if (!strcmp(w, "quality")) { if (L->nplain) quality(L->plain[0]); }
    else if (!strcmp(w, "camera")) {
        ST.cam_h = getf(L, "height", ST.cam_h); ST.fov = getf(L, "fov", ST.fov); ST.horizon = getf(L, "horizon", ST.horizon);
    } else if (!strcmp(w, "stereo")) {
        if (get(L, "period")) ST.period_set = 1;
        ST.period = getf(L, "period", ST.period); ST.depth = getf(L, "depth", ST.depth); ST.znear = getf(L, "near", ST.znear);
        SC.dir.alloc = getf(L, "allocate", SC.dir.alloc); SC.dir.round = getf(L, "round", SC.dir.round);
        SC.dir.gmax = getf(L, "round_max", SC.dir.gmax);
        const char *dv = get(L, "director");
        if (dv && (!strcasecmp(dv, "off") || !strcmp(dv, "0") || !strcasecmp(dv, "no"))) { SC.dir.alloc = 0; SC.dir.round = 0; }
    } else if (!strcmp(w, "display")) {
        // the picture as it will be seen: its width (or a screen's diagonal), and how far the eyes are from it
        float d = getf(L, "diagonal", 0);
        if (d > 0) ST.disp_w = d * 16 / sqrtf(16 * 16 + 9 * 9);     // a 16:9 screen the picture fills
        ST.disp_w = getf(L, "width", ST.disp_w);
        ST.view = getf(L, "distance", ST.view);
        ST.ipd = getf(L, "eyes", ST.ipd);
    } else if (!strcmp(w, "ground")) {
        ST.ground = !(L->nplain && !strcasecmp(L->plain[0], "none"));
    } else if (is_thing(w)) {
        V3 p; int hy;
        if (at_of(L, &p, &hy) && p.z > 0.3f) ST.zthing = fminf(ST.zthing, p.z);
    }
    for (int i = 0; i < L->nkv; i++) L->used[i] = 0;
}

// ------------------------------------------------------------------------------------------------------ pass 2
typedef struct { int mat, kind, blades; float hscale; } ScatterUser;
static void cb_grass(V3 b, float s, float r, int seed, void *u) { (void)r; ScatterUser *su = u; asset_grass_clump(b, s, su->blades, seed, su->mat); }
static void cb_flower(V3 b, float s, float r, int seed, void *u) { (void)r; ScatterUser *su = u; asset_flower(b, s, seed, su->mat); }
static void cb_fern(V3 b, float s, float r, int seed, void *u) { (void)r; ScatterUser *su = u; asset_fern(b, s, seed, su->mat); }
static void cb_rock(V3 b, float s, float r, int seed, void *u) { ScatterUser *su = u; asset_rock(b, s, r, seed, su->mat); }
static void cb_bush(V3 b, float s, float r, int seed, void *u) { (void)r; ScatterUser *su = u; asset_bush(b, s, seed, su->mat); }
static void cb_reeds(V3 b, float s, float r, int seed, void *u) { (void)r; (void)u; asset_reeds(b, s, seed); }
static void cb_lily(V3 b, float s, float r, int seed, void *u) { (void)r; ScatterUser *su = u; asset_lilypad(b, s, seed, su->mat); }
static void cb_mush(V3 b, float s, float r, int seed, void *u) { (void)r; (void)u; asset_mushroom(b, s, seed); }
static void cb_tree(V3 b, float s, float r, int seed, void *u) { ScatterUser *su = u; asset_tree(su->kind, b, s, r, seed, su->mat, -1); }

static int SEEDC = 1;
static int seed_of(Line *L) { return geti(L, "seed", 0) ? geti(L, "seed", 0) * 7919 + 17 : (SEEDC++ * 104729 + SC.seed * 31); }

// a placed thing, n_per_repeat times across the repeat (each its own seed)
// A thing wider than the repeat at its depth would run into its own copies (they make one solid wall that cannot
// be fused).  Its width is measured in copy coordinates (repeats), over every vertex it made; if it spans more than
// FIT of a repeat it is shrunk about its base until it fits.
#define FIT 0.9f
static int LIGHTS_BEFORE;
static float c_span(int v0, int v1) {
    float lo = 1e30f, hi = -1e30f;
    // only what the picture shows counts (a tall tree's crown above the frame may be as wide as it likes)
    const Stereo *st = &SC.st;
    float up = st->hrow / st->f * 1.02f, dn = (st->H - st->hrow) / st->f * 1.02f;
    for (int i = v0; i < v1; i++) {
        V3 p = SC.vert[i].p;
        float z = fmaxf(p.z, 0.1f);
        if (p.y > st->cam_h + z * up || p.y < st->cam_h - z * dn) continue;
        float c = copy_coord(p);
        lo = fminf(lo, c); hi = fmaxf(hi, c);
    }
    return hi > lo ? hi - lo : 0;
}
static void fit_thing(Line *L, int v0, int o0, V3 base) {
    int v1 = SC.nv;
    if (v1 <= v0) return;
    float span = c_span(v0, v1);
    // foliage may reach into its copies' (a canopy that joins its neighbours fuses as one band); solid things not
    float fit = !strcmp(L->word, "tree") || !strcmp(L->word, "bush") ? 1.1f : FIT;
    if (span <= fit) return;
    const char *f = get(L, "fit");
    if (f && !strcasecmp(f, "keep")) {
        say("warning", "line %d: \"%s\" is %.1f repeats wide at %.0f m: its copies run into each other (fit=keep)", L->line, L->word, span, base.z);
        return;
    }
    float total = 1;
    for (int it = 0; it < 6 && span > fit; it++) {
        float s = fit / span * 0.98f;
        total *= s;
        for (int i = v0; i < v1; i++) SC.vert[i].p = add(base, scl(sub(SC.vert[i].p, base), s));
        span = c_span(v0, v1);
    }
    for (int o = o0; o < SC.nobj; o++) {
        Object *ob = &SC.obj[o];
        ob->bmin = vs(1e30f); ob->bmax = vs(-1e30f);
        for (int t = ob->t0; t < ob->t1; t++)
            for (int k = 0; k < 3; k++) {
                V3 q = SC.vert[SC.tri[t * 3 + k]].p;
                ob->bmin = v3(fminf(ob->bmin.x, q.x), fminf(ob->bmin.y, q.y), fminf(ob->bmin.z, q.z));
                ob->bmax = v3(fmaxf(ob->bmax.x, q.x), fmaxf(ob->bmax.y, q.y), fmaxf(ob->bmax.z, q.z));
            }
        ob->scale *= total;
    }
    for (int i = 0; i < SC.nlight; i++)
        if (i >= LIGHTS_BEFORE) { SC.light[i].p = add(base, scl(sub(SC.light[i].p, base), total)); SC.light[i].r *= total; }
    say("fixed", "line %d: \"%s\" at %.0f m was wider than the repeat there (%.2f m): shrunk to %.0f%%; place it deeper, or make the picture's repeat wider (stereo period=), to keep its size",
        L->line, L->word, base.z, period_m(base.z), total * 100);
}
typedef void (*place_fn)(Line *L, V3 p, int seed);
static void place(Line *L, place_fn fn) {
    V3 p; int hy;
    if (!at_of(L, &p, &hy)) say("warning", "line %d: \"%s\" has no at=x,z; put at 0,10", L->line, L->word);
    int n = geti(L, "count", 1);
    if (n < 1) n = 1;
    if (n > 16) n = 16;
    int seed = seed_of(L);
    for (int i = 0; i < n; i++) {
        V3 q = p;
        if (n > 1) q.x = p.x + ((i + 0.5f) / n - 0.5f) * period_m(p.z);
        if (!hy) q.y = terrain_h(q.x, q.z);
        if (q.z - SC.st.z0 < 0.3f) { say("warning", "line %d: \"%s\" at %.1f m is nearer than the picture can show; left out", L->line, L->word, q.z); return; }
        int v0 = SC.nv, o0 = SC.nobj;
        LIGHTS_BEFORE = SC.nlight;
        MB_GROUP = SC.dir.ngroup++;           // one placed thing: the director shapes it as one
        fn(L, q, seed + i * 7);
        MB_GROUP = -1;
        if (n == 1) fit_thing(L, v0, o0, q);
    }
}

static void p_tree(Line *L, V3 p, int seed) {
    const char *s = get(L, "species");
    if (!s) s = get(L, "kind");
    int sp = s ? tree_species(s) : TREE_OAK;
    if (sp < 0) { say("error", "line %d: no tree \"%s\" (oak, pine, birch, cypress, willow, tall pine, dead, blossom); oak used", L->line, s); sp = TREE_OAK; }
    float h = getf(L, "height", sp == TREE_TALLPINE ? 18 : 9);
    int lm = get(L, "leaves") ? mat_find(get(L, "leaves")) : -1;
    asset_tree(sp, p, h, getf(L, "turn", 0) * PI / 180, seed, lm, get(L, "material") ? getmat(L, "bark") : -1);
}
static void p_bush(Line *L, V3 p, int seed) { asset_bush(p, getf(L, "size", 1), seed, get(L, "material") || get(L, "color") ? getmat(L, "leaves") : -1); }
static void p_rock(Line *L, V3 p, int seed) { asset_rock(p, getf(L, "size", 1), getf(L, "turn", 0) * PI / 180, seed, getmat(L, "rock")); }
static void p_fern(Line *L, V3 p, int seed) { asset_fern(p, getf(L, "size", 0.6f), seed, -1); }
static void p_flower(Line *L, V3 p, int seed) { asset_flower(p, getf(L, "height", 0.3f), seed, getmat(L, "petals")); }
static void p_mush(Line *L, V3 p, int seed) { asset_mushroom(p, getf(L, "size", 0.1f), seed); }
static void p_house(Line *L, V3 p, int seed) {
    float per = period_m(p.z);
    float w = getf(L, "width", fminf(per * 0.6f, 7)), d = getf(L, "depth", w * 0.8f), h = getf(L, "height", w * 1.05f);
    if (w > per * 0.95f && !(get(L, "fit") && !strcasecmp(get(L, "fit"), "keep"))) {
        float s = per * 0.9f / w;
        say("fixed", "line %d: the house was %.1fx too wide for the repeat at %.0f m (%.1f m): shrunk to fit", L->line, w / (per * 0.9f), p.z, per);
        w *= s; d *= s; h *= s;
    }
    const char *style = get(L, "style");
    HOUSE_LIT = getf(L, "lit", -1);
    asset_house(p, w, d, h, getf(L, "turn", 0) * PI / 180, style ? style : "village", seed);
    HOUSE_LIT = -1;
}
static void p_lantern(Line *L, V3 p, int seed) {
    asset_lantern(p, getf(L, "height", 1.6f), getc_(L, "color", v3(1, 0.55f, 0.2f)), getf(L, "brightness", 1), seed);
}
static void p_lamp(Line *L, V3 p, int seed) {
    (void)seed;
    asset_lamp_light(p, getf(L, "radius", 0.05f), getc_(L, "color", v3(1, 0.6f, 0.3f)), getf(L, "brightness", 1), !(get(L, "bulb") && !strcasecmp(get(L, "bulb"), "no")));
}
static void p_shape(Line *L, V3 p, int seed) {
    (void)seed;
    const char *w = L->word;
    int m = getmat(L, "stone");
    char nm[48];
    snprintf(nm, sizeof nm, "%s", get(L, "name") ? get(L, "name") : w);
    mb_begin_object(nm, 0);
    float rot = getf(L, "turn", 0) * PI / 180;
    SC.obj[SC.nobj - 1].pos = p; SC.obj[SC.nobj - 1].rot = rot; SC.obj[SC.nobj - 1].scale = 1;
    mb_set_xf(xf_trs(p, rot, 1));
    mb_material(m);
    if (!strcmp(w, "sphere")) { float r = getf(L, "radius", 0.5f); mb_sphere(v3(0, r, 0), r, 64); }
    else if (!strcmp(w, "box")) {
        float s[3] = {1, 1, 1};
        int n = getv(L, "size", s, 3);
        if (n == 1) s[1] = s[2] = s[0];
        mb_box(v3(-s[0] / 2, 0, -s[2] / 2), v3(s[0] / 2, s[1], s[2] / 2));
    } else {
        float r = getf(L, "radius", 0.5f), h = getf(L, "height", 1);
        mb_cylinder(v3(0, 0, 0), v3(0, h, 0), r, !strcmp(w, "cone") ? 0 : r, 48, 3);
    }
    mb_end_object();
}

// an imported model (glTF, glb or OBJ): size= its largest dimension in metres (0: the file's own units)
static void p_model(Line *L, V3 p, int seed) {
    (void)seed;
    const char *f = get(L, "file");
    if (!f && L->nplain) f = L->plain[0];
    if (!f) { say("error", "line %d: model needs file=path (a .gltf, .glb or .obj)", L->line); return; }
    char path[1200];
    if (f[0] == '/') snprintf(path, sizeof path, "%s", f); else snprintf(path, sizeof path, "%s%s", FILE_DIR, f);
    char err[256] = "";
    int mo = get(L, "material") || get(L, "color") || get(L, "colour") ? getmat(L, "plastic") : -1;
    int n = import_model(path, p, getf(L, "size", 2), getf(L, "turn", 0) * PI / 180, mo, err, sizeof err);
    if (n < 0) say("error", "line %d: %s", L->line, err);
    else say("note", "line %d: %s", L->line, err);
}

static void scatter_line(Line *L) {
    const char *w = L->word;
    float from = getf(L, "from", SC.st.zmin_fit), to = getf(L, "to", from + 20);
    int seed = seed_of(L);
    ScatterUser su = {-1, 0, 14, 1};
    float dens, lo, hi;
    scatter_fn fn = 0;
    int water = 0;
    char nm[32];
    snprintf(nm, sizeof nm, "%s", w);
    if (!strcmp(w, "grass")) {
        float h = getf(L, "height", 0.35f);
        dens = getf(L, "density", 1) * 50; lo = h * 0.6f; hi = h * 1.2f; fn = cb_grass;
        su.mat = getmat(L, "grass");
        su.blades = geti(L, "blades", 14);
        // far grass in bigger, sparser clumps: the ground's texture carries the rest
        float split = fminf(to, from + 15);
        mb_begin_object("grass", 0);
        int n = scatter(from, split, dens, lo, hi, seed, 0, fn, &su);
        if (to > split) n += scatter(split, to, dens * 0.25f, lo * 1.4f, hi * 1.6f, seed + 1, 0, fn, &su);
        mb_end_object();
        say("note", "line %d: %d grass clumps from %.0f to %.0f m", L->line, n, from, to);
        return;
    } else if (!strcmp(w, "flowers")) {
        float h = getf(L, "height", 0.3f);
        dens = getf(L, "density", 1) * 4; lo = h * 0.8f; hi = h * 1.2f; fn = cb_flower;
        const char *c = get(L, "color");
        if (!c) c = get(L, "colour");
        su.mat = !c || !strcasecmp(c, "white") ? mat_find("petals") : !strcasecmp(c, "yellow") ? mat_find("yellow petals") :
                 !strcasecmp(c, "pink") ? mat_find("pink petals") : !strcasecmp(c, "red") ? mat_find("red petals") :
                 !strcasecmp(c, "blue") ? mat_find("blue petals") : getmat(L, "petals");
    } else if (!strcmp(w, "ferns")) { float s = getf(L, "size", 0.6f); dens = getf(L, "density", 1) * 0.6f; lo = s * 0.7f; hi = s * 1.2f; fn = cb_fern; }
    else if (!strcmp(w, "rocks") || !strcmp(w, "stones")) { float s = getf(L, "size", 0.5f); dens = getf(L, "density", 1) * 0.1f; lo = s * 0.4f; hi = s * 1.3f; fn = cb_rock; su.mat = getmat(L, "rock"); }
    else if (!strcmp(w, "bushes")) { float s = getf(L, "size", 1); dens = getf(L, "density", 1) * 0.05f; lo = s * 0.7f; hi = s * 1.3f; fn = cb_bush; su.mat = get(L, "material") ? getmat(L, "leaves") : -1; }
    else if (!strcmp(w, "reeds")) { float s = getf(L, "height", 1.2f); dens = getf(L, "density", 1) * 0.8f; lo = s * 0.7f; hi = s * 1.2f; fn = cb_reeds; water = -1; }
    else if (!strcmp(w, "mushrooms")) { float s = getf(L, "size", 0.08f); dens = getf(L, "density", 1) * 0.5f; lo = s * 0.6f; hi = s * 1.4f; fn = cb_mush; }
    else if (!strcmp(w, "lilies")) { float s = getf(L, "size", 0.35f); dens = getf(L, "density", 1) * 1.2f; lo = s * 0.7f; hi = s * 1.3f; fn = cb_lily; water = 1; su.mat = getmat(L, "lily pad"); }
    else if (!strcmp(w, "forest") || !strcmp(w, "trees")) {
        const char *s = get(L, "species");
        su.kind = s ? tree_species(s) : TREE_PINE;
        if (su.kind < 0) { say("error", "line %d: no tree \"%s\"; pine used", L->line, s); su.kind = TREE_PINE; }
        float h = getf(L, "height", 12);
        dens = getf(L, "density", 1) * 0.02f; lo = h * 0.75f; hi = h * 1.2f; fn = cb_tree;
        su.mat = get(L, "leaves") ? mat_find(get(L, "leaves")) : -1;
        int n = scatter(from, to, dens, lo, hi, seed, 0, fn, &su);
        say("note", "line %d: %d trees from %.0f to %.0f m", L->line, n, from, to);
        return;
    } else return;
    mb_begin_object(nm, 0);
    int n = scatter(from, to, dens, lo, hi, seed, water, fn, &su);
    mb_end_object();
    say("note", "line %d: %d %s from %.0f to %.0f m", L->line, n, w, from, to);
}

static void fireflies(Line *L) {
    float from = getf(L, "from", SC.st.zmin_fit), to = getf(L, "to", from + 15);
    int n = geti(L, "count", 40);
    float h0 = getf(L, "low", 0.2f), h1 = getf(L, "high", 2.5f);
    V3 col = getc_(L, "color", v3(0.75f, 1.0f, 0.25f));
    float b = getf(L, "brightness", 1);
    Rng r = rng_seed(seed_of(L), 77);
    float z0 = SC.st.z0, a1 = sq(from - z0), a2 = sq(to - z0);
    for (int i = 0; i < n; i++) {
        float z = z0 + sqrtf(a1 + (a2 - a1) * rng_f(&r));
        float x = (rng_f(&r) - 0.5f) * period_m(z);
        float y = terrain_h(x, z) + h0 + (h1 - h0) * rng_f(&r);
        if (SC.water.on && z > SC.water.from) y = fmaxf(y, SC.water.level + h0);
        float s = 0.6f + 0.8f * rng_f(&r);
        // a glowing point a few times brighter than the lit scene around it, never more than a pixel or two
        float rad = fmaxf(0.008f * (0.7f + 0.6f * rng_f(&r)), 1.3f * (z - SC.st.z0) / SC.st.f);
        float bright = 20 * b * s;                                       // radiance of the ball (before the scene's lamp strength)
        asset_lamp_light(v3(x, y, z), rad, col, bright * PI * rad * rad, 1);
    }
    say("note", "line %d: %d fireflies", L->line, n);
}

// ------------------------------------------------------------------------------------------------- the studio
static WStage WS;               // the world's staging, when the scene has one
static int WORLD_ON;
const WStage *scene_world(void) { return WORLD_ON ? &WS : 0; }
static struct { int on, line; char path[1200]; float turn, size, w, d, h, zc, zfloor; } SHOW;

// a seamless sweep: the floor from near the camera, curving up into a wall behind the thing; joined across the repeat
static void studio_sweep(float z_start, float z_wall, float height, int mat) {
    float R = fminf(0.45f * (z_wall - SHOW.zc - SHOW.d / 2), 0.3f * height);
    R = fmaxf(R, 0.02f);
    enum { NP = 64 };
    V3 prof[NP + 1], nrm[NP + 1];
    int np = 0;
    // floor (8 pieces), the curve (24), the wall (8)
    for (int i = 0; i <= 8; i++) { float t = i / 8.0f; prof[np] = v3(0, 0, z_start + (z_wall - R - z_start) * t); nrm[np++] = v3(0, 1, 0); }
    for (int i = 1; i <= 24; i++) {
        float a = (PI / 2) * i / 24;
        prof[np] = v3(0, R - R * cosf(a), z_wall - R + R * sinf(a)); nrm[np++] = v3(0, cosf(a), -sinf(a));
    }
    for (int i = 1; i <= 8; i++) { float t = i / 8.0f; prof[np] = v3(0, R + (height - R) * t, z_wall); nrm[np++] = v3(0, 0, -1); }
    mb_begin_object("studio", OBJ_JOIN);
    mb_material(mat);
    int prev[2] = {-1, -1};
    for (int i = 0; i < np; i++) {
        float half = 0.65f * period_m(fmaxf(prof[i].z, SC.st.z0 + 0.05f)) + 0.05f;
        int a = mb_vert(v3(-half, prof[i].y, prof[i].z), nrm[i], 0, 0), b = mb_vert(v3(half, prof[i].y, prof[i].z), nrm[i], 0, 0);
        if (prev[0] >= 0) { mb_tri(prev[0], prev[1], b); mb_tri(prev[0], b, a); }
        prev[0] = a; prev[1] = b;
    }
    mb_end_object();
}

int scene_show(float *turn_deg, float *w, float *h, float *d, float *zc) {
    if (!SHOW.on) return 0;
    *turn_deg = SHOW.turn * 180 / PI; *w = SHOW.w; *h = SHOW.h; *d = SHOW.d; *zc = SHOW.zc;
    return 1;
}

static void show_line(Line *L) {
    get(L, "file"); get(L, "turn"); get(L, "size"); get(L, "backdrop");
    if (!SHOW.on || L->line != SHOW.line) return;
    char err[256] = "";
    int mo = get(L, "material") || get(L, "color") || get(L, "colour") ? getmat(L, "plastic") : -1;
    MB_GROUP = SC.dir.ngroup++;
    int n = import_model(SHOW.path, v3(0, 0, SHOW.zc), SHOW.size, SHOW.turn, mo, err, sizeof err);
    MB_GROUP = -1;
    if (n < 0) { say("error", "line %d: %s", L->line, err); return; }
    const char *bd = get(L, "backdrop");
    if (bd && !strcasecmp(bd, "none")) return;
    // the wall far enough behind to stand apart in depth, tall enough to fill the picture's top
    float zf = SHOW.zc - SHOW.d / 2, zw = fmaxf(SHOW.zc + SHOW.d * 1.5f, 2.2f * zf);
    float top = SC.st.cam_h + zw * SC.st.hrow / SC.st.f;
    int m = bd ? mat_find(bd) : -1;
    if (m < 0) m = mat_find("backdrop");
    {   // its pattern sized to the thing shown (a toy car and a statue get the same canvas, relative to them)
        Material bm = SC.mat[m];
        bm.scale = 0.1f * fmaxf(SHOW.h, SHOW.w);
        m = mat_add(&bm);
    }
    studio_sweep(SHOW.zfloor, zw, 1.3f * fmaxf(top, SHOW.h * 1.5f), m);
}

static void pass2(Line *L) {
    const char *w = L->word;
    LINE_NO = L->line;
    if (!strcmp(w, "picture") || !strcmp(w, "quality") || !strcmp(w, "camera") || !strcmp(w, "stereo") || !strcmp(w, "display")) {
        for (int i = 0; i < L->nkv; i++) L->used[i] = 1;   // read in pass 1
    } else if (!strcmp(w, "look") || !strcmp(w, "mood")) { /* applied before */ }
    else if (!strcmp(w, "sun")) {
        float az = getf(L, "azimuth", -999), el = getf(L, "elevation", -999);
        if (az > -999 || el > -999) {
            V3 d = SC.sky.sun_dir;
            float caz = atan2f(d.x, -d.z) * 180 / PI, cel = asinf(d.y) * 180 / PI;
            SC.sky.sun_dir = sun_from(az > -999 ? az : caz, el > -999 ? el : cel);
            if (!SC.sky.night) SC.sky.atmo_sun = vs(0);
        }
        float s = getf(L, "strength", 1);
        V3 c = getc_(L, "color", vs(-1));
        if (!SC.sky.night) { SC.sky.sun_rad = vs(0); sky_setup(); }   // the daylight follows the sun's height
        else if (SC.sky.atmo_gain < 0.5f) { SC.sky.atmo_sun = vs(0); SC.sky.atmo_gain = 0; sky_setup(); }  // moonlit sky follows the moon
        if (c.x >= 0) SC.sky.sun_rad = scl(c, lum(SC.sky.sun_rad) / fmaxf(lum(c), 1e-4f));
        SC.sky.sun_rad = scl(SC.sky.sun_rad, s);
    } else if (!strcmp(w, "sky")) {
        Sky *S = &SC.sky;
        S->clouds = getf(L, "clouds", S->clouds); S->cloud_cover = getf(L, "cover", S->cloud_cover);
        S->stars = getf(L, "stars", S->stars); S->milky = getf(L, "milky", S->milky); S->moon = getf(L, "moon", S->moon);
        S->sun_disc = getf(L, "sun_disc", S->sun_disc); S->glow = getf(L, "glow", S->glow);
        S->turbidity = getf(L, "haze", S->turbidity); S->cloud_height = getf(L, "cloud_band", S->cloud_height);
        float mp[2];
        if (getv(L, "moon_at", mp, 2) == 2) { S->moon_u = mp[0]; S->moon_e = mp[1] * PI / 180; }
        S->moon_size = getf(L, "moon_size", S->moon_size / (PI / 180)) * PI / 180;
        if (S->moon_size <= 0) S->moon_size = 0.011f;
        S->tint = getc_(L, "tint", S->tint);
        S->cloud_col = getc_(L, "cloud_color", S->cloud_col);
    } else if (!strcmp(w, "fog") || !strcmp(w, "air")) {
        Fog *F = &SC.fog;
        F->density = getf(L, "haze", F->density * 1000) / 1000; F->height = getf(L, "height", F->height);
        F->mist = getf(L, "mist", F->mist * 100) / 100; F->mist_h = getf(L, "mist_height", F->mist_h);
        F->shafts = getf(L, "shafts", F->shafts); F->color = getc_(L, "color", F->color);
        F->anisotropy = getf(L, "glow", F->anisotropy);
    } else if (!strcmp(w, "grade")) {
        Look *K = &SC.look;
        K->exposure = getf(L, "exposure", K->exposure); K->contrast = getf(L, "contrast", K->contrast);
        K->saturation = getf(L, "saturation", K->saturation); K->warmth = getf(L, "warmth", K->warmth);
        K->bloom = getf(L, "bloom", K->bloom); K->punch = getf(L, "punch", K->punch); K->lamps = getf(L, "lamps", K->lamps);
        K->lift = getc_(L, "lift", K->lift); K->gain = getc_(L, "gain", K->gain);
        K->grain = getf(L, "grain", K->grain);
    } else if (!strcmp(w, "drift")) {
        // the grade from the picture's left end to its right (a,b), and a pool of light on the middle copies; each
        // kept small enough between neighbouring copies for the eyes to fuse them
        Look *K = &SC.look;
        float v[2], G = 0.5f * SC.st.W / SC.st.period_px;   // copies from the middle to an end
        if (getv(L, "exposure", v, 2) == 2) { K->drift_ex[0] = v[0]; K->drift_ex[1] = v[1]; }
        if (getv(L, "warmth", v, 2) == 2) { K->drift_warm[0] = v[0]; K->drift_warm[1] = v[1]; }
        if (getv(L, "saturation", v, 2) == 2) { K->drift_sat[0] = v[0]; K->drift_sat[1] = v[1]; }
        K->drift_spot = getf(L, "spot", K->drift_spot); K->drift_spot_w = getf(L, "spot_width", K->drift_spot_w > 0 ? K->drift_spot_w : 1.5f);
        // the most the eyes take between neighbours: a quarter stop, 0.15 of warmth, 12% of saturation
        float lim[3] = {0.25f, 0.15f, 0.12f}, *pr[3] = {K->drift_ex, K->drift_warm, K->drift_sat};
        const char *nm[3] = {"exposure", "warmth", "saturation"};
        for (int k = 0; k < 3; k++) {
            float step = fabsf(pr[k][1] - pr[k][0]) / (2 * G);
            if (step > lim[k]) {
                float mid = 0.5f * (pr[k][0] + pr[k][1]), half = lim[k] * G;
                pr[k][0] = mid - copysignf(half, pr[k][1] - pr[k][0]); pr[k][1] = mid + copysignf(half, pr[k][1] - pr[k][0]);
                say("fixed", "line %d: drift %s changed %.2f between neighbouring copies; eased to %.2f so they still fuse", L->line, nm[k], step, lim[k]);
            }
        }
        float spot_step = fabsf(K->drift_spot) * 0.61f / fmaxf(K->drift_spot_w, 0.1f);   // steepest slope of the pool
        if (spot_step > 0.25f) {
            K->drift_spot_w = fabsf(K->drift_spot) * 0.61f / 0.25f;
            say("fixed", "line %d: the pool of light changed %.2f stops between neighbouring copies; widened to %.1f copies", L->line, spot_step, K->drift_spot_w);
        }
    } else if (!strcmp(w, "exposure")) {
        if (L->nplain) SC.look.exposure = num(L->plain[0], 0);
    } else if (!strcmp(w, "ground")) {
        if (L->nplain && !strcasecmp(L->plain[0], "none")) return;
        get(L, "hills"); get(L, "bumps"); get(L, "hill_size"); get(L, "terrace");   // read before anything stands on it
        const char *pm = L->nplain ? L->plain[0] : 0;
        int m;
        if (pm && !get(L, "material")) { m = mat_find(pm); if (m < 0) { say("error", "line %d: no material \"%s\"; meadow used", L->line, pm); m = mat_find("meadow"); } }
        else m = getmat(L, "meadow");
        asset_ground(getf(L, "from", SC.st.z0 + 0.3f), getf(L, "to", 1500), m, SC.water.on ? SC.water.from : 0);
    } else if (!strcmp(w, "water")) {
        /* set up before the ground (pass 1.5) */
        for (int i = 0; i < L->nkv; i++) L->used[i] = 1;
    } else if (!strcmp(w, "mountains") || !strcmp(w, "hills")) {
        int hills = !strcmp(w, "hills");
        float d = getf(L, "distance", hills ? 150 : 700), h = getf(L, "height", d * (hills ? 0.08f : 0.11f));
        asset_mountains(d, h, getf(L, "snow", hills ? 0 : 0.4f), get(L, "material") ? getmat(L, "mountain") : hills ? mat_find("forest floor") : -1, seed_of(L));
    } else if (!strcmp(w, "tree")) place(L, p_tree);
    else if (!strcmp(w, "bush")) place(L, p_bush);
    else if (!strcmp(w, "rock") || !strcmp(w, "boulder")) place(L, p_rock);
    else if (!strcmp(w, "fern")) place(L, p_fern);
    else if (!strcmp(w, "flower")) place(L, p_flower);
    else if (!strcmp(w, "mushroom")) place(L, p_mush);
    else if (!strcmp(w, "house")) place(L, p_house);
    else if (!strcmp(w, "lantern")) place(L, p_lantern);
    else if (!strcmp(w, "lamp")) place(L, p_lamp);
    else if (!strcmp(w, "model")) place(L, p_model);
    else if (!strcmp(w, "show")) show_line(L);
    else if (!strcmp(w, "world")) { get(L, "file"); get(L, "eye"); get(L, "face"); get(L, "scale"); get(L, "view"); get(L, "material"); get(L, "color"); get(L, "colour"); }
    else if (!strcmp(w, "sphere") || !strcmp(w, "box") || !strcmp(w, "cylinder") || !strcmp(w, "cone")) place(L, p_shape);
    else if (!strcmp(w, "wall")) {
        const char *s = get(L, "style");
        asset_wall(getf(L, "z", 8), getf(L, "height", 2), getf(L, "thick", 0.8f), geti(L, "stones", 4), s ? s : "mossy", seed_of(L));
    } else if (!strcmp(w, "bridge")) {
        const char *s = get(L, "style");
        asset_bridge(getf(L, "z", 25), getf(L, "height", 2.5f), getf(L, "width", 3), geti(L, "arches", 2), s ? s : "stone", seed_of(L));
    } else if (!strcmp(w, "fence")) asset_fence(getf(L, "z", 7), getf(L, "height", 1), geti(L, "posts", 3), seed_of(L));
    else if (!strcmp(w, "fireflies")) fireflies(L);
    else if (!strcmp(w, "ivy")) {
        float a[3] = {0, 0, 8};
        getv(L, "at", a, 3);
        V3 o = v3(a[0], a[1], a[2]);
        float wd = getf(L, "width", 1), h = getf(L, "height", 1.5f);
        asset_ivy(v3(o.x - wd / 2, o.y, o.z - 0.05f), v3(0, 1, 0), v3(1, 0, 0), h, wd, seed_of(L));
    } else if (!strcmp(w, "grass") || !strcmp(w, "flowers") || !strcmp(w, "ferns") || !strcmp(w, "rocks") ||
               !strcmp(w, "stones") || !strcmp(w, "bushes") || !strcmp(w, "reeds") || !strcmp(w, "lilies") ||
               !strcmp(w, "forest") || !strcmp(w, "trees") || !strcmp(w, "mushrooms"))
        scatter_line(L);
    else {
        say("error", "line %d: \"%s\" is not a word the scene knows; line left out", L->line, w);
        return;
    }
    // keys every thing may carry
    get(L, "seed"); get(L, "name"); get(L, "fit"); get(L, "count");
    unused(L);
}

// ------------------------------------------------------------------------------------------------- the scene
const char *SCENE_EXTRA[64];
int SCENE_NEXTRA;
int scene_load(const char *path, int W, int H, int quality_override, int *spp_out) {
    FILE *f = fopen(path, "r");
    if (!f) { say("error", "cannot open %s", path); return -1; }
    static char dir[1024];
    snprintf(dir, sizeof dir, "%s", path);
    char *sl = strrchr(dir, '/');
    if (sl) sl[1] = 0; else dir[0] = 0;
    FILE_DIR = dir;
    int nl = 0, cap = 256;
    Line *lines = malloc(sizeof(Line) * cap);
    char buf[2048];
    int ln = 0;
    while (fgets(buf, sizeof buf, f)) {
        ln++;
        if (nl == cap) lines = realloc(lines, sizeof(Line) * (cap *= 2));
        if (parse_line(buf, &lines[nl])) { lines[nl].line = ln; nl++; }
    }
    fclose(f);
    // lines given on the command line (--set): read after the file's, numbered on from its end
    for (int i = 0; i < SCENE_NEXTRA; i++) {
        ln++;
        if (nl == cap) lines = realloc(lines, sizeof(Line) * (cap *= 2));
        snprintf(buf, sizeof buf, "%s", SCENE_EXTRA[i]);
        if (parse_line(buf, &lines[nl])) { lines[nl].line = ln; nl++; }
    }

    scene_init();
    SC.dir.alloc = 0.75f; SC.dir.round = 1; SC.dir.gmax = 5;
    SC.look.drift_sat[0] = SC.look.drift_sat[1] = 1;
    SC.look.grain = 1;
    memset(&ST, 0, sizeof ST);
    ST.W = 1920; ST.H = 1080; ST.spp = 32; ST.cam_h = 1.6f; ST.fov = 50; ST.horizon = 0.42f;
    ST.period = 1 / 7.5f; ST.depth = 0.8f; ST.zthing = 1e9f; ST.ground = 0;
    ST.disp_w = 0.53f; ST.view = 0.6f; ST.ipd = 0.063f;     // a 24-inch screen at arm's length
    mood("golden");
    for (int i = 0; i < nl; i++) { LINE_NO = lines[i].line; pass1(&lines[i]); }
    if (W > 0 && H > 0) { ST.W = W; ST.H = H; }
    if (quality_override >= 0) ST.spp = quality_override == 0 ? 8 : quality_override == 1 ? 32 : 128;
    // the look first (later lines change it); a thing shown alone gets the studio unless a look is named
    {
        int has_look = 0, has_show = 0;
        for (int i = 0; i < nl; i++) { has_look |= !strcmp(lines[i].word, "look") || !strcmp(lines[i].word, "mood"); has_show |= !strcmp(lines[i].word, "show"); }
        if (has_show && !has_look) mood("studio");
    }
    SHOW.on = 0;
    for (int i = 0; i < nl; i++)
        if (!strcmp(lines[i].word, "look") || !strcmp(lines[i].word, "mood")) { LINE_NO = lines[i].line; if (lines[i].nplain) mood(lines[i].plain[0]); }
    ST.W = ST.W < 64 ? 64 : ST.W > 16384 ? 16384 : ST.W;
    ST.H = ST.H < 64 ? 64 : ST.H > 16384 ? 16384 : ST.H;
    SC.st.W = ST.W; SC.st.H = ST.H; SC.st.cam_h = ST.cam_h;
    SC.seed = 1;
    // the fit: the nearest depth the picture must fuse is where the ground leaves the bottom edge, or the nearest
    // thing; its separation is `depth` of infinity's
    float fpx = ST.W / (2 * tanf(ST.fov * PI / 360));
    float below = (1 - ST.horizon) * ST.H;
    float zground = ST.ground ? ST.cam_h * fpx / below : 1e9f;
    // Infinity's separation is where the eyes look parallel: on the display it must be under the eyes' spacing, or they
    // would have to turn outward, which few can.  Unless the scene sets the repeat, it is the widest that stays 8%
    // under (about 58 mm), and never more than 1/7.5 of the picture.
    SC.st.disp_w = ST.disp_w; SC.st.view = ST.view; SC.st.ipd = ST.ipd;
    float safe = 0.92f * ST.ipd / ST.disp_w;
    if (!ST.period_set) ST.period = fminf(1 / 7.5f, safe);
    // a whole world is staged first: where to stand and face, and the nearest depth its view shows
    int world = 0;
    WORLD_ON = 0;
    for (int i = 0; i < nl && !world; i++)
        if (!strcmp(lines[i].word, "world")) {
            Line *L = &lines[i];
            LINE_NO = L->line;
            const char *f = get(L, "file");
            if (!f && L->nplain) f = L->plain[0];
            if (!f) { say("error", "line %d: world needs file=path (a .gltf, .glb or .obj scene)", L->line); break; }
            char path[1200], err[256] = "";
            if (f[0] == '/') snprintf(path, sizeof path, "%s", f); else snprintf(path, sizeof path, "%s%s", FILE_DIR, f);
            int mo = get(L, "material") || get(L, "color") || get(L, "colour") ? getmat(L, "plastic") : -1;
            if (world_read(path, mo, err, sizeof err) < 0) { say("error", "line %d: %s", L->line, err); break; }
            float e[3];
            V3 eye;
            int ge = getv(L, "eye", e, 3) == 3;
            if (ge) eye = v3(e[0], e[1], -e[2]);                // (the file's hand: z toward the viewer)
            float yaw = get(L, "face") ? getf(L, "face", 0) * PI / 180 : NAN;
            WView v = {ST.W, ST.H, fpx, ST.horizon * ST.H, ST.cam_h, 0.9f * ST.period * ST.W};
            if (world_stage(getf(L, "scale", 1), ge ? &eye : 0, yaw, geti(L, "view", 1) - 1, &v, &WS) < 0) { say("error", "line %d: the world is empty", L->line); break; }
            world = 1; WORLD_ON = 1;
            ST.zthing = fminf(ST.zthing, WS.znear);
            say("note", "line %d: world %.0f x %.0f x %.0f m; the floor at %.2f; %s at (%.2f, %.2f, %.2f) of the file, facing %.0f deg (of %d views tried): it shows from %.1f m, using %.0f%% of the depth budget",
                L->line, WS.size.x * WS.scale, WS.size.y * WS.scale, WS.size.z * WS.scale, WS.floor, ge ? "standing" : "the best view stands",
                WS.eye.x, WS.eye.y, -WS.eye.z, WS.yaw * 180 / PI, WS.tried, WS.znear, 100 * fminf(WS.spread, 1));
            for (int k = 0; k < WS.nviews && WS.nviews > 1; k++)
                say("note", "world view=%d%s: eye=%.2f,%.2f,%.2f face=%.0f (score %.3f, from %.1f m, %.0f%% of the depth budget)", k + 1,
                    k == WS.pick ? " (used)" : "", WS.views[k].eye.x, WS.views[k].eye.y, -WS.views[k].eye.z,
                    fmodf(WS.views[k].yaw * 180 / PI + 360, 360), WS.views[k].score, WS.views[k].znear, 100 * fminf(WS.views[k].spread, 1));
            if (WS.znear < 1)
                say("warning", "line %d: the view meets something %.1f m away: it is cut away nearer than %.1f m and the rest is cramped; stand further back or face elsewhere",
                    L->line, WS.znear, 0.75f * WS.znear);
        }
    // one thing shown in a studio: measured and turned first, then placed at its own size where it just fits its
    // repeat, with the camera and its lens shift chosen so it sits in the middle of the picture and the floor in
    // front of it is not much nearer than it
    for (int i = 0; i < nl && !world && !SHOW.on; i++)
        if (!strcmp(lines[i].word, "show")) {
            Line *L = &lines[i];
            LINE_NO = L->line;
            const char *f = get(L, "file");
            if (!f && L->nplain) f = L->plain[0];
            if (!f) { say("error", "line %d: show needs file=path (a .gltf, .glb or .obj)", L->line); break; }
            if (f[0] == '/') snprintf(SHOW.path, sizeof SHOW.path, "%s", f); else snprintf(SHOW.path, sizeof SHOW.path, "%s%s", FILE_DIR, f);
            enum { NT = 17 };
            float tu[NT], w[NT], d[NT], h[NT];
            int given = get(L, "turn") != 0, nt = given ? 1 : NT;
            for (int k = 0; k < nt; k++) tu[k] = given ? getf(L, "turn", 0) * PI / 180 : (-40 + 80.0f * k / (NT - 1)) * PI / 180;
            if (model_measure(SHOW.path, nt, tu, w, d, h) < 0) { say("error", "line %d: cannot read the model '%s'", L->line, SHOW.path); break; }
            // the turn: as tall for its width as it gets (a copy is at most a repeat wide), the front preferred
            int b = 0;
            float bs = -1;
            for (int k = 0; k < nt; k++) {
                float sc = h[k] / fmaxf(w[k], 1e-6f) * (1 - 0.15f * fabsf(tu[k]) / (40 * PI / 180));
                if (sc > bs) { bs = sc; b = k; }
            }
            float big = fmaxf(w[b], fmaxf(d[b], h[b])), sz = getf(L, "size", 0);
            float sc = sz > 0 ? sz / big : 1;
            SHOW.on = 1; SHOW.line = L->line; SHOW.turn = tu[b]; SHOW.size = sz;
            SHOW.w = w[b] * sc; SHOW.d = d[b] * sc; SHOW.h = h[b] * sc;
            float k = ST.period * ST.W / fpx;
            // at its front, a repeat is 0.8 k z wide (z0 a fifth of the nearest depth): the thing takes 85% of it, and
            // no more than 80% of the picture's height
            float zf = fmaxf(SHOW.w / (0.68f * k), fpx * SHOW.h / (0.8f * ST.H));
            zf = fmaxf(zf, 0.3f);
            SHOW.zc = zf + SHOW.d / 2;
            // camera height c and horizon row r: the middle of the thing on the middle row, the floor at the bottom edge
            // at 0.8 of its front: r = H/2 + a (h/2 - c), H - r = b c
            int cam_given = 0;
            for (int j = 0; j < nl; j++) if (!strcmp(lines[j].word, "camera") && (get(&lines[j], "height") || get(&lines[j], "horizon"))) cam_given = 1;
            if (!cam_given) {
                float a = fpx / SHOW.zc, bb = fpx / (0.8f * zf);
                float c = (ST.H * 0.5f - a * SHOW.h * 0.5f) / (bb - a);
                float r = ST.H - bb * c;
                if (r < -0.25f * ST.H) { r = -0.25f * ST.H; c = SHOW.h * 0.5f - (r - ST.H * 0.5f) / a; }
                // never looking down on it steeper than about 14 degrees (the floor then shares the depth budget)
                if (c > SHOW.h * 0.5f + 0.25f * SHOW.zc) { c = SHOW.h * 0.5f + 0.25f * SHOW.zc; r = ST.H * 0.5f + a * (SHOW.h * 0.5f - c); }
                c = fmaxf(c, 0.05f * SHOW.h);
                ST.cam_h = c; ST.horizon = r / ST.H;
                SC.st.cam_h = c;
            }
            float zground_s = ST.cam_h * fpx / fmaxf(ST.H - ST.horizon * ST.H, 1);
            SHOW.zfloor = fmaxf(fminf(zground_s, zf) * 0.98f, 0.05f);
            ST.zthing = fminf(ST.zthing, fminf(zf, SHOW.zfloor));
            ST.ground = 0;
            say("note", "line %d: shown turned %.0f deg, %.2f x %.2f x %.2f m (w x h x d), its front at %.1f m (where it just fits its repeat); the camera %.2f m up, the horizon at %.0f%% of the height",
                L->line, SHOW.turn * 180 / PI, SHOW.w, SHOW.h, SHOW.d, zf, ST.cam_h, 100 * ST.horizon);
        }
    float znear = ST.znear > 0 ? ST.znear : fminf(zground, ST.zthing);
    if (znear > 1e8f) znear = 5;
    stereo_fit(znear, ST.depth, ST.period, ST.fov, ST.horizon);
    if (world) {
        // nearer than three quarters of the nearest depth fused is cut away (it would be too near to fuse)
        float zc = fmaxf(0.75f * znear, 2 * SC.st.z0);
        int n = world_emit(WS.X, zc);
        say("note", "world: %d triangles, joined across the repeat; what is nearer than %.1f m is cut away", n, zc);
    }
    float mm = ST.disp_w * 1000 / ST.W;
    say("note", "shown %.0f mm wide at %.0f mm: infinity's separation is %.0f mm, the nearest depth's %.0f mm (the eyes are %.0f mm apart)",
        ST.disp_w * 1000, ST.view * 1000, SC.st.period_px * mm, sep_at(znear) * mm, ST.ipd * 1000);
    if (SC.st.period_px * mm > ST.ipd * 1000)
        say("warning", "infinity's separation (%.0f mm) is wider than the eyes (%.0f mm) on a display %.0f mm wide: the far depths cannot be fused there; set stereo period= smaller or display width= to where it will be seen",
            SC.st.period_px * mm, ST.ipd * 1000, ST.disp_w * 1000);
    say("note", "the picture repeats every %.0f pixels at infinity; the nearest depth (%.1f m) repeats every %.0f",
        SC.st.period_px, znear, sep_at(znear));
    say("note", "a repeat is %.2f m wide at %.0f m, %.2f m at %.0f m and %.1f m at %.0f m: arrange things in depth, within that of x = 0",
        period_m(znear), znear, period_m(znear * 3), znear * 3, period_m(znear * 10), znear * 10);
    sky_setup();
    // water before the ground (the land slopes into it)
    for (int i = 0; i < nl; i++)
        if (!strcmp(lines[i].word, "water")) {
            Line *L = &lines[i];
            SC.water.on = 1;
            SC.water.level = getf(L, "level", -0.3f);
            SC.water.from = getf(L, "from", getf(L, "shore", 20));
            SC.water.to = getf(L, "to", 0);
            SC.water.ripple = getf(L, "ripples", 1);
            SC.water.deep = getc_(L, "color", SC.water.deep);
        } else if (!strcmp(lines[i].word, "ground")) {
            Line *L = &lines[i];
            TERRAIN.hills = getf(L, "hills", TERRAIN.hills); TERRAIN.rough = getf(L, "bumps", TERRAIN.rough);
            TERRAIN.scale = getf(L, "hill_size", TERRAIN.scale);
            float tr[2];
            if (getv(L, "terrace", tr, 2) == 2) { TERRAIN.terrace_z = tr[0]; TERRAIN.terrace_h = tr[1]; }
            for (int j = 0; j < L->nkv; j++) L->used[j] = 0;
        }
    for (int i = 0; i < nl; i++) { lines[i].nplain = lines[i].nplain; pass2(&lines[i]); }
    // the scene's own sun line may have rebuilt the sky; make sure the sky knows the final sun
    sky_setup();
    free(lines);
    *spp_out = ST.spp;
    return 0;
}
