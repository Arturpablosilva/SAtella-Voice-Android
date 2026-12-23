# TEST_RESULTS_V221 — Execução Real (Host `x86_64`)

## `run_satella_v221_validation.sh`
- `V218_SHA256SUMS (12/12 intact)`: **PASS**
- `MPSC_QUEUE`: **PASS**
- `HOOK_LIFECYCLE`: **PASS**
- `V220_TTS_MOCK`: **PASS**
- `V221_PIPELINE_MOCK`: **PASS** (`played=66 dedup=1 guard=1 overlap=1 drop=1`)
- `ARM64_ABI_LAB`: **SKIP** (host é `x86_64`, não `aarch64`)
- `ELF_AUDIT`: **SKIP** (nenhum `.so` real fornecido)

**Resumo:** `PASS=5 FAIL=0 SKIP=2`

## Sanitizers (`v221/tts/test_v221_pipeline.cpp`)
- GCC ASan+UBSan (`-Wall -Wextra -Werror`): **PASS**
- GCC TSan (`-Wall -Wextra -Werror`): **PASS**
- Clang `-O2` (`-Wall -Wextra -Werror`): **PASS**

## Correção aplicada durante execução
- Caminhos relativos de `#include` ajustados em `v221/hooks/aml_glosshook_v221.h` (`../../v2192/...`) e `v221/tts/satella_v221_pipeline.h` (`../../v2192/...`, `../../v220/...`).
