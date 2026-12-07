# gen_sprite.ps1 -- 把一张或多张 vtf 原样编成 C++ 头文件(精灵贴图内嵌用).
# 用法: powershell -NoProfile -ExecutionPolicy Bypass -File gen_sprite.ps1 -Files "图片路径|变量名",... -OutPath <out.hpp>
#   例: -Files "deepseek_character\moyu.vtf|Moyu","deepseek_character\bag.vtf|Bag"
#   "变量名" 是 C++ 变量里那一截(字母开头, 只含字母数字下划线); 表里的引擎名自动取它的小写.
# 生成的文件不要手改; 换图/加图就重跑这个脚本.
# 字节原样抄进去(不缩放、不转码), 每 3000 字节一块、每块一个字符串字面量, 写成八进制转义.
param(
    [Parameter(Mandatory = $true)][string[]]$Files,
    [Parameter(Mandatory = $true)][string]$OutPath
)
$ErrorActionPreference = "Stop"

# 命令行传数组会被拼成一个字符串, 所以每一项里还可以用分号分隔多张图: "a.vtf|A;b.vtf|B".
$specs = @()
foreach ($f in $Files) {
    foreach ($one in $f.Split(";")) {
        if ($one.Trim().Length -gt 0) { $specs += $one.Trim() }
    }
}

$entries = @()
foreach ($f in $specs) {
    $parts = $f.Split("|")
    if ($parts.Length -ne 2) { throw "bad -Files item, want <path>|<Name>: $f" }
    $path = $parts[0]
    $name = $parts[1]
    if ($name -notmatch "^[A-Za-z][A-Za-z0-9_]*$") { throw "bad Name (letters/digits/underscore, must start with a letter): $name" }
    $bytes = [System.IO.File]::ReadAllBytes($path)
    if ($bytes.Length -eq 0) { throw "input is empty: $path" }
    $entries += [pscustomobject]@{ Path = $path; Var = $name; Eng = $name.ToLower(); Bytes = $bytes }
}

$esc = New-Object "string[]" 256
for ($i = 0; $i -lt 256; $i++) {
    $esc[$i] = '\' + [Convert]::ToString($i, 8).PadLeft(3, '0')
}

$chunkSize = 3000
$q = [char]34

$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine('#pragma once')
[void]$sb.AppendLine('// ============================================================================')
[void]$sb.AppendLine('// P2dsSpriteData -- 内嵌的精灵贴图(原样字节, 不缩放不转码).')
[void]$sb.AppendLine('// 生成: gen_sprite.ps1 -Files <vtf>|<Name>,... -OutPath <hpp>')
foreach ($e in $entries) {
    [void]$sb.AppendLine('//   ' + $e.Eng + ' <- ' + $e.Path + ' (' + $e.Bytes.Length + ' B)')
}
[void]$sb.AppendLine('// 不要手改; 换图/加图就重跑脚本再编译.')
[void]$sb.AppendLine('// ============================================================================')
[void]$sb.AppendLine('')
[void]$sb.AppendLine('struct P2dsSpriteBlob {')
[void]$sb.AppendLine('    const char* name;                  // engine material name, no path, no extension, lowercase')
[void]$sb.AppendLine('    const char* const* chunks;')
[void]$sb.AppendLine('    const unsigned int* sizes;')
[void]$sb.AppendLine('    int chunkCount;')
[void]$sb.AppendLine('    unsigned int total;')
[void]$sb.AppendLine('};')
[void]$sb.AppendLine('')
foreach ($e in $entries) {
    $bytes = $e.Bytes
    $chunkCount = [int][math]::Ceiling($bytes.Length / $chunkSize)
    $varBase = "kP2dsSprite" + $e.Var
    for ($c = 0; $c -lt $chunkCount; $c++) {
        $start = $c * $chunkSize
        $len = [math]::Min($chunkSize, $bytes.Length - $start)
        $arr = New-Object "string[]" $len
        for ($i = 0; $i -lt $len; $i++) { $arr[$i] = $esc[[int]$bytes[$start + $i]] }
        $body = ($arr -join '')
        [void]$sb.Append('static const char ' + $varBase + '_' + $c + '[] = ' + $q + $body + $q + ';')
        [void]$sb.AppendLine()
    }
[void]$sb.AppendLine('')
[void]$sb.AppendLine('static const char* const ' + $varBase + 'Chunks[] = {')
    for ($c = 0; $c -lt $chunkCount; $c++) {
        [void]$sb.AppendLine('    ' + $varBase + '_' + $c + ',')
    }
[void]$sb.AppendLine('};')
[void]$sb.AppendLine('static const unsigned int ' + $varBase + 'Sizes[] = {')
    for ($c = 0; $c -lt $chunkCount; $c++) {
        $len = [math]::Min($chunkSize, $bytes.Length - $c * $chunkSize)
        [void]$sb.AppendLine('    ' + $len + ',')
    }
[void]$sb.AppendLine('};')
[void]$sb.AppendLine('')
}
[void]$sb.AppendLine('static const P2dsSpriteBlob kP2dsSpriteBlobs[] = {')
foreach ($e in $entries) {
    $varBase = "kP2dsSprite" + $e.Var
    $chunkCount = [int][math]::Ceiling($e.Bytes.Length / $chunkSize)
    [void]$sb.AppendLine('    { ' + $q + $e.Eng + $q + ', ' + $varBase + 'Chunks, ' + $varBase + 'Sizes, ' + $chunkCount + ', ' + $e.Bytes.Length + ' },')
}
[void]$sb.AppendLine('};')
[void]$sb.AppendLine('static const int kP2dsSpriteBlobCount = (int)(sizeof(kP2dsSpriteBlobs) / sizeof(kP2dsSpriteBlobs[0]));')

$utf8Bom = New-Object System.Text.UTF8Encoding $true
[System.IO.File]::WriteAllText($OutPath, $sb.ToString(), $utf8Bom)
foreach ($e in $entries) {
    Write-Output ("gen_sprite: " + $e.Eng + " <- " + $e.Path + " (" + $e.Bytes.Length + " B)")
}
Write-Output ("gen_sprite: -> " + $OutPath)
