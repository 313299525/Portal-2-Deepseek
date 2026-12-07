# gen_prompt.ps1 -- 构建时把提示词压缩后编进头文件(第两百一十三轮, MSZIP)
# 由 p2ds.vcxproj 的 PreBuildEvent 在每次编译前调用(Windows PowerShell 5.1 可用):
#   powershell -NoProfile -ExecutionPolicy Bypass -File gen_prompt.ps1 <system_prompt.txt> <hpp>
# 说明:
#   - 输入: <dir>\system_prompt.txt / system_prompt_autoplay.txt / ref\*.txt
#   - 输出: src\P2dsPromptData.hpp(UTF-8 + BOM, 勿手改), 纯 ASCII 八进制转义;
#   - 每份文本用 cabinet.dll 的 Compression API 以 MSZIP 压缩(约 2.1x), 运行期由
#     src\P2dsBlob.hpp 用同一套 API 解开; 压缩不划算时(极小文件)原样存放;
#   - 内容与上次生成一致时跳过写入, 避免头文件时间戳变化引起无谓重编译.
# 注意: 本脚本自身必须 UTF-8 + BOM(PS 5.1 把无 BOM 脚本按 GBK 读, 中文注释会搅坏语法).

param(
    [Parameter(Mandatory = $true)][string]$InputTxt,
    [Parameter(Mandatory = $true)][string]$OutputHpp
)

$ErrorActionPreference = 'Stop'

$inPath = [System.IO.Path]::GetFullPath($InputTxt)
$outPath = [System.IO.Path]::GetFullPath($OutputHpp)
if (-not (Test-Path -LiteralPath $inPath -PathType Leaf)) { Write-Error "gen_prompt: input not found: $inPath"; exit 1 }
$promptDir = Split-Path -Parent $inPath
$autoPath = Join-Path $promptDir 'system_prompt_autoplay.txt'
if (-not (Test-Path -LiteralPath $autoPath -PathType Leaf)) { Write-Error "gen_prompt: missing $autoPath"; exit 1 }
$refDir = Join-Path $promptDir 'ref'
if (-not (Test-Path -LiteralPath $refDir -PathType Container)) { Write-Error "gen_prompt: missing ref dir $refDir"; exit 1 }
$refFiles = @(Get-ChildItem -LiteralPath $refDir -File -Filter *.txt | Sort-Object Name)
if ($refFiles.Count -eq 0) { Write-Error "gen_prompt: no ref *.txt in $refDir"; exit 1 }

# 构建机的 LIB 环境变量可能写坏(实测 VS 2026 的 atlmfc\\lib\\x86 根本不存在), 而 Add-Type 编 C# 时
# 会把它当成"视为错误的警告"直接失败 ⇒ 先把不存在的路径摘掉, 编译完再原样还回去.
$savedLib = $env:LIB
$script:ZipReady = $false
if ($env:LIB) {
    $env:LIB = (@($env:LIB -split ';' | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Container) }) -join ';')
}
try {
    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class P2dsZip {
    [DllImport("cabinet.dll", SetLastError = true)] public static extern bool CreateCompressor(uint alg, IntPtr alloc, out IntPtr handle);
    [DllImport("cabinet.dll", SetLastError = true)] public static extern bool Compress(IntPtr handle, byte[] src, uint srcLen, byte[] dst, uint dstLen, out uint outLen);
    [DllImport("cabinet.dll", SetLastError = true)] public static extern bool CloseCompressor(IntPtr handle);
}
"@
    $script:ZipReady = $true
} catch {
    Write-Warning ('gen_prompt: no MSZIP at build time, text is embedded uncompressed: ' + $_.Exception.Message)
} finally {
    $env:LIB = $savedLib
}

# MSZIP 压缩(alg=2); 返回 byte[]
function Compress-Mszip([byte[]]$data) {
    $h = [IntPtr]::Zero
    if (-not [P2dsZip]::CreateCompressor(2, [IntPtr]::Zero, [ref]$h)) {
        throw ('gen_prompt: CreateCompressor failed (err=' + [System.Runtime.InteropServices.Marshal]::GetLastWin32Error() + ')')
    }
    try {
        $cap = $data.Length * 2 + 4096
        $buf = New-Object byte[] $cap
        $n = [uint32]0
        if (-not [P2dsZip]::Compress($h, $data, [uint32]$data.Length, $buf, [uint32]$cap, [ref]$n)) {
            throw ('gen_prompt: Compress failed (err=' + [System.Runtime.InteropServices.Marshal]::GetLastWin32Error() + ')')
        }
        $out = New-Object byte[] ([int]$n)
        [Array]::Copy($buf, $out, [int]$n)
        return ,$out
    } finally {
        [void][P2dsZip]::CloseCompressor($h)
    }
}

