# NoMoreCapture2 构建脚本
#
# 依赖两个 MinGW 工具链（都解压在本目录下，不参与运行，可随时删除）：
#   .\w64devkit\bin\gcc.exe        x64（w64devkit）
#   .\tc32\w64devkit\bin\gcc.exe   x86（w64devkit-i686）
# 没有的话先跑 .\tools\fetch-toolchain.ps1 自动下载。
#
# 用法：powershell -ExecutionPolicy Bypass -File build.ps1
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot
$bin  = Join-Path $root 'bin'
$obj  = Join-Path $root 'obj'
New-Item -ItemType Directory -Force $bin, $obj | Out-Null

# gcc 的中间文件也放本地，避免系统 Temp 偶尔写不进去
$tmp = Join-Path $obj 'tmp'
New-Item -ItemType Directory -Force $tmp | Out-Null
$env:TMP = $tmp
$env:TEMP = $tmp

$src   = Join-Path $root 'src\NoMoreCapture2.c'
$rc    = Join-Path $root 'res\res.rc'
$grab  = Join-Path $root 'tools\dxgigrab.cpp'
$gcc64 = Join-Path $root 'w64devkit\bin\gcc.exe'
$gpp64 = Join-Path $root 'w64devkit\bin\g++.exe'
$wr64  = Join-Path $root 'w64devkit\bin\windres.exe'
$gcc32 = Join-Path $root 'tc32\w64devkit\bin\gcc.exe'
$wr32  = Join-Path $root 'tc32\w64devkit\bin\windres.exe'

foreach ($f in @($gcc64, $gcc32, $wr64, $wr32)) {
    if (-not (Test-Path $f)) {
        Write-Host "缺少工具链：$f"
        Write-Host "先运行：powershell -ExecutionPolicy Bypass -File tools\fetch-toolchain.ps1"
        throw "工具链不完整"
    }
}

Write-Host "==> 资源（立绘 PNG 打进 exe）"
$env:PATH = (Join-Path $root 'w64devkit\bin') + ';' + $env:PATH
& $wr64 -I (Join-Path $root 'res') -i $rc -o (Join-Path $obj 'res64.o') -O coff
if ($LASTEXITCODE) { throw "windres x64 失败" }
$env:PATH = (Join-Path $root 'tc32\w64devkit\bin') + ';' + $env:PATH
& $wr32 -I (Join-Path $root 'res') -i $rc -o (Join-Path $obj 'res32.o') -O coff
if ($LASTEXITCODE) { throw "windres x86 失败" }

Write-Host "==> x64: NoMoreCapture2.exe"
$env:PATH = (Join-Path $root 'w64devkit\bin') + ';' + $env:PATH
& $gcc64 -O2 -s -municode -mwindows -o (Join-Path $bin 'NoMoreCapture2.exe') $src (Join-Path $obj 'res64.o') `
    -luser32 -lgdi32 -lshell32 -lgdiplus -lole32 -luuid
if ($LASTEXITCODE) { throw "x64 编译失败" }

Write-Host "==> x86: NoMoreCapture2_32.exe（处理 32 位目标进程）"
$env:PATH = (Join-Path $root 'tc32\w64devkit\bin') + ';' + $env:PATH
& $gcc32 -O2 -s -municode -mwindows -o (Join-Path $bin 'NoMoreCapture2_32.exe') $src (Join-Path $obj 'res32.o') `
    -luser32 -lgdi32 -lshell32 -lgdiplus -lole32 -luuid
if ($LASTEXITCODE) { throw "x86 编译失败" }

Write-Host "==> 自检工具: dxgigrab.exe"
$env:PATH = (Join-Path $root 'w64devkit\bin') + ';' + $env:PATH
& $gpp64 -O2 -s -static -o (Join-Path $bin 'dxgigrab.exe') $grab -ld3d11 -ldxgi -lole32 -luuid
if ($LASTEXITCODE) { throw "dxgigrab 编译失败" }

Get-ChildItem $bin | Select-Object Name, Length | Format-Table -AutoSize
Write-Host "构建完成。"
