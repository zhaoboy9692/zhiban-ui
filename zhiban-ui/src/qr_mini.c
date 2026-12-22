#include "qr_mini.h"

#include <string.h>

/* GF(256) with primitive polynomial x^8 + x^4 + x^3 + x^2 + 1 (0x11D) */
static uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t p = 0;
    for (int i = 0; i < 8; i++) {
        if (b & 1) p ^= a;
        uint8_t hi = (uint8_t)(a & 0x80);
        a <<= 1;
        if (hi) a ^= 0x1D;
        b >>= 1;
    }
    return p;
}

static void rs_divisor(int degree, uint8_t *result) {
    memset(result, 0, (size_t)degree);
    result[degree - 1] = 1;
    uint8_t root = 1;
    for (int i = 0; i < degree; i++) {
        for (int j = 0; j < degree; j++) {
            result[j] = gf_mul(result[j], root);
            if (j + 1 < degree) result[j] ^= result[j + 1];
        }
        root = gf_mul(root, 0x02);
    }
}

static void rs_remainder(const uint8_t *data, int data_len, int ecc_len, uint8_t *ecc_out) {
    uint8_t gen[32];
    rs_divisor(ecc_len, gen);
    memset(ecc_out, 0, (size_t)ecc_len);
    for (int i = 0; i < data_len; i++) {
        uint8_t factor = (uint8_t)(data[i] ^ ecc_out[0]);
        memmove(ecc_out, ecc_out + 1, (size_t)(ecc_len - 1));
        ecc_out[ecc_len - 1] = 0;
        for (int j = 0; j < ecc_len; j++) {
            ecc_out[j] ^= gf_mul(gen[j], factor);
        }
    }
}

/* Format info bits for ECC Level L (01) + mask (0..7), BCH(15,5) masked with 0x5412 */
static uint16_t format_info_bits(int mask) {
    static const uint16_t lut[8] = {
        0x77C4, 0x72F3, 0x7DAA, 0x789D,
        0x662F, 0x6318, 0x6C41, 0x6976
    };
    return lut[mask & 7];
}

typedef struct {
    int version;
    int size;
    int data_cw;
    int ecc_cw;
    int align_pos; /* 第二个对齐图形坐标 (6, align_pos) ... */
} VerSpec;

/* ECC Level L, 均为单 RS 块，极简清晰且符合 ISO/IEC 18004 */
static const VerSpec k_specs[3] = {
    {2, 25, 34, 10, 18}, /* Byte mode max 32 bytes */
    {3, 29, 55, 15, 22}, /* Byte mode max 53 bytes */
    {4, 33, 80, 20, 26}, /* Byte mode max 78 bytes */
};

static void set_func(uint8_t *mod, uint8_t *is_func, int size, int x, int y, int dark) {
    if (x < 0 || y < 0 || x >= size || y >= size) return;
    mod[y * size + x] = (uint8_t)(dark ? 1 : 0);
    is_func[y * size + x] = 1;
}

static void draw_finder(uint8_t *mod, uint8_t *is_func, int size, int ox, int oy) {
    for (int dy = -1; dy <= 7; dy++) {
        for (int dx = -1; dx <= 7; dx++) {
            int x = ox + dx, y = oy + dy;
            if (x < 0 || y < 0 || x >= size || y >= size) continue;
            int dark = 0;
            if (dx >= 0 && dx <= 6 && dy >= 0 && dy <= 6) {
                if (dx == 0 || dx == 6 || dy == 0 || dy == 6) dark = 1;
                else if (dx >= 2 && dx <= 4 && dy >= 2 && dy <= 4) dark = 1;
            }
            set_func(mod, is_func, size, x, y, dark);
        }
    }
}

static void draw_alignment(uint8_t *mod, uint8_t *is_func, int size, int cx, int cy) {
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            int d = (dx < 0 ? -dx : dx);
            int e = (dy < 0 ? -dy : dy);
            int dist = d > e ? d : e;
            set_func(mod, is_func, size, cx + dx, cy + dy, (dist != 1));
        }
    }
}

