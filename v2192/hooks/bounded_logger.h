#pragma once

/*
 * SAtella Voice V219.2 — Bounded Thread-Safe Metadata Logger
 *
 * Fixes V218 npc_capture.cpp:21-27 issues:
 * - Protects all file I/O with a pthread_mutex_t.
 * - Enforces hard byte cap (maxBytes) and entry cap (maxEntries).
 * - Checks write/flush errors explicitly instead of ignoring return values.
 * - Designed for metadata-only entries (no raw dialogue text in production logs).
 * - Supports optional sink callback for offline unit tests without touching GTA paths.
 */

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

struct SatellaLogStats {
    uint64_t writtenEntries;
    uint64_t writtenBytes;
    uint64_t droppedCap;
    uint64_t writeErrors;
};

class SatellaBoundedLogger {
public:
    using SinkFn = bool (*)(const char* line, size_t len, void* user);

    SatellaBoundedLogger(uint64_t maxBytes = 64u * 1024u,
                         uint64_t maxEntries = 512u,
                         const char* path = nullptr,
                         SinkFn sink = nullptr,
                         void* user = nullptr)
        : maxBytes_(maxBytes),
          maxEntries_(maxEntries),
          path_(path),
          sink_(sink),
          user_(user) {
        pthread_mutex_init(&lock_, nullptr);
    }

    ~SatellaBoundedLogger() {
        pthread_mutex_destroy(&lock_);
    }

    SatellaBoundedLogger(const SatellaBoundedLogger&) = delete;
    SatellaBoundedLogger& operator=(const SatellaBoundedLogger&) = delete;

    bool logLine(const char* line) {
        if (!line) {
            return false;
        }
        const size_t rawLen = strlen(line);
        const size_t clampedLen = rawLen > 255u ? 255u : rawLen;
        char buf[257];
        memcpy(buf, line, clampedLen);
        buf[clampedLen] = '\n';
        buf[clampedLen + 1u] = '\0';
        const size_t totalLen = clampedLen + 1u;

        pthread_mutex_lock(&lock_);

        if (entries_ >= maxEntries_ || bytes_ + totalLen > maxBytes_) {
            droppedCap_++;
            pthread_mutex_unlock(&lock_);
            return false;
        }

        bool ok = false;
        if (sink_) {
            ok = sink_(buf, totalLen, user_);
        } else if (path_ && path_[0] != '\0') {
            FILE* f = fopen(path_, "ab");
            if (f) {
                const size_t w = fwrite(buf, 1u, totalLen, f);
                const int rc = fclose(f);
                ok = (w == totalLen && rc == 0);
            }
        } else {
            ok = false;
        }

        if (ok) {
            entries_++;
            bytes_ += totalLen;
        } else {
            writeErrors_++;
        }

        pthread_mutex_unlock(&lock_);
        return ok;
    }

    SatellaLogStats stats() const {
        pthread_mutex_lock(&lock_);
        SatellaLogStats s{entries_, bytes_, droppedCap_, writeErrors_};
        pthread_mutex_unlock(&lock_);
        return s;
    }

private:
    mutable pthread_mutex_t lock_{};
    uint64_t maxBytes_;
    uint64_t maxEntries_;
    const char* path_;
    SinkFn sink_;
    void* user_;
    uint64_t entries_{0};
    uint64_t bytes_{0};
    uint64_t droppedCap_{0};
    uint64_t writeErrors_{0};
};
