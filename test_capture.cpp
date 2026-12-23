
#include "capture_queue.h"
#include <assert.h>
#include <stdio.h>

static void* producer(void*) {
    for(unsigned i=0;i<1000;i++)
        enqueue(42,"Teste",5);
    return nullptr;
}

int main() {
    Dialogue d{};

    assert(!dequeue(&d));
    puts("FILA VAZIA: OK");

    for(unsigned i=0;i<16;i++)
        assert(enqueue(i,"Ola CJ",6));

    assert(!enqueue(99,"Extra",5));
    puts("CAPACIDADE 16 E LIMITE: OK");

    for(unsigned i=0;i<8;i++) {
        assert(dequeue(&d));
        assert(d.model==i);
    }

    for(unsigned i=16;i<24;i++)
        assert(enqueue(i,"NPC",3));

    for(unsigned i=8;i<24;i++) {
        assert(dequeue(&d));
        assert(d.model==i);
    }

    assert(!dequeue(&d));
    puts("FIFO E RETORNO CIRCULAR: OK");

    char big[2049];
    memset(big,'A',sizeof(big));

    assert(enqueue(1,big,2048));
    assert(dequeue(&d));
    assert(d.len==2048 && d.text[2048]==0);
    assert(!enqueue(1,big,2049));
    assert(!enqueue(1,big,0));
    assert(!enqueue(1,nullptr,1));
    assert(!enqueue(10001,big,5));
    assert(!enqueue(1,"A\0B",3));
    puts("LIMITES DE TEXTO E MODELO: OK");

    Obj obj{};
    unsigned char* p=(unsigned char*)&obj;
    p[0]=10;
    memcpy(p+1,"OlaCJ",5);

    char out[2048]{};
    uint32_t n=0;

    assert(readText((uintptr_t)&obj,out,n));
    assert(n==5 && !memcmp(out,"OlaCJ",5));
    assert(!readText(1,out,n));
    puts("STRING CURTA E PONTEIRO INVALIDO: OK");

    const char msg[]="Resposta longa de teste";
    Obj longObj{65,sizeof(msg)-1,(uintptr_t)msg};

    assert(readText((uintptr_t)&longObj,out,n));
    assert(n==sizeof(msg)-1);
    longObj.len=99999;
    assert(!readText((uintptr_t)&longObj,out,n));
    puts("STRING LONGA E LIMITE: OK");

    pthread_t threads[4];

    for(auto& t:threads)
        assert(pthread_create(&t,nullptr,producer,nullptr)==0);

    for(auto& t:threads)
        assert(pthread_join(t,nullptr)==0);

    assert(q.count==16);

    unsigned total=0;
    while(dequeue(&d)) {
        assert(d.model==42);
        assert(d.len==5);
        assert(!memcmp(d.text,"Teste",5));
        total++;
    }

    assert(total==16);
    puts("CONCORRENCIA COM 4 PRODUTORES: OK");
    puts("TESTES OFFLINE: 7/7");
}
