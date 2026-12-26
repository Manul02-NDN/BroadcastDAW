# check_license_compliance.ps1 -Source DIR -Build DIR
# BroadcastDAW license policy (Windows): the same source checks as check_license_compliance.sh, and every DLL that the
# binaries import (dumpbin /dependents) must be a Windows system / MSVC runtime library.
param([Parameter(Mandatory = $true)][string]$Source, [Parameter(Mandatory = $true)][string]$Build)
$ErrorActionPreference = 'Stop'
$fail = 0
$files = Get-ChildItem -Path $Source -Recurse -File | Where-Object {
    $rel = $_.FullName.Substring($Source.Length).TrimStart('\', '/')
    -not ($rel -match '^(build|\.git)') -and -not ($_.Name -like 'check_license_compliance.*')
}
Write-Output "sources scanned: $($files.Count) file(s)"
$code = $files | Where-Object { $_.Name -match '\.(c|cc|cpp|cxx|h|hpp|hxx|mm|m|cmake|txt|sh|ps1|py)$' }
$copyleft = $code | Select-String -Pattern 'GNU (Lesser |Affero )?General Public', 'SPDX-License-Identifier:.*(GPL|LGPL|AGPL)', '\bAGPLv?3\b', '\bLGPLv?[23]\b', '\bGPLv?[23]\b'
if ($copyleft) { Write-Output 'FAIL copyleft markers:'; $copyleft | ForEach-Object { Write-Output $_.ToString() }; $fail = 1 } else { Write-Output 'copyleft markers (GPL/LGPL/AGPL): 0' }
$sdk = $code | Select-String -CaseSensitive -Pattern 'JuceHeader', 'juce::', 'JUCE_', '#include *[<"]Q[A-Z][A-Za-z]+[>"]', '\bQObject\b', 'pluginterfaces/', 'public\.sdk', 'IAudioProcessor', 'AudioEffectX', 'asiosys\.h', 'asiodrvr', '\bASIOInit\b', '\bASIOCreateBuffers\b', 'iasiodrv\.h', 'Steinberg::'
if ($sdk) { Write-Output 'FAIL SDK identifiers:'; $sdk | ForEach-Object { Write-Output $_.ToString() }; $fail = 1 } else { Write-Output 'JUCE / Qt / VST / ASIO SDK identifiers: 0' }
$names = $files | Where-Object { $_.Name -match '^(asio\.(h|cpp)|asiosys\.h|asiodrivers\.(h|cpp)|iasiodrv\.h|aeffect\.h|aeffectx\.h|COPYING|COPYING\.LESSER)$' -or $_.Name -match '^juce_' }
if ($names) { Write-Output 'FAIL SDK / copyleft files:'; $names | ForEach-Object { Write-Output $_.FullName }; $fail = 1 } else { Write-Output 'SDK / copyleft files: 0' }
$cm = Select-String -Path (Join-Path $Source 'CMakeLists.txt'), (Join-Path $Source 'tests\CMakeLists.txt') -Pattern 'FetchContent', 'ExternalProject', 'find_package\(', 'third_party' | Where-Object { $_.Line -notmatch 'find_package\(Threads REQUIRED\)' }
if ($cm) { Write-Output 'FAIL third-party build dependencies:'; $cm | ForEach-Object { Write-Output $_.ToString() }; $fail = 1 } else { Write-Output 'FetchContent / ExternalProject / foreign find_package / third_party: 0' }

$dumpbin = Get-Command dumpbin.exe -ErrorAction SilentlyContinue
if (-not $dumpbin) {
    $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
    $cand = Get-ChildItem -Path (Join-Path $vs 'VC\Tools\MSVC') -Recurse -Filter dumpbin.exe | Where-Object { $_.FullName -match 'Hostx64\\x64' } | Select-Object -First 1
    $dumpbin = $cand.FullName
} else { $dumpbin = $dumpbin.Source }
$allowed = '^(KERNEL32|USER32|GDI32|ADVAPI32|SHELL32|SHLWAPI|OLE32|OLEAUT32|SHCORE|AVRT|PSAPI|WINMM|D2D1|DWRITE|COMDLG32|WS2_32|QWAVE|IPHLPAPI|MSVCP140(_[0-9A-Z]+)?|VCRUNTIME140(_1)?|api-ms-win-[a-z0-9-]+|ucrtbase)\.dll$'
$bins = Get-ChildItem -Path $Build -Recurse -File -Include broadcastdaw_cli.exe, daw_testwav.exe, daw_av_probe.exe, BroadcastDAW.exe, test_*.exe
if ($bins.Count -eq 0) { Write-Output "FAIL no binaries in $Build"; $fail = 1 }
foreach ($b in $bins) {
    $deps = & $dumpbin /nologo /dependents $b.FullName | ForEach-Object { $_.Trim() } | Where-Object { $_ -match '\.dll$' }
    $bad = $deps | Where-Object { $_ -notmatch $allowed }
    if ($bad) { Write-Output "FAIL $($b.Name) imports: $($bad -join ', ')"; $fail = 1 }
    if ($b.Name -eq 'BroadcastDAW.exe' -or $b.Name -eq 'broadcastdaw_cli.exe') { Write-Output "  $($b.Name): $($deps -join ' ')" }
}
Write-Output "binaries checked: $($bins.Count)"
if ($fail -eq 0) { Write-Output 'check_license_compliance: PASS'; exit 0 }
Write-Output 'check_license_compliance: FAIL'
exit 1
