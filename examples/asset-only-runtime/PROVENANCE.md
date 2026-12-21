# Asset-only starter runtime provenance

This first-party no-op example is copied from the companion
[All-Stars-Mod-Manager repository](https://github.com/Demaunix/All-Stars-Mod-Manager)
at commit `339c696bdd9883875e11d6459fa216075d0b9fe6`.

- Binary: [examples/minimal-mod/runtime/example-runtime.dll](https://github.com/Demaunix/All-Stars-Mod-Manager/blob/339c696bdd9883875e11d6459fa216075d0b9fe6/examples/minimal-mod/runtime/example-runtime.dll)
- SHA-256: `92bbdbc3cc9837d7f5a58dc96b6001c11985356013bb922959faae5f13b4415b` (also pinned in that example's mod.ini).
- Source, export definition, build command: `examples/runtime-src` in that commit, copied here.
- License: MIT, included here and in generated packages that use it.

Static inspection confirmed PE32/i386, no entry point, no imports, and the
undecorated exports SsasrModInitialize and SsasrModRollback. Both source functions
return success and make no changes; this is not the diagnostic C++ starter runtime.
The authoring wizard verifies the pinned SHA-256 and both direct executable exports
before using it. It never executes the DLL. This copy is not Authenticode-signed;
provenance and hash identity do not replace a Windows loader/game test.

Rebuild with the copied build-runtime.cmd from an x86 Native Tools Command Prompt.
Compiler version differences can change the resulting file hash; intentional
binary updates require review and updating the pin and provenance.
