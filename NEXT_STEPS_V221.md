# NEXT_STEPS_V221 — Procedimento no Moto G54 5G (Termux ARM64)

1. Sincronizar branch experimental via SSH (somente leitura / sem tocar no GTA):
   ```bash
   git clone -b experimental/v2192 git@github.com:Arturpablosilva/SAtella-Voice-Android.git satella-v221
   cd satella-v221
   ```
2. Executar validação única offline (inclui `ARM64_ABI_LAB` real em `aarch64`):
   ```bash
   ./run_satella_v221_validation.sh
   ```
3. Verificar disponibilidade de NDK/AML/GlossHook:
   ```bash
   ./build_android_v221.sh
   ```
4. Gerar manifesto somente-leitura dos fontes V20953 (sem copiar arquivos nem credenciais):
   ```bash
   ./v221/tts/audit_v20953_local.sh
   ```
5. Manter `SATELLA_V219_ALLOW_INSTALL=0` e `SATELLA_V221_ALLOW_INSTALL=0` até revisar os resultados reais com o ChatGPT.
