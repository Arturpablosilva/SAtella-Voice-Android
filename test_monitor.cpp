
#include "monitor_metrics.h"
#include <assert.h>
#include <stdio.h>

int main() {
    assert(validUtf8("Ola CJ",6));
    puts("ASCII: OK");

    const char pt[]="Olá, você está bem?";
    assert(validUtf8(pt,sizeof(pt)-1));
    puts("PORTUGUES UTF8: OK");

    assert(validUtf8("\xf0\x9f\x98\x80",4));
    puts("UNICODE 4 BYTES: OK");

    assert(!validUtf8("\xc0\xaf",2));
    assert(!validUtf8("\xed\xa0\x80",3));
    assert(!validUtf8("\xf4\x90\x80\x80",4));
    assert(!validUtf8("\xe2\x82",2));
    assert(!validUtf8("\x80",1));
    assert(!validUtf8("A\0B",3));
    puts("UTF8 INVALIDO: OK");

    char big[2049];
    memset(big,'A',sizeof(big));

    assert(validUtf8(big,2048));
    assert(!validUtf8(big,2049));
    assert(!validUtf8(nullptr,1));
    assert(!validUtf8(big,0));
    puts("LIMITES UTF8: OK");

    for(unsigned i=0;i<16;i++)
        assert(enqueue(i,pt,sizeof(pt)-1));

    assert(!enqueue(99,"Extra",5));
    assert(q.dropped==1);
    puts("FILA CHEIA E CONTADOR: OK");

    MonitorStats stats{};
    Dialogue d{};

    for(unsigned i=0;i<16;i++) {
        assert(dequeue(&d));
        assert(d.model==i);
        consumeMetrics(stats,d);
    }

    assert(!dequeue(&d));
    assert(stats.processed==16);
    assert(stats.bytes==16*(sizeof(pt)-1));
    puts("CONSUMO FIFO E METRICAS: OK");

    assert(!enqueue(1,"\xc0\xaf",2));
    assert(invalidCount==1);
    puts("CONTADOR INVALIDOS: OK");

    pthread_mutex_lock(&q.lock);
    assert(!enqueue(1,"Teste",5));
    pthread_mutex_unlock(&q.lock);

    assert(contentionCount==1);
    puts("CONTADOR CONTENCAO: OK");

    for(unsigned i=0;i<64;i++) {
        assert(enqueue(i,"NPC",3));
        assert(dequeue(&d));
        assert(d.model==i);
    }

    puts("REUTILIZACAO DA FILA: OK");
    puts("NOVOS TESTES: 10/10");
}
