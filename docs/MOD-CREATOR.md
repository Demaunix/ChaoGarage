# ChaoGarage Mod Creator

**A local graphical wizard for packaging existing edited game assets.** You don't
need to edit manifests, calculate hashes or compile a DLL for simple asset mods.

## Start on Windows

1. Install Python 3.10 or newer with the Windows `py` launcher.
2. Download the **source checkout** of ChaoGarage containing the authoring tooling
   (not just the runtime release ZIP).
3. Double-click `tools\launch-mod-creator.cmd`. Alternatively, from the repository
   root run:

   ```bat
   py -3 -B tools\mod_wizard.py
   ```

4. Keep the terminal open; your normal browser opens a local wizard. If it does not,
   paste the printed address into a browser. Press Ctrl+C in the terminal when done.

The wizard runs a temporary HTTP server bound only to 127.0.0.1; it does not upload
assets, contact a server or install anything. The local file picker can navigate
folders you select (enter a full path or drive such as C:\ and click Go to change
locations). Requests require the local address/origin and a per-process token.
Don't forward the port or expose the server; this is intended for one trusted
local user, not shared or hosted use.

## Step 1: Project

Give your mod a distinct ID, display name and three-part version. Choose the root
of a clean supported Steam game installation (use Steam's Installed Files → Browse)
and an **existing workspace outside that game folder**. The wizard validates
paths at build; it cannot independently verify that your game is a clean,
supported Steam version.

Select the **Asset-only starter** (default). The existing first-party no-op
[example DLL from the companion manager](../examples/asset-only-runtime/PROVENANCE.md)
has been copied byte-for-byte with source, license, and SHA-256 pin. It is not
the same as the C++ diagnostic starter and does not log the diagnostic message;
it simply returns success from its two exports. No compiler is needed to package
with this binary. The authoring tool checks the pinned bytes, machine type and both
direct executable exports, without executing the DLL. For advanced native mods,
select your own trusted x86 DLL instead. Static checks do not prove runtime safety,
calling convention, dependencies or loadability.

## Step 2: Changes

- **Whole file**: choose an original file under Resource or Scripts, then your
  edited replacement file outside the game folder.
- **Replace XPAC member**: select the original archive, click Find members, filter
  by hexadecimal prefix, choose the existing eight-digit key, and select the
  correctly encoded edited member. You may extract the chosen stock member to the
  workspace to edit it in a separate asset tool; do not distribute unmodified game
  data.
- **Add XPAC member**: choose an archive, enter a new unused eight-digit key, then
  provide the edited asset. Creating game references or registering a character is
  not automatic.

Use Add change for each operation; remove individual rows if needed. You can also
build an empty smoke-test mod. Original files stay read-only, and duplicate or
incompatible logical file/member operations are refused by the package generator.
The XPAC browser displays up to 200 matches; filter by key prefix to find another.
File and member keys in examples are illustrative; this is not a named asset
database.

## Step 3: Build

Review the selected paths and changes. Click Generate mod package. Large archive
hashing may take time. A successful build creates a new versioned directory:

```
<workspace>/<mod-id>-<version>/
  project/                   Editable inputs, project.json and selected runtime
  mod/<mod-id>/               Complete generated mod folder
    mod.ini
    plan.json
    allstars-mod.json
    runtime/mod.dll
    payloads/
    STARTER-LICENSE.txt
    ASSET-RUNTIME-LICENSE.txt (when using the bundled runtime)
```

If build fails you get an error rather than a partial output directory. Existing
version folders are never intentionally overwritten. Rebuild using a new version
or separate workspace. The generated project is also compatible with the command
line tool; the wizard does not yet reopen or modify an existing authoring project.
The browser's queued changes are in memory until build; don't refresh or close it
before saving a package.

## Test before installing or publishing

Use the applicable AllStarsModCheck profile, then install manually in a clean
test setup using the [first-mod guide](FIRST-MOD.md). The creator does **not**
validate all manager requirements or perform native game tests, and bundled
runtime provenance is not an Authenticode signature. Test behavior separately on
Windows and with the real game. Use only assets and code you may redistribute.

Supported scope: baseline whole-file and uncompressed XPAC member replace/add plans.
Advanced variants, optional operations, scene/table patches, RTSC seeds, character
and track registration, and asset conversion are not automated.

## Developer checks

```
python -B -m unittest discover -s tests/authoring -v
node --check tools/wizard_ui/wizard.js
```

The optional browser smoke test requires Playwright and an installed Chromium
browser, in addition to Python. Set `CHAO_BROWSER` to a Chromium executable if
using an existing installation, otherwise use Playwright's installed Chromium:

```
python -B tests/authoring/browser_smoke.py
```

The test starts the actual local server, selects an original file in the picker,
queues a file + XPAC change, extracts a member, builds, and checks the result.
It uses synthetic game files, not the Steam game. The default portable tests
also exercise backend package generation, old-output refusal and HTTP isolation.
