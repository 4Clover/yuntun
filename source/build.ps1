param([string]$OutputPath = (Join-Path $PSScriptRoot '..\云吞.exe'))
$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs = & $vswhere -latest -products '*' -property installationPath
if (-not $vs) { throw '需要 Visual Studio C++ 桌面开发工具及 Windows 10/11 SDK。' }
$msvc = Get-ChildItem (Join-Path $vs 'VC\Tools\MSVC') -Directory | Sort-Object Name -Descending | Where-Object { Test-Path (Join-Path $_.FullName 'bin\Hostx64\x64\cl.exe') } | Select-Object -First 1
$kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10'
$sdk = Get-ChildItem (Join-Path $kits 'Include') -Directory | Sort-Object Name -Descending | Where-Object { Test-Path (Join-Path $_.FullName 'cppwinrt\winrt\Windows.Media.Control.h') } | Select-Object -First 1
if (-not $msvc -or -not $sdk) { throw '未找到完整的 C++ 编译器 / Windows SDK。' }
$savedPath = $env:PATH
$savedInclude = $env:INCLUDE
$savedLib = $env:LIB
$buildDir = Join-Path $PSScriptRoot '.build'
New-Item -ItemType Directory -Force $buildDir | Out-Null
try {
    $env:PATH = "$(Join-Path $msvc.FullName 'bin\Hostx64\x64');$(Join-Path $kits "bin\$($sdk.Name)\x64");$savedPath"
    $env:INCLUDE = (@((Join-Path $msvc.FullName 'include')) + @('ucrt','shared','um','winrt','cppwinrt' | ForEach-Object { Join-Path $sdk.FullName $_ })) -join ';'
    $env:LIB = (@((Join-Path $msvc.FullName 'lib\x64')) + @('ucrt','um' | ForEach-Object { Join-Path $kits "Lib\$($sdk.Name)\$_\x64" })) -join ';'
    & (Join-Path $kits "bin\$($sdk.Name)\x64\rc.exe") /nologo "/i$PSScriptRoot" "/fo$buildDir\app.res" (Join-Path $PSScriptRoot 'app.rc')
    if ($LASTEXITCODE -ne 0) { throw '图标资源编译失败。' }
    & (Join-Path $msvc.FullName 'bin\Hostx64\x64\cl.exe') /nologo /std:c++17 /EHsc /W4 /O2 /MT /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN "/Fo$buildDir\CoverFloat.obj" "/Fe$OutputPath" (Join-Path $PSScriptRoot 'CoverFloat.cpp') "$buildDir\app.res" /link /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF /MANIFEST:EMBED "/MANIFESTINPUT:$PSScriptRoot\app.manifest" windowsapp.lib user32.lib gdi32.lib msimg32.lib ole32.lib shell32.lib oleaut32.lib shlwapi.lib windowscodecs.lib dwmapi.lib advapi32.lib
    if ($LASTEXITCODE -ne 0) { throw "编译失败：$LASTEXITCODE" }
} finally {
    $env:PATH = $savedPath
    $env:INCLUDE = $savedInclude
    $env:LIB = $savedLib
}
Get-Item -LiteralPath $OutputPath | Select-Object FullName,Length
