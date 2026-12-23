#pragma once

/*
 * SAtella Voice V219.2 — Safe Self-Process Memory Read & libc++ String Reader
 *
 * Preserves V218 process_vm_readv strategy with added pointer/length guards.
 * Layout assumes 64-bit little-endian libc++ std::string ABI (24 bytes).
 */

#include "utf8_validator_v2192.h"

#include <stdint.h>
#include <errno.h>
#include <limits.h>
#include <stddef.h>
#include <string.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

struct SatellaStdStringObj {
    uint64_t cap;
    uint64_t len;
    uint64_t ptr;
};

static_assert(sizeof(SatellaStdStringObj) == 24,
              "Expected 24-byte libc++ std::string layout");

static inline uint64_t satellaMonotonicNs() {
    timespec t{};
    if (clock_gettime(CLOCK_MONOTONIC, &t) != 0) {
        return 0;
    }
    return static_cast<uint64_t>(t.tv_sec) * 1000000000ULL +
           static_cast<uint64_t>(t.tv_nsec);
}

// Injectable syscall for deterministic offline failure tests. EINTR retries are bounded.
template<class ReadCall>
static inline bool satellaSafeReadWith(uintptr_t p, void* out, size_t n, ReadCall readCall) {
    if (!p || !out || n == 0 || n > static_cast<size_t>(SSIZE_MAX) || p > UINTPTR_MAX - n) {
        return false;
    }
    iovec local{out, n};
    iovec remote{reinterpret_cast<void*>(p), n};
    const int saved = errno;
    ssize_t rc = -1;
    for (unsigned attempt = 0; attempt < 4; ++attempt) {
        rc = readCall(&local, &remote);
        if (rc != -1 || errno != EINTR) break;
    }
    errno = saved;
    return rc >= 0 && static_cast<size_t>(rc) == n;
}

static inline bool satellaSafeRead(uintptr_t p, void* out, size_t n) {
    return satellaSafeReadWith(p, out, n, [](const iovec* local, const iovec* remote) {
        return process_vm_readv(getpid(), local, 1, remote, 1, 0);
    });
}

static inline bool satellaReadText(uintptr_t p, char* text, uint32_t& outLen) {
    outLen = 0;
    if (!text) {
        return false;
    }

    SatellaStdStringObj obj{};
    if (!satellaSafeRead(p, &obj, sizeof(obj))) {
        return false;
    }

    uint32_t n = 0;
    if ((obj.cap & 1ULL) == 0ULL) {
        /* libc++ short-string optimization (SSO): length stored in byte 0 >> 1. */
        n = static_cast<uint32_t>((static_cast<uint8_t>(obj.cap)) >> 1);
        if (n == 0 || n > 22u) {
            return false;
        }
        memcpy(text, reinterpret_cast<const char*>(&obj) + 1, n);
    } else {
        const uint64_t allocCap = obj.cap & ~1ULL;
        if (obj.len == 0 || obj.len > SATELLA_MAX_DIALOGUE_BYTES ||
            obj.len >= allocCap || obj.ptr == 0) {
            return false;
        }
        n = static_cast<uint32_t>(obj.len);
        if (!satellaSafeRead(static_cast<uintptr_t>(obj.ptr), text, n)) {
            return false;
        }
    }

    if (memchr(text, 0, n) != nullptr) {
        return false;
    }
    outLen = n;
    return true;
}
