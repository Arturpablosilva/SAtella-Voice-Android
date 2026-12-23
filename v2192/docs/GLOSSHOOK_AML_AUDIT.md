# Auditoria GlossHook, AML e Ciclo de Vida — V219.2 (Etapa 4)

**Status:** Auditoria estática da V218 (`npc_capture.cpp`) + controlador de ciclo de vida offline (somente mocks) + logger limitado.  
**Restrição mantida:** Nenhum hook real instalado, nenhum `GlossHookDelete`, nenhum descarregamento de trampolins residentes, `SATELLA_V219_ALLOW_INSTALL=0`.

---

## 1. Achados em `npc_capture.cpp` (V218)

| # | Severidade | Linha(s) | Achado | Mitigação V219.2 |
|---|------------|----------|--------|------------------|
| 1 | **Crítica** | `npc_capture.cpp:288` | `g_voiceOriginal = base + 0x2ceec` gravado de forma não atômica e sem verificar `previous` retornado pelos hooks | Publicação com `std::memory_order_release` somente após validar alinhamento/não-nulidade; rejeita `previous == nullptr` ou `previous != expectedTarget`. |
| 2 | **Crítica** | `npc_capture.cpp:210-226,293` | `satellaPersistentHook` ignora o parâmetro `C` (`&previous`) e guarda `handle` mesmo quando `previous == nullptr`, sem chamar `GlossHookDisable(handle)` | Interface V219.2 devolve `outPrevious` corretamente, registra `handle` imediatamente e chama `disableHook()` em ordem reversa para qualquer falha parcial. |
| 3 | **Alta** | `npc_capture.cpp:133,283-318` | Worker criado com `PTHREAD_CREATE_DETACHED` **antes** da instalação dos hooks | Worker agora é **joinable**, criado somente após 3/3 hooks validados; gate atômico só abre após `workerReady == 1`. |
| 4 | **Alta** | `npc_capture.cpp:21-27` | `report()` faz `fopen/fprintf/fclose` sem mutex, sem limite de tamanho/entradas e sem checar erros de escrita | `SatellaBoundedLogger` com `pthread_mutex_t`, limites `maxBytes`/`maxEntries`, contadores `droppedCap`/`writeErrors` e saída limitada a metadados. |
| 5 | **Média** | `npc_capture.cpp:244-254` | `lstat` testa `errno != ENOENT` sem zerar `errno = 0` previamente | Deve limpar `errno = 0` antes de cada `lstat` quando habilitado em build Android futuro. |
| 6 | **Média** | `npc_capture.cpp:218` | Placeholder `$ARM64` não compilável diretamente | A ser substituído por assinatura/enum real do `Gloss.h` no build NDK (Etapa 7). |
| 7 | **Informativa** | `npc_capture.cpp:229-230` | `return;` bloqueando instalação real em `ON_ALL_MODS_LOAD()` | Preservado e reforçado com trava de compilação `#error` se `SATELLA_V219_ALLOW_INSTALL != 0`. |

---

## 2. Política GlossHook e trampolins residentes

- **`GlossHookDisable`:** restaura o comportamento da chamada, mas **não** restaura os bytes `BL` originais. Isso é aceito apenas como desativação lógica — não constitui rollback binário completo.
- **`GlossHookDelete`:** **PROIBIDO** na V219.2 (provocou `SIGILL` em experimentos anteriores). A interface `SatellaHookOps` nem sequer expõe operação de delete ou unload.
- **Trampolins:** permanecem residentes até o encerramento do processo; nenhum código de hook vivo é descarregado.
- **Gate atômico:** nasce em `0`, é aberto (`release`) somente após validação completa (`3/3` hooks com `previous == expectedTarget` + worker joinable pronto) e fechado (`release`) antes de `pthread_join` no encerramento.

---

## 3. Offsets históricos da `libGeminiNPC64_ptBR.so` (APENAS REFERÊNCIA)

> **NÃO é prova de compatibilidade** com o binário atualmente instalado no dispositivo. O ELF real não está disponível neste ambiente e não foi validado.

Verificação puramente aritmética das palavras `BL` históricas fornecidas:

| Callsite histórico | Palavra `BL` | `is_BL` | `imm26` | Destino decodificado | Confere com `0x2ceec` |
|--------------------|--------------|---------|---------|----------------------|-----------------------|
| `0x2948c` | `0x94000e98` | Sim | `0xe98` | `0x2ceec` | Sim (aritmética apenas) |
| `0x295f4` | `0x94000e3e` | Sim | `0xe3e` | `0x2ceec` | Sim (aritmética apenas) |
| `0x29748` | `0x94000de9` | Sim | `0xde9` | `0x2ceec` | Sim (aritmética apenas) |

Primeira instrução histórica em `0x2ceec`: `0xfc180fea` (não verificada contra o binário real).

---

## 4. Exports AML esperados (auditoria futura na Etapa 7)

Exports obrigatórios do plugin Android `.so`:
- `OnModLoad`
- `OnAllModsLoaded`
- `__GetModInfo`

Dependências externas `AML` e `GlossHook` não estão incluídas no repositório e permanecem não verificadas até build real com NDK.

---

## 5. Pendências para validação no Moto G54 5G

- Verificar se `libGeminiNPC64_ptBR.so` no dispositivo mantém exatamente os offsets e bytes históricos acima.
- Confirmar comportamento de `GlossHookBranchBL` quando outro mod já encadeou o mesmo callsite (`previous != expectedTarget`).
- Validar ausência de `GlossHookDelete` e ausência de `DT_NEEDED` do Termux no `.so` final (Etapa 7).
