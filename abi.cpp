
#include <Gloss.h>
#include <atomic>
#include <thread>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <vector>

struct Big {
    uint64_t a,b,c,d;
};

struct Pair {
    uint64_t a,b;
};

struct HFA {
    double a,b,c,d;
};

static std::atomic<bool> active{false};
static std::atomic<uint64_t> captures{0};
static std::atomic<uint64_t> errors{0};

extern "C" Big struct_target(uint64_t n) {
    return {n,n+1,n+2,n+3};
}

extern "C" Pair pair_target(uint64_t n) {
    return {n+10,n+20};
}

extern "C" HFA simd_target(
    double a,double b,double c,double d,
    double e,double f,double g,double h
) {
    return {a+e,b+f,c+g,d+h};
}

extern "C" Big struct_site(uint64_t);
extern "C" Pair pair_site(uint64_t);
extern "C" HFA simd_site(
    double,double,double,double,
    double,double,double,double
);

extern "C" char struct_site_branch[];
extern "C" char pair_site_branch[];
extern "C" char simd_site_branch[];

static Big (*oldBig)(uint64_t)=nullptr;
static Pair (*oldPair)(uint64_t)=nullptr;

static HFA (*oldSimd)(
    double,double,double,double,
    double,double,double,double
)=nullptr;

static void capture() {
    if(active.load(std::memory_order_acquire))
        captures.fetch_add(1,std::memory_order_relaxed);
}

static Big replaceBig(uint64_t n) {
    Big r=oldBig(n);
    capture();
    return r;
}

static Pair replacePair(uint64_t n) {
    Pair r=oldPair(n);
    capture();
    return r;
}

static HFA replaceSimd(
    double a,double b,double c,double d,
    double e,double f,double g,double h
) {
    HFA r=oldSimd(a,b,c,d,e,f,g,h);
    capture();
    return r;
}

static void check(bool ok,const char* label) {
    printf("%s: %s\n",label,ok?"OK":"FALHOU");
    if(!ok) _Exit(2);
}

static bool verify(uint64_t n) {
    Big b=struct_site(n);
    Pair p=pair_site(n);
    HFA f=simd_site(
        n,n+1,n+2,n+3,
        n+4,n+5,n+6,n+7
    );
    return b.a==n &&
           b.b==n+1 &&
           b.c==n+2 &&
           b.d==n+3 &&
           p.a==n+10 &&
           p.b==n+20 &&
           f.a==2*n+4 &&
           f.b==2*n+6 &&
           f.c==2*n+8 &&
           f.d==2*n+10;
}

int main() {
    setbuf(stdout,nullptr);

    check(verify(10),"ABI ORIGINAL");

    void* p=nullptr;

    void* h1=GlossHookBranchBL(
        struct_site_branch,
        reinterpret_cast<void*>(replaceBig),
        &p,$ARM64
    );
    oldBig=reinterpret_cast<decltype(oldBig)>(p);
    check(h1 && oldBig,"HOOK RETORNO INDIRETO X8");

    p=nullptr;
    void* h2=GlossHookBranchBL(
        pair_site_branch,
        reinterpret_cast<void*>(replacePair),
        &p,$ARM64
    );
    oldPair=reinterpret_cast<decltype(oldPair)>(p);
    check(h2 && oldPair,"HOOK RETORNO X0 X1");

    p=nullptr;
    void* h3=GlossHookBranchBL(
        simd_site_branch,
        reinterpret_cast<void*>(replaceSimd),
        &p,$ARM64
    );
    oldSimd=reinterpret_cast<decltype(oldSimd)>(p);
    check(h3 && oldSimd,"HOOK SIMD FP");

    active.store(true);
    check(verify(100),"X8 SIMD E RETORNOS");
    check(captures.load()==3,"CAPTURA ATIVA");

    std::vector<std::thread> workers;

    for(int t=0;t<6;t++){
        workers.emplace_back([t](){
            for(uint64_t j=0;j<20000;j++){
                if(!verify(j+100000*t))
                    errors.fetch_add(1);
            }
        });
    }

    std::thread toggle([](){
        for(int j=0;j<10000;j++){
            active.store(true);
            std::this_thread::yield();
            active.store(false);
            std::this_thread::yield();
        }
    });

    for(auto& t:workers)t.join();
    toggle.join();

    active.store(false);
    check(errors.load()==0,"CONCORRENCIA ABI");
    puts("CHAMADAS DE FUNCOES: 360000");

    auto count=captures.load();

    for(int j=0;j<1000;j++){
        if(!verify(j))return 3;
    }

    check(captures.load()==count,
          "CAPTURA ATOMICA DESATIVADA");

    GlossHookDisable(h3);
    GlossHookDisable(h2);
    GlossHookDisable(h1);

    check(verify(500),"DESATIVACAO FUNCIONAL");
    puts("GLOSS DELETE: NAO EXECUTADO");
    puts("ABI LAB: APROVADO");
    return 0;
}
