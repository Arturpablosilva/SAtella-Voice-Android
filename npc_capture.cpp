#include "Gloss.h"

#include "monitor_metrics.h"
#include <inttypes.h>
#include <stdio.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <link.h>
#include <elf.h>
#include <mod/amlmod.h>
#include <mod/iaml.h>
#include <mod/interface.h>

MYMOD(net.satella.voice.capture,
      SAtella Dialogue Monitor, 2.1.8, SAtella)

#define ROOT "/storage/emulated/0/Android_Unprotected/Data/com.rockstargames.gtasa/mods/"

static unsigned captureEnabled=0;

static void report(const char* s) {
    FILE* f=fopen(ROOT "SAtellaDialogueMonitor_status.txt","a");
    if(f) {
        fprintf(f,"%s\n",s);
        fclose(f);
    }
}

extern "C" {
    __attribute__((visibility("hidden")))
    uintptr_t g_voiceOriginal=0;
    void SAtellaVoiceEntry();
}

extern "C" __attribute__((visibility("hidden")))
void SAtellaVoiceCapture(unsigned model,uintptr_t result) {
    int saved=errno;

    if(__atomic_load_n(&captureEnabled,__ATOMIC_ACQUIRE)) {
        char text[2048];
        uint32_t n=0;

        if(readText(result,text,n)) {
            enqueue(model,text,n);
        } else {
            __atomic_add_fetch(&readFailures,1,
                __ATOMIC_RELAXED);
        }
    }

    errno=saved;
}


static unsigned monitorStop=0;
static unsigned monitorStarted=0;

static void* monitorWorker(void*) {
    MonitorStats stats{};
    Dialogue d{};
    uint64_t last=monotonicNs();

    report("MONITOR THREAD: INICIADA");

    while(!__atomic_load_n(
        &monitorStop,__ATOMIC_ACQUIRE)) {

        bool received=dequeue(&d);

        if(received) {
            consumeMetrics(stats,d);

            char line[256];

            snprintf(line,sizeof(line),
                "NPC CAPTURADO: MODEL=%u BYTES=%u SEQ=%" PRIu64,
                d.model,d.len,stats.processed);

            report(line);
            memset(&d,0,sizeof(d));
        }

        uint64_t now=monotonicNs();

        if(now>=last &&
           now-last>=5000000000ULL) {

            pthread_mutex_lock(&q.lock);
            unsigned count=q.count;
            unsigned accepted=q.accepted;
            unsigned full=q.dropped;
            pthread_mutex_unlock(&q.lock);

            char line[512];

            snprintf(line,sizeof(line),
                "METRICAS: ACEITOS=%u PROCESSADOS=%" PRIu64
                " FILA=%u CHEIA=%u INVALIDOS=%u"
                " CONTENCAO=%u LEITURA_FALHA=%u"
                " BYTES=%" PRIu64
                " LATENCIA_MEDIA_US=%" PRIu64
                " LATENCIA_MAX_US=%" PRIu64,
                accepted,stats.processed,count,full,
                __atomic_load_n(&invalidCount,__ATOMIC_RELAXED),
                __atomic_load_n(&contentionCount,__ATOMIC_RELAXED),
                __atomic_load_n(&readFailures,__ATOMIC_RELAXED),
                stats.bytes,
                stats.processed
                    ? stats.latencyNs/stats.processed/1000
                    : uint64_t(0),
                stats.maxLatencyNs/1000);

            report(line);
            last=now;
        }

        if(!received)
            usleep(50000);
    }

    memset(&d,0,sizeof(d));
    report("MONITOR THREAD: FINALIZADA");
    return nullptr;
}

static bool startMonitor() {
    pthread_attr_t attr;

    if(pthread_attr_init(&attr)!=0)
        return false;

    int rc=pthread_attr_setdetachstate(
        &attr,PTHREAD_CREATE_DETACHED);

    pthread_t thread;

    if(rc==0)
        rc=pthread_create(
            &thread,&attr,monitorWorker,nullptr);

    pthread_attr_destroy(&attr);

    if(rc!=0)
        return false;

    __atomic_store_n(
        &monitorStarted,1,__ATOMIC_RELEASE);

    return true;
}

static uintptr_t base=0;
static unsigned matches=0;
static bool covered=false;

static const uintptr_t offsets[]={
    0x2948c,0x295f4,0x29748
};

static const uint32_t expected[]={
    0x94000e98,0x94000e3e,0x94000de9
};

