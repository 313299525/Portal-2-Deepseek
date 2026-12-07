// ============================================================================
// p2ds -- Portal 2 + DeepSeek 插件主体
//
// 参考:上级目录 autobhop(最小示例)与 SourceAutoRecord(完整工程).
//
// 使用方式(编译由用户执行, AI 不编译):
//   1. 编译: VS 打开 p2ds.slnx -> Release|Win32 -> 生成 -> bin\p2ds.dll
//      (生成后事件会自动复制 p2ds.dll 到 Portal 2 游戏根目录)
//   2. 部署: 若自动复制未生效, 手动复制 p2ds.dll 到
//      D:\SteamLibrary\steamapps\common\Portal 2 目录
//   3. 加载: 游戏内控制台输入 plugin_load p2ds
//   4. 查看: plugin_print 列出插件与编号
//   5. 卸载: plugin_unload <编号>
//
// 设计要点:
//   - 本 DLL 不链接任何引擎库(lib\ 里的 x64 SDK 库与 32 位游戏不兼容,
//     详见项目总结 5.2 节).
//   - 控制台输出通过运行时动态获取 tier0.dll 导出的 Msg 实现.
//   - 引擎接口在 Load(interfaceFactory, ...) 中获取(后续功能在此扩展).
//
// 注意: 本文件为 UTF-8 编码(带 BOM), 工程同时启用了 /utf-8 编译选项,
//       请勿在注释中使用特殊符号(星号/箭头/全角标点等), 详见项目总结 9.2 节.
// ============================================================================

#include "pch.h"
#include "Exports.hpp"
#include "P2dsUI.hpp"
#include "Console.hpp"
#include "P2dsCrash.hpp"
#include "FileAgent.hpp"
#include "P2dsUnlock.hpp"
#include "P2dsGel.hpp"
#include "P2dsRules.hpp"
#include "P2dsHeap.hpp"
#include "PlayerMeta.hpp"
#include "Version.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

// ============================================================================
// 控制台输出 -- 运行时"借用" tier0.dll 的 Msg
//
// 本 DLL 不链接 tier0.lib, 无法使用编译期符号, 只能运行时 GetProcAddress.
// 游戏进程已经加载了 tier0.dll, 这里只是把 Msg 的函数指针取出来.
// ============================================================================
typedef void(__cdecl* ConsoleMsgFn)(const char* pMsg, ...);

// 注意: 非 static, 供其他 .cpp 通过 Console.hpp 调用
void ConsoleMsg(const char* fmt, ...) {
    static ConsoleMsgFn Msg = nullptr;

    // 第一次调用时才获取函数指针(懒初始化)
    if (!Msg) {
        HMODULE hTier0 = GetModuleHandleA("tier0.dll");
        if (hTier0) {
            Msg = reinterpret_cast<ConsoleMsgFn>(GetProcAddress(hTier0, "Msg"));
        }
        if (!Msg) {
            return;  // 理论上游戏进程必有 tier0.dll; 取不到则静默放弃
        }
    }

    // 先格式化为缓冲区, 再以 "%s" 转发, 避免 Msg 二次解析格式串
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);

    Msg("%s", buf);
}

// 当前地图名(对话元数据用; LevelInit 设置, LevelShutdown 清空).
// 注意: 必须定义在 P2DSPlugin 类之前, 类方法里要直接引用它.
static char g_CurMap[128] = {0};

// ============================================================================
// P2DSPlugin -- 插件主体, 实现全部 21 个回调
//
// 要添加新功能:
//   1. 在 Load() 里做初始化(可在此用 interfaceFactory 获取引擎接口)
//   2. 在 GameFrame() 里写每帧逻辑
//   3. 在 Unload() 里清理
// ============================================================================
class P2DSPlugin : public IServerPluginCallbacks {
public:
    // Load -- 插件被加载时调用一次; 返回 false 引擎会卸载插件
    bool Load(CreateInterfaceFn interfaceFactory,
              CreateInterfaceFn gameServerFactory) override {
        // 初始化游戏内 UI(右下角按钮 + 弹窗)
        if (!p2dsui::Init(interfaceFactory)) {
            ConsoleMsg("P2DS: WARNING: UI init failed (no button/popup)\n");
        }
        // (2026-08-22 简洁控制台: "UI initialized" 已移除, UI init 汇总行在 Init 内打印)

        return true;
    }

    // Unload -- 插件被卸载时调用, 清理 Load() 中分配的资源
    void Unload() override {
        p2dsui::Shutdown();
        ConsoleMsg("P2DS unloaded. Cya :)\n");
    }

    void Pause() override {}
    void UnPause() override {}

    // GetPluginDescription -- plugin_print 里显示的名字
    const char* GetPluginDescription() override {
        return P2DS_DISPLAY_NAME;
    }

