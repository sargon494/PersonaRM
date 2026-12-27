# Fails unless a release folder (or zip) holds exactly the expected program files: never recompiled
# game code (modules.dll/.so, smt4.dll, generated .c, manifest.json from a native cache), game data or BIOS.
# The only Rust programs are the prebuilt 3DS ones, 3dsrecomp.exe and smt4.exe; no Rust project ships.
# Used by package-release.ps1 on the staged folder and by release.yml on the final zip.
param([string]$Dir, [string]$Zip)
$ErrorActionPreference = 'Stop'
$expected = @(
    'PersonaRM.exe', 'launcher.exe', 'personarm_sdl.exe', 'SDL3.dll', 'personarm_native.exe', 'libtcc.dll',
    'README.md', 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'docs/LAUNCHER.md', 'docs/SETTINGS.md', 'docs/NATIVE_CODE.md',
    'licenses/TinyCC-LICENSE.txt', 'licenses/TinyCC-SOURCE.txt', 'licenses/Kenney-Input-Prompts-License.txt', 'licenses/Rust-crates.txt',
    'personarm_ctr.exe', '3dsrecomp.exe', 'smt4.exe',
    'games/smt4/overrides/multipliers.c', 'games/smt4/overrides/recruit.c', 'games/smt4/overrides/widescreen.c',
    'data/achievements/p2ep.json', 'data/achievements/p2is.json', 'data/achievements/smt4.json', 'data/achievements/smt4a.json') | Sort-Object
if ($Zip) {
    $files = @(tar -t -f $Zip | Where-Object { $_ -and -not $_.EndsWith('/') } | ForEach-Object { $_ -replace '^\./', '' })
    if ($LASTEXITCODE) { throw "cannot list $Zip" }
} else {
    # Both names from one DirectoryInfo, so a short (8.3) temp path cannot make the prefixes differ.
    $dirInfo = Get-Item -LiteralPath $Dir
    $root = $dirInfo.FullName.TrimEnd('\', '/')
    $files = @(Get-ChildItem -LiteralPath $dirInfo.FullName -Recurse -File | ForEach-Object { $_.FullName.Substring($root.Length + 1) -replace '\\', '/' })
}
$files = $files | Sort-Object
# Named first, so the message says why: a prepared 3DS folder (recompiled code, build output) or a game image.
# The only .c files allowed are the listed hand-written enhancements of games/smt4/overrides, the only
# libraries SDL3.dll and libtcc.dll.
$bad = @($files | Where-Object { $_ -match '(^|/)(code|port|target|3dsrecomp|native|c|src)/|\.(3ds|cci|cxi|a|lib|o|c|h|dll|so|hints|key|rs|toml|lock)$|librecomp' -and $expected -cnotcontains $_ })
if ($bad) { throw "recompiled code, build output or game data must never ship: $($bad -join ', ')" }
# Case-sensitive: Windows file names are not, so a personarm.exe once silently replaced PersonaRM.exe.
$extra = @($files | Where-Object { $expected -cnotcontains $_ })
$missing = @($expected | Where-Object { $files -cnotcontains $_ })
if ($extra -or $missing) {
    throw "release files differ from the allowed list (no generated game code may ship). Unexpected: $($extra -join ', '). Missing: $($missing -join ', ')"
}
# PersonaRM.exe and launcher.exe must be the same launcher binary (launcher.exe is the pre-rename name).
if ($Dir) {
    # .NET, not Get-FileHash: under ctest the Utility module may not autoload (seen on the CI runner)
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $a = [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes((Join-Path $root 'PersonaRM.exe'))))
    $b = [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes((Join-Path $root 'launcher.exe'))))
    if ($a -ne $b) { throw "PersonaRM.exe and launcher.exe differ: PersonaRM.exe is not the launcher" }
}
Write-Host "release files OK ($($files.Count) files, no generated game code)"
