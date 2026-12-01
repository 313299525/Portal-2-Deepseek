#pragma once

// ============================================================================
// ChatHistory -- DeepSeek 对话历史(会话文件 + 内存轮次)
//
// 会话文件(append-only, 规范命名): p2ds_content\conversations\conv_YYYYMMDD_HHMMSS.txt
//   - 一次"上下文" = 一个会话文件; 清空上下文 = 开新会话文件(旧文件保留为存档);
//   - 每个完整问答追加一个 [turn] 块, 已写入的内容永不修改(保证发给 DeepSeek 的
//     前文逐字节不变, 前缀缓存可命中);
//   - 插件加载时读取最新的会话文件, 恢复最近轮次并继续追加.
// 识图模式(2026-08-23): visionMode=true 时读写 conv_vision_YYYYMMDD_HHMMSS.txt——
// 看图模式的对话独立成文件, 与普通文本对话互不混写; 切换模式 = 重载对应模式
// 的最新会话(普通模式只读 conv_*.txt 并排除 conv_vision_*).
//
// 文件格式(v1, 2026-08-21 增 player 行; 旧文件无此行, 解析为空):
//   [turn]
//   time=2026-08-20 18:30:05
//   level=sp_a1_intro1
//   player=名字 pos=(x,y,z) ang=(yaw,pitch)   <- 可选行, 玩家名+坐标+本地玩家视角角(多人分号拼接)
//   [user]
//   <用户发言或智能体工具结果, 可多行; 按行写, 解析按行拼回>
//   [assistant]
//   <回复, 可多行; 按行写, 解析拼回>
//
// 元数据 = time(发言时间) + level(主菜单=mainmenu / 游戏中=地图名)
//          + player(玩家名/坐标/本地玩家视角角, 2026-08-21 坐标 / 2026-08-24 视角角),
// 在提问发生时冻结一次, 此后永不改写(缓存友好).
// 注意: user/assistant 内容里单独一行恰好等于 [turn]/[user]/[assistant]
//       会被误判为标记(格式固有限制, 关卡描述/回复含这种行概率极低).
// ============================================================================

// 内存/发送窗口的轮次上限(超出丢弃最旧, 旧轮次仍在文件里)
// 2026-11-14 (v0.5.0): 40 -> 16, 且到顶一次性丢 kDropBatch=8 条(见 AddTurnToMemory).
// 为什么: 每轮都往请求里塞 40 轮历史, 前缀缓存又只在"头部完全不变"时才命中——
// 每多一轮就多几千 token 的 miss; 一次性丢 8 条则能让缓存前缀稳定 8 轮, 而不是
// 每轮都丢掉最旧 1 条、把整段前缀打乱重算
// 2026-11-17 第八十七轮(玩家 m09642 要求"上下文拓宽"): 16 -> 32 轮, 丢批 8 -> 16 条.
// 为什么不更大: 每轮都把整个窗口整份重发, 而前缀缓存只在"请求头部逐字节不变"时命中 ——
// 一次性丢 16 条能让缓存前缀稳 16 轮(原来 8 轮), 比每轮丢 1 条重算全前缀便宜得多.
// 代价: 稳态请求的历史文本约翻倍; 截图不跟着翻倍(另有 g_Frames 卡住, 默认只重挂最近 4 轮).
#define P2DS_MAX_TURNS 32
#define P2DS_DROP_BATCH 16

