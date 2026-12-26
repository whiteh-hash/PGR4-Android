# Receiving the real codegen inputs (Gate B) — the private transfer pipeline

`docs/CODEGEN.md` defines **what** codegen consumes. This document defines
**how** the user's own files reach CI without ever touching this public repo
and without shipping any protected content.

## What codegen actually consumes (ground truth)

Source of truth: `tools/prepare_game.py` + the upstream manifest reference
(`tools/pgr4_manifest_upstream.reference.toml`, upstream
`beatrixzy/PGR4-Recomp`).

| Input | Role | Size |
|---|---|---|
| `default.xex` — base XEX2 from the disc dump root | validation input: title id + version cross-check; the target the raw TU delta would be applied to | a few MiB to ~25 MiB |
| `TitleUpdate/default.xex` — the TU#2-patched XEX | **the codegen entrypoint file** (`file_path` in the manifest; the manifest's setjmp/longjmp and entry addresses are TU2 addresses) | same order |
| TU#2 package `TU_16L61VP_0000004000000.00000000000G1` (STFS) or a raw `.xexp` | validates the update (STFS signature + title id encoded in the `TU_` name); the game does not launch without a title update | a few MiB |

> **Not a TU:** console dashboard update files such as
> `su20076000_00000000` (PIRS, 28 `$flash_*` entries, metadata title id
> `FFFE07D1`, content type Installer) are Xbox 360 **system** updates. They
> are valid STFS packages — the pipeline verifies all their block SHA-1s —
> but they are not PGR4 content and are rejected by the metadata title-id
> cross-check. The PGR4 Title Update is the `TU_`-prefixed package inside
> your dump.

So the answer to "original XEX, patched XEX or both?" is **both**, plus the
TU#2 package. Everything else in the ~5.8 GB tree — content volumes, tracks,
cars, audio, `.xmo`/`.xmop` videos, DLC, saves — is **runtime data**: it
stays on the device and reaches the app through SAF. Codegen never reads it.
The expected upload is tens of MB, not gigabytes.

## The pipeline

1. **`whiteh-hash/pgr4-inbox` (PRIVATE)** — the only landing zone for user
   files. Uploads go in as GitHub **release assets** (2 GiB per asset, no
   repo bloat, outside the git tree; the 25 MiB browser limit only applies
   to files committed into a repository tree).
2. **Upload from Android** (Samsung Galaxy S20):
   - Option A — browser: create a release tagged `inbox` and attach the
     files (`default.xex`, `TitleUpdate_default.xex`, the `TU_...` package,
     `SHA256SUMS`).
   - Option B — chunked: `split -b 150m -d --numeric-suffixes=1 NAME NAME.`
     produces `NAME.01`, `NAME.02`, ...; upload the parts and run the inbox
     workflow with `assemble_parts = true` (it reassembles and can re-upload
     the assembled files with `reupload_assembled = true`).
3. **Integrity (`verify-inbox` workflow in the inbox repo)**: re-computes
   every SHA-256 server-side, cross-checks the user's device-computed
   `SHA256SUMS`, and parses the XEX2/STFS structures with the **same rules**
   as `tools/prepare_game.py` (Execution Info block, title id must be
   `4D5307F9`, the newest PGR4 XEX is the patched one — PGR4's canonical
   TU#2 XEX carries version == base_version `0.0.2.1`, so "version > base
   version" cannot separate them —, `TU_` name must decode to the same
   title id, STFS magic PIRS/CON/LIVE). Result: verdict
   `READY` / `PARTIAL` / `BLOCKED` in the run summary plus a
   `MANIFEST-VERIFIED.txt` artifact listing every file with size, hash,
   parsed fields and verdict.
4. **Codegen CI (live)**: the PRIVATE repo's `.github/workflows/codegen.yml`
   runs on `workflow_dispatch` — no PAT secret, no cross-repo trust: it
   checks out this public repo for `tools/prepare_game.py`, downloads the
   verified assets from the private release, re-verifies them
   (`verify_inbox.py` gate: `RESULT: READY`), assembles the codegen input
   tree (`assemble_inputs.py`), builds the host `rexglue` CLI (SDK v0.13.1
   pinned, cached) and runs codegen. Proven with the real TU#2 inputs: the
   patched XEX was produced from the `.xexp` delta inside CI
   (`scripts/build_patched_xex.py`) and the generated C++ lands as the
   private `codegen-output` artifact.
5. **APK CI (`android-apk` job, same run)**: the generated tree + manifest
   are restored into `game/generated/`, the full ReXGlue Android runtime
   builds with this repo's exact recipe (patches + libadrenotools), then
   `libpgr4_recompiled.so` is compiled with the NDK (real build, no stub),
   the `pgr4_recompiled_entry` export is verified, `build_libshell.sh`
   stages it into the host APK and `gradlew assembleDebug` packages it.
   Result: private artifact `pgr4-gateb-apk` and an optional private
   release `apk` for one-click install. Nothing proprietary ever enters
   this public repo.

## Rules

- Never commit XEX / XEXP / STFS / ISO / XMO data to this public repo. The
  private inbox is the only landing zone and must stay private forever.
- Never ask the user to push the full ~5.8 GB game tree to GitHub — only the
  tens-of-MB executable set above.
- The inbox release can be deleted once codegen has succeeded, if the owner
  prefers.
- The device-side tree on the phone must keep holding everything the runtime
  needs (content volumes + title update); the inbox upload is a *copy of the
  executable set only*, not a replacement.
