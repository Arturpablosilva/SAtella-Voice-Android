# Auditoria ARM64 ABI — V218 `voice_arm64.S` e wrappers experimentais V219.2

**Status:** Análise estática + montagem AArch64 (`clang -target aarch64-linux-android35`) + testes de lógica em host `x86_64`.  
**Aviso crítico:** Nenhum wrapper ARM64 foi executado em hardware AArch64 neste ambiente (host `x86_64`, sem `qemu-aarch64` e sem Moto G54 conectado). Nenhuma validação do runtime do GTA SA ou do `libGeminiNPC64_ptBR.so` foi realizada.  
**Instalação:** Bloqueada (`SATELLA_V219_ALLOW_INSTALL=0`, imposto em tempo de compilação por `v2192/abi/abi_contracts.h`).

---

## 1. Contexto e proveniência

- Baseline preservada: V218, commit `32b03eb7de1ab2cf2d30c6c5d82cebb81b0b62b1` (`main`).
- As versões anteriores V219 e V219.1 foram desenvolvidas em outra conta e **não estão disponíveis** neste ambiente; V219.2 é uma **reconstrução independente** a partir da V218.
- Arquivo auditado: `voice_arm64.S` (SHA256: `6c26bf48b5b5332d52a38237268ed5cf00a72b7bf336fc0137ec1a3145915067`).
- Arquivos correlacionados lidos: `abi.S`, `abi.cpp`, `npc_capture.cpp`, `capture_queue.h`, `monitor_metrics.h`, `utf8_validator.h`, `test_capture.cpp`, `test_monitor.cpp`.

---

## 2. Achados concretos na V218 (`voice_arm64.S` e `npc_capture.cpp`)

| # | Severidade | Linha(s) | Problema encontrado | Efeito real sob AAPCS64 |
|---|------------|----------|---------------------|-------------------------|
| 1 | **Crítica** | `voice_arm64.S:11,25` | `stp x29,x30,[sp,#-64]!` antes de `blr x16` | Desloca `SP` em `-64` bytes antes de chamar a função original. Qualquer argumento passado em pilha (`>8` GP, `>8` FP/SIMD ou struct em pilha) lê lixo do frame do wrapper em vez dos argumentos do chamador. |
| 2 | **Crítica** | `voice_arm64.S:27-32` | Salva e restaura apenas `x0, x1` ao redor de `bl SAtellaVoiceCapture` | Retornos em ponto flutuante (`float`/`double`), `long double` (`q0`), vetores SIMD 128 bits (`q0-q7`) e HFA (até 4 floats/doubles/vetores em `q0-q3`) podem ser silenciosamente corrompidos por `SAtellaVoiceCapture`. Também não restaura `x2-x8`. |
| 3 | **Crítica** | `voice_arm64.S:23-25` | `ldr x16,[x16,:lo12:g_voiceOriginal]` + `blr x16` sem `ldar` e sem `cbz` | Falta semântica *acquire* frente à publicação concorrente de `g_voiceOriginal` e não há checagem de ponteiro nulo (salta para `0x0` -> SIGSEGV se nulo). |
| 4 | **Alta** | `voice_arm64.S:30` | `NZCV`, `FPSR` e `FPCR` não são preservados ao redor de `bl SAtellaVoiceCapture` | Flags de condição e bits de status/controle de ponto flutuante podem ser alterados pelo callback de captura (inclusive via chamadas libc). |
| 5 | **Alta** | `voice_arm64.S:9-40` | Sem landing pad `BTI` | Em páginas protegidas com ARMv8.5 BTI, uma chamada indireta (`bl`/`blr` ou `br` vindo de trampolim) pode gerar `SIGILL` (Branch Target Exception). |
| 6 | **Média** | `voice_arm64.S:20-32` | `SAtellaVoiceCapture` chamado mesmo com captura desabilitada | Paga custo de entrada no C++, leitura de `errno` e `captureEnabled` mesmo quando o gate está em `0`, além de manter o frame de `-64` bytes quando desabilitado. |
| 7 | **Média** | `voice_arm64.S:23-25` + `npc_capture.cpp:288` | `g_voiceOriginal=base+0x2ceec;` (armazenamento não atômico) | Sem `__atomic_store_n(..., __ATOMIC_RELEASE)` nem validação explícita de alinhamento/não-nulidade em helper reutilizável. |
| 8 | **Média** | `voice_arm64.S:11-40` | `errno` protegido apenas em C (`npc_capture.cpp:37,51`) | Correto dentro do corpo de `SAtellaVoiceCapture`, mas não cobre eventual resolução PLT ou falha prévia. Deve permanecer explicitamente documentado e testado. |
| 9 | **Informativa** | `voice_arm64.S:16-39` | `X18` não é modificado; `SP` permanece alinhado em 16 bytes (`-64`) | Correto na V218 e mantido na V219.2. |
| 10 | **Informativa** | `voice_arm64.S:11-39` | `.cfi_restore 29/30` vem após `.cfi_def_cfa_offset 0` | Em unwind linear funciona para `ret`, mas é mais limpo emitir `.cfi_restore` consistentemente com o estado de `SP`/`CFA`. |

