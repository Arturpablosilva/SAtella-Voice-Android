# AUDIT_V221 — Consolidação Técnica Offline

**Branch:** `experimental/v2192`  
**Base anterior:** `fbe275b56f4d7cbc87da866a65a535d4d15ad9a6`  
**Baseline protegida (`main`):** `32b03eb7de1ab2cf2d30c6c5d82cebb81b0b62b1` (12/12 SHA256 intactos)  
**Travas de instalação:** `SATELLA_V219_ALLOW_INSTALL=0` e `SATELLA_V221_ALLOW_INSTALL=0`

## Escopo concluído offline
1. **Preflight AML 1.4/1.5 & GlossHook (`v221/hooks/aml_glosshook_v221.h`):**
   - Decodificador ARM64 `BL` (`decodeArm64BlTarget`) validado contra os 3 offsets históricos (`0x2948c`, `0x295f4`, `0x29748` -> `0x2ceec`).
   - Valores históricos tratados como referência apenas, **não** como validação do binário real do dispositivo.
   - Sem `GlossHookDelete`. Trampolins residentes. Falha parcial fail-closed.
2. **ABI ARM64 (`v2192/abi/voice_arm64_fixed.S` / `voice_arm64_shadow.S`):**
   - Revisado: BTI landing pad, zero uso de `X18`, `ldar` em ponteiro original e gate, trap `brk #0x1` para ponteiro nulo, preservação de `X0-X8`, `Q0-Q7`, `NZCV`, `FPSR`, `FPCR`, `errno`.
   - Limitação mantida: wrapper `Fixed` desloca `SP` em `-256` bytes quando ativo (incompatível com argumentos em pilha). Wrapper `Shadow` permanece **proibido para produção**.
3. **Fila MPSC (`v2192/queue/mpsc_dialogue_queue.h`):**
   - Reutilizada sem alocação dinâmica e sem mutex. UTF-8 estrito, limite 2048 B.
   - Limitação mantida: *head-of-line blocking* se produtor interrompido após CAS em `tail_`; nenhuma recuperação por timeout insegura foi introduzida.
4. **Pipeline V221 (`v221/tts/satella_v221_pipeline.h`):**
   - Janela de deduplicação limitada (ring FNV-1a 64), política Request Guard obrigatória, prevenção de sobreposição de áudio, backpressure, métricas de latência e `GeminiTtsConfig::enableRealTransport = false`.
5. **Auditoria local V20953 (`v221/tts/audit_v20953_local.sh`):**
   - Procedimento somente-leitura para gerar manifesto SHA256 dos 8 fontes históricos no Termux sem copiar arquivos nem acessar credenciais.

## Bloqueadores reais
- Execução real do `ARM64_ABI_LAB` no Moto G54 5G (`aarch64`).
- Validação dos headers AML 1.5 contra AML 1.4 instalado no GTA SA.
- Offsets e SHA256 reais de `libGeminiNPC64_ptBR.so` no aparelho.
- `ANDROID_NDK_HOME`, `aml-core-src` e `libGlossHook.a` ausentes nesta VM.
- Fontes reais V20953 indisponíveis nesta VM (transporte Gemini permanece desativado).
