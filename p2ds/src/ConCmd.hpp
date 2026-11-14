#pragma once

// ============================================================================
// 最小控制台命令定义 -- 布局与 Portal 2 SDK 完全一致.
// 参照 SourceAutoRecord 的 Utils/SDK/Convar.hpp.
//
// 注册技巧(SAR 同款):
//   1. 用 new 创建我们自己的 ConCommand 对象(字段布局与引擎一致);
//   2. 通过 ICvar::FindCommandBase("listdemo") 拿到游戏真实 ConCommand 的
//      虚表指针, 覆盖到我们对象的首 4 字节;
//   3. 调用 ICvar::RegisterConCommand(索引 9)注册.
//   引擎执行命令时通过该真实虚表派发, 最终调用我们对象里的
//   m_fnCommandCallback 回调(字段偏移 24 处).
// ============================================================================

#define FCVAR_NONE 0
#define FCVAR_PROTECTED (1 << 5)

#define COMMAND_COMPLETION_MAXITEMS 64
#define COMMAND_COMPLETION_ITEM_LENGTH 64

// 控制台自动补全回调(引擎在输入时调用, 返回候选行)
typedef int (*FnCommandCompletionCallback)(
    const char* partial,
    char commands[COMMAND_COMPLETION_MAXITEMS][COMMAND_COMPLETION_ITEM_LENGTH]);

// 引擎传入命令回调的参数(布局与引擎一致, 不可改动)
struct CCommand {
    enum {
        COMMAND_MAX_ARGC = 64,
        COMMAND_MAX_LENGTH = 512
    };
    int m_nArgc;
    int m_nArgv0Size;
    char m_pArgSBuffer[COMMAND_MAX_LENGTH];
    char m_pArgvBuffer[COMMAND_MAX_LENGTH];
    const char* m_ppArgv[COMMAND_MAX_ARGC];

    int ArgC() const {
        return m_nArgc;
    }
    const char* Arg(int nIndex) const {
        return m_ppArgv[nIndex];
    }
    // 完整参数字符串(命令名之后、引擎填的原始字节流, 保留引号; 布局偏移 8).
    // p2ds_wait 用它把"秒数之后的全部内容"原样取回——指令带空格也无需加引号
    // (2026-08-24; 只读方法, 不改布局).
    const char* ArgS() const {
        return m_pArgSBuffer;
    }
    const char* operator[](int nIndex) const {
        return Arg(nIndex);
    }
};

// 命令基类(字段布局与引擎一致)
struct ConCommandBase {
    ConCommandBase(const char* name, int flags, const char* helpstr)
        : m_pNext(nullptr)
        , m_bRegistered(false)
        , m_pszName(name)
        , m_pszHelpString(helpstr)
        , m_nFlags(flags) {
    }

    // 注意: 这里不能放真正的虚析构函数(会破坏布局), 用占位虚函数.
    // 注册时虚表会被游戏真实 ConCommand 的虚表覆盖.
    virtual void _dtor() {}
    virtual bool IsCommand() const { return false; }

    ConCommandBase* m_pNext;      // 4
    bool m_bRegistered;           // 8
    const char* m_pszName;        // 12
    const char* m_pszHelpString;  // 16
    int m_nFlags;                 // 20
};

typedef void (*FnCommandCallback)(const CCommand& args);

// 命令类(字段布局与引擎一致)
struct ConCommand : ConCommandBase {
    union {
        void* m_fnCommandCallbackV1;
        FnCommandCallback m_fnCommandCallback;
    };
    void* m_pCommandCompletionCallback;

    bool m_bHasCompletionCallback : 1;
    bool m_bUsingNewCommandCallback : 1;
    bool m_bUsingCommandCallbackInterface : 1;

    ConCommand(const char* name, FnCommandCallback callback, const char* helpstr, int flags)
        : ConCommandBase(name, flags, helpstr)
        , m_fnCommandCallback(callback)
        , m_pCommandCompletionCallback(nullptr)
        , m_bHasCompletionCallback(false)
        , m_bUsingNewCommandCallback(true)
        , m_bUsingCommandCallbackInterface(false) {
    }
};

// ICvar (VEngineCvar007) 函数指针, 虚表索引来自 SAR 偏移表(Portal 2 实测)
typedef void  (__thiscall* FnRegisterConCommand)(void*, ConCommandBase*);   // 9
typedef void  (__thiscall* FnUnregisterConCommand)(void*, ConCommandBase*); // 10
typedef void* (__thiscall* FnFindCommandBase)(void*, const char*);          // 13

// ============================================================================
// ConVar 支持(布局与引擎一致, 参照 SAR Utils/SDK/Convar.hpp + UtlMemory.hpp)
// 引擎原生会在控制台命令列表里显示 "命令名 + 当前值"(如 sv_cheats),
// FCVAR_PROTECTED 标志则让控制台把值显示为 ***PROTECTED***.
// ============================================================================
typedef void (*FnChangeCallback_t)(void* var, const char* pOldValue, float flOldValue);

template <class T, class I = int>
struct CUtlMemory {
    T* m_pMemory;
    int m_nAllocationCount;
    int m_nGrowSize;
};

template <class T, class A = CUtlMemory<T>>
struct CUtlVector {
    A m_Memory;
    int m_Size;
    T* m_pElements;
};

struct ConVar : ConCommandBase {
    void* ConVar_VTable;                                // 24  (内部 IConVar 虚表)
    ConVar* m_pParent;                                  // 28
    const char* m_pszDefaultValue;                      // 32
    char* m_pszString;                                  // 36
    int m_StringLength;                                 // 40
    float m_fValue;                                     // 44
    int m_nValue;                                       // 48
    bool m_bHasMin;                                     // 52
    float m_fMinVal;                                    // 56
    bool m_bHasMax;                                     // 60
    float m_fMaxVal;                                    // 64
    CUtlVector<FnChangeCallback_t> m_fnChangeCallback;  // 68

    ConVar(const char* name, const char* value, int flags, const char* helpstr,
           bool hasmin, float min, bool hasmax, float max)
        : ConCommandBase(name, flags, helpstr)
        , ConVar_VTable(nullptr)
        , m_pParent(nullptr)
        , m_pszDefaultValue(value)
        , m_pszString(nullptr)
        , m_StringLength(0)
        , m_fValue(0.0f)
        , m_nValue(0)
        , m_bHasMin(hasmin)
        , m_fMinVal(min)
        , m_bHasMax(hasmax)
        , m_fMaxVal(max)
        , m_fnChangeCallback() {
    }
};
