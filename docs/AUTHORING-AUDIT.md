# Mod developer experience audit and roadmap

**Baseline:** ChaoGarage 1.4.0, main commit [0f357359](https://github.com/Demaunix/ChaoGarage/commit/0f357359e4f2f140d4b54baeb3f50d2dc5fcb764). This is source inspection, not a fresh Windows/game validation. The released loader, not this page or the new author tool, is authoritative.

## Findings

The project already has solid native loading, deterministic file composition, a new capability system, and tested synthetic fixtures. The gap is teaching an author how to construct the required files. The [author reference](MOD-AUTHORS.md) assumes authors can already supply a runtime and plan. The companion manager has valid minimal examples and a hash-pin updater, but no end-to-end asset-to-plan generator in its inspected tree. The new starter and creator are deliberately separate from loader code, with no ABI changes.

### Architecture and scope

| Area | Confirmed implementation | Source |
|---|---|---|
| Bootstrap | Matching dinput8.dll/ChaoGarage.dll pair, supported game verification, early startup gate | [proxy](../src/proxy/proxy.cpp), [bootstrap API](../src/common/bootstrap_api.h), [design](DESIGN.md) |
| Discovery | Direct folders under mods with mod.ini; absent manifest skipped; another loader's [Main]/ID format recognized and skipped; junctions refused | [host.cpp](../src/host/host.cpp) |
| Manifest | schema 1, unique IDs, exact plan/runtime hashes and relative paths | [host.cpp](../src/host/host.cpp), [files.h](../src/host/files.h) |
| Requirements | Optional allstars-mod.json; recognized features and declared loader constraints checked before any native runtime loads | [compat.h](../src/host/compat.h), [capabilities.h](../src/host/capabilities.h) |
| File I/O | Game file API import hooks, validated redirects and read-only virtual XPAC layout; no general filesystem overlay | [resources.h](../src/host/resources.h), [virtual_xpac.h](../src/host/virtual_xpac.h), [virtual_io.h](../src/host/virtual_io.h), [host.cpp](../src/host/host.cpp) |
| Shared data | XPAC add/replace, variants, optional changes, SSRT/table and scene patches, shared shaders | [virtual_xpac.h](../src/host/virtual_xpac.h), [member_compose.h](../src/host/member_compose.h), [rtsc.h](../src/host/rtsc.h) |
| Native runtime | Mandatory x86 DLL, initialize and rollback exports, host ABI 1; not a generic game scripting interface | [mod_api.h](../src/common/mod_api.h), [host.cpp](../src/host/host.cpp) |
| Recovery | Whole-set refusal on preflight/merge errors; 1.4.0 tries to skip individual runtime initialization failures when safe; rollback failure aborts startup | [host.cpp](../src/host/host.cpp), [design](DESIGN.md) |
| Staged updates | Pending mod folder swap with ready marker, checked hashes, lock and journal; no downloader | [pending_updates.h](../src/host/pending_updates.h) |
| Diagnostics | Startup warning and mods/SsasrMods.log; loader info, Steam code and state exports | [host.cpp](../src/host/host.cpp), [loader_info.h](../src/common/loader_info.h), [mod_api.h](../src/common/mod_api.h) |

### Manifest inventory

All lookups use the Windows INI profile reader in section [mod]. Required fields:

| Key | Rule |
|---|---|
| schema | exactly 1 |
| id | unique, nonempty (use stable lowercase IDs) |
| plan | mod-relative path |
| plan_sha256 | hash of the exact plan bytes; 64 lowercase hex digits |
| runtime | mod-relative DLL path |
| runtime_sha256 | hash of DLL; 64 lowercase hex digits |
| name | optional display label |
| version | optional display version |

No general INI priority, auto-enable, scripting or registration field was found. Paths must remain within the respective roots, free of traversal/junctions. The host's lookup buffer requires each required value to fit within 2046 characters; the path helper applies its own stricter limits. Use conservative ASCII INIs and plain UTF-8 JSON without BOM/comments/trailing commas.

### plan.json schema 1

The top-level schema and archive_groups array are required. Each logical path appears once (path comparison folds case). The original files are pinned, not copied into a package.

| Group format | Fields besides path and format | Notes |
|---|---|---|
| file | base_sha256, payload, payload_sha256 | Resource or Scripts path; whole-file read redirection |
| copy | payload, payload_sha256 | Resource or Scripts path; cached writable copy, not arbitrary installer |
| xpac | base_sha256, operations, expected_composed_sha256, expected_composed_size, expected_member_count | canonical virtual layout with sorted keys, 2048-aligned boundaries; stock rows must have matching stored sizes and zero flags |
| rtsc_merge | payload, payload_sha256, key_size | ShaderCache/*.rtsc; 1.3.0 supports shared shader seeds |

XPAC operation forms:

- **replace**: key, kind, base_stored_sha256, payload, payload_sha256, stored_size, optional entry_flags (only zero).
- **add**: same without base_stored_sha256; key must be absent.
- **patch**: key, kind, patch_format (ssrt-patch/1 or scene-patch/1), patch, patch_sha256, base_stored_sha256, expected_on_stock_sha256, optional boolean. No variants on patches. The stock member remains unchanged for the group's expected combined layout; the patch pins its own on-stock semantic result.
- For add/replace, optional boolean and variants list may be supplied since 1.2.0; variant fields are over_payload_sha256, payload, payload_sha256, stored_size and optional descriptive over_mod. Every variant payload is verified, used or not. Base layout hashes describe the mod alone.
- There is no general archive member deletion or arbitrary binary diff format. The [shared patches](SHARED-FILE-PATCHES.md) tool handles supported additions and edits, not every possible scene/table modification.

### Compatibility rules

Native startup rank: ID metal-sonic, then any mod with runtime/MetalSonicMod.dll, then the rest; within rank ordinary sorted folder path order. This is distinct from resource composition in folder order. Native rank is a hardcoded policy, not a general mod priority API. load_order.after/before declarations are checked against actual installed mods; they do not reorder them.

A whole-file replacement and another redirect of that logical path conflict, except composable XPAC groups or shared shader seeds. Different members in the same XPAC merge; the same member requires a fitting variant, an optional operation yielding, or a compatible patch. Whole-member resolution happens before patches. Two incompatible variants or nonoptional patches that clash lead to refusal; shared shader seeds that disagree on the same key also conflict.

Optional manifest allstars-mod.json: the host checks manifest_schema major 1, known must_understand entries (loader-requirements/1, load-order/1, target-build/1), loader.host_abi / mod_ini_schema / plan_schema, loader.capabilities, loader.host_sha256 / proxy_sha256, and load_order.after / before. Target executable hashes are descriptive/logged. Description ID must agree for restrictive rules. Manager-only declarations (requires, conflicts_with, exclusive capabilities, native patch ranges, loose assets) are not enforced by the host. No automatic inference of native DLL interaction or guarantee of multiplayer compatibility. See [Compatibility](COMPATIBILITY.md) and the [manager package format](https://github.com/Demaunix/All-Stars-Mod-Manager/blob/main/docs/PACKAGE-FORMAT.md).

The exact capability list resides in [capabilities.h](../src/host/capabilities.h) and is explained in [MOD-AUTHORS.md](MOD-AUTHORS.md#capabilities-provided-by-chaogarage). The 1.4.0 source provides 26 named capabilities; bootstrap-abi-1 is retired. Never invent a capability or infer support from a release's name alone. The manager/checker shipped 1.3.0 at audit time; its inspected loader profile table lists ssasr-host-1, chaogarage-1.1.0 and chaogarage-1.2.0. Modern loader features, state/export details and recognition may be ahead of the released manager.

### Developer-facing limitations

- Even assets-only mods require an x86 DLL exporting SsasrModInitialize and SsasrModRollback. This is the biggest entry barrier.
- There is no generic author-facing registration function for new characters/tracks, asset conversion or mapping of member keys to asset names. The game-specific editing/research is still required.
- Native APIs are intentionally narrow: start/rollback, logging, host context, loader information, checked Steam code and mod startup states. No hook manager exposed to mods.
- No arbitrary mod hot reload; staged runtime updates are validated and applied on the next startup.
- No live network compatibility guarantee, no signing/authenticity check, no auto-download of a loader.
- Existing matrix documentation in README emphasizes 1.1/1.2 while the source is 1.4.0. A beginner entry needs to work without interpreting historical changelogs.
- Existing Windows native tests are valuable, but are not in-game proofs. The new authoring tests are portable, synthetic and do not execute DLLs.

## Prioritized roadmap

| Priority | Deliverable | Completion / acceptance |
|---|---|---|
| P0 | First-mod walkthrough, precise source audit, native ABI guide | Draft here; novice can build a complete empty package and find its runtime log after Windows validation |
| P0 | Offline project scaffolding + plan and hash generation | Draft here: empty, file, XPAC add/replace, member listing/extraction; test against real Windows loader plus synthetic cross-check |
| P1 | Verified texture/model examples | Obtain a small authorized example with an identifiable member and editor steps; reproduce on stock Steam and document exact keys and results |
| P1 | Manager/checker parity for current loader | update profiles and patch formats in the separate manager project; run differential tests before its release |
| P1 | Migration recipes | generic checklist here; request a representative Kartin package/source with permission; document concrete mapping after inspecting it |
| P1 | Automated native integration | run the portable tests in CI; generate a mod against a synthetic game fixture, pass the actual Windows loader/checker and prove startup/rollback; then manual Steam smoke test |
| P2 | Graphical mod creation wizard | Draft implemented: local browser UI wraps the package generator, file picker, XPAC member search and bundled asset-only runtime. Pending browser/Windows game verification; no fake character/track creation promise |
| P2 | Official SDK distribution | package and version the existing public headers, starter and samples; document game-specific hook ownership and add stable helper APIs only after design review |
| P2 | Advanced authoring | variants/optional/patch/RTSC generation using the existing patch engine rather than duplicating it; inspect common packs and verify actual conflicts |
| Future | Character/track registration API | design and implement only after confirming game's underlying tables, registration and multiplayer behavior; maintain existing ABI and capability negotiation |

## Evidence for this draft

Run the portable authoring tests with Python 3.10+:

```
python -m unittest discover -s tests/authoring -v
```

Synthetic tests cover output hashes, stock preservation, supported archive layout and malformed archive handling, zero-sized members, add/replace, traversal, symlinks, duplicate operations, output and runtime PE header/export checks. Wizard backend tests also cover project rebuild, no compiler packaging, extraction, workspace boundaries and local HTTP access controls. An additional local smoke exercise packaged the companion manager's existing x86 minimal DLL; that is a package assembly check, not execution. The new starter runtime and generated mod have **not** been built/run in the Steam game or checked by the actual Windows loader in this audit.

Proposed definition of done for a community SDK release: a new author independently follows the guide, builds the starter, generates a real permitted asset mod, runs the official checker with a current profile, sees expected runtime logs and visible asset change in game, tests alongside another mod and publishes only their own payloads.