static void draw_format(uint8_t *mod, uint8_t *is_func, int size, int mask) {
    uint16_t bits = format_info_bits(mask);
    /* Top-left copy */
    for (int i = 0; i <= 5; i++) set_func(mod, is_func, size, 8, i, (bits >> i) & 1);
    set_func(mod, is_func, size, 8, 7, (bits >> 6) & 1);
    set_func(mod, is_func, size, 8, 8, (bits >> 7) & 1);
    set_func(mod, is_func, size, 7, 8, (bits >> 8) & 1);
    for (int i = 9; i < 15; i++) set_func(mod, is_func, size, 14 - i, 8, (bits >> i) & 1);

    /* Right & bottom copy */
    for (int i = 0; i < 8; i++) set_func(mod, is_func, size, size - 1 - i, 8, (bits >> i) & 1);
    for (int i = 8; i < 15; i++) set_func(mod, is_func, size, 8, size - 15 + i, (bits >> i) & 1);
    set_func(mod, is_func, size, 8, size - 8, 1); /* Dark module */
}

static int mask_cond(int mask, int x, int y) {
    switch (mask) {
        case 0: return ((x + y) % 2) == 0;
        case 1: return (y % 2) == 0;
        case 2: return (x % 3) == 0;
        case 3: return ((x + y) % 3) == 0;
        case 4: return (((y / 2) + (x / 3)) % 2) == 0;
        case 5: return ((x * y) % 2 + (x * y) % 3) == 0;
        case 6: return ((((x * y) % 2) + ((x * y) % 3)) % 2) == 0;
        default: return ((((x + y) % 2) + ((x * y) % 3)) % 2) == 0;
    }
}

static int penalty_score(const uint8_t *m, int size) {
    int score = 0;
    /* Rule 1: runs in rows & cols */
    for (int y = 0; y < size; y++) {
        int run = 1;
        for (int x = 1; x < size; x++) {
            if (m[y * size + x] == m[y * size + x - 1]) run++;
            else {
                if (run >= 5) score += 3 + (run - 5);
                run = 1;
            }
        }
        if (run >= 5) score += 3 + (run - 5);
    }
    for (int x = 0; x < size; x++) {
        int run = 1;
        for (int y = 1; y < size; y++) {
            if (m[y * size + x] == m[(y - 1) * size + x]) run++;
            else {
                if (run >= 5) score += 3 + (run - 5);
                run = 1;
            }
        }
        if (run >= 5) score += 3 + (run - 5);
    }
    /* Rule 2: 2x2 blocks */
    for (int y = 0; y < size - 1; y++) {
        for (int x = 0; x < size - 1; x++) {
            uint8_t c = m[y * size + x];
            if (c == m[y * size + x + 1] &&
                c == m[(y + 1) * size + x] &&
                c == m[(y + 1) * size + x + 1]) {
                score += 3;
            }
        }
    }
    return score;
}

static void bit_push(uint8_t *buf, int *bit_pos, uint32_t val, int nbits) {
    for (int i = nbits - 1; i >= 0; i--) {
        int bp = (*bit_pos)++;
        if ((val >> i) & 1U) buf[bp >> 3] |= (uint8_t)(1U << (7 - (bp & 7)));
    }
}

