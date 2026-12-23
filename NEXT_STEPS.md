# NEXT_STEPS — Procedimento Reproduzível no Moto G54 5G (Termux ARM64)

## 1. Sincronização segura (sem alterar mods nem GTA)
```bash
git clone -b experimental/v2192 https://github.com/Arturpablosilva/SAtella-Voice-Android.git satella-v2192
cd satella-v2192
```

## 2. Executar validação única offline
```bash
chmod +x validate_termux_arm64.sh
./validate_termux_arm64.sh
```
O script cria um diretório temporário isolado, verifica os 12 hashes SHA256 da V218, compila e executa os testes C++ e o **laboratório ARM64 real** (`abi_lab_arm64.cpp` com `voice_arm64_fixed.S` e `voice_arm64_shadow.S`), sem instalar dependências e sem acessar credenciais ou o GTA.

## 3. Auditoria ELF (quando houver `.so` compilado com NDK + AML + GlossHook)
```bash
./validate_termux_arm64.sh /caminho/para/libSAtellaVoiceV2192.so
```
Ou diretamente:
```bash
python3 v2192/tools/audit_elf.py /caminho/para/libSAtellaVoiceV2192.so
```

## 4. Portões obrigatórios antes de qualquer desbloqueio
1. `ARM64_ABI_LAB` PASS no Moto G54 5G (incluindo `360000` chamadas, `10000` ciclos de gate, `errno`, `SRET`, `SIMD128` e traps de ponteiro nulo).
2. Confirmar compatibilidade real entre **AML 1.4 instalado** e **headers AML 1.5**.
3. Validar offsets/bytes reais de `libGeminiNPC64_ptBR.so` (não confiar apenas nos históricos).
4. `audit_elf.py` PASS sem `RUNPATH` do Termux, sem `libc++_shared` indesejado, sem `GlossHookDelete` e com `OnModLoad`, `OnAllModsLoaded`, `__GetModInfo`.
5. Manter `SATELLA_V219_ALLOW_INSTALL=0` até aprovação explícita após os itens 1–4.
