<# :
@echo off
set "AVOPS2_SELF=%~f0"
set "AVOPS2_MODE=%~1"
powershell -NoProfile -ExecutionPolicy Bypass -Command "Invoke-Expression ([IO.File]::ReadAllText($env:AVOPS2_SELF))"
set "RC=%errorlevel%"
echo.
pause
exit /b %RC%
#>
# chay.bat: finds the tools already on this machine, builds AVOPS2 and starts it.
# It never downloads or installs anything.
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $env:AVOPS2_SELF
Set-Location -LiteralPath $root
try { Start-Transcript -LiteralPath (Join-Path $root 'chay_log.txt') -Force | Out-Null } catch {}

function Stop-Script($msg) {
    Write-Host "`nTHAT BAI: $msg" -ForegroundColor Red
    Write-Host "Script khong cai gi ca. Gui file chay_log.txt cho nguoi sua."
    try { Stop-Transcript | Out-Null } catch {}
    exit 1
}
if (Get-Process -Name AVOPS2 -ErrorAction SilentlyContinue) { Stop-Script 'AVOPS2 dang chay. Hay dong no truoc.' }

$drives = @(Get-CimInstance Win32_LogicalDisk -Filter 'DriveType=3' | ForEach-Object { $_.DeviceID + '\' })
$found = @{ qt = @(); vc = @(); cmake = @(); ninja = @(); gxx = @() }
$bad = @()   # tools that exist on disk but do not run
function Test-Tool($path) {
    try {
        $global:LASTEXITCODE = -1
        & $path --version 2>&1 | Out-Null
        return ($LASTEXITCODE -eq 0)
    } catch {
        Write-Host "  BO QUA (khong chay duoc): $path"
        Write-Host "     $($_.Exception.Message.Split([char]10)[0])"
        return $false
    }
}
function Remove-Broken {
    foreach ($key in 'cmake', 'ninja', 'gxx') {
        $good = @()
        foreach ($p in $found[$key]) { if (Test-Tool $p) { $good += $p } else { $script:bad += $p } }
        $found[$key] = $good
    }
}
function Add-Found($key, $path) {
    if ($script:bad -contains $path) { return }
    if ($path -and (Test-Path -LiteralPath $path) -and ($found[$key] -notcontains $path)) { $found[$key] += $path }
}
function Find-Glob($key, $pattern) {
    Get-Item -Path $pattern -ErrorAction SilentlyContinue | ForEach-Object { Add-Found $key $_.FullName }
}
function Add-QtConfig($file) {   # <kit>\lib\cmake\Qt6\Qt6Config.cmake
    if ($file -match '^(.*)\\lib\\cmake\\Qt6\\Qt6Config\.cmake$') { Add-Found 'qt' $Matches[1] }
}

Write-Host '[1/4] Tim o cac vi tri thuong gap...'
# first in the list = the one used: the CMake shipped with Visual Studio on this machine
Add-Found 'cmake' 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
foreach ($v in $env:QTDIR, $env:Qt6_DIR, $env:CMAKE_PREFIX_PATH) {
    if (-not $v) { continue }
    foreach ($p in $v -split ';') {
        if (Test-Path -LiteralPath "$p\lib\cmake\Qt6\Qt6Config.cmake") { Add-Found 'qt' $p.TrimEnd('\') }
        if ($p -match '^(.*)\\lib\\cmake\\Qt6\\?$') { Add-Found 'qt' $Matches[1] }
    }
}
foreach ($n in 'qmake', 'qmake6', 'windeployqt') {
    Get-Command $n -CommandType Application -ErrorAction SilentlyContinue | ForEach-Object {
        Add-QtConfig (Join-Path (Split-Path (Split-Path $_.Source)) 'lib\cmake\Qt6\Qt6Config.cmake') }
}
foreach ($n in 'cmake', 'ninja') { Get-Command $n -CommandType Application -ErrorAction SilentlyContinue | ForEach-Object { Add-Found $n $_.Source } }
Get-Command g++ -CommandType Application -ErrorAction SilentlyContinue | ForEach-Object { Add-Found 'gxx' $_.Source }

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (Test-Path -LiteralPath $vswhere) {
    & $vswhere -all -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath |
        ForEach-Object { Add-Found 'vc' "$_\VC\Auxiliary\Build\vcvars64.bat" }
}
$bases = @($drives) + @("$env:USERPROFILE\", "$env:ProgramFiles\", "${env:ProgramFiles(x86)}\")
foreach ($b in $bases) {
    Get-Item -Path "${b}Qt*\6.*\*\lib\cmake\Qt6\Qt6Config.cmake", "${b}Qt*\*\lib\cmake\Qt6\Qt6Config.cmake" -ErrorAction SilentlyContinue |
        ForEach-Object { Add-QtConfig $_.FullName }
    Find-Glob 'vc'    "${b}Microsoft Visual Studio\*\*\VC\Auxiliary\Build\vcvars64.bat"
    Find-Glob 'cmake' "${b}Qt*\Tools\CMake*\bin\cmake.exe"
    Find-Glob 'cmake' "${b}CMake\bin\cmake.exe"
    Find-Glob 'ninja' "${b}Qt*\Tools\Ninja\ninja.exe"
    Find-Glob 'gxx'   "${b}Qt*\Tools\mingw*_64\bin\g++.exe"
}
foreach ($vc in $found.vc) {   # CMake and Ninja shipped inside Visual Studio
    $ide = Join-Path ($vc -replace '\\VC\\Auxiliary\\Build\\vcvars64\.bat$', '') 'Common7\IDE\CommonExtensions\Microsoft\CMake'
    Add-Found 'cmake' "$ide\CMake\bin\cmake.exe"
    Add-Found 'ninja' "$ide\Ninja\ninja.exe"
}

function Get-QtKits {
    foreach ($k in $found.qt) {
        $name = Split-Path $k -Leaf
        $type = if ($name -match 'arm') { $null } elseif ($name -match '^msvc.*_64$') { 'msvc' } elseif ($name -match '^mingw.*64$') { 'mingw' } else { $null }
        if (-not $type) { continue }
        if (-not (Test-Path -LiteralPath "$k\lib\cmake\Qt6Multimedia")) { continue }
        if (-not (Test-Path -LiteralPath "$k\bin\windeployqt.exe")) { continue }
        $ver = [version]'6.0'
        if ((Split-Path (Split-Path $k) -Leaf) -match '^\d+\.\d+(\.\d+)?$') { $ver = [version]$Matches[0] }
        [pscustomobject]@{ Path = $k; Type = $type; Version = $ver }
    }
}
function Select-Kit {
    $kits = @(Get-QtKits | Sort-Object Version -Descending)
    $k = $kits | Where-Object { $_.Type -eq 'msvc' -and $found.vc.Count } | Select-Object -First 1
    if (-not $k) { $k = $kits | Where-Object { $_.Type -eq 'mingw' -and $found.gxx.Count } | Select-Object -First 1 }
    $k
}

Remove-Broken
if (-not (Select-Kit) -or -not $found.cmake.Count) {
    Write-Host '[2/4] Chua du. Luc toan bo cac o dia (co the mat vai phut)...'
    foreach ($d in $drives) {
        Write-Host "      $d"
        cmd /c "where /r $d Qt6Config.cmake vcvars64.bat cmake.exe ninja.exe g++.exe 2>nul" | ForEach-Object {
            if ($_ -match '\\\$Recycle\.Bin\\') { return }
            switch -Regex (Split-Path $_ -Leaf) {
                '^Qt6Config\.cmake$' { Add-QtConfig $_ }
                '^vcvars64\.bat$'    { Add-Found 'vc' $_ }
                '^cmake\.exe$'       { Add-Found 'cmake' $_ }
                '^ninja\.exe$'       { Add-Found 'ninja' $_ }
                '^g\+\+\.exe$'       { Add-Found 'gxx' $_ }
            }
        }
    }
    Remove-Broken
} else { Write-Host '[2/4] Da du, khong can luc toan o dia.' }

Write-Host "`nDa tim thay:"
foreach ($key in 'qt', 'vc', 'cmake', 'ninja', 'gxx') {
    Write-Host "  $key :"
    if ($found[$key].Count) { $found[$key] | ForEach-Object { Write-Host "     $_" } } else { Write-Host '     (khong co)' }
}
$kit = Select-Kit
if (-not $kit) { Stop-Script 'Khong co bo Qt 6 64-bit (kem Qt Multimedia) di cung trinh bien dich (MSVC hoac MinGW) tren may nay.' }
if (-not $found.cmake.Count) { Stop-Script 'Khong co cmake.exe nao chay duoc (xem cac dong BO QUA).' }
$cmake = $found.cmake[0]
$ninja = $found.ninja | Select-Object -First 1
Write-Host "`n[3/4] Build voi Qt $($kit.Version) ($($kit.Type)): $($kit.Path)"

$pgo = $env:AVOPS2_MODE -eq 'pgo'
if ($pgo -and ($kit.Type -ne 'msvc' -or -not $ninja)) { Stop-Script 'Build PGO can Qt ban MSVC va Ninja.' }
$out = "build-$($kit.Type)-$($kit.Version)"
if ($pgo) { $out += '-pgo' }
$opts = @('-S', '.', '-B', $out, '-DCMAKE_BUILD_TYPE=Release', "-DCMAKE_PREFIX_PATH=$($kit.Path -replace '\\', '/')")

if ($kit.Type -eq 'msvc') {
    $vc = $found.vc | Sort-Object -Descending | Select-Object -First 1
    cmd /c "`"$vc`" >nul 2>&1 && set" | ForEach-Object { if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] } }
    if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) { Stop-Script "Khong nap duoc moi truong MSVC tu $vc" }
    if ($ninja) { $opts += '-G', 'Ninja', "-DCMAKE_MAKE_PROGRAM=$($ninja -replace '\\', '/')" }
    else { $opts += '-A', 'x64' }
} else {
    # prefer the MinGW that ships with Qt
    $gxx = @($found.gxx | Where-Object { $_ -match '\\Tools\\mingw' } | Sort-Object -Descending) + @($found.gxx) | Select-Object -First 1
    $bin = Split-Path $gxx
    $env:PATH = "$bin;$($kit.Path)\bin;$env:PATH"
    $opts += "-DCMAKE_CXX_COMPILER=$($gxx -replace '\\', '/')"
    if ($ninja) { $opts += '-G', 'Ninja', "-DCMAKE_MAKE_PROGRAM=$($ninja -replace '\\', '/')" }
    elseif (Test-Path -LiteralPath "$bin\mingw32-make.exe") { $opts += '-G', 'MinGW Makefiles' }
    else { Stop-Script 'Khong co Ninja hay mingw32-make.' }
}
function Invoke-CMake($list) {
    try {
        $global:LASTEXITCODE = -1
        & $cmake @list 2>&1 | ForEach-Object { "$_" } | Out-Host
    } catch { Stop-Script "Khong chay duoc $cmake : $($_.Exception.Message)" }
    if ($LASTEXITCODE -ne 0) { Stop-Script 'CMake bao loi (xem cac dong phia tren).' }
}
function Build-App {
    Invoke-CMake @('--build', $out, '--config', 'Release', '--target', 'AVOPS2')
    $script:exe = @("$root\$out\AVOPS2.exe", "$root\$out\Release\AVOPS2.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (-not $script:exe) { Stop-Script 'Build xong nhung khong thay AVOPS2.exe.' }
    & "$($kit.Path)\bin\windeployqt.exe" --release --compiler-runtime $script:exe | Out-Null
    if ($LASTEXITCODE -ne 0) { Stop-Script 'windeployqt bao loi.' }
    Get-ChildItem -LiteralPath $root -File | Where-Object { $_.Length -eq 4MB -and $_.Extension -in '.bin', '.rom' } |
        Copy-Item -Destination (Split-Path $script:exe)
}

if ($env:AVOPS2_MODE -eq 'bench') {   # do_vulkan.bat: time the Vulkan GS with each setting, on this machine
    Invoke-CMake $opts
    Invoke-CMake @('--build', $out, '--config', 'Release', '--target', 'gs_vk_bench')
    $bench = @("$root\$out\gs_vk_bench.exe", "$root\$out\Release\gs_vk_bench.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (-not $bench) { Stop-Script 'Build xong nhung khong thay gs_vk_bench.exe.' }
    $script:lines = @('AVOPS2: do Vulkan GS (ms/khung, cang thap cang nhanh)')
    foreach ($try in '', 'AVOPS2_VK_ASYNC=0', 'AVOPS2_VK_UMA=0', 'AVOPS2_VK_SIMD=0', 'AVOPS2_VK_SIMD=8', 'AVOPS2_VK_SIMD=16') {
        Remove-Item env:AVOPS2_VK_ASYNC, env:AVOPS2_VK_UMA, env:AVOPS2_VK_SIMD -ErrorAction SilentlyContinue
        $label = 'mac dinh'
        if ($try) { $name, $value = $try -split '='; Set-Item -Path "env:$name" -Value $value; $label = $try }
        @("", "== $label") + @(& $bench 90 2>&1 | ForEach-Object { "$_" }) | ForEach-Object { Write-Host $_; $script:lines += $_ }
    }
    $report = Join-Path $root 'do_vulkan.txt'
    Set-Content -LiteralPath $report -Value $script:lines
    # Speed is not enough: check that this GPU also draws the same pictures as the CPU renderer
    Remove-Item env:AVOPS2_VK_ASYNC, env:AVOPS2_VK_UMA, env:AVOPS2_VK_SIMD -ErrorAction SilentlyContinue
    Invoke-CMake @('--build', $out, '--config', 'Release', '--target', 'gs_vk_diff')
    $diff = @("$root\$out\gs_vk_diff.exe", "$root\$out\Release\gs_vk_diff.exe") | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    if (-not $diff) { Stop-Script 'Build xong nhung khong thay gs_vk_diff.exe.' }
    foreach ($mode in 've', 'async') {
        $given = @(); if ($mode -eq 'async') { $given = @('async') }
        $said = @(& $diff @given 2>&1 | ForEach-Object { "$_" })
        $said = @('', "== kiem tra hinh ($mode)") + $said + @("ma thoat $LASTEXITCODE (0 la dung)")
        $said | ForEach-Object { Write-Host $_ }
        Add-Content -LiteralPath $report -Value $said
    }
    Write-Host "`nDa ghi do_vulkan.txt. Gui file nay de kiem tra va chon cau hinh."
    try { Stop-Transcript | Out-Null } catch {}
    exit 0
}
if ($pgo) { $opts += '-DAVOPS2_PGO=GEN' }
Invoke-CMake $opts
Build-App
if ($pgo) {
    Write-Host "`nBUOC 1: choi game vai phut roi DONG cua so AVOPS2 (ban nay chay cham hon)."
    Start-Process -FilePath $exe -WorkingDirectory (Split-Path $exe) -Wait
    Invoke-CMake @('-S', '.', '-B', $out, '-DAVOPS2_PGO=USE')
    Build-App
}
Write-Host "`n[4/4] Mo AVOPS2: $exe"
Start-Process -FilePath $exe -WorkingDirectory (Split-Path $exe)
try { Stop-Transcript | Out-Null } catch {}
exit 0
