// stereo.c - the stereo geometry: the repeat at every depth, the fit of a scene into a picture that fuses, and the
// report the engine writes about what it did.
#include "sm.h"
#include <stdarg.h>

float sep_at(float z) { return SC.st.period_px * (1 - SC.st.z0 / fmaxf(z, 1e-3f)); }
float period_m(float z) { return SC.st.k * (z - SC.st.z0); }
float copy_coord(V3 p) { return p.x / (SC.st.k * fmaxf(p.z - SC.st.z0, 1e-4f)); }

// znear: the nearest depth that must fuse comfortably; ratio: its separation as a share of infinity's (0.7..0.9:
// the deeper the scene, the lower); period_frac: infinity's repeat as a share of the picture's width.
void stereo_fit(float znear, float ratio, float period_frac, float fov_deg, float horizon) {
    Stereo *s = &SC.st;
    s->f = s->W / (2 * tanf(fov_deg * PI / 360));
    s->period_px = period_frac * s->W;
    s->k = s->period_px / s->f;
    s->z0 = (1 - ratio) * znear;
    s->hrow = horizon * s->H;
    s->zmin_fit = znear;
}

// ------------------------------------------------------------------------------------------------------- report
static FILE *REPORT;
static int PROBLEMS;
// every line said, kept for the machine-readable report
typedef struct { char kind[12]; char *text; } Said;
static Said *SAID;
static int NSAID, CSAID;
int report_count(void) { return NSAID; }
const char *report_kind(int i) { return SAID[i].kind; }
const char *report_text(int i) { return SAID[i].text; }
void report_open(const char *path) { REPORT = path ? fopen(path, "w") : 0; PROBLEMS = 0; }
void report_close(void) { if (REPORT) fclose(REPORT); REPORT = 0; }
int report_problems(void) { return PROBLEMS; }
void say(const char *kind, const char *fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (!strcmp(kind, "error") || !strcmp(kind, "warning")) PROBLEMS++;
    fprintf(stderr, "%-8s %s\n", kind, buf);
    if (REPORT) fprintf(REPORT, "%-8s %s\n", kind, buf);
    if (NSAID == CSAID) SAID = realloc(SAID, sizeof(Said) * (CSAID = CSAID ? CSAID * 2 : 64));
    snprintf(SAID[NSAID].kind, sizeof SAID[NSAID].kind, "%s", kind);
    SAID[NSAID++].text = strdup(buf);
}
