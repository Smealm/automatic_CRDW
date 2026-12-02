# Automatic CRDW Cache Switcher

*Working name — the shipped file is `automatic_CRDW.dll`. Final name still being decided.*

A small SKSE plugin that decides on every launch whether CRDW has to rebuild its cache of
loose files or can simply reuse the one it already has. It flips one setting for you, so you
never have to edit `Mode=` by hand again.

---

## The problem it solves

CRDW (Cached Recursive Directory Walk) speeds up Skyrim's startup by writing a list — a cache —
of the loose files sitting in `Data\`. Loose files are mod files that are not packed into a `.bsa`,
so the game has to find them one by one; the cache means that work only happens once.

CRDW is told what to do through one line in `Data\SKSE\Plugins\CRDW.ini`:

| Setting | What CRDW does | Cost |
|---|---|---|
| `Mode=s:CACHE` | Walks every folder again and rewrites the cache | tens of seconds |
| `Mode=s:LOAD` | Reads the existing cache as-is | fast |

That leaves you with a chore. Installed, updated or removed a mod with loose files? You have to
remember to set `s:CACHE` before launching, or the game loads a stale cache that does not know
about your changes. Then you have to remember to set it back to `s:LOAD`, or every single launch
pays for a full rebuild it did not need.

Forget in one direction and your mods misbehave. Forget in the other and you rebuild for a minute
on every launch.

**This plugin deletes that chore.** It works out which of the two situations you are in and sets
the line itself, correctly, before CRDW ever looks at it.

---

## What it does

The plugin runs at the very start of the game, before CRDW reads its ini.

1. It asks Windows one question: *did anything inside the loose-file folders change since the last
   time I asked?*
2. It writes **one line** of `CRDW.ini` to match the answer:
   - something changed → `Mode=s:CACHE` → CRDW rebuilds the cache during that same boot
   - nothing changed → `Mode=s:LOAD` → CRDW uses the cache and startup stays fast

On the next launch it asks the same question again. If nothing has changed since the rebuild, the
answer is "no", so it stays on `s:LOAD` — launch after launch, for as long as you leave the loose
files alone. One change puts it back to `s:CACHE` for a single boot, and then it is `s:LOAD` again.

**The first launch is always a rebuild.** On a fresh install the plugin has no memory of "what the
folders looked like last time", so it cannot claim anything is unchanged. It rebuilds once, records
a baseline, and from then on it only rebuilds when something is actually different.

It edits only that one line. Every other setting, comment and blank line in your `CRDW.ini` is left
exactly as it was, and if the line already holds the right value the file is not touched at all.

---

## How it decides — the short version

Windows keeps a change journal for every NTFS drive: a running receipt tape of every file and
folder that was created, changed, renamed or deleted. Each entry on the tape has a sequence number.

CRDW builds one cache file per loose-file folder the game walks at startup, so the set of folders
CRDW caches is easy to see: `textures`, `meshes`, `interface`, `music`, `sound`, `scripts`,
`strings` — seven cache files on a typical install. The plugin tracks exactly those, and also
`grass`, which some setups have and which costs nothing to watch.

The plugin writes its own small state file that remembers two things: the last sequence number it
had seen, and the identity of those folders.

Next launch it asks: *"show me everything recorded after number N."* If any of those entries is
about one of those folders or a file inside one, something changed and CRDW must rebuild. Entries
about anything else — save games, config files, logs, other mods' data — are ignored.

This is not the whole `Data` folder on purpose. Everything else at the top of `Data` (`Source`,
`skse`, `Shaders`, `LODSettings`, `ShaderCache`, DynDOLOD output, mod tools' folders) produces no
CRDW cache file, so a change there cannot make the caches stale. Watching it would only spend a
CRDW rebuild for nothing.

That is why it is fast: reading the tape is a lookup, not a walk. Walking 182,000 files takes
seconds; asking the journal what changed takes under a millisecond. The one and only full walk
happens on the first launch, or if the plugin's baseline is lost.

New folders are handled too. If you add `Data\meshes\MyNewMod\`, the plugin sees the new folder
appear inside a folder it tracks, so that counts as a change, and the folder stays tracked from
then on. Deleted and renamed folders are updated the same way.

---

## Performance

Measured on a real, heavily modded install — **182,695 files, 12,743 folders, 60.9 GB** under
`Data\`, with all seven loose-file folders present:

| Situation | Decision time |
|---|---|
| First launch ever (one-time full walk, 12,750 folders mapped) | **3.0 s** |
| Quiet launch, nothing changed | **46–50 ms** |
| Launch after adding a folder and two files | **45 ms** |
| Launch after deleting that folder | **33 ms** |
| For comparison: CRDW rebuilding its seven cache files in this same install | **≈25–30 s** |

The startup decision itself is a fraction of a millisecond of actual work; almost all of the 50 ms
is opening the drive and reading the journal. Nothing runs after the decision is made, so there is
zero cost while you play. There is no timer, no background thread, no file watching.

---

## Requirements

- **Windows 8.1, 10 or 11**, 64-bit.
- **Skyrim Special Edition / Anniversary Edition** with **SKSE64**.
- **CRDW** installed and already working (this plugin only steers CRDW, it is not a replacement).
- Your game folder — specifically `Data\` — on an **NTFS** drive. This is the normal case on
  Windows; it is the one hard requirement, because the change journal only exists on NTFS.
- **No administrator rights.** It is designed to work as a normal user, with no UAC prompt, no
  service, no driver. That was a deliberate design goal, not an afterthought.
- **`ShowPopUp=b:false`** in `CRDW.ini`. With the popup switched on, CRDW asks you a question
  instead of obeying `Mode=`, and this plugin's decision has no effect.

---

## When *not* to use it

**If you use Mod Organizer 2, use the MO2 extension instead.** There is already an MO2 plugin with
a very similar purpose, and inside MO2 it is the better choice, because MO2 builds a virtual `Data`
folder and can see mod changes directly.

This plugin exists for everyone else — Vortex, hand-built setups, or a plain
folder of mods. Its biggest advantage is that it depends on **no mod manager at all**: it runs
inside the game, so it cannot be confused by how a manager deploys files. The trade-off is that it
needs a different way to notice changes, which is the NTFS journal described above.

**It will not work on Linux or Steam Deck (Proton) when the game sits on a Linux filesystem**
(ext4, btrfs, …), because those have no NTFS change journal. That is the one thing the MO2
extension does better. On a drive formatted as NTFS it may work under Proton, but that is untested
and unsupported.

**It also cannot help if the journal is unavailable** — for example a FAT32/exFAT stick or a network
share. In that case it fails safe: it keeps telling CRDW to rebuild every launch, which is slow but
never wrong.

---

## Installing

1. Copy `automatic_CRDW.dll` into `<game folder>\Data\SKSE\Plugins\`.
2. In `Data\SKSE\Plugins\CRDW.ini`, make sure `ShowPopUp=b:false`.
3. Start the game through SKSE as usual.

No `.esp`, no `plugins.txt` entry, no load order slot — SKSE finds the DLL by itself. The first
launch rebuilds the cache once (expect it to take noticeably longer than later launches); every
launch after that should be fast unless you actually changed loose files.

Two files appear next to the DLL and are safe to delete at any time:

| File | Purpose |
|---|---|
| `automatic_CRDW.log` | human-readable record of every decision (see below) |
| `CRDW.usnstate` | the baseline: last journal position and the folders it tracks |

Deleting them costs you exactly one extra rebuild, because the plugin starts over with no baseline.
A mod manager purge that removes them is therefore harmless.

---

## Checking that it is working

Open `Data\SKSE\Plugins\automatic_CRDW.log`. Each launch appends a block like these, taken from a
real test session:

```
=== 2026-12-01 12:33:50  automatic_CRDW ===
           phase=preload exe-dir -> Data: E:\...\Skyrim Special Edition\Data
           scope map built: 12750 dirs, 0 unreadable, 2.963s
           Mode was s:CACHE, now s:CACHE (already correct, file untouched)
           state saved: watermark 2388310440, 12750 dirs
           verdict: CACHE (rebuild) in 2997.7 ms (cannot verify: state unusable: no state file)