# 一行原始字节 -> C 字符串字面量片段(纯 ASCII)
function ConvertTo-CEscaped([byte[]]$chunk) {
    $parts = New-Object System.Collections.Generic.List[string]
    foreach ($b in $chunk) {
        switch ($b) {
            92 { $parts.Add('\\'); break }
            34 { $parts.Add('\"'); break }
            10 { $parts.Add('\n'); break }
            13 { $parts.Add('\r'); break }
            9  { $parts.Add('\t'); break }
            default {
                if ($b -lt 32 -or $b -ge 127) {
                    $oct = [Convert]::ToString($b, 8).PadLeft(3, '0')
                    $parts.Add('\' + $oct)
                } else {
                    $parts.Add([string][char]$b)
                }
            }
        }
    }
    return ($parts -join '')
}

# 一份文本 -> 一块 blob(压缩 + 切块)
function New-Blob([string]$name, [byte[]]$raw) {
    $mode = 0
    $payload = $null
    if ($script:ZipReady) {
        $payload = Compress-Mszip $raw
    }
    if (-not $script:ZipReady -or $payload.Length -ge $raw.Length) {   # 压不动 / 编不出 interop: 原样存
        $mode = 1
        $payload = $raw
    }
    $lines = New-Object System.Collections.Generic.List[string]
    $sizes = New-Object System.Collections.Generic.List[string]
    $chunk = 3000
    $i = 0
    while ($i -lt $payload.Length) {
        $n = [Math]::Min($chunk, $payload.Length - $i)
        $piece = New-Object byte[] $n
        [Array]::Copy($payload, $i, $piece, 0, $n)
        $lines.Add((ConvertTo-CEscaped $piece))
        $sizes.Add([string]$n)
        $i += $n
    }
    if ($lines.Count -eq 0) { $lines.Add(''); $sizes.Add('0') }
    return [pscustomobject]@{
        Name = $name; Raw = $raw.Length; Stored = $payload.Length; Mode = $mode;
        Lines = $lines; Sizes = $sizes
    }
}

# 往 StringBuilder 里写一块(三个符号 + 结构)
function Add-Blob($sb, [string]$sym, $blob) {
    [void]$sb.AppendLine('static const char* const ' + $sym + 'Chunks[] = {')
    foreach ($l in $blob.Lines) { [void]$sb.AppendLine('    "' + $l + '",') }
    [void]$sb.AppendLine('};')
    [void]$sb.AppendLine('static const unsigned int ' + $sym + 'ChunkSizes[] = { ' + ($blob.Sizes -join ', ') + ' };')
    [void]$sb.AppendLine('static const P2dsBlob ' + $sym + ' = { "' + $blob.Name + '", ' +
                         $blob.Raw + ', ' + $blob.Stored + ', ' + $blob.Mode + ', ' +
                         $sym + 'Chunks, ' + $sym + 'ChunkSizes, ' + $blob.Lines.Count + ' };')
    [void]$sb.AppendLine('')
}

function Get-Symbol([string]$fileName) {
    $base = [System.IO.Path]::GetFileNameWithoutExtension($fileName)
    $sbSym = New-Object System.Text.StringBuilder
    foreach ($c in $base.ToCharArray()) {
        if ([char]::IsLetterOrDigit($c) -or $c -eq '_') { [void]$sbSym.Append($c) } else { [void]$sbSym.Append('_') }
    }
    if ($sbSym.Length -eq 0) { return 'ref' }
    return $sbSym.ToString()
}

# 指纹: 名字 + 内容, 顺序与表一致; 改名/改内容都会变(运行期拿它判断"内嵌版是不是新的")
function New-Stamp($pairs) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $ms = New-Object System.IO.MemoryStream
        foreach ($p in $pairs) {
            $nb = [System.Text.Encoding]::UTF8.GetBytes($p.N)
            $ms.Write($nb, 0, $nb.Length)
            $ms.WriteByte(0)
            $ms.Write($p.B, 0, $p.B.Length)
        }
        $bytes = $sha.ComputeHash($ms.ToArray())
        $hex = ''
        for ($i = 0; $i -lt 8; $i++) { $hex += $bytes[$i].ToString('x2') }
        return $hex
    } finally {
        $sha.Dispose()
    }
}

