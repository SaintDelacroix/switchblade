// Pure Unicode visibility filter and contiguous-edit text-span tracker for Linux selection
// capture and AT-SPI2 replace-selected-text (zero D-Bus or OS dependencies).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    OS_LIN_SPAN_LOST    = 0,
    OS_LIN_SPAN_SAME    = 1,
    OS_LIN_SPAN_CHANGED = 2,
} OsLinSpanMatch;

typedef struct {
    bool      valid;
    uint64_t  pid;
    char      bus_name[128];
    char      obj_path[256];
    size_t    from_cp;
    size_t    to_cp;
    uint32_t *doc_cp;
    size_t    doc_len;
} OsLinAtspiPlace;

static inline bool os_lin_cp_is_invisible(uint32_t cp) {
    return cp <= 0x20u || (cp >= 0x7fu && cp <= 0xa0u) || cp == 0xadu ||
           cp == 0x1680u || cp == 0x180eu ||
           (cp >= 0x2000u && cp <= 0x200fu) || (cp >= 0x2028u && cp <= 0x202fu) ||
           (cp >= 0x205fu && cp <= 0x206fu) || cp == 0x3000u ||
           (cp >= 0xfe00u && cp <= 0xfe0fu) || cp == 0xfeffu ||
           (cp >= 0xfff9u && cp <= 0xfffcu);
}

static inline size_t os_lin_utf8_decode_one(const uint8_t *s, size_t n, uint32_t *out_cp) {
    if (!s || n == 0u) return 0u;
    uint8_t b0 = s[0];
    if (b0 < 0x80u) { *out_cp = b0; return 1u; }
    if ((b0 & 0xE0u) == 0xC0u && n >= 2u && (s[1] & 0xC0u) == 0x80u) {
        *out_cp = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(s[1] & 0x3Fu);
        return 2u;
    }
    if ((b0 & 0xF0u) == 0xE0u && n >= 3u && (s[1] & 0xC0u) == 0x80u && (s[2] & 0xC0u) == 0x80u) {
        *out_cp = ((uint32_t)(b0 & 0x0Fu) << 12) | ((uint32_t)(s[1] & 0x3Fu) << 6) |
                  (uint32_t)(s[2] & 0x3Fu);
        return 3u;
    }
    if ((b0 & 0xF8u) == 0xF0u && n >= 4u && (s[1] & 0xC0u) == 0x80u &&
        (s[2] & 0xC0u) == 0x80u && (s[3] & 0xC0u) == 0x80u) {
        *out_cp = ((uint32_t)(b0 & 0x07u) << 18) | ((uint32_t)(s[1] & 0x3Fu) << 12) |
                  ((uint32_t)(s[2] & 0x3Fu) << 6) | (uint32_t)(s[3] & 0x3Fu);
        return 4u;
    }
    *out_cp = 0xFFFDu;
    return 1u;
}

// True when `s[0..n)` contains at least one visible (non-blank, non-zero-width, non-FFFC) scalar.
static inline bool os_lin_sel_has_visible_text(const uint8_t *s, size_t n) {
    size_t i = 0u;
    while (i < n) {
        uint32_t cp = 0u;
        size_t step = os_lin_utf8_decode_one(s + i, n - i, &cp);
        if (step == 0u) break;
        if (!os_lin_cp_is_invisible(cp)) return true;
        i += step;
    }
    return false;
}

// Decode UTF-8 into normalized Unicode scalars (Qt U+2028/U+2029 -> '\n', NBSP U+00A0 -> ' ').
static inline size_t os_lin_atspi_normalize_utf8(const uint8_t *s, size_t n,
                                                 uint32_t *out, size_t cap) {
    size_t i = 0u, o = 0u;
    while (i < n && o < cap) {
        uint32_t cp = 0u;
        size_t step = os_lin_utf8_decode_one(s + i, n - i, &cp);
        if (step == 0u) break;
        if (cp == 0x2028u || cp == 0x2029u) cp = '\n';
        else if (cp == 0x00A0u) cp = ' ';
        out[o++] = cp;
        i += step;
    }
    return o;
}

// Track where `before[from..to)` moved inside `now[0..now_len)` assuming one contiguous edit.
// Handles edits before the span, edits after the span, edits inside the span
// (OS_LIN_SPAN_CHANGED), and ambiguous/removed spans (OS_LIN_SPAN_LOST).
static inline OsLinSpanMatch os_lin_atspi_find_span(const uint32_t *before, size_t before_len,
                                                    const uint32_t *now, size_t now_len,
                                                    size_t from, size_t to,
                                                    size_t *out_from, size_t *out_to) {
    if (out_from) *out_from = 0u;
    if (out_to) *out_to = 0u;
    if (!before || !now || from > to || to > before_len) return OS_LIN_SPAN_LOST;

    size_t most = (before_len < now_len) ? before_len : now_len;
    size_t head = 0u;
    while (head < most && before[head] == now[head]) head++;
    size_t tail = 0u;
    while (tail < most && before[before_len - 1u - tail] == now[now_len - 1u - tail]) tail++;

    size_t after = before_len - to;
    bool stayed = (head >= to);
    bool moved = (tail >= before_len - from);
    if (stayed && moved && before_len != now_len) return OS_LIN_SPAN_LOST;
    if (stayed) {
        if (out_from) *out_from = from;
        if (out_to) *out_to = to;
        return OS_LIN_SPAN_SAME;
    }
    if (moved) {
        if (out_from) *out_from = now_len - (before_len - from);
        if (out_to) *out_to = now_len - after;
        return OS_LIN_SPAN_SAME;
    }
    if (head >= from && tail >= after && now_len >= from + after) {
        if (out_from) *out_from = from;
        if (out_to) *out_to = now_len - after;
        return OS_LIN_SPAN_CHANGED;
    }
    return OS_LIN_SPAN_LOST;
}

static inline void os_lin_atspi_place_clear(OsLinAtspiPlace *p) {
    if (!p) return;
    if (p->doc_cp) {
        explicit_bzero(p->doc_cp, p->doc_len * sizeof(uint32_t));
        free(p->doc_cp);
        p->doc_cp = NULL;
    }
    explicit_bzero(p, sizeof(*p));
}

static inline bool os_lin_atspi_place_clone(const OsLinAtspiPlace *src, OsLinAtspiPlace *dst) {
    if (!dst) return false;
    memset(dst, 0, sizeof(*dst));
    if (!src || !src->valid || !src->doc_cp || src->doc_len == 0u) return false;
    uint32_t *copy = (uint32_t *)malloc(src->doc_len * sizeof(uint32_t));
    if (!copy) return false;
    memcpy(copy, src->doc_cp, src->doc_len * sizeof(uint32_t));
    *dst = *src;
    dst->doc_cp = copy;
    return true;
}