    // LevelInit -- 进入新地图时调用
    void LevelInit(char const* pMapName) override {
        p2dscrash::SetStage("server: LevelInit %s", pMapName ? pMapName : "(null)");
        p2dscrash::Note("LevelInit: %s", pMapName ? pMapName : "(null)");
        // 第七十轮: 换关是崩溃高发点 —— 抢回顶层过滤器, 并把换关写进 box.txt 时间线
        p2dscrash::Mark("LevelInit: %s", pMapName ? pMapName : "(null)");
        p2dscrash::Rearm();
        // 第七十一轮: 换关落地, 解锁下一次 map/changelevel
        p2dsagent::NotifyLevelInit(pMapName);
        // 第七十二轮: 人数上限补丁可能在插件载入时打不全(server.dll 比插件晚加载), 每进一张图重试一次.
        // 第七十六轮: 按地图决定目标人数 —— 单人图(非 mp_coop*)保持 1 人, 否则引擎会判成多人模式(不能暂停).
        p2dsunlock::OnLevelInit(pMapName);
        // 第百八十六轮: 凝胶补丁是全局的, 这里只读一次引擎那个 flag 打日志(这张图到底能不能喷)
        p2dsgel::OnLevelInit(pMapName);
        // 第百八十八轮: 叫醒 overlay guard 的扫描 —— 新图的 accessor 是进图之后才陆续建出来的
        p2dmeta::OverlayGuardOnLevelInit();
        // 第百九十四轮: 进图落地之后翻一次堆(读档/换图前那批写入的账到这里结一次)
        p2dsheap::CheckStageNow("level init");
        // 第七十八轮: 换图后复位世界精灵(旧坐标/旧接口指针全部作废).
        // 第百五十七轮: 传地图名 —— 同一张图读档不走"坐标作废"那一条.
        p2dsui::SpriteOnLevelInit(pMapName);
        // 第百五十八轮(玩家 m01108): 同一张图重进(读档/回菜单再进来)也要让情境的触发计数从头算,
        // 否则 "进图摆一次坐标" 的情境在第二次进图时不会再跑.
        p2dsui::SceneOnLevelInit();
        // 第两百零一轮: 换图后规则类会把"自动回血"重新设成 ON, 摔伤那边也是新规则对象 ——
        // 这里把我们选的开关再压一次(回血关掉 / 摔伤钩子重装).
        p2dsui::RulesOnLevelInit();
        ConsoleMsg("P2DS: map started: %s\n", pMapName);
        snprintf(g_CurMap, sizeof(g_CurMap), "%s", pMapName ? pMapName : "");
        p2dsui::SetGameState(true, true, g_CurMap);
    }

    void ServerActivate(void* pEdictList, int edictCount, int clientMax) override {}

    // GameFrame -- 每帧调用; simulating 表示是否正在模拟游戏(暂停时 false)
    void GameFrame(bool simulating) override {
        p2dscrash::SetThreadTag("server");
        p2dscrash::SetStage("GameFrame: PollChat(%s)", simulating ? "sim" : "paused");
        p2dsui::SetGameState(true, simulating, g_CurMap);
        p2dsui::PollChat();   // 每帧轮询 DeepSeek 回复(与绘制路径双路轮询, 幂等)
        // 第两百零一轮: 摔伤钩子要"落地那一刻"的速度 —— 每帧记一次(摔伤关着时是空函数).
        if (simulating) p2dsrules::Tick();
        p2dsui::SceneTick(simulating);
    p2dsui::SpriteRvProbeTick();   // 第百六十二轮: rvprobe 自动扫槽(每 400 ms 换一个虚表槽试)   // 情境: 条件求值 + 延迟动作, 排进下面那条命令通道
        // 第七十一轮: 控制台命令在**服务器帧**执行, 不在绘制帧的调用栈里执行.
        // 玩家实机: 连续两次由 AI 发起的 map, 第二次稳定崩溃 —— 因为换关的拆卸/
        // 重建被塞进了 EngineVGui::Paint 中间. 这里每帧最多执行一条.
        p2dsagent::DrainConsoleCmds(1, false);
        // 第七十六轮: 引擎若在别处把 maxclients 改回去, 这里每帧校准一次(只在值不对时才写).
        p2dsunlock::Tick();
    }

    void LevelShutdown() override {
        p2dscrash::Note("LevelShutdown: %s", g_CurMap);
        p2dscrash::SetStage("server: LevelShutdown");
        // 第两百零二轮: 换关这一秒要逐个阶段结账, 用不受限频的那一档
        p2dsheap::CheckStageNow("level shutdown");
        g_CurMap[0] = 0;
        p2dsui::SetGameState(false, false, nullptr);
        p2dsunlock::OnLevelShutdown();   // 第百一十五轮: 只记"地图未知", 不动任何数值
    }

