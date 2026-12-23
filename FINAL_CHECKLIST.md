# FINAL_CHECKLIST — SAtella Voice V221

- [x] V218 intacta (12/12 SHA256)
- [x] `main` protegida em `32b03eb7de1ab2cf2d30c6c5d82cebb81b0b62b1`
- [x] `v2192/` e `v220/` preservadas
- [x] `v221/` criada separadamente
- [x] `SATELLA_V219_ALLOW_INSTALL=0` e `SATELLA_V221_ALLOW_INSTALL=0`
- [x] Zero uso de `GlossHookDelete`
- [x] Zero credenciais, zero chamadas Gemini, zero dependências instaladas
- [x] Testes host C++ + ASan/UBSan + TSan + Clang aprovados
- [x] Scripts `build_android_v221.sh`, `run_satella_v221_validation.sh`, `v221/tts/audit_v20953_local.sh` criados
- [ ] `ARM64_ABI_LAB` real no Moto G54 5G (`aarch64`)
- [ ] Validação AML 1.4 vs headers 1.5
- [ ] Offsets/SHA256 reais de `libGeminiNPC64_ptBR.so`
- [ ] Build Android `.so` real com NDK + GlossHook + auditoria ELF
- [ ] Auditoria e integração dos fontes reais V20953 (preservando Request Guard)
