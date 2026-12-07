// ============================================================================
// 界面语言(第两百零九轮, 玩家 m06974「界面原来只能用英文, 现在能支持中文吗」)
//
// 做法: 代码里那句英文原样不动, 画到屏幕前过一次 Tr(). 表里有就换当前语言, 没有就原样
// 返回 —— 模型回复/玩家输入/坐标/地图名全都走同一条路, 永远不会被改写.
// 字形只在浮层字体(g_ChatFont, Default/Tahoma 系, 会链接到系统宋体/雅黑)里有, 等宽的
// g_Font(Lucida Console)不链接: 所以非英文语言下把"本该用 g_Font 画的那一层"整层换成
// g_ChatFont, 度量也走 UiFont() —— 否则字宽/行高和实际画出来的对不上.
//
// 第两百一十五轮(玩家 m07753「我还想加入日语和俄罗斯语等 留个位置 等之后开发」):
// 语言从"中文/英文两档布尔"改成**编号**, 就是 P2dsLangRow::text 的下标:
//     0 = English   1 = 中文   2 = 日本語(预留)   3 = Русский(预留)
// 一行词表有 P2DS_LANG_COUNT 列, 空着的列(null)自动退回英文 —— 加一门语言只要两步:
//   ① 在 kP2dsLangName / kP2dsLangReady 里把名字填好、置 true;
//   ② 新建一个 fragment(写成 { { "English 原文", nullptr, "訳文" } }, 这样只填自己那一列),
//      加进下面的 #include 列表. 别的代码一行都不用改(欢迎卡片的语言栏按语言数循环画).
//
// 控制台: p2ds_lang 0|1|2|3. 写进 settings.cfg, 切一次就够.
// 控制台与日志一律保持英文(引擎控制台没有中文字形), 只有屏幕上的字被替换.
// ============================================================================
struct P2dsLangRow {
    // [0] = English 原文(查表键) / [1] 中文 / [2] 日本語 / [3] Русский
    const char* text[P2DS_LANG_COUNT];
};

static const P2dsLangRow kP2dsLangRows[] = {
#include "P2dsLang_zh_hud.inc"
#include "P2dsLang_zh_menu.inc"
#include "P2dsLang_zh_play2.inc"
#include "P2dsLang_zh_dev1.inc"
#include "P2dsLang_zh_dev2.inc"
#include "P2dsLang_zh_fix.inc"
};

// 语言名用该语言自己的写法(切到哪门语言, 都能认出自己那个按钮).
// kP2dsLangReady = 这门语言的词表填好了没有: 没填的按钮画成灰的、点不动, 命令也会拒绝.
static const char* const kP2dsLangName[P2DS_LANG_COUNT]  = { "English", "中文", "日本語", "Русский" };
static const bool        kP2dsLangReady[P2DS_LANG_COUNT] = { true, true, false, false };

const char* LangName(int lang) {
    if (lang < 0 || lang >= P2DS_LANG_COUNT) lang = P2DS_LANG_EN;
    return kP2dsLangName[lang];
}

bool LangReady(int lang) {
    return (lang >= 0 && lang < P2DS_LANG_COUNT) && kP2dsLangReady[lang];
}

// 非英文文本的估宽(第两百一十五轮): TextWidthFont() 只认 g_Font(Lucida, 没有 CJK / 西里尔
// 字形), 用它量「中文」「日本語」「Русский」会偏窄, 按钮就切字. 这里按字形粗算:
// ASCII 与两字节的西里尔算 0.6 字高, 三/四字节的 CJK 与假名算 1 字高.
int LangTextWidthApprox(const char* s, int tall) {
    if (!s || !s[0] || tall <= 0) return 0;
    int w = 0;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(s); *p; ) {
        if (p[0] < 0x80) { w += tall * 6 / 10; ++p; continue; }
        if ((p[0] & 0xE0) == 0xC0) { w += tall * 6 / 10; p += 2; continue; }
        w += tall;
        p += ((p[0] & 0xF0) == 0xE0) ? 3 : 4;
    }
    return w;
}

// 漏翻审计(p2ds_lang_audit, 第两百一十七轮): 屏幕上出现而词表里没有的整句打一行控制台,
// 只打前 64 条不同的句子 —— 句子都是字面量, 指针稳定, 按指针去重就够. 默认关.
static void LangAuditMiss(const char* en) {
    if (!g_LangAudit || !en || !en[0]) return;
    static const char* s_seen[64] = { nullptr };
    static int s_count = 0;
    for (int i = 0; i < s_count; ++i) {
        if (s_seen[i] == en) return;
    }
    if (s_count >= 64) return;
    s_seen[s_count++] = en;
    ConsoleMsg("P2DS: lang: no translation: [%s]\n", en);
}

// 屏幕文字 -> 当前语言. 同一帧里同一句会被画很多次, 所以缓存上一次的命中(带语言编号).
// 一行里没有这门语言的译文时继续往后找 —— 词表可以按语言拆成多个 fragment 文件.
const char* Tr(const char* en) {
    if (!en || !en[0] || g_Lang <= P2DS_LANG_EN || g_Lang >= P2DS_LANG_COUNT) return en;
    static const char* s_LastEn = nullptr;
    static int         s_LastLang = -1;
    static const char* s_LastOut = nullptr;
    if (en == s_LastEn && g_Lang == s_LastLang) return s_LastOut;
    const char* out = en;
    const size_t n = sizeof(kP2dsLangRows) / sizeof(kP2dsLangRows[0]);
    for (size_t i = 0; i < n; ++i) {
        if (kP2dsLangRows[i].text[0][0] != en[0]) continue;
        if (strcmp(kP2dsLangRows[i].text[0], en) != 0) continue;
        const char* v = kP2dsLangRows[i].text[g_Lang];
        if (v && v[0]) { out = v; break; }
    }
    if (out == en) LangAuditMiss(en);
    s_LastEn = en;
    s_LastLang = g_Lang;
    s_LastOut = out;
    return out;
}

// 当前语言该用的界面字体: 非英文用浮层字体(有 CJK / 西里尔字形), 英文仍用等宽字体(像素级不变).
HFont UiFont() {
    return (g_Lang != P2DS_LANG_EN && g_ChatFont) ? g_ChatFont : g_Font;
}
