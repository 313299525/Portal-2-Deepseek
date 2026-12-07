#pragma once

// ============================================================================
// FileAgent -- 智能体文件操作 + 控制台命令执行: 让 DeepSeek 通过回复中的
// 命令读写沙盒文件, 并能执行游戏控制台命令
//
// 命令协议(在回复中单独成行, 可多次出现; 关键词刻意从简, 减少输出 token):
//   <<A:动作>>                autoplay 玩家操作协议(2026-08-24, **不在这里解析**):
//                            由 P2dsUI 的 ProcessAutoPlayActions 逐行解析执行——
//                            W/S/A/D/jump/duck/portal1/2/use 经 hold 队列(游戏时间),
//                            look 经 GetViewAngles+增量->SetViewAngles(角度归一化),
//                            wait 无操作; 详见 P2dsUI.cpp ExecuteAutoPlayAction.
//   <<R:文件名>>              读取 p2ds_content\files\ 下的文本文件;
//                            插件会把内容作为新一条用户消息追加进对话(并记入历史)
//   <<RL:文件名>>             只读 p2ds_content\level_description\ 下的关卡描述
//                            文件(文件名与地图名一致, 如 sp_a1_intro1.txt;
//                            内容构建期内嵌 DLL, 插件启动时按需释放, 只读);
//                            读取结果同样作为新用户消息追加进对话
//   <<SEE:文件名>>            识图(2026-08-23): 只读 p2ds_content\screenshots\ 下的
//                            截图(带扩展名按字面找: .jpg/.jpeg/.png 均可; 无扩展
//                            名自动补 .jpg 再试 .tga; .tga 不支持, 视觉模型吃不了),
//                            交给视觉模型返回文字描述; 插件会挂起工具循环, 描述
//                            回来后作为新用户消息追加进对话再继续回答
//   <<W:文件名>>
//   要写入的内容(多行)
//   <<E>>                    写入结束标记
//   <<C:命令文本>>            执行游戏控制台命令(如 <<C:sv_cheats 1>>,
//                            <<C:bind "x" "say hello">>);
//                            命令文本会原样传给引擎(引号/括号/分号/逗号等
//                            控制台语法字符全部保留, 不做转义/过滤), 执行结果
//                            记入历史; 命令文本长度上限 512 字符
//   <<CMD:命令文本>>          Windows shell 命令(2026-11-18, 第九十二轮): 由
//                            cmd.exe /c 执行, 工作目录 = 游戏目录(portal2.exe
//                            所在), stdout+stderr 合并后作为工具结果回到对话;
//                            单条 15 秒超时(超时强杀), 输出 8 KB 截断;
//                            命令文本按 UTF-8 转宽字符走 CreateProcessW
//                            (中文路径可用), 输出按 UTF-8 读回; 超时只杀
//                            cmd.exe 本身, 它再起的子进程可能残留.
//                            **默认关闭**: 必须玩家在控制台开 p2ds_allowcmd 1;
//                            普通模式下 AI 自己发的 p2ds_allowcmd 命令会被拒
//                            (开发者模式例外), 破坏性命令普通模式拦/开发者模式不拦
//
// 安全约束:
//   - 文件名: 不含路径分隔符/危险字符/"..", 长度 <= 64; 禁止单双引号/括号/
//     分号/逗号/尖括号/竖线等控制台与脚本解析器特殊字符(防止命令经游戏控制台
//     传参时被拆断/误解析); 读写上限 8KB; level_description 目录只读
//   - 控制台命令文本: 与文件名不同, 允许引号/括号/分号/逗号(控制台语法需要),
//     由 P2dsUI 注入的执行通道原样执行:
//       优先 ExecuteClientCmd(虚表 104, SAR 9568)——与玩家控制台输入同路径,
//       **不检查 FCVAR_CLIENTCMD_CAN_EXECUTE**, map/changelevel 等受保护命令
//       可正常执行(2026-08-21 实测: ClientCmd 路径被该标志拦截 "prevented
//       running command: map");
//       退路 ClientCmd(虚表 7)——会做 FCVAR 检查, 受保护命令会被拒绝.
// 执行结果通过 ProcessCommands 的 result 输出, 由 P2dsUI 作为新轮次继续提问.
// ============================================================================

