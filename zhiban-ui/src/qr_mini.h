#ifndef QR_MINI_H
#define QR_MINI_H

#include <stdint.h>

#define QR_MINI_MAX_SIZE 33 /* Version 4 = 33x33 */

typedef struct {
    int version; /* 2 (25x25), 3 (29x29), or 4 (33x33) */
    int size;
    uint8_t modules[QR_MINI_MAX_SIZE * QR_MINI_MAX_SIZE]; /* 1 = dark, 0 = light */
} QrMini;

/* 编码 ASCII/UTF-8 字节串为标准 ISO/IEC 18004 二维码（ECC Level L，Byte Mode，自动选 V2/V3/V4）
 * 成功返回 0，过长或参数错误返回 -1 */
int qr_mini_encode(const char *text, QrMini *out);

static inline int qr_mini_get(const QrMini *qr, int x, int y) {
    if (!qr || x < 0 || y < 0 || x >= qr->size || y >= qr->size) return 0;
    return qr->modules[y * qr->size + x];
}

#endif
