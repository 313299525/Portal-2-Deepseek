<#
    fetch-docs.ps1 -- 重新下载 DeepSeek 官方 API 文档(原始 Markdown)

    用法:
        powershell -ExecutionPolicy Bypass -File .\fetch-docs.ps1

    说明:
        官方文档站点每个页面都提供原始 Markdown 版本, 即在页面 URL 末尾加 ".md"
        (例如 https://api-docs.deepseek.com/zh-cn/guides/asr.md), 拿到的是未渲染的原文.
        本脚本把 $pages 里列出的页面按站点路径下载到本脚本所在目录, 中英文各一套,
        并顺手保存 sitemap.xml 方便以后查有没有新页面.

    想加新页面: 把相对路径追加到 $pages 数组即可. 中文页 URL = https://api-docs.deepseek.com/zh-cn/<路径>,
                英文页 URL = https://api-docs.deepseek.com/<路径>(英文是默认语言, 没有 /en/ 前缀).
#>

$ErrorActionPreference = "Stop"

# 脚本所在目录 = docs\deepseek-api, 文档就落在它下面
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$site = "https://api-docs.deepseek.com"
# 站点语言前缀: 中文在 /zh-cn/ 下; 英文是该站的"默认语言", 路径没有前缀(直接是根路径).
# 注意: /en/... 那套 URL 返回的是前端 404 外壳 HTML(约 50 KB), 不是文档, 所以英文必须走根路径.
$sources = @(
    @{ dir = "zh-cn"; prefix = "/zh-cn" },
    @{ dir = "en";    prefix = "" }
)

# 要下载的页面(站点路径). 语音相关四个带注释, 其余是背景资料.
$pages = @(
    "news/news261113.md",          # 2026-11-13 全家桶应用 API 的官方新闻
    "guides/build_a_chatbot.md",   # 用 V4.1-Flash 搭 Chatbot 的示例
    "guides/asr.md",               # 语音识别指南: 格式/限制/错误/计费/限速
    "guides/tts.md",               # 语音合成指南: 整段 + WebSocket 流式
    "api/asr.md",                  # ASR 接口参考(结构定义)
    "api/tts.md",                  # TTS 接口参考(结构定义)
    "quick_start/pricing.md",      # 价格(含语音价格)
    "quick_start/rate_limit.md",   # 限速与隔离(并发上限)
    "updates.md",                  # 更新日志
    "guides/vision.md",            # 图像理解(V4.1-Flash 内置视觉)
    "guides/thinking_mode.md",     # 思考模式(思考/非思考切换)
    "guides/web_tools.md",         # 联网工具(搜索/阅读链接/文件输入)
    "guides/search.md",            # 搜索与抓取独立接口
    "guides/tool_calls.md",        # 工具调用
    "guides/json_mode.md",         # JSON 输出
    "guides/responses_api.md",     # Responses API
    "api/list-models.md",          # GET /models 模型列表
    "api/create-chat-completion.md" # 对话补全接口参考
)

$ua = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) p2ds-docs-fetch/1.0"
$okCount = 0
$failed = New-Object System.Collections.ArrayList

function Save-One([string]$url, [string]$outFile) {
    $dir = Split-Path -Parent $outFile
    if (-not (Test-Path -LiteralPath $dir)) {
        New-Item -ItemType Directory -Path $dir -Force | Out-Null
    }
    # 用 -OutFile 落盘: 由 .NET 直接写原始字节, 不会被 PowerShell 重新编码(避免 BOM / 换行被改写)
    $null = Invoke-WebRequest -Uri $url -UseBasicParsing -TimeoutSec 60 -Headers @{ "User-Agent" = $ua } -OutFile $outFile
    # 防御: 站点对不存在的 .md 会返回 HTTP 200 + 前端 404 外壳 HTML, 这种结果当失败处理并删掉落盘文件
    $head = Get-Content -LiteralPath $outFile -TotalCount 1 -Encoding UTF8
    if ($head -match '(?i)<!doctype html|<html') {
        Remove-Item -LiteralPath $outFile -Force
        throw "返回 HTML 页面而不是 Markdown, URL 可能不存在"
    }
    return (Get-Item -LiteralPath $outFile).Length
}

Write-Host ""
Write-Host "DeepSeek 官方文档镜像下载 -> $root" -ForegroundColor Cyan
Write-Host ""

foreach ($src in $sources) {
    foreach ($page in $pages) {
        $url  = "$site$($src.prefix)/$page"
        $out  = Join-Path $root (Join-Path $src.dir $page)
        try {
            $n = Save-One $url $out
            Write-Host ("[OK]   {0,-46} {1,7} B" -f "$($src.dir)/$page", $n) -ForegroundColor Green
            $script:okCount++
        } catch {
            Write-Host ("[FAIL] {0,-46} {1}" -f "$($src.dir)/$page", $_.Exception.Message) -ForegroundColor Red
            $null = $script:failed.Add($url)
        }
    }
}

# sitemap 顺便存一份, 方便以后发现新增页面
try {
    $n = Save-One "$site/sitemap.xml" (Join-Path $root "_sitemap.xml")
    Write-Host ("[OK]   {0,-46} {1,7} B" -f "_sitemap.xml", $n) -ForegroundColor Green
    $script:okCount++
} catch {
    Write-Host ("[FAIL] {0,-46} {1}" -f "_sitemap.xml", $_.Exception.Message) -ForegroundColor Red
    $null = $script:failed.Add("$site/sitemap.xml")
}

Write-Host ""
Write-Host ("完成: 成功 {0} 个, 失败 {1} 个" -f $okCount, $failed.Count) -ForegroundColor Cyan
if ($failed.Count -gt 0) {
    Write-Host "失败清单:" -ForegroundColor Yellow
    foreach ($f in $failed) { Write-Host "  $f" -ForegroundColor Yellow }
    exit 1
}
Write-Host "文档目录里的 README.md 有 ASR / TTS 速查与接入要点." -ForegroundColor Cyan
exit 0
