# 下载并解压 w64devkit（x64 + x86）到本项目目录
#   .\w64devkit\        x64 工具链
#   .\tc32\w64devkit\   x86 工具链
# 只在需要重新编译时才用；运行 bin\ 里的 exe 不需要它们。
$ErrorActionPreference = 'Stop'
$root = $PSScriptRoot | Split-Path -Parent
$ver  = '1.23.0'
$base = "https://github.com/skeeto/w64devkit/releases/download/v$ver"
$mirror = "https://ghfast.top/$base"    # 国内访问 GitHub 慢时的加速镜像

$files = @(
    @{ name = "w64devkit-$ver.zip";       dest = $root },
    @{ name = "w64devkit-i686-$ver.zip";  dest = Join-Path $root 'tc32' }
)

function Get-Zip([string]$url, [string]$out) {
    if (Test-Path $out) { Remove-Item $out -Force }
    if (Get-Command curl.exe -ErrorAction SilentlyContinue) {
        & curl.exe -L --retry 3 --retry-delay 2 -o $out $url
        if ($LASTEXITCODE -eq 0 -and (Test-Path $out)) { return $true }
    }
    try {
        Invoke-WebRequest -Uri $url -OutFile $out -UseBasicParsing -TimeoutSec 600
        return (Test-Path $out)
    } catch { return $false }
}

foreach ($f in $files) {
    $zip = Join-Path $env:TEMP $f.name
    Write-Host "==> 下载 $($f.name)"
    if (-not (Get-Zip "$mirror/$($f.name)" $zip)) {
        Write-Host "    镜像失败，改用 GitHub 直连"
        if (-not (Get-Zip "$base/$($f.name)" $zip)) { throw "下载失败：$($f.name)" }
    }
    New-Item -ItemType Directory -Force $f.dest | Out-Null
    Write-Host "==> 解压到 $($f.dest)"
    Expand-Archive -LiteralPath $zip -DestinationPath $f.dest -Force
    Remove-Item $zip -Force -ErrorAction SilentlyContinue
}

Write-Host ""
Write-Host "完成："
Write-Host "  $root\w64devkit\bin\gcc.exe"
Write-Host "  $root\tc32\w64devkit\bin\gcc.exe"
Write-Host "现在可以运行 build.ps1 了。"
