#pragma once

/*
 * SAtella Voice V219.2 — Strict UTF-8 Validator
 *
 * Preserves V218 validation semantics:
 * - Rejects NULL pointer, length 0, or length > 2048 bytes.
 * - Rejects embedded NUL bytes (0x00).
 * - Rejects overlong encodings, UTF-16 surrogates (U+D800..U+DFFF),
 *   code points > U+10FFFF, truncated sequences, and stray continuation bytes.
 */

#include <stddef.h>
#include <stdint.h>

#ifndef SATELLA_MAX_DIALOGUE_BYTES
#define SATELLA_MAX_DIALOGUE_BYTES 2048u
#endif

static inline bool satellaValidUtf8(const char* text, size_t n) {
    if (!text || n == 0 || n > SATELLA_MAX_DIALOGUE_BYTES) {
        return false;
    }

    const unsigned char* s = reinterpret_cast<const unsigned char*>(text);
    size_t i = 0;

    while (i < n) {
        const unsigned c = s[i++];
        unsigned need = 0;
        uint32_t cp = 0;
        uint32_t minimum = 0;

        if (c == 0u) {
            return false;
        }
        if (c <= 0x7fu) {
            continue;
        }

        if (c >= 0xc2u && c <= 0xdfu) {
            need = 1u;
            cp = c & 0x1fu;
            minimum = 0x80u;
        } else if (c >= 0xe0u && c <= 0xefu) {
            need = 2u;
            cp = c & 0x0fu;
            minimum = 0x800u;
        } else if (c >= 0xf0u && c <= 0xf4u) {
            need = 3u;
            cp = c & 0x07u;
            minimum = 0x10000u;
        } else {
            return false;
        }

        if (need > n - i) {
            return false;
        }

        for (unsigned j = 0; j < need; ++j) {
            const unsigned b = s[i++];
            if ((b & 0xc0u) != 0x80u) {
                return false;
            }
            cp = (cp << 6) | (b & 0x3fu);
        }

        if (cp < minimum || cp > 0x10ffffu || (cp >= 0xd800u && cp <= 0xdfffu)) {
            return false;
        }
    }

    return true;
}
