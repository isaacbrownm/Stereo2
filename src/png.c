// png.c - PNG files: reading colour images (models' textures, panels) and writing the pictures.  zlib does the
// compression.
#include "sm.h"
#include <zlib.h>

// READING: any of its colour types at 8 or 16 bits (not interlaced), to RGBA8

static uint32_t get32(const unsigned char *p) {
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static unsigned char *png_decode(const unsigned char *b, long n, int *w, int *h) {
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (n < 33 || memcmp(b, sig, 8)) return 0;
    int W = (int)get32(b + 16), H = (int)get32(b + 20), depth = b[24], ct = b[25], lace = b[28];
    static const int chans[7] = {1, 0, 3, 1, 2, 0, 4};
    if (W <= 0 || H <= 0 || W > 16384 || H > 16384 || ct > 6 || !chans[ct] || lace || (depth != 8 && depth != 16 &&
                                                                                      !(ct == 3 && depth < 8)))
        return 0;
    unsigned char pal[256 * 4];
    memset(pal, 255, sizeof pal);
    size_t zn = 0, zc = 1 << 16;
    unsigned char *z = malloc(zc);
    for (long p = 8; p + 12 <= n;) {
        uint32_t len = get32(b + p);
        const unsigned char *d = b + p + 8;
        if (p + 12 + (long)len > n) break;
        if (!memcmp(b + p + 4, "PLTE", 4))
            for (uint32_t i = 0; i < len / 3 && i < 256; i++) memcpy(pal + i * 4, d + i * 3, 3);
        if (!memcmp(b + p + 4, "tRNS", 4) && ct == 3)
            for (uint32_t i = 0; i < len && i < 256; i++) pal[i * 4 + 3] = d[i];
        if (!memcmp(b + p + 4, "IDAT", 4)) {
            while (zn + len > zc) z = realloc(z, zc *= 2);
            memcpy(z + zn, d, len);
            zn += len;
        }
        if (!memcmp(b + p + 4, "IEND", 4)) break;
        p += 12 + len;
    }
    int bpp = chans[ct] * depth / 8, bits = chans[ct] * depth;
    size_t stride = ((size_t)W * bits + 7) / 8;
    uLongf rn = (stride + 1) * H;
    unsigned char *raw = malloc(rn), *out = 0;
    if (uncompress(raw, &rn, z, zn) == Z_OK && rn == (stride + 1) * H) {
        int sb = bpp > 0 ? bpp : 1;                     // the filter's byte distance
        for (int y = 0; y < H; y++) {
            unsigned char *r = raw + y * (stride + 1), *row = r + 1, *up = y ? row - (stride + 1) : 0;
            for (size_t i = 0; i < stride; i++) {
                int left = i >= (size_t)sb;
                int a = left ? row[i - sb] : 0, u = up ? up[i] : 0, c = up && left ? up[i - sb] : 0;
                int pr = a + u - c, pa = abs(pr - a), pb = abs(pr - u), pc = abs(pr - c);
                int add = r[0] == 1 ? a : r[0] == 2 ? u : r[0] == 3 ? (a + u) / 2
                        : r[0] == 4 ? (pa <= pb && pa <= pc ? a : pb <= pc ? u : c) : 0;
                row[i] = (unsigned char)(row[i] + add);
            }
        }
        out = malloc((size_t)W * H * 4);
        for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
            const unsigned char *row = raw + y * (stride + 1) + 1;
            unsigned char *o = out + ((size_t)y * W + x) * 4;
            int k = depth == 16 ? 2 : 1;                 // 16 bits: the high byte
            if (ct == 3) {
                int idx = depth == 8 ? row[x]
                                     : (row[x * depth / 8] >> (8 - depth - (x * depth) % 8)) & ((1 << depth) - 1);
                memcpy(o, pal + idx * 4, 4);
                continue;
            }
            const unsigned char *s = row + (size_t)x * chans[ct] * k;
            int g = s[0], al = 255;
            if (ct == 0 || ct == 4) {
                o[0] = o[1] = o[2] = (unsigned char)g;
                if (ct == 4) al = s[k];
            } else {
                o[0] = s[0];
                o[1] = s[k];
                o[2] = s[2 * k];
                if (ct == 6) al = s[3 * k];
            }
            o[3] = (unsigned char)al;
        }
        *w = W;
        *h = H;
    }
    free(z);
    free(raw);
    return out;
}

unsigned char *png_read(const char *path, int *w, int *h) {
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc(n);
    if (fread(b, 1, n, f) != (size_t)n) { fclose(f); free(b); return 0; }
    fclose(f);
    unsigned char *px = png_decode(b, n, w, h);
    free(b);
    return px;
}

static void put32(unsigned char *p, uint32_t v) {
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static void png_chunk(FILE *f, const char *type, const unsigned char *data, uint32_t n) {
    unsigned char h[8];
    put32(h, n);
    memcpy(h + 4, type, 4);
    fwrite(h, 1, 8, f);
    if (n) fwrite(data, 1, n, f);
    uint32_t crc = (uint32_t)crc32(crc32(0, (const unsigned char *)type, 4), data, n);
    put32(h, crc);
    fwrite(h, 1, 4, f);
}

// 8-bit RGB rows (w * 3 bytes each) to a PNG file
int png_write(const char *path, int w, int h, int ch, const unsigned char *px) {
    size_t row = (size_t)w * ch + 1, n = row * h;
    unsigned char *raw = malloc(n);
    for (int y = 0; y < h; y++) {
        raw[y * row] = 0;
        memcpy(raw + y * row + 1, px + (size_t)y * w * ch, (size_t)w * ch);
    }
    uLongf zn = compressBound(n);
    unsigned char *z = malloc(zn);
    compress2(z, &zn, raw, n, 6);
    free(raw);
    FILE *f = fopen(path, "wb");
    if (!f) {
        free(z);
        return 0;
    }
    static const unsigned char sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    unsigned char ih[13] = {0};
    put32(ih, (uint32_t)w);
    put32(ih + 4, (uint32_t)h);
    ih[8] = 8;                                     // 8 bits, grey / RGB / RGBA
    ih[9] = ch == 1 ? 0 : ch == 4 ? 6 : 2;
    fwrite(sig, 1, 8, f);
    png_chunk(f, "IHDR", ih, 13);
    png_chunk(f, "IDAT", z, (uint32_t)zn);
    png_chunk(f, "IEND", 0, 0);
    free(z);
    return fclose(f) == 0;
}
