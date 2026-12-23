# AUDIT_V220 — Arquitetura Offline de Integração TTS

**Status:** Interfaces e mocks offline apenas. **Transporte real Gemini desativado.** Nenhuma chave acessada, nenhuma requisição de rede, nenhuma reprodução de áudio no GTA.

## 1. Pipeline offline implementado (`v220/`)
`Captura NPC -> SatellaMpscQueue<64> -> stepOne()/drainAll() -> Deduplicação (FNV-1a 64) -> Request Guard -> resolveVoiceForModel -> synthesize -> decode -> play`

## 2. Componentes históricos da V20953 (ausentes neste repositório)
Não inventados e não alegados como integrados:
- `credential_validator.h`
- `request_guard.cpp`
- `tts_engine.cpp`
- `https_native.cpp`
- `decoder.cpp`
- `wav_memory.cpp`
- `voice_native.cpp`
- `aml_voice_integrated.cpp`

## 3. Resultados reais (`v220/test_tts_pipeline.cpp`)
- **GCC ASan+UBSan (`-Wall -Wextra -Werror`):** **7/7 OK**
- **GCC TSan (`-Wall -Wextra -Werror`):** **7/7 OK**
- **Clang plain (via `validate_termux_arm64.sh`):** **PASS**

Cobertura validada (mock):
1. Despacho e associação NPC/voz (`Charon`/`Puck`).
2. Deduplicação consecutiva.
3. Bloqueio por Request Guard.
4. Falhas de síntese, decode e reprodução.
5. Cancelamento.
6. Limites de texto e UTF-8 estrito.
7. Backpressure (64 aceitos + 1 `DroppedFull`) e drain completo.

## 4. Pendências para integração futura
- Reunir os fontes reais da V20953 fora deste repositório (sem expor credenciais).
- Ligar `SatellaTtsAdapters` ao `request_guard.cpp`, `tts_engine.cpp`, `decoder.cpp` e `voice_native.cpp` reais somente após validação da V219.2 no Moto G54 5G.