    void ClientFullyConnect(void* pEdict) override {}
    void ClientActive(void* pEntity) override {}
    void ClientDisconnect(void* pEntity) override {}
    void ClientPutInServer(void* pEntity, char const* playername) override {}
    void SetCommandClient(int index) override {}
    void ClientSettingsChanged(void* pEdict) override {}

    // 返回 0 = 允许连接, 非 0 = 拒绝
    int ClientConnect(bool* bAllowConnect, void* pEntity,
                      const char* pszName, const char* pszAddress,
                      char* reject, int maxrejectlen) override {
        return 0;
    }

    // 返回 0 = 未处理, 交给其他插件
    int ClientCommand(void* pEntity, const void*& args) override {
        return 0;
    }

    int NetworkIDValidated(const char* pszUserName,
                           const char* pszNetworkID) override {
        return 0;
    }

    void OnQueryCvarValueFinished(int iCookie, void* pPlayerEntity,
                                  int eStatus, const char* pCvarName,
                                  const char* pCvarValue) override {}
    void OnEdictAllocated(void* edict) override {}
    void OnEdictFreed(const void* edict) override {}
};

// ============================================================================
// DLL 导出部分 -- 这一部分不要随意修改
// ============================================================================

// 全局唯一插件实例
static P2DSPlugin g_Plugin;

// 无参工厂函数 -- InterfaceReg 注册时使用
static void* CreatePlugin() {
    return &g_Plugin;
}

// 接口注册链表的头指针(必须定义在全局作用域,
// 且必须位于任何 InterfaceReg 静态实例之前, 保证初始化顺序)
InterfaceReg* InterfaceReg::s_pInterfaceRegs = nullptr;

// 静态注册: 构造函数在 DLL 加载时把插件挂进全局接口链表,
// 引擎通过遍历该链表发现"这个 DLL 提供了 IServerPluginCallbacks".
static InterfaceReg g_PluginReg(CreatePlugin, P2DS_PLUGIN_INTERFACE_VERSION);

// ============================================================================
// CreateInterface -- DLL 唯一导出函数
//
// 调用关系:
//   游戏 plugin_load p2ds
//     -> LoadLibrary("p2ds.dll")
//     -> GetProcAddress(hModule, "CreateInterface")
//     -> CreateInterface("ISERVERPLUGINCALLBACKS002", &ret)   <- 你在这里
//     -> 返回 &g_Plugin 给引擎
//     -> 引擎调用 g_Plugin.Load(...)
//
// 必须 extern "C" 导出(x86 下默认 __cdecl 调用约定), 名字不能带修饰.
// ============================================================================
extern "C" __declspec(dllexport) void* CreateInterface(const char* pName,
                                                       int* pReturnCode) {
    // 路径 1: plugin_load 命令会直接以版本字符串查询
    if (pName && std::strcmp(pName, P2DS_PLUGIN_INTERFACE_VERSION) == 0) {
        if (pReturnCode) *pReturnCode = 0;
        return &g_Plugin;
    }

    // 路径 2: 遍历 InterfaceReg 链表(引擎内部扫描插件时走这条路)
    for (InterfaceReg* cur = InterfaceReg::s_pInterfaceRegs; cur;
         cur = cur->m_pNext) {
        if (pName && std::strcmp(cur->m_pName, pName) == 0) {
            if (pReturnCode) *pReturnCode = 0;
            return cur->m_CreateFn();
        }
    }

    // 不是引擎要找的接口
    if (pReturnCode) *pReturnCode = 1;
    return nullptr;
}

// ============================================================================
// DllMain -- Windows DLL 入口点(在 CreateInterface 之前触发)
// ============================================================================
BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call,
                      LPVOID lpReserved) {
    switch (ul_reason_for_call) {
    case DLL_PROCESS_ATTACH:
        break;  // 可在此做一次性全局初始化
    case DLL_PROCESS_DETACH:
        // 第百二十六轮: 引擎卸插件时不一定先调 Unload, 这里补一次 vptr 还原.
        p2dsui::RestoreEngineHooksOnDetach();
        // 第两百零八轮: 摔伤写在 server.dll 的 vt[62]、overlay guard 换进去的 accessor vptr
        // 也指向本 DLL —— 引擎 FreeLibrary 之后再落地/删实体就跳到已卸载的内存.
        p2dsrules::RemoveFallDamage();
        p2dmeta::OverlayGuardShutdown();
        break;
    case DLL_THREAD_ATTACH:
    case DLL_THREAD_DETACH:
        break;
    }
    return TRUE;
}
