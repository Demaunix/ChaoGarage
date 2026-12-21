# Make your first ChaoGarage mod

This guide is for *Sonic & SEGA All-Stars Racing* on PC (Steam). It takes you from a new project to a **complete mod folder**, with all the resource and runtime hashes generated for you. Start here before using the [advanced author reference](MOD-AUTHORS.md).

**Prefer a graphical workflow?** Start with the [Mod Creator wizard](MOD-CREATOR.md), which includes the first-party asset-only runtime and does not require a compiler for basic package creation. The following sections describe the manual/CLI workflow.

## What you need

- A clean, supported Steam installation of the game and the two files from the same [ChaoGarage release](https://github.com/Demaunix/ChaoGarage/releases/latest). This guide targets 1.4.0; the simple plan formats used here date back to schema 1.
- A checkout of this repository (GitHub **Code → Download ZIP** is fine for this guide).
- Python 3.10 or newer, for the offline mod creator.
- Visual Studio 2022 Build Tools with **Desktop development with C++**, including x86 tools and a Windows SDK. Use its **x86 Native Tools Command Prompt**. You can also use a trusted, compatible x86 runtime you built separately.
- An editing tool appropriate to your asset, if making a resource mod. ChaoGarage is not a DDS, model, track, scene or table editor.

Keep your source project outside the game directory. Close the game while developing or installing. Do not edit its original files. Use an unmodified game archive for every base hash.

## 1. Create and build a starter project

Open the x86 Native Tools Command Prompt in the repository root, then run:

```bat
py -3 tools\mod_creator.py new MyFirstMod --id my-first-mod --name "My First Mod"
MyFirstMod\build-runtime.cmd
```

Choose a unique ID for each mod. The generated project contains:

```
MyFirstMod/
  project.json           editable authoring recipe (not a loader file)
  runtime.cpp            starter runtime, no gameplay changes
  exports.def            two required export names
  mod_api.h              official host API header
  bootstrap_api.h        its dependency
  loader_info.h
  chaogarage_require.h   optional old-loader runtime gate
  build-runtime.cmd
  assets/                put your own edited assets here
  runtime/               created by the build: starter_runtime.dll
```

The starter runtime checks the host ABI, logs a message and returns success; it calls no game function and installs no hooks. Even an asset-only ChaoGarage mod **needs a runtime DLL**. Do not substitute a 64-bit DLL or a DLL from another loader. The runtime form is described in [the API guide](NATIVE-MODS.md).

If you are unable to compile yet, the [Mod Manager minimal example](https://github.com/Demaunix/All-Stars-Mod-Manager/tree/main/examples/minimal-mod) contains a no-op x86 DLL and its source is in that repository's `examples/runtime-src`. You can use that trusted example for local packaging experiments by copying it to `MyFirstMod\runtime\starter_runtime.dll`; it will not emit the starter message or check older loaders. Do not assume a DLL with these names is safe or compatible just because it is present.

## 2. Generate the smallest mod

```bat
py -3 tools\mod_creator.py build MyFirstMod\project.json --out "My First Mod"
```

A **new** folder is created. It will not overwrite an old package.

```
My First Mod/
  mod.ini
  plan.json
  allstars-mod.json
  runtime/mod.dll
  payloads/               empty for this example
  STARTER-LICENSE.txt     attribution for the reusable MIT starter
```

The creator writes a real `mod.ini` schema-1 manifest (including hashes of the exact plan and runtime bytes) and an empty plan: `{"schema":1,"archive_groups":[]}`. The optional description declares the loader capabilities it uses. The build may succeed offline yet have a nonworking DLL; validation is described below.

Install both loader DLLs from the same release beside the game's executable. Copy **My First Mod** into the game's `mods` folder so `mods\My First Mod\mod.ini` exists. Start the game. If the starter was built successfully and loaded, look for `Starter runtime initialized.` and the mod's start summary in `mods\SsasrMods.log`. The game itself should look unmodified. Move the folder out of `mods` to disable it.

## 3. Choose what you want to alter

| Goal | Use |
|---|---|
| Replace an existing loose resource or script | Whole-file replacement (next section) |
| Change a texture, model, audio or other stored archive member | XPAC member replacement; depends on the asset format and editor |
| Add a new XPAC member | XPAC `add` (references and game-side logic are still your responsibility) |
| Add menu graphics or text / edit supported SSRT tables | Shared member patch (advanced; 1.3.0+) |
| Add a racer or track, not just replace one | Custom game-specific work: assets, references, UI, game logic and often native runtime; no generic registration API is provided |
| Change physics, gameplay or networking | Native x86 runtime; see [API guide](NATIVE-MODS.md) |

### A. Replace a whole file

For illustration, suppose an existing file in your own game is at `Resource\example.dat`. This is a placeholder path, not a claim that such a file ships with the game. Put your edited counterpart at `MyFirstMod\assets\edited.dat`. Then:

```bat
py -3 tools\mod_creator.py add-file MyFirstMod\project.json Resource/example.dat assets/edited.dat
py -3 tools\mod_creator.py build MyFirstMod\project.json --game "C:\Path\To\Game" --out "My First Mod v2"
```

Use an actual file under `Resource/` or `Scripts/`. The tool hashes the original **on disk**, copies and hashes your payload, then writes the plan and manifest. The runtime redirects the game's reads to your payload without modifying the original game file. Only one mod can redirect a given whole file; use XPAC member operations rather than whole-archive replacements when possible.

### B. Replace or add an XPAC member

If the asset is stored inside an XPAC archive, list its member keys. The key is eight hexadecimal digits, not the name displayed by an unrelated asset editor.

```bat
py -3 tools\mod_creator.py members "C:\Path\To\Game\Resource\YourArchive.xpac"
py -3 tools\mod_creator.py extract "C:\Path\To\Game\Resource\YourArchive.xpac" AABBCCDD MyFirstMod\assets\stock.dat
```

`YourArchive.xpac`, `AABBCCDD` and `stock.dat` are illustrative; substitute the actual archive and key returned by the listing. The extracted bytes are the stored member, **not necessarily a directly editable texture/model**. Decode/edit/re-encode in an appropriate asset tool outside the game folder, then name the edited stored member `edited-member.dat`.

```bat
py -3 tools\mod_creator.py add-member MyFirstMod\project.json Resource/YourArchive.xpac assets/edited-member.dat AABBCCDD
py -3 tools\mod_creator.py build MyFirstMod\project.json --game "C:\Path\To\Game" --out "My First Mod v3"
```

Repeat `add-member` for different member keys. Use `--kind add` only for a new absent key. To change/remove an existing operation, edit `project.json` (do not edit the generated plan). The generator supports the loader's uncompressed XPAC row format, hashes the clean archive and original member, computes the composed archive's exact sorted/2048-aligned layout and hashes that layout without writing an entire modified archive. Only the edited payloads are included. Limits: it does not generate variants, optional operations, SSRT/scene patches or shader cache seeds. For these, use the [advanced reference](MOD-AUTHORS.md) and [shared file patch guide](SHARED-FILE-PATCHES.md).

## 4. Validate, install, and test

Download [AllStarsModCheck](https://github.com/Demaunix/All-Stars-Mod-Manager/releases/latest) separately. The checker does not execute mod code. See available loader profiles first:

```bat
AllStarsModCheck --list-loaders
AllStarsModCheck "My First Mod v3" --loader chaogarage-1.2.0
AllStarsModCheck "C:\Path\To\Game" --add "My First Mod v3" --deep
```

The assumed 1.2.0 profile is useful only for the baseline capabilities of **this generator's** plans, not proof of 1.4.0 compatibility. As of the audit, the latest checker release was 1.3.0 and its published source profiles only named older loader builds. A newer installed loader can be reported as unknown; verify the available profiles. Do not ignore an actual conflicting plan, hash or export error. Do not relabel features as older than they are to force an answer.

- 0: declared compatible; not proof of game behavior.
- 1: insufficient information; investigate every reason (unknown loader/profile, untested native interaction, etc.).
- 2: definite incompatible finding (fix before installing).

The creator statically checks the x86 PE DLL header and both required direct executable exports. The separate checker validates package requirements and compatibility; only a game test demonstrates behavior.

First test with only your mod installed (move other mods out and back later, do not delete them). Confirm the install folder and the loader log, run a race, return to the menu, restart, and verify the change persists. Next test with the mods you claim to support, especially Metal Sonic and, for gameplay-affecting work, multiplayer with a consenting test lobby. No built-in network parity guarantee exists. Record version, mod set, observed results and failures. Use [Troubleshooting](TROUBLESHOOTING.md) when the loader refuses a package.

If you rebuild your DLL or change an asset/project, **generate a fresh output folder**. Never hand-edit a pinned plan or replace its DLL without refreshing hashes. Remove the old installed copy before installing the updated package; two packages with the same ID conflict.

## 5. Publish

ZIP the one generated mod folder so it unpacks into `mods\<folder>\mod.ini`. Include the MIT license and appropriate attribution for any reusable starter code in your release documentation and comply with the licenses of all included assets/code. Publish only files you are authorized to redistribute. Keep extracted stock files, editing projects, temporary files, built game archives and debug artifacts outside the ZIP. Do not ship either loader DLL.

Link the separate ChaoGarage release, list the minimum loader capabilities and the exact version(s) and mod sets tested, and provide installation instructions. Use the [GameBanana text](MOD-AUTHORS.md#text-for-your-gamebanana-page).

## Next steps

- [Full format and capability reference](MOD-AUTHORS.md)
- [Native runtime SDK entry points](NATIVE-MODS.md)
- [Port an existing mod from another loader](MIGRATION.md)
- [Shared-file patches](SHARED-FILE-PATCHES.md)
- [Source audit and authoring roadmap](AUTHORING-AUDIT.md)

The package generator is a first-pass authoring aid tested against synthetic fixtures. The released loader, game's asset editors and Windows-native tests remain the authorities on actual in-game behavior.
