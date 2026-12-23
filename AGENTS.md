# SAtella development instructions

Continue from V218. Do not restart the project.

Next milestone: V219.

1. Audit the actual ARM64 assembly wrapper.
2. Validate X8, integer and SIMD arguments and return values.
3. Review stack alignment and register preservation.
4. Review atomic capture gating and partial hook failures.
5. Test native queue concurrency and bounded logging.
6. Prepare reproducible offline Android ARM64 builds.
7. Eliminate Termux-specific runtime dependencies where possible.
8. Verify AML exports and ELF dependencies.
9. Keep installation blocked until runtime safety is validated.

Never claim synthetic ABI tests validate the actual GTA runtime.
Do not use GlossHookDelete as a proven rollback mechanism.
Do not unload live hook code or trampolines.

Restrictions:
- No installation of mods or dependencies.
- No Gemini API requests.
- No access to API keys, SSH private keys or credentials.
- Preserve V1, V20953, V213, V218 and Request Guard.
- Preserve all 64 installed mods and previous laboratories.
- No direct changes to the Android device.
- Request approval before deployment or external dependency setup.
- Report missing dependencies and unverified assumptions.

Use isolated changes, offline tests and detailed reports.
Do not push further changes without user approval.
