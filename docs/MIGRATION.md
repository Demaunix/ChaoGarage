# Migrating a mod from another loader

A different loader's mod is not automatically a ChaoGarage mod. ChaoGarage 1.4.0 recognizes a mod.ini with no [mod] section but a [Main] section and a nonempty ID, and skips that folder instead of trying to start it. This is a coexistence/detection rule, **not** a converter or a promise that two loaders run together. No assumptions about a specific third-party loader's complete format, binary ABI or license are made here.

## Migration checklist

1. Obtain the author's permission and source/assets where needed. Keep a clean copy of the original mod and game. Work in a new project outside the game.
2. Record what the existing mod actually changes: each relative game filename, archive member key, added/removed data, configuration, and native code dependency. Distinguish an asset replacement from code.
3. For direct replacements, use [the mod creator](FIRST-MOD.md#3-choose-what-you-want-to-alter). For a modified XPAC, identify individual changed keys against the same clean original, extract your modified members, and make replace/add operations. Prefer individual members to replacing the archive. Do not ship unchanged stock content. The loader has no general member deletion operation.
4. For common menu scenes and SSRT tables, use [shared patches](SHARED-FILE-PATCHES.md) when the tool can express your edits. If other mods change the same member, use a tested variant for exact payload hashes or make a patch. Optional means your conflicting change may disappear, not that it merges.
5. Rebuild any runtime with the ChaoGarage ABI 1 entry points and rollback contract. A different loader's binary cannot be relabeled or blindly loaded. Port game-specific hooks and check their target bytes; do not call game functions before initialization. Asset-only work can use the starter runtime.
6. Use a new unique ID and matching manifest/description. A [Main] INI is not the ChaoGarage [mod] manifest. Recalculate all hashes from clean stock and edited payloads rather than copying another mod's pins. Declare compatibility only where known.
7. Test the generated package alone, then specific combinations. Test later load order when needed, starting after Metal Sonic if your code relies on it. Test multiplayer separately. Report actual versions, loader log and what is untested.
8. ZIP the mod folder, excluding the loader DLLs. Provide the ChaoGarage requirement separately. Do not include another loader or its code without permission.

For a concrete Kartin-loader port, request one representative package with permission and the author's format/source documentation. Inspect it before documenting field mappings or writing an automated converter.