```

```
=== 2026-12-01 12:59:16  automatic_CRDW ===
           phase=preload exe-dir -> Data: E:\...\Skyrim Special Edition\Data
           read 458 records (0 unparsable) in 0.602 ms
           Mode was s:CACHE, now s:LOAD
           state saved: watermark 2388485400, 12750 dirs
           verdict: LOAD (reuse) in 50.2 ms (no in-scope changes (458 records ignored))
```

The `verdict:` line is the whole story: `CACHE (rebuild)` means the cache is out of date and being
rebuilt, `LOAD (reuse)` means nothing changed and the cache is being reused. "458 records ignored"
are journal entries about files outside the loose-file folders — normal and expected.

---

## Failing safe

The rule is simple: **if it cannot prove the cache is still valid, it rebuilds.** Missing or corrupt
state file, a recreated journal, a baseline older than the journal can remember, a folder that was
replaced, an unreadable journal, any unexpected error — all of them lead to `s:CACHE`, never to a
silent `s:LOAD` with an out-of-date cache.

If it cannot decide at all (game folder not found, drive not identified) it leaves `CRDW.ini`
completely alone rather than guessing. And if writing the ini fails, it keeps the old baseline, so
the same decision is made again next launch instead of being forgotten.

---

## Files in this folder

| File | What it is |
|---|---|
| `automatic_CRDW.cpp` | the SKSE plugin entry point: locate `Data\`, call the detector, write the log |
| `cwj_core.h` | all of the actual logic: journal access, folder mapping, state file, ini editing |
| `skse_api.h` | the small slice of SKSE's plugin API that this plugin needs |
| `harness.cpp` | command-line test program for the detector, without starting the game |
| `build_plugin.bat` / `build_harness.bat` | build scripts (MSVC) |
| `third_party/skse64-2.2.8/` | SKSE headers used for building |

The plugin deliberately touches no game memory, resolves no addresses and uses no part of the SKSE
interface beyond being loaded. That makes it version independent: it does not need rebuilding when
Skyrim SE/AE or SKSE updates.
