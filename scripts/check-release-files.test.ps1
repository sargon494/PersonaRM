# Test of check-release-files.ps1 (ctest unit_test_release_files): the exact list passes; game code, a game
# library, a Rust project or a missing prebuilt program fail. Synthetic empty files, no game data.
$ErrorActionPreference = 'Stop'
$tmp = Join-Path ([IO.Path]::GetTempPath()) "prm_release_test_$PID"
$text = Get-Content "$PSScriptRoot/check-release-files.ps1" -Raw
$start = $text.IndexOf('$expected = @(')
$list = [regex]::Matches($text.Substring($start, $text.IndexOf('Sort-Object') - $start), "'([^']+)'") | ForEach-Object { $_.Groups[1].Value }
function Test-List([string]$Extra, [string]$Without) {
    Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
    foreach ($f in @($list) + @($Extra | Where-Object { $_ })) {
        if ($f -eq $Without) { continue }
        New-Item -ItemType File -Force (Join-Path $tmp $f) | Out-Null
    }
    Copy-Item (Join-Path $tmp 'PersonaRM.exe') (Join-Path $tmp 'launcher.exe') -Force
    try { & "$PSScriptRoot/check-release-files.ps1" -Dir $tmp *> $null; return $true } catch { $script:why = $_; return $false }
}
try {
    if (-not (Test-List)) { throw "the exact list was refused: $script:why" }
    foreach ($bad in 'native/smt4.dll', 'smt4.dll', 'c/code000.c', 'games/smt4/Cargo.toml', 'games/smt4/src/main.rs', 'game.3ds', 'smt4.hints') {
        if (Test-List $bad) { throw "$bad was let through" }
    }
    if (Test-List '' 'smt4.exe') { throw "a missing smt4.exe was let through" }
    Write-Host "release file rules OK"
} finally { Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue }
