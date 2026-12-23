# AUDIT_V2192 — Relatório Técnico Consolidado (Offline)

**Branch:** `experimental/v2192`  
**Baseline protegida (`main`):** `32b03eb7de1ab2cf2d30c6c5d82cebb81b0b62b1` (12/12 SHA256 intactos)  
**Instalação:** **BLOQUEADA** (`SATELLA_V219_ALLOW_INSTALL=0` imposto por `#error`)  
**Checkpoints anteriores publicados:** `9f7b3551ec60345ce4c4832ba7b6f51a7e7ad50f` (Etapas 1–2), `6b5b2f1a6e889be02fd519822abe26cc3f991240` (Etapas 3–4).

## 1. Resumo de resultados reais (host `x86_64`)

| Módulo | Verificação | Resultado |
|--------|-------------|-----------|
| Baseline V218 | `sha256sum -c v2192/V218_SHA256SUMS.txt` | **PASS** (12/12) |
| Wrappers ARM64 | `clang -target aarch64-linux-android35 -Wall -Wextra -c` | **PASS** (`fixed`: 224 B, `shadow`: 392 B, 0 warnings, 0 `x18`/`w18`) |
| SRS host logic | GCC ASan+UBSan, GCC TSan, Clang plain | **PASS** (11/11 × 3 = 33/33) |
| Fila MPSC | GCC ASan+UBSan, GCC TSan, Clang plain | **PASS** (7/7 × 3 = 21/21; `cap=64`: 6000/6000, `droppedContention=0`) |
| Lifecycle + Logger | GCC ASan+UBSan, GCC TSan, Clang plain | **PASS** (7/7 × 3 = 21/21; 0 `GlossHookDelete`) |
| Benchmark MPSC | `bench_mpsc_capacities.cpp` (Clang `-O2`, 50×40=2000) | **PASS** (ver tabela abaixo) |
| `audit_elf.py` | Teste negativo em ELF `x86_64` | **PASS** (rejeitou `x86_64`, `libstdc++`, `libgcc_s` e exports AML ausentes) |
| `validate_termux_arm64.sh` | Execução isolada em `x86_64` | **PASS=5 FAIL=0 SKIP=2** |
| Laboratório dinâmico ARM64 | `abi_lab_arm64.cpp` | **SKIP** (host é `x86_64`, sem `qemu-aarch64`) |
| Clang ASan/UBSan/TSan | Link de `libclang_rt.*-x86_64.a` | **SKIP** (bibliotecas ausentes na VM) |

## 2. Benchmark de capacidade MPSC (`50 × 40 = 2000`, barreira de 8 threads, Clang `-O2`)

| Capacidade | Memória (`sizeof`) | Aceitos/Total | `droppedFull` | `droppedContention` | Média | p95 | p99 | Máx |
|-----------:|-------------------:|--------------:|--------------:|--------------------:|------:|----:|----:|----:|
| 16 | 34048 B | 1628/2000 | 372 | 0 | 32.6 µs | 108.5 µs | 474.3 µs | 590.6 µs |
| 32 | 67840 B | 1984/2000 | 16 | 0 | 30.8 µs | 125.0 µs | 133.4 µs | 148.6 µs |
| **64** | **135424 B** | **2000/2000** | **0** | **0** | **19.5 µs** | **96.8 µs** | **111.3 µs** | **113.5 µs** |
| 128 | 270592 B | 2000/2000 | 0 | 0 | 31.7 µs | 100.4 µs | 358.3 µs | 437.1 µs |

## 3. Bugs reais corrigidos nesta linha V219.2
1. `SatellaMpscQueue::reset(startSeq)`: indexação `slots_[i]` corrigida para `slots_[seq & kMask]`.
2. `SatellaHookLifecycle::startMockForTest()`: tentativa repetida não sobrescreve mais estado `Active`.
3. `voice_arm64_shadow.S`: `.eh_frame`/CFI ajustado inline nos traps `brk #0x1`/`brk #0x2`.

## 4. Limitações e bloqueadores reais
- **Wrapper A (`Fixed`):** desloca `SP` em `-256` bytes quando ativo; incompatível com argumentos em pilha.
- **Wrapper B (`Shadow`):** proibido para produção devido a riscos não resolvidos de exceções C++/DWARF unwind, `longjmp`, cancelamento de thread, PAC e RAS.
- **Fila MPSC:** **não é estritamente lock-free** perante produtor permanentemente interrompido após CAS em `tail_` (*head-of-line blocking*, sem sobrescrita/leitura parcial).
- **AML / GlossHook / GTA:** AML instalado `1.4` vs headers locais `1.5` (não presumir compatibilidade). Offsets históricos (`0x2948c`, `0x295f4`, `0x29748` → `0x2ceec`, prólogo `0xfc180fea`) **não** estão validados contra o `libGeminiNPC64_ptBR.so` real.
- **Dependências ausentes na VM:** `ANDROID_NDK_HOME`, `SATELLA_AML_INCLUDE`, `SATELLA_GLOSS_INCLUDE`, `llvm-objdump`, `qemu-aarch64`, `libclang_rt.{asan,tsan}-x86_64.a`.

## 5. Detalhes em relatórios dedicados
- `v2192/docs/ABI_AUDIT_V218.md`
- `v2192/docs/MPSC_QUEUE_AUDIT.md`
- `v2192/docs/GLOSSHOOK_AML_AUDIT.md`
