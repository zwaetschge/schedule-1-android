/* Fast Unity 2022.3.62f2 SerializedFile v22 LZ4 Shader DXBC extractor & deduplicator.
 * Extracts all unique DXBC subprograms from Schedule I .assets files in <100ms.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint32_t be32(const uint8_t *p) { return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3]; }
static uint64_t be64(const uint8_t *p) { return ((uint64_t)be32(p)<<32)|be32(p+4); }

static size_t lz4_decomp(const uint8_t *src, size_t slen, uint8_t *dst, size_t dlen) {
    size_t i = 0, o = 0;
    while (i < slen && o < dlen) {
        uint8_t tok = src[i++];
        size_t lit = tok >> 4;
        if (lit == 15) {
            uint8_t b;
            do { if (i >= slen) break; b = src[i++]; lit += b; } while (b == 255);
        }
        if (i + lit > slen) lit = slen - i;
        if (o + lit > dlen) lit = dlen - o;
        memcpy(dst + o, src + i, lit);
        i += lit;
        o += lit;
        if (i + 2 > slen || o >= dlen) break;
        size_t off = src[i] | ((size_t)src[i + 1] << 8);
        i += 2;
        if (off == 0 || off > o) break;
        size_t ml = (tok & 15) + 4;
        if (ml == 19) {
            uint8_t b;
            do { if (i >= slen) break; b = src[i++]; ml += b; } while (b == 255);
        }
        size_t s = o - off;
        for (size_t k = 0; k < ml && o < dlen; ++k) dst[o++] = dst[s + k];
    }
    return o;
}

static uint64_t fnv1a(const uint8_t *p, size_t n) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < n; ++i) {
        h ^= p[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <file.assets> <out_dxbc_dir>\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) return 3;
    fseek(f, 0, SEEK_END);
    size_t fsz = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = (uint8_t *)malloc(fsz);
    if (!d || fread(d, 1, fsz, f) != fsz) {
        fclose(f);
        free(d);
        return 4;
    }
    fclose(f);

    uint64_t data_off = be64(d + 32);
    size_t pos = 48;
    while (pos < fsz && d[pos] != 0) pos++;
    pos += 1 + 5;
    int32_t tcnt = (int32_t)rd32(d + pos);
    pos += 4;
    int32_t *cids = (int32_t *)malloc((size_t)tcnt * sizeof(int32_t));
    for (int32_t i = 0; i < tcnt; ++i) {
        cids[i] = (int32_t)rd32(d + pos);
        pos += 7;
        if (cids[i] == 114) pos += 16;
        pos += 16;
    }
    int32_t ocnt = (int32_t)rd32(d + pos);
    pos += 4;

    const size_t HT_MASK = (1u << 18) - 1; /* 262,144 slots O(1) open-addressing hash set */
    uint64_t *seen = (uint64_t *)calloc(HT_MASK + 1, sizeof(uint64_t));
    size_t n_seen = 0, total_subs = 0, total_sh = 0;
    for (int32_t oi = 0; oi < ocnt; ++oi) {
        if (pos & 3) pos += 4 - (pos & 3);
        uint64_t bstart = 0;
        memcpy(&bstart, d + pos + 8, 8);
        uint32_t bsz = rd32(d + pos + 16);
        int32_t tidx = (int32_t)rd32(d + pos + 20);
        pos += 24;
        if (tidx < 0 || tidx >= tcnt || cids[tidx] != 48) continue;
        if (data_off + bstart + bsz > fsz) continue;
        total_sh++;
        const uint8_t *blob = d + data_off + bstart;
        for (size_t idx = 0; idx + 48 < bsz; idx += 4) {
            if (rd32(blob + idx) != 1 || rd32(blob + idx + 4) != 4 || rd32(blob + idx + 8) != 1) continue;
            uint32_t k = rd32(blob + idx + 12);
            if (k == 0 || k > 512) continue;
            size_t p2 = idx + 16 + (size_t)k * 4;
            if ((uint64_t)p2 + 8 + (uint64_t)k * 8 + 12 > bsz) continue;
            if (rd32(blob + p2) != 1 || rd32(blob + p2 + 4) != k) continue;
            size_t p3 = p2 + 8 + (size_t)k * 4;
            if (rd32(blob + p3) != 1 || rd32(blob + p3 + 4) != k) continue;
            size_t p4 = p3 + 8 + (size_t)k * 4;
            uint32_t blen = rd32(blob + p4);
            uint32_t sumc = 0;
            for (uint32_t bi = 0; bi < k; ++bi) sumc += rd32(blob + p2 + 8 + bi * 4);
            if (blen != sumc || p4 + 4 + blen > bsz) continue;
            const uint8_t *cblob = blob + p4 + 4;
            for (uint32_t bi = 0; bi < k; ++bi) {
                uint32_t boff = rd32(blob + idx + 16 + bi * 4);
                uint32_t bcl = rd32(blob + p2 + 8 + bi * 4);
                uint32_t bdl = rd32(blob + p3 + 8 + bi * 4);
                if ((uint64_t)boff + bcl > blen || bdl > 64u * 1024u * 1024u) continue;
                uint8_t *raw = (uint8_t *)malloc(bdl + 16);
                if (!raw) continue;
                lz4_decomp(cblob + boff, bcl, raw, bdl);
                uint32_t scnt = rd32(raw);
                for (uint32_t ei = 0; ei < scnt; ++ei) {
                    if (4 + (uint64_t)(ei + 1) * 12 > bdl) break;
                    uint32_t eo = rd32(raw + 4 + ei * 12);
                    uint32_t el = rd32(raw + 8 + ei * 12);
                    if ((uint64_t)eo + el > bdl || el < 40) continue;
                    const uint8_t *sub = raw + eo;
                    const uint8_t *dp = NULL;
                    for (uint32_t z = 0; z + 28 <= el; ++z) {
                        if (sub[z] == 'D' && sub[z + 1] == 'X' && sub[z + 2] == 'B' && sub[z + 3] == 'C') {
                            dp = sub + z;
                            break;
                        }
                    }
                    if (!dp) continue;
                    uint32_t dsz = rd32(dp + 24);
                    if ((size_t)(dp - sub) + dsz > el) continue;
                    total_subs++;
                    uint64_t h = fnv1a(dp, dsz);
                    if (h == 0) h = 1;
                    size_t slot = (size_t)h & HT_MASK;
                    int dup = 0;
                    while (seen[slot]) {
                        if (seen[slot] == h) { dup = 1; break; }
                        slot = (slot + 1) & HT_MASK;
                    }
                    if (!dup && n_seen < 200000) {
                        seen[slot] = h;
                        n_seen++;
                        char outp[512];
                        snprintf(outp, sizeof(outp), "%s/%016llx.dxbc", argv[2], (unsigned long long)h);
                        FILE *of = fopen(outp, "wb");
                        if (of) { fwrite(dp, 1, dsz, of); fclose(of); }
                    }
                }
                free(raw);
            }
            break;
        }
    }
    printf("shaders=%zu total_dxbc_subprograms=%zu unique_dxbc=%zu\n", total_sh, total_subs, n_seen);
    free(seen);
    free(cids);
    free(d);
    return 0;
}