int qr_mini_encode(const char *text, QrMini *out) {
    if (!text || !out) return -1;
    int len = (int)strlen(text);
    if (len <= 0) return -1;

    const VerSpec *sp = NULL;
    for (int i = 0; i < 3; i++) {
        /* 4 bit mode + 8 bit len + 8*len data + 4 bit term <= 8 * data_cw */
        int need_bytes = (4 + 8 + 8 * len + 7) / 8;
        if (need_bytes <= k_specs[i].data_cw) {
            sp = &k_specs[i];
            break;
        }
    }
    if (!sp) return -1;

    uint8_t cw[128];
    memset(cw, 0, sizeof(cw));
    int bit_pos = 0;
    bit_push(cw, &bit_pos, 0x4, 4); /* Byte mode */
    bit_push(cw, &bit_pos, (uint32_t)len, 8);
    for (int i = 0; i < len; i++) {
        bit_push(cw, &bit_pos, (uint8_t)text[i], 8);
    }
    /* Terminator (up to 4 zero bits) */
    int cap_bits = sp->data_cw * 8;
    int rem = cap_bits - bit_pos;
    if (rem > 4) rem = 4;
    if (rem > 0) bit_push(cw, &bit_pos, 0, rem);
    /* Pad to byte boundary */
    while (bit_pos & 7) bit_push(cw, &bit_pos, 0, 1);
    /* Pad codewords 0xEC, 0x11 */
    int idx = bit_pos / 8;
    for (int p = 0; idx < sp->data_cw; idx++, p++) {
        cw[idx] = (uint8_t)((p & 1) ? 0x11 : 0xEC);
    }

    rs_remainder(cw, sp->data_cw, sp->ecc_cw, cw + sp->data_cw);
    int total_cw = sp->data_cw + sp->ecc_cw;

    int size = sp->size;
    uint8_t base_mod[QR_MINI_MAX_SIZE * QR_MINI_MAX_SIZE];
    uint8_t is_func[QR_MINI_MAX_SIZE * QR_MINI_MAX_SIZE];
    memset(base_mod, 0, sizeof(base_mod));
    memset(is_func, 0, sizeof(is_func));

    /* Timing patterns */
    for (int i = 0; i < size; i++) {
        set_func(base_mod, is_func, size, 6, i, (i % 2) == 0);
        set_func(base_mod, is_func, size, i, 6, (i % 2) == 0);
    }
    /* Finders + separators */
    draw_finder(base_mod, is_func, size, 0, 0);
    draw_finder(base_mod, is_func, size, size - 7, 0);
    draw_finder(base_mod, is_func, size, 0, size - 7);
    /* Alignment pattern (for V2..V4, single bottom-right one) */
    draw_alignment(base_mod, is_func, size, sp->align_pos, sp->align_pos);
    /* Reserve format info cells */
    draw_format(base_mod, is_func, size, 0);

    /* Place data bits in zig-zag */
    int bi = 0;
    int total_bits = total_cw * 8;
    for (int right = size - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int vert = 0; vert < size; vert++) {
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                int upward = (((right + 1) & 2) == 0);
                int y = upward ? (size - 1 - vert) : vert;
                if (!is_func[y * size + x] && bi < total_bits) {
                    int bit = (cw[bi >> 3] >> (7 - (bi & 7))) & 1;
                    base_mod[y * size + x] = (uint8_t)bit;
                    bi++;
                }
            }
        }
    }

    /* Evaluate all 8 masks and pick lowest penalty */
    int best_mask = 0;
    int best_score = 1000000000;
    uint8_t best_mod[QR_MINI_MAX_SIZE * QR_MINI_MAX_SIZE];
    uint8_t cand[QR_MINI_MAX_SIZE * QR_MINI_MAX_SIZE];
    uint8_t tmp_func[QR_MINI_MAX_SIZE * QR_MINI_MAX_SIZE];
    for (int mask = 0; mask < 8; mask++) {
        memcpy(cand, base_mod, (size_t)(size * size));
        for (int y = 0; y < size; y++) {
            for (int x = 0; x < size; x++) {
                if (!is_func[y * size + x] && mask_cond(mask, x, y)) {
                    cand[y * size + x] ^= 1;
                }
            }
        }
        memcpy(tmp_func, is_func, (size_t)(size * size));
        draw_format(cand, tmp_func, size, mask);
        int sc = penalty_score(cand, size);
        if (sc < best_score) {
            best_score = sc;
            best_mask = mask;
            memcpy(best_mod, cand, (size_t)(size * size));
        }
    }

    (void)best_mask;
    out->version = sp->version;
    out->size = size;
    memcpy(out->modules, best_mod, (size_t)(size * size));
    return 0;
}