### Observação sobre `abi.S` e `abi.cpp` (V218)

- O laboratório da V218 (`abi.cpp`) **não testa `voice_arm64.S`**: ele substitui os call sites por funções C++ geradas pelo compilador (`replaceBig`, `replacePair`, `replaceSimd`). Por isso passou em X8/X0-X1/SIMD mesmo com os bugs #1, #2, #3, #4 e #5 em `voice_arm64.S`.
- `abi.cpp` usa o token inválido/placeholder `$ARM64` (também presente em `npc_capture.cpp:218`), dependente do script de build externo ausente.

---

## 3. Wrappers experimentais V219.2

### A) Fixed ABI — `v2192/abi/voice_arm64_fixed.S` (`SAtellaVoiceEntryFixed`)

- Landing pad `hint #38` (`bti jc`): seguro tanto para `bl`/`blr` quanto para trampolim `br`; executa como `NOP` em CPUs ARMv8.0–v8.4.
- Leitura *acquire* (`ldar`) de `g_satellaVoiceOriginal` e `g_satellaVoiceCaptureEnabled`.
- **Ponteiro original nulo:** `cbz x16` desvia para `brk #0x1` (trap determinístico; **nunca** inventa valor de retorno).
- **Gate desabilitado (`0`):** tail-branch imediato (`br x16`) com `SP` original intacto (preserva argumentos em pilha, `X0-X8`, `Q0-Q7`, `NZCV`, `X18`, `X29`, `X30`).
- **Gate habilitado (`1`):** frame fixo de `256` bytes (alinhado em 16 bytes):
  - `[sp, #0..#15]` `x29, x30`
  - `[sp, #16..#31]` `x19, x20` (`x19` = `x8` de entrada / SRET; `w20` = `w2` de entrada / model)
  - `[sp, #32..#159]` `q0..q7`
  - `[sp, #160..#223]` `x0..x7`
  - `[sp, #224..#239]` `x8, nzcv`
  - `[sp, #240..#255]` `fpsr, fpcr` (escreve `fpcr` somente se alterado, evitando flush de pipeline; `cmp` ocorre antes de restaurar `nzcv`)
- Revalida `g_satellaVoiceCaptureEnabled` com `ldar` após `blr x16` (sem alterar `NZCV`) antes de salvar/restaurar registradores e chamar `SAtellaVoiceCaptureV2192`.
- Nunca lê ou modifica `X18` (Android ShadowCallStack).
- `errno` deve ser preservado por `SAtellaVoiceCaptureV2192`.

