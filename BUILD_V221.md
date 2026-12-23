# BUILD_V221 — Android ARM64 Build Check

Script: `./build_android_v221.sh`

## Ferramentas detectadas nesta VM (`x86_64`)
- `clang++`: PASS (`/usr/bin/clang++`)
- `readelf`: PASS (`/usr/bin/readelf`)
- `python3`: PASS (`/opt/pyenv/shims/python3`)
- `objdump`: PASS (fallback; `llvm-objdump` ausente)

## Dependências Android ausentes nesta VM
- `ANDROID_NDK_HOME`: MISSING
- `aml-core-src` (`$HOME/aml-core-src`): MISSING
- `Gloss.h`: MISSING
- `libGlossHook.a`: MISSING

## Resultado
`STATUS: SKIP (missing 4 Android/AML/GlossHook dependencies; real link NOT claimed)`

## Exports obrigatórios quando houver link real
- `OnModLoad`
- `OnAllModsLoaded`
- `__GetModInfo`

Auditoria ELF pós-build: `python3 v2192/tools/audit_elf.py <libSAtellaVoiceV221.so>`.