static int inspect(dl_phdr_info* info,size_t,void*) {
    const char* name=strrchr(info->dlpi_name,'/');
    name=name?name+1:info->dlpi_name;

    if(strcmp(name,"libGeminiNPC64_ptBR.so"))
        return 0;

    matches++;
    base=info->dlpi_addr;
    unsigned hits=0;

    const uintptr_t checks[]={
        0x2948c,0x295f4,0x29748,0x2ceec
    };

    for(auto off:checks) {
        for(unsigned i=0;i<info->dlpi_phnum;i++) {
            const auto& h=info->dlpi_phdr[i];

            if(h.p_type==PT_LOAD &&
               (h.p_flags&PF_X) &&
               off>=h.p_vaddr &&
               off-h.p_vaddr+4<=h.p_memsz) {
                hits++;
                break;
            }
        }
    }

    covered=hits==4;
    return 0;
}


ON_MOD_LOAD() {
    report("SATELLA DIALOGUE MONITOR 2.1.8");
    report("MODO OFFLINE");
}

static unsigned installAttempted=0;


static void* satellaHandles[3]={};
static unsigned satellaHandleCount=0;

template<typename A,typename B,typename C>
static bool satellaPersistentHook(A addr,B func,C) {
    if(satellaHandleCount>=3)return false;

    void* previous=nullptr;

    void* handle=GlossHookBranchBL(
        reinterpret_cast<void*>(addr),
        reinterpret_cast<void*>(func),
        &previous,$ARM64
    );

    if(!handle)return false;

    satellaHandles[satellaHandleCount++]=handle;

    return previous!=nullptr;
}

ON_ALL_MODS_LOAD() {
    report("V218 EXPERIMENTAL: INSTALACAO BLOQUEADA");
    return;

    if(__atomic_exchange_n(
        &installAttempted,1,__ATOMIC_ACQ_REL)) {
        report("ABORT: INSTALACAO REPETIDA");
        return;
    }
    if(!aml) {
        report("ABORT: AML AUSENTE");
        return;
    }

    struct stat st{};

    if(lstat(ROOT "libSAtellaVoice.so",&st)==0 ||
       errno!=ENOENT) {
        report("ABORT: V1 PRESENTE");
        return;
    }

    if(lstat(ROOT "SAtellaVoice_runtime/active",&st)==0 ||
       errno!=ENOENT) {
        report("ABORT: MARCADOR V1 PRESENTE");
        return;
    }

    dl_iterate_phdr(inspect,nullptr);

    if(matches!=1 || !base || !covered) {
        report("ABORT: MODULE INVALID");
        return;
    }

    uint32_t first=0;

    if(!safeRead(base+0x2ceec,&first,4) ||
       first!=0xfc180fea) {
        report("ABORT: ORIGINAL MISMATCH");
        return;
    }

    for(unsigned i=0;i<3;i++) {
        uint32_t word=0;

        if(!safeRead(base+offsets[i],&word,4) ||
           word!=expected[i] ||
           aml->GetBranchDest(base+offsets[i])
               !=base+0x2ceec) {
            report("ABORT: CALLSITE MISMATCH");
            return;
        }
    }

    if(!startMonitor()) {
        report("ABORT: MONITOR THREAD");
        return;
    }

    g_voiceOriginal=base+0x2ceec;

    unsigned installed=0;

    for(unsigned i=0;i<3;i++) {
        void* previous=nullptr;

        if(!satellaPersistentHook((void*)(base+offsets[i]),
                        (void*)&SAtellaVoiceEntry,
                        &previous))
            break;

        installed++;
    }

    char status[80];
    snprintf(status,sizeof(status),
             "CAPTURE HOOKS: %u/3",installed);
    report(status);

    if(installed!=3) {
        __atomic_store_n(
            &captureEnabled,0,__ATOMIC_RELEASE);

        __atomic_store_n(
            &monitorStop,1,__ATOMIC_RELEASE);

        report("CAPTURE DESATIVADA: HOOK PARCIAL");
        report("REINICIO NECESSARIO: SEM NOVA TENTATIVA");
        return;
    }

    __atomic_store_n(&captureEnabled,1,__ATOMIC_RELEASE);

    report("CAPTURE ATIVA: FILA NATIVA 16");
    report("UTF8: VALIDACAO ATIVA");
    report("MONITOR: METADADOS SEM TEXTO");
    report("GEMINI TTS: NAO INTEGRADO");
}