$mainBlob = New-Blob 'system_prompt.txt' ([System.IO.File]::ReadAllBytes($inPath))
$autoBlob = New-Blob 'system_prompt_autoplay.txt' ([System.IO.File]::ReadAllBytes($autoPath))
$refs = @()
foreach ($f in $refFiles) {
    $refs += [pscustomobject]@{ Name = $f.Name; Sym = ('kP2dsRef_' + (Get-Symbol $f.Name)); Blob = (New-Blob $f.Name ([System.IO.File]::ReadAllBytes($f.FullName))) }
}

$pairs = @(@{ N = 'system_prompt.txt'; B = [System.IO.File]::ReadAllBytes($inPath) },
             @{ N = 'system_prompt_autoplay.txt'; B = [System.IO.File]::ReadAllBytes($autoPath) })
foreach ($f in $refFiles) { $pairs += @{ N = ('ref\' + $f.Name); B = [System.IO.File]::ReadAllBytes($f.FullName) } }
$stamp = New-Stamp $pairs

$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine('#pragma once')
[void]$sb.AppendLine('#include "P2dsBlob.hpp"')
[void]$sb.AppendLine('// ============================================================================')
[void]$sb.AppendLine('// P2dsPromptData -- system prompts embedded in the DLL as MSZIP blobs.')
[void]$sb.AppendLine('// Generated by gen_prompt.ps1 at build time from:')
[void]$sb.AppendLine('//   assets/prompt/system_prompt.txt           -> kP2dsSystemPrompt')
[void]$sb.AppendLine('//   assets/prompt/system_prompt_autoplay.txt  -> kP2dsSystemPromptAutoplay')
[void]$sb.AppendLine('//   assets/prompt/ref/*.txt                   -> kP2dsRefFiles')
[void]$sb.AppendLine('// Do not edit by hand; edit the txt files and rebuild instead.')
[void]$sb.AppendLine('// Runtime decode: p2dsblob::Text / p2dsblob::WriteToFile (src/P2dsBlob.hpp).')
[void]$sb.AppendLine('// ============================================================================')
[void]$sb.AppendLine('')
[void]$sb.AppendLine('static const char kP2dsPromptStamp[] = "' + $stamp + '";   // 内嵌提示词指纹')
[void]$sb.AppendLine('')
Add-Blob $sb 'kP2dsSystemPrompt' $mainBlob
Add-Blob $sb 'kP2dsSystemPromptAutoplay' $autoBlob
foreach ($r in $refs) { Add-Blob $sb $r.Sym $r.Blob }
[void]$sb.AppendLine('// 参考资料表: name = 释放到 p2ds_content\files\ 的文件名')
[void]$sb.AppendLine('struct P2dsRefFile { const char* name; const P2dsBlob* blob; };')
[void]$sb.AppendLine('static const P2dsRefFile kP2dsRefFiles[] = {')
foreach ($r in $refs) { [void]$sb.AppendLine('    { "' + $r.Name + '", &' + $r.Sym + ' },') }
[void]$sb.AppendLine('};')
[void]$sb.AppendLine('static const int kP2dsRefFileCount = ' + $refs.Count + ';')

$text = $sb.ToString()
$changed = $true
if (Test-Path -LiteralPath $outPath -PathType Leaf) {
    $old = [System.IO.File]::ReadAllText($outPath)
    if ($old -eq $text) { $changed = $false }
}
if (-not $changed) {
    Write-Host ('gen_prompt: unchanged, skipped (' + $mainBlob.Raw + ' + ' + $autoBlob.Raw + ' bytes of text)')
    exit 0
}
[System.IO.File]::WriteAllText($outPath, $text, (New-Object System.Text.UTF8Encoding($true)))
$totalRaw = $mainBlob.Raw + $autoBlob.Raw
$totalStored = $mainBlob.Stored + $autoBlob.Stored
foreach ($r in $refs) { $totalRaw += $r.Blob.Raw; $totalStored += $r.Blob.Stored }
Write-Host ('gen_prompt: wrote ' + $outPath + ' (' + $refs.Count + ' refs, text ' + $totalRaw + ' -> stored ' + $totalStored + ' bytes)')