namespace p2dsagent {

// 控制台命令执行函数指针(注入: 来自 P2dsUI 的 IVEngineClient, thiscall)
typedef void (__thiscall* FnConsoleExec)(void* thisptr, const char* szCmdString);

// 创建沙盒目录 p2ds_content\files\ 与关卡描述目录 level_description\(Init 时调用)
bool Init(const char* contentDir);

// 注入引擎客户端对象与执行函数指针(供 <<C:>> 执行控制台命令):
//   execChecked   = ClientCmd(虚表 7, 带 FCVAR 检查)
//   execUnchecked = ExecuteClientCmd(虚表 104, 不带 FCVAR 检查, 玩家输入同路径)
void SetConsoleExec(void* engineClient, FnConsoleExec execChecked,
                    FnConsoleExec execUnchecked);

// 引擎原始命令缓冲写入(第两百二十轮之二, 玩家 m08742「控制台输出 map 未知指令」):
//   Cbuf_AddText(slot, text, tickDelay), 与 p2ds_exit 卸载走同一条通道.
//   ClientCmd(虚表 7)会过 FCVAR_CLIENTCMD_CAN_EXECUTE, map/changelevel 会被拒
//   (实测原话: FCVAR_CLIENTCMD_CAN_EXECUTE prevented running command: map);
//   这条通道只写文本, 由引擎帧循环在没有任何插件栈帧时执行.
typedef void (__cdecl* FnEngineCbufAddText)(int slot, const char* text, int tickDelay);
void SetEngineCbufAddText(FnEngineCbufAddText fn);

// 截图实际文件名提供者(2026-08-23): P2dsUI 注入; DoExec 执行 p2ds_screenshot 后
// 把真实文件名(重名自动 _1/_2)附加到命令结果里, 模型才能用对名字发 <<SEE:>>.
typedef const char* (*FnScreenshotNameProvider)();
void SetScreenshotNameProvider(FnScreenshotNameProvider fn);

// 安全策略注入(2026-11-18, 第九十二轮): P2dsUI 在 p2ds_allowcmd / p2ds_devmode
// 变更时推过来. allowed=false 时 <<CMD:>> 一律拒绝; devMode=false 时破坏性
// 命令被拦(用户要求: 普通模式严格拦, 开发者模式不拦).
void SetShellPolicy(bool allowed, bool devMode);

// 扫描 reply 中的文件命令并执行; 执行结果追加写入 result(0 结尾);
// 返回执行的命令数(0 = 无命令, 调用方可跳过后续处理)
int ProcessCommands(const char* reply, char* result, size_t cap);

// <<SEE:>> 挂起查询: ProcessCommands 返回后调用. 若回复里含 <<SEE:>>, 返回 true
// 并把图片完整路径与显示名(去扩展名)写出(只可取一次, 取后清空); 无 SEE 命令时
// 返回 false. 图片的网络识别由 P2dsUI/P2dsNet 异步执行, 本模块只做文件定位.
bool TakePendingSee(char* pathOut, size_t pathCap, char* nameOut, size_t nameCap);

// ---- 第七十一轮(2026-11-15): 控制台命令队列 ----
// <<C:>> 的命令不再就地执行(那会发生在绘制帧的调用栈里, 第二次换关稳定崩溃),
// 而是入队, 由 p2ds.cpp 的 GameFrame(服务器帧)取出执行; 排队超过 5 秒还没被
// 取走(主菜单/暂停时服务器帧不走)则由渲染帧兜底执行.
bool QueueConsoleCmd(const char* cmd);              // 任意线程: 入队
int  DrainConsoleCmds(int maxRun, bool onlyStale);  // 引擎线程: 取出执行
int  PendingConsoleCmdCount();                      // 队列里还有几条
void NotifyLevelInit(const char* mapName);          // LevelInit: 解锁下一次换关
} // namespace p2dsagent
