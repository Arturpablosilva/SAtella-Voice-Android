# Auditoria da Fila MPSC — V218 vs V219.2

**Status:** Executado em host `x86_64` sob GCC (ASan+UBSan e TSan) e Clang (plain).  
**Aviso:** Testes de fila em `x86_64` validam lógica e modelo de memória C++17 em host; reexecução em ARM64 (Moto G54 5G / Termux) continua pendente (Etapa 6/8) por causa da ordenação de memória mais fraca do ARMv8.

---

## 1. Causa raiz da perda na V218/V219.1

Em `capture_queue.h` (V218), `enqueue()` usa `pthread_mutex_trylock(&q.lock)`, enquanto `dequeue()` e o snapshot periódico de métricas (`npc_capture.cpp:88`) usam `pthread_mutex_lock(&q.lock)`.

- Sob cenários densos (e especialmente sob ASan/UBSan, que amplia o tempo dentro da seção crítica), **qualquer** colisão produtor×produtor, produtor×consumidor ou produtor×métricas faz `trylock` falhar imediatamente e descartar o diálogo em `contentionCount`, **mesmo com slots livres na fila**.
- Além disso, `q.accepted` e `q.dropped` eram `unsigned` (32 bits) e `safeRead()` não checava `!out` nem `n == 0`.

---

## 2. Solução V219.2 (`v2192/queue/mpsc_dialogue_queue.h`)

- Anel MPSC limitado baseado em sequência por slot (Dmitry Vyukov), alinhado em cache line (`alignas(64)`).
- Zero alocação dinâmica no caminho de captura.
- Zero mutexes em `tryEnqueue`, `tryDequeue` e `snapshotMetrics`.
- Orçamento finito de retentativas no produtor (`MaxSpinAttempts = 64`), com dica `yield`/`pause` (sem espera ilimitada).
- Aritmética segura contra wraparound de 64 bits: `static_cast<int64_t>(seq - pos)` (subtração sem sinal antes do cast).
- **Bug real detectado e corrigido durante o teste:** `reset(startSeq)` inicialmente gravava `slots_[i]` em vez de `slots_[seq & kMask]`, falhando quando `startSeq = UINT64_MAX - 5`. Corrigido imediatamente e coberto por `TEST 3`.
- Validação UTF-8 estrita (`utf8_validator_v2192.h`) e leitura segura (`safe_memory_read.h`) preservam integralmente a V218, com guardas extras (`!out`, `n == 0`, `obj.ptr == 0`).

### Classificação honesta de concorrência (NÃO é estritamente lock-free)

- **Não declarada como estritamente lock-free** perante um produtor permanentemente interrompido/morto.
- Se um produtor vencer o CAS em `tail_` e for interrompido antes de publicar `sequence = pos + 1`, o consumidor único aguarda nessa posição (*head-of-line blocking*, sem ler dados pela metade) e produtores subsequentes eventualmente recebem `DroppedFull` quando `tail - head == Capacity` (sem sobrescrever o slot em voo).
- Produtores concorrentes continuam avançando nos demais slots livres até o anel encher. Esse comportamento é verificado explicitamente por `TEST 7`.

---

## 3. Resultados reais — Comparação V218 vs V219.2

Cenário: **50 rodadas × 40 diálogos = 2000 diálogos**, 8 produtores liberados simultaneamente por barreira com consumidor concorrente.

| Implementação | Compilador / Sanitizer | Aceitos | `droppedFull` (saturação) | `droppedContention` (falsa perda) |
|---------------|------------------------|--------:|--------------------------:|----------------------------------:|
| V218 (`mutex_trylock`, cap=16) | GCC ASan+UBSan | 1244/2000 | 100 | **656** |
| V219.2 (MPSC ring, cap=16) | GCC ASan+UBSan | 1548/2000 | 452 | **0** |
| V219.2 (MPSC ring, cap=64) | GCC ASan+UBSan | **2000/2000** | **0** | **0** |
| V218 (`mutex_trylock`, cap=16) | GCC TSan | 573/2000 | 25 | **1402** |
| V219.2 (MPSC ring, cap=16) | GCC TSan | 1497/2000 | 503 | **0** |
| V219.2 (MPSC ring, cap=64) | GCC TSan | **2000/2000** | **0** | **0** |
| V218 (`mutex_trylock`, cap=16) | Clang plain | 1200/2000 | 115 | **685** |
| V219.2 (MPSC ring, cap=16) | Clang plain | 1754/2000 | 246 | **0** |
| V219.2 (MPSC ring, cap=64) | Clang plain | **2000/2000** | **0** | **0** |

### Suite `test_mpsc_queue.cpp` (7/7)
- **GCC ASan+UBSan (`-Wall -Wextra -Werror`):** `7/7 OK` (`TEST 5`: `accepted=4000 consumed=4000 droppedFullRetry=2382 droppedCont=0 snapshots=6200`)
- **GCC TSan (`-Wall -Wextra -Werror`):** `7/7 OK` (`TEST 5`: `accepted=4000 consumed=4000 droppedFullRetry=8686 droppedCont=0 snapshots=3201`, 0 data races)
- **Clang plain (`-Wall -Wextra -Werror`):** `7/7 OK` (`TEST 5`: `accepted=4000 consumed=4000 droppedFullRetry=721 droppedCont=0 snapshots=4214`)
- **Clang ASan+UBSan / TSan:** indisponíveis nesta VM (`libclang_rt.asan-x86_64.a` e `libclang_rt.tsan-x86_64.a` ausentes).

---

## 4. Pendências

- Executar `test_mpsc_queue.cpp` e `test_compare_v218_vs_v2192.cpp` em AArch64 real (Termux no Moto G54 5G) para validar barreiras *acquire/release* em ARMv8.
- Definir capacidade final do anel de produção (`64` recomendado como mínimo para rajadas densas de 40 diálogos).
