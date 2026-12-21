# ChaoGarage development and authoring instructions

ChaoGarage targets the supported Steam PC build of Sonic & SEGA All-Stars Racing. Do not invent game assets, keys, functions, offsets, capabilities or public APIs. Base changes on source, supported formats and verified user-provided research. The live loader is authoritative; documents are not evidence of functionality without checking the implementation.

## Start here

- First-mod workflow: docs/FIRST-MOD.md; local graphical wizard: docs/MOD-CREATOR.md
- Format/capabilities: docs/MOD-AUTHORS.md, docs/COMPATIBILITY.md; the companion All-Stars-Mod-Manager docs/PACKAGE-FORMAT.md
- ABI: src/common/mod_api.h, bootstrap_api.h, loader_info.h; docs/NATIVE-MODS.md
- Design: docs/DESIGN.md, docs/AUTHORING-AUDIT.md
- Native tests: tests/README.md, docs/BUILDING.md; portable creator tests: tests/authoring

## Mod authoring

- Generate a schema-1 [mod] manifest and JSON plan with exact lowercase SHA-256 pins from actual files. Use the official Windows x86 runtime exports, even for asset-only mods. Only declare real loader feature requirements and tested mod composition.
- Keep the game and stock assets read-only. Use separate development/output directories; do not include loader DLLs, stock game content, unsigned third-party runtimes or unlicensed assets in examples or packages.
- Runtime code must not call game functions during initialization before the native game CRT. Validate host ABI and exact game target bytes; implement rollback of only owned changes, including partially initialized states.
- Keep the existing ABI and capability meanings stable. Do not equate loader requirements with the manager-only dependency/conflict metadata. Do not claim compatibility from a hash or static check alone.
- When modifying the author tool, run python -m unittest discover -s tests/authoring -v. The tool is intentionally limited to supported baseline operations. Improve it against independent synthetic vectors before expanding capabilities. Keep the wizard loopback-only, require its local origin/session token, and never install mods or execute a selected runtime. The bundled asset-only runtime must match its recorded first-party SHA-256 and include its license/provenance. Do not invent hashes or hand-edit outputs to pass checks.
- Follow docs/BUILDING.md for Windows-native builds/tests where possible. Distinguish portable tests, native fixture tests, official checker checks and actual in-game tests in every report.
- Never publish changes directly to a release; use a reviewed branch/PR and state limitations honestly.