**Restrições explícitas (não assumir compatibilidade universal):**
- **Argumentos em pilha:** quando o gate está habilitado, `SP` é deslocado em `-256` bytes antes de `blr x16`. **Não usar** em funções que recebam argumentos em pilha.
- **Metade superior de `Q8-Q15`:** caller-saved sob AAPCS64; não é preservada por este wrapper.
- **PAC (`paciasp`/`autiasp`):** não emitido aqui; requer confirmação de `HWCAP` no dispositivo e consistência de flags de compilação (`-mbranch-protection`) em todo o `.so`.

### B) Shadow Return Stack — `v2192/abi/voice_arm64_shadow.S` + `v2192/abi/shadow_return_stack.cpp`

> **STATUS: EXPERIMENTAL APENAS. NÃO USAR EM PRODUÇÃO** enquanto riscos de unwind, exceções, `longjmp`, cancelamento de thread e PAC não estiverem resolvidos e testados no dispositivo alvo.

- Landing pads `hint #38` (`bti jc`) em `SAtellaVoiceEntryShadow` e `hint #34` (`bti c`) em `SAtellaVoiceShadowReturn`.
- Gate desabilitado (`0`): tail-branch puro `br x16` com `SP` e `X30` originais intactos.
- Gate habilitado (`1`):
  1. Usa frame temporário de `256` bytes abaixo de `SP_orig` (AAPCS64 não possui red zone).
  2. Salva `X0-X8`, `Q0-Q7`, `NZCV`, `FPSR`, `FPCR`, `X29`, `X30` e chama `satella_srs_push(orig_lr, expected_sp, model, x8_entry)`.
  3. Restaura todos os registradores e `SP` exato (`SP_orig`).
  4. Se `push == 0` (bypass: desabilitado, não inicializado, pool cheio, profundidade máxima, reentrância em captura ou `orig_lr`/`sp` nulo): mantém `orig_lr` e executa `br x16`.
  5. Se `push == 1`: ajusta `x30 = &SAtellaVoiceShadowReturn` (via `adrp`/`add`, PIC-safe) e executa `br x16`. A função original roda com **`SP == SP_orig` e argumentos em pilha intactos**.
- Retorno em `SAtellaVoiceShadowReturn`:
  1. Frame temporário de `256` bytes, salva `X0-X8`, `Q0-Q7`, `NZCV`, `FPSR`, `FPCR`.
  2. Chama `satella_srs_pop_and_capture(current_sp)`.
  3. Se retornar `0` (underflow ou `expected_sp` incompatível), trap determinístico `brk #0x2` (com `.cfi_undefined 30` e `CFA = 256` exato).
  4. Grava `orig_lr` recuperado em `[sp, #8]`, restaura todos os registradores e `SP_orig`, e executa `ret`.
- Armazenamento por thread sem alocação dinâmica: pool estático `64 threads x 32 frames`, indexado via `pthread_key_t` apenas para armazenar índice 1-based e liberar slot no destrutor de saída da thread.
- Preserva `errno` via `ErrnoGuard` em `satella_srs_init`, `satella_srs_reset_for_test`, `satella_srs_push` e `satella_srs_pop_and_capture`.
- Nunca lê ou modifica `X18` (Android ShadowCallStack).

**Riscos não resolvidos (bloqueantes para produção):**
1. **Exceções C++ e DWARF unwind:** durante a execução da função original não existe frame do wrapper em `SP`; unwinders não conseguem recuperar `orig_lr` a partir de `SAtellaVoiceShadowReturn`.
2. **`longjmp` / `pthread_exit` / cancelamento de thread:** podem abandonar slots na pilha sombra. Há mitigação parcial via `expected_sp` (descarta frames estritamente mais fundos `expectedSp < spRef`, preservando `==` para recursão por tail-call), mas um `longjmp` para o mesmo `SP` ainda pode desalinhar o estado.
3. **Proteção de retorno (PAC / RAS / debuggers):** substituir `X30` causa uma falha de previsão RAS por chamada capturada, complica backtraces/tombstones e a interação com binários compilados com PAC não está verificada.
4. **Capacidade fixa:** se >64 threads simultâneas ou profundidade >32 forem atingidas, ocorre bypass silencioso (contabilizado em `bypassedNoThreadSlot` e `bypassedDepthFull`).
5. **Reconstrução do `libstdc++` / TLS:** `shadow_return_stack.cpp` não usa `malloc`/`new`/exceções/RTTI; em host Linux depende apenas de `__errno_location`, `pthread_once`, `pthread_key_create`, `pthread_getspecific`, `pthread_setspecific`, `memset` e `SAtellaVoiceCaptureV2192`. Ainda precisa ser linkado e auditado com NDK/Bionic (Etapa 7).