namespace p2dshist {

struct Turn {
    char time[32];       // "2026-08-20 18:30:05"
    char level[96];      // "mainmenu" 或地图名(如 "sp_a1_intro1")
    char player[256];    // 玩家名+坐标+视角角元数据段(如 "player=Chell pos=(1,2,3) ang=(45,-10)"; 可空)
    char user[40960];    // 用户发言或智能体工具结果(UTF-8, 可多行; 第八十七轮 16384 -> 40960:
                         // 问题尾部现在会附带关卡描述(<=16K) + 地图名清单(<=4K) + 实体常识(<=8K),
                         // 原来那个 16384 会把附件尾部静默截断(预算: 16K + 4K + 8K + 表头约
                         // 1.2K, 合计不到 30K, 40960 留了约 10K 余量).
    char assistant[24576];// DeepSeek 回复(UTF-8, 可多行). 2026-11-14 (v0.5.0): 2048 -> 24576,
                          // 与 p2dsnet::g_ChatReply 同尺寸——2048 只够约 680 个汉字, 半句话
                          // 存进历史后下一轮模型会接着残句往下说
    // v0.6.0 (2026-11-14, 多帧历史): 这一轮提问时挂的截图**本地完整路径**(空 = 没挂图).
    // 发请求时把最近几轮的图一起塞回去(见 P2dsUI 的 AskDeepSeek), 模型才有连续画面感;
    // **不写进会话文件**——重启后历史图只是文件名, 磁盘上的 jpg 仍在 screenshots\\ 里
    // (<<SEE:>> 仍能凭文件名回看)。
    char image[MAX_PATH];
};

// 初始化: 设置会话目录并加载最新会话的最后若干轮次. 失败返回 false(插件继续可用).
// visionMode = true 时使用独立的识图模式会话文件(conv_vision_*.txt, 2026-08-23);
// autoplayMode = true 时使用独立的自动游玩会话文件(conv_autoplay_*.txt, 2026-08-24),
// 与文本/识图模式互不混写(开启自动游玩时还会先 Clear 清空再开新文件).
// forceNew = true 时**跳过加载旧会话**(2026-08-29): 每次都从全新空会话开始,
// 但旧会话文件保留为存档(StartAutoPlay 不再删除磁盘文件——用户要求"历史不
// 被读取, 但也要保存下来").
bool Init(const char* convDir, bool visionMode = false, bool autoplayMode = false,
          bool forceNew = false);

// 当前内存中的轮次数(0 = 最旧)
int TurnCount();

// 累计被丢弃出内存窗口的旧轮次数(2026-11-17, 第八十六轮).
// 为什么需要: 关卡描述只附在"本关第一次提问"的提问尾部, 而内存窗口只有
// P2DS_MAX_TURNS(=16) 轮, 满了一次丢 P2DS_DROP_BATCH(=8) 轮(第八十七轮起改为 32 / 16)——
// 那一轮滚出窗口后
// 模型就再也看不到描述, 而 g_LevelBriefLevel 会让插件以为"已经附过".
// 玩家 m09469 实测: 94 轮的自动游玩会话里只有前 13 轮带描述, 之后 80 多轮在盲走
// (会话文件 conv_autoplay_20261117_125654.txt, 描述出现在第 4 轮, 文件共 94 轮).
// 调用方(AskDeepSeek)用这个计数判断"我附的那一轮是否已被丢掉", 丢掉就再附一份.
int TurnsDropped();

// 按时间顺序取轮次
const Turn* GetTurn(int index);

// 开始一轮提问: 冻结元数据与用户发言(发请求前调用).
// metaPlayer = 玩家名+坐标段(可空; 见 BuildMeta). 元数据冻结后保持不变.
// image = 本轮提问挂的截图完整路径(可空; v0.6.0 多帧历史用, 只在内存里, 不落盘)
bool BeginTurn(const char* metaTime, const char* metaLevel, const char* metaPlayer,
               const char* user, const char* image = nullptr);

// 完成一轮: 存入内存并追加进会话文件(收到回复后调用). 无进行中的轮次时返回 false.
bool CompleteTurn(const char* assistant);

// 记录一条"工具结果轮次"(无模型回复; 用于工具轮次上限兜底):
// user = 工具结果(关卡描述等), assistant = 固定 ASCII 标记.
// 保证历史不缺段, 后续请求前缀逐字节稳定(上下文缓存可命中).
bool RecordToolResult(const char* metaTime, const char* metaLevel, const char* metaPlayer,
                      const char* toolResult);

// 取消进行中的轮次(请求失败/无回复时调用)
void CancelPending();

// 清空上下文: 清内存轮次, 下次写入时开新会话文件(旧文件保留为存档)
void Clear();

// 当前会话文件名(仅文件名, 不含目录); 尚未创建时返回 ""
const char* SessionFile();

} // namespace p2dshist
