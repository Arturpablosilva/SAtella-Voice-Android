
#pragma once
#include <time.h>
#include "utf8_validator.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>
#include <sys/uio.h>
#include <pthread.h>
#include <errno.h>

struct Obj {
    uint64_t cap,len,ptr;
};

struct Packet {
    uint32_t magic,seq,model,len;
    uint64_t timestamp;
    char text[2048];
};

static_assert(sizeof(Obj)==24);
static_assert(sizeof(Packet)==2072);

static bool safeRead(uintptr_t p,void* out,size_t n) {
    if (!p || p>UINTPTR_MAX-n) return false;
    iovec a{out,n},b{(void*)p,n};
    return process_vm_readv(getpid(),&a,1,&b,1,0)
        == (ssize_t)n;
}

static bool readText(uintptr_t p,char* text,uint32_t& n) {
    Obj o{};
    if(!safeRead(p,&o,sizeof(o))) return false;
    if(!(o.cap&1)) {
        n=((uint8_t)o.cap)>>1;
        if(!n || n>22) return false;
        memcpy(text,((char*)&o)+1,n);
    } else {
        if(!o.len || o.len>2048 ||
           o.len>=(o.cap&~1ULL)) return false;
        n=(uint32_t)o.len;
        if(!safeRead(o.ptr,text,n)) return false;
    }
    return !memchr(text,0,n);
}

static uint64_t monotonicNs() {
    timespec t{};
    if(clock_gettime(CLOCK_MONOTONIC,&t)!=0)
        return 0;
    return uint64_t(t.tv_sec)*1000000000ULL+
        uint64_t(t.tv_nsec);
}

struct Dialogue {
    uint64_t queuedNs;
    uint32_t model;
    uint32_t len;
    char text[2049];
};

struct NativeQueue {
    pthread_mutex_t lock;
    Dialogue slots[16];
    unsigned head;
    unsigned tail;
    unsigned count;
    unsigned accepted;
    unsigned dropped;
};

static NativeQueue q={
    PTHREAD_MUTEX_INITIALIZER,{},0,0,0,0,0
};

static unsigned invalidCount=0;
static unsigned contentionCount=0;
static unsigned readFailures=0;

static bool enqueue(unsigned model,
                    const char* text,unsigned n) {
    if(model>10000 || !validUtf8(text,n)) {
        __atomic_add_fetch(&invalidCount,1,
            __ATOMIC_RELAXED);
        return false;
    }

    if(pthread_mutex_trylock(&q.lock)!=0) {
        __atomic_add_fetch(&contentionCount,1,
            __ATOMIC_RELAXED);
        return false;
    }

    if(q.count==16) {
        q.dropped++;
        pthread_mutex_unlock(&q.lock);
        return false;
    }

    Dialogue& d=q.slots[q.tail];
    d.queuedNs=monotonicNs();
    d.model=model;
    d.len=n;
    memcpy(d.text,text,n);
    d.text[n]=0;

    q.tail=(q.tail+1)%16;
    q.count++;
    q.accepted++;

    pthread_mutex_unlock(&q.lock);
    return true;
}

static bool dequeue(Dialogue* out) {
    if(!out) return false;

    pthread_mutex_lock(&q.lock);

    if(!q.count) {
        pthread_mutex_unlock(&q.lock);
        return false;
    }

    *out=q.slots[q.head];
    memset(&q.slots[q.head],0,sizeof(Dialogue));
    q.head=(q.head+1)%16;
    q.count--;

    pthread_mutex_unlock(&q.lock);
    return true;
}
