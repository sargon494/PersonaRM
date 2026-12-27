# Release downloads: checking them, antivirus warnings, Linux formats

Every release on the [Releases page](https://github.com/sargon494/PersonaRM/releases) is built by GitHub
Actions from the tagged source (`.github/workflows/release.yml`), never on someone's PC. Each download has:

| File | What it is |
|---|---|
| `PersonaRM-vX.Y.Z-windows-x64.zip` | Windows: unzip, run `PersonaRM.exe` |
| `PersonaRM-vX.Y.Z-linux-x64.tar.gz` | Linux: unpack into a folder of its own, run `./PersonaRM` (the launcher updates this one by itself) |
| `PersonaRM-vX.Y.Z-x86_64.AppImage` | Linux: one file, `chmod +x` it and run it |
| `<file>.sha256` | the file's SHA-256 checksum |

None of them holds game data, BIOS files or game code: the native code is built on your PC from your own disc
or cartridge ([NATIVE_CODE.md](NATIVE_CODE.md)).

## Check a download

**Checksum.** Compare the file's SHA-256 with its `.sha256` file:

- Windows (PowerShell): `Get-FileHash PersonaRM-vX.Y.Z-windows-x64.zip` and compare with the text in the `.sha256` file.
- Linux: `sha256sum -c PersonaRM-vX.Y.Z-linux-x64.tar.gz.sha256` (prints `OK`).

The launcher's own updates do this check by themselves and refuse a file that does not match.

**Build provenance.** A checksum only proves the file is the one on the release page. The attestation also
proves it was built by this repository's release workflow from a given commit. With the
[GitHub CLI](https://cli.github.com/):

```
gh attestation verify PersonaRM-vX.Y.Z-windows-x64.zip -R sargon494/PersonaRM
```

It prints the workflow, commit and tag the file was built from, and fails for any file that was not built
there. Releases after v0.4.2 have attestations; older ones only have the checksum.

## My antivirus flagged it

PersonaRM is new, unsigned and rarely downloaded, and it builds native code on your PC (`personarm_native` and
`personarm_ctr` compile code from your own disc with a small C compiler, `libtcc`). Antivirus programs often
flag exactly that kind of program by heuristics or machine learning ("Trojan:Win32/...!ml", "Wacatac",
"generic" or "suspicious" names) without any real finding. Such a report on a file from this project is very
likely a false positive, but do not take our word for it:

1. Check the download as described above (checksum and `gh attestation verify`). If both pass, the file is
   exactly what this repository's public workflow built from public source.
2. Look at the file's details (Windows: right-click, Properties, Details): product PersonaRM, the release's
   version, GPL-3.0-or-later.
3. Report the false positive to your antivirus vendor, so it is fixed for everyone. For Microsoft Defender:
   <https://www.microsoft.com/en-us/wdsi/filesubmission> (choose "Software developer" or "Home customer",
   "Incorrectly detected as malware/malicious"), with the file and a link to the release. Other vendors have
   similar false-positive forms on their websites.
4. Restore the file from quarantine, or add an exclusion for the PersonaRM folder only, once you are sure.
   Do not turn your antivirus off.
5. Tell us in an issue (the vendor, the detection name, the file) so we can track it.

Files in the native code cache are built on your PC, so no vendor has ever seen them. If one is quarantined,
the game runs on the slower interpreter instead; restore it, or delete the cache folder so it is built again
on the next PLAY (where it is: [NATIVE_CODE.md](NATIVE_CODE.md)).

## Linux: tar.gz or AppImage

Both hold the same program files. Your settings, saves, native code cache and logs are in the usual folders
(`~/.local/share/PersonaRM`, `~/.cache/personarm`), never inside the AppImage, so you can switch between the
two or replace the AppImage with a newer one at any time.

- The **tar.gz** updates itself from the launcher.
- The **AppImage** cannot change itself: download the new AppImage to update. It needs FUSE (installed on
  most desktops and on Steam Deck); without it, run it with `--appimage-extract-and-run`.

A Flathub package is not planned: Flathub's rules require the manifest and submission to be written by
people, without AI tools, and this project is developed with them.