---

## 4. Comportamento fatal residual (ponteiro original nulo / corrupção)

- Prevenção na instalação: `satella_validate_and_publish_original(candidate)` rejeita `0` e endereços não alinhados em 4 bytes; `satella_set_capture_enabled(1)` recusa ativar o gate se `g_satellaVoiceOriginal == 0`.
- Defesa em profundidade no assembly:
  - `brk #0x1`: se `g_satellaVoiceOriginal` for nulo no momento da entrada (ou após `satella_srs_push`).
  - `brk #0x2`: se `satella_srs_pop_and_capture` retornar `0` (underflow/corrupção/incompatibilidade de `expected_sp`).
- Nenhum valor de retorno fictício é sintetizado em nenhuma falha.

---

## 5. Resultados reais obtidos neste ambiente (Etapa 2)

| Verificação | Ferramenta / Alvo | Resultado |
|-------------|-------------------|-----------|
| Montagem `voice_arm64_fixed.S` | `clang -target aarch64-linux-android35 -Wall -Wextra -c` | **OK** (`.text` = `0xe0` = 224 bytes, 7 relocs PIC, `.note.GNU-stack` presente, `.eh_frame` válido, 0 warnings) |
| Montagem `voice_arm64_shadow.S` | `clang -target aarch64-linux-android35 -Wall -Wextra -c` | **OK** (`.text` = `0x188` = 392 bytes, 10 relocs PIC, `.note.GNU-stack` presente, `.eh_frame` válido, 0 warnings) |
| Auditoria `X18` / `W18` | `grep` nos dois `.S` | **OK** (zero referências em instruções) |
| Símbolos de `shadow_return_stack.cpp` | `clang++ -fno-exceptions -fno-rtti -fPIC -c` + `readelf -s` | **OK** (sem `malloc`/`new`/`libstdc++`/`libc++_shared`) |
| Trava `SATELLA_V219_ALLOW_INSTALL=1` | `g++ -DSATELLA_V219_ALLOW_INSTALL=1 -fsyntax-only` | **OK** (rejeitado por `#error`) |
| Lógica SRS (host `x86_64`) | `g++ -Wall -Wextra -Werror -fsanitize=address,undefined` | **11/11 OK** (não é teste ABI ARM64) |
| Lógica SRS (host `x86_64`) | `g++ -Wall -Wextra -Werror -fsanitize=thread` | **11/11 OK** (0 races; não é teste ABI ARM64) |
| Lógica SRS (host `x86_64`) | `clang++ -Wall -Wextra -Werror` (sem sanitizer) | **11/11 OK** (não é teste ABI ARM64) |
| Lógica SRS (host `x86_64`) | `clang++ -fsanitize=address,undefined` / `-fsanitize=thread` | **Indisponível** (`libclang_rt.asan-x86_64.a` e `libclang_rt.tsan-x86_64.a` ausentes na VM) |
| Execução dinâmica ARM64 | `qemu-aarch64` / Moto G54 5G | **Pendente** (`qemu-aarch64` e toolchain `aarch64-linux-gnu-*` ausentes; dispositivo não conectado) |

### Suposições não verificadas (reportadas explicitamente)

- Recursos reais de CPU do Moto G54 5G (`HWCAP` para BTI/PAC/FP16 etc.) não foram consultados no dispositivo.
- Nenhuma verificação de `libGeminiNPC64_ptBR.so`, AML ou GlossHook foi executada.
- Nenhuma dependência externa foi instalada.
