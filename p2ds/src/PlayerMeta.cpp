#include "pch.h"
#include "PlayerMeta.hpp"
#include "Console.hpp"
#include "P2dsHeap.hpp"

#include <cstdio>
#include <cstring>
#include <cmath>      // 第百七十八轮: p2ds_ent 打距离用 sqrtf
#include <cstdlib>    // 第百七十八轮: near:<半径> 解析用 atof

// ============================================================================
// PlayerMeta 实现 -- 见 PlayerMeta.hpp 说明.
// 全部接口索引与结构布局取自 SAR Portal 2 9568 实测 + P2:MM SDK 头(布局可信).
// ============================================================================

namespace p2dmeta {
namespace {

// ---- 结构布局(P2:MM SDK 头, x86) ----

// datamap.h 布局
struct typedescription_min_t {
    int          fieldType;        // fieldtype_t
    const char*  fieldName;
    int          fieldOffset;
    unsigned short fieldSize;
    short        flags;
    const char*  externalName;
    void*        pSaveRestoreOps;
    void*        inputFunc;
    void*        td;               // datamap_t* (FIELD_EMBEDDED 嵌套)
    // 后面字段用不到
};

struct datamap_min_t {
    typedescription_min_t* dataDesc;
    int                    dataNumFields;
    const char*            dataClassName;
    datamap_min_t*         baseMap;
};

// 字段类型(fieldtype_t, P2:MM datamap.h; Portal 2 为 Source 2013 带 QUATERNION 版本)
enum {
    kFieldVoid = 0,
    kFieldFloat,          // 1
    kFieldString,         // 2
    kFieldVector,         // 3
    kFieldQuaternion,     // 4
    kFieldInteger,        // 5
    kFieldBoolean,        // 6
    kFieldShort,          // 7
    kFieldCharacter,      // 8
    kFieldColor32,        // 9
    kFieldEmbedded,       // 10
    kFieldCustom,         // 11
    kFieldClassptr,       // 12
    kFieldEHandle,        // 13
    kFieldEdict,          // 14
    kFieldPositionVector, // 15   // 世界坐标(跨关卡修正)——m_vecAbsOrigin 就是这个类型!
};

// ---- 网络表(RecvTable)布局, P2:MM dt_recv.h / client_class.h(x86) ----
// 第二条坐标路径: datamap 虚表索引(15/17)可能版本漂移, 网络表字段 m_vecOrigin[0]
// 是 CBasePlayer 的标准网络字段(任何地图都有), 布局取自官方头文件.
struct RecvPropMin {
    char*  m_pVarName;           // 0
    int    m_RecvType;           // 4   (SendPropType)
    int    m_Flags;              // 8
    int    m_StringBufferSize;   // 12
    bool   m_bInsideArray;       // 16
    // padding 17..19
    const void* m_pExtraData;    // 20
    void*  m_pArrayProp;         // 24
    void*  m_ArrayLengthProxy;   // 28
    void*  m_ProxyFn;            // 32
    void*  m_DataTableProxyFn;   // 36
    void*  m_pDataTable;         // 40
    int    m_Offset;             // 44
    // 第百八十二轮实测(玩家 m04643 的 p2ds_ent raw): 真结构是 60 字节, 上面这些字段的偏移全对,
    // 只是尾部还有 3 个成员没写进结构体 —— 于是我们按 48 步长递增属性数组, 从第 2 项起全部错位
    // (`all` 里的乱码名、m_fFlags 查不到、m_flPoseParameter 被当成 table 都是这一个原因).
    // 按步长数名字: 48 -> 2/6, 60 -> 6/6; 60 字节那组里 +36 是共用的 datatable 代理函数,
    // +40 是每张表不同的 pDataTable, +44 是偏移 —— 与本结构体一致.
    int    m_ElementStride;      // 48 (未使用, 只为占满 60 字节)
    int    m_nElements;          // 52 (未使用)
    const char* m_pExcludeDTName;// 56 (未使用)
};

struct RecvTableMin {
    RecvPropMin* m_pProps;       // 0
    int          m_nProps;       // 4
    void*        m_pDecoder;     // 8
    char*        m_pNetTableName;// 12
};

struct ClientClassMin {
    // 第百一十六轮按 public/client_class.h:49-76 校正: 真顺序是 m_pCreateFn(0)
    // m_pCreateEventFn(4) m_pNetworkName(8) m_pRecvTable(12) m_pNext(16) m_ClassID(20).
    // 之前把 m_pNetworkName 摆在 0 —— m_pRecvTable 恰好在同一个偏移 12, 所以取表一直能
    // 用, 但类名会被读成函数指针; 以后任何"按名字判断类"的写法都会错.
    void*  m_pCreateFn;          // 0
    void*  m_pCreateEventFn;     // 4
    char*  m_pNetworkName;       // 8
    RecvTableMin* m_pRecvTable;  // 12
    ClientClassMin* m_pNext;     // 16
    int    m_ClassID;            // 20
};

// SendPropType 取值(dt_common.h)
enum { kDPT_Int = 0, kDPT_Float, kDPT_Vector, kDPT_VectorXY, kDPT_String,
       kDPT_Array, kDPT_DataTable, kDPT_Quaternion, kDPT_Int64 };

// ---- 虚表函数指针 ----

// IVEngineClient (VEngineClient015)
typedef bool (__thiscall* FnGetPlayerInfo)(void*, int, void*);   // 索引 8
typedef int  (__thiscall* FnGetMaxClients)(void*);               // 索引 20
typedef int  (__thiscall* FnGetLocalPlayer)(void*);              // 索引 12
// GetViewAngles(虚表 18, SAR 9568, Win/Linux 均 18): 出参 QAngle(3 float), 2026-08-24 新增
typedef int  (__thiscall* FnGetViewAngles)(void*, float*);

// IClientEntityList (VClientEntityList003)
typedef void* (__thiscall* FnGetClientEntity)(void*, int);       // 索引 3
typedef void* (__thiscall* FnGetClientNetworkable)(void*, int);  // 索引 0(第百八十四轮: 盖层自动修补要在实体表里按 networkable 反查)

// 客户端实体主虚表 datamap 获取(SAR 9568: C_GetDataDescMap=15, GetPredDescMap=17, Win)
typedef void* (__thiscall* FnGetDataDescMap)(void*);

void* g_EngineClient  = nullptr;
void* g_EntityList    = nullptr;
FnGetPlayerInfo    GetPlayerInfoFn    = nullptr;
FnGetMaxClients    GetMaxClientsFn    = nullptr;
FnGetLocalPlayer   GetLocalPlayerFn   = nullptr;
FnGetViewAngles    GetViewAnglesFn    = nullptr;   // 视角角(2026-08-24)
FnGetClientEntity  GetClientEntityFn  = nullptr;
FnGetClientNetworkable GetClientNetworkableFn = nullptr;   // 第百八十四轮
FnGetDataDescMap   GetDataDescMapFn   = nullptr;
FnGetDataDescMap   GetPredDescMapFn   = nullptr;

// 虚表槽位读取
void* VMT(void* obj, int idx) {
    if (!obj) return nullptr;
    void** vt = *reinterpret_cast<void***>(obj);
    if (!vt) return nullptr;
    return vt[idx];
}

// ---- 指针安全校验(2026-08-21 崩溃修复) ----
// datamap/RecvTable 虚表索引可能在用户游戏版本漂移, 槽位里拿到的"函数"可能
// 根本不是函数、返回的"结构"可能根本不是结构——调用/解引用前必须校验内存属性:
//   函数指针 -> VirtualQuery 确认落在可执行内存;
//   数据指针 -> VirtualQuery 确认落在可读(非 NOACCESS/GUARD)内存.
// 校验失败一律放弃该路径(坐标取不到也不崩溃), 并打日志.
bool IsExecutablePtr(const void* p) {
    if (!p) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    return (mbi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ |
                           PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

bool IsReadablePtr(const void* p) {
    if (!p) return false;
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(p, &mbi, sizeof(mbi)) == 0) return false;
    if (mbi.State != MEM_COMMIT) return false;
    if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
    return true;
}

// 跨模块获取接口(与 P2dsUI 同款: CreateInterface + 版本串)
void* GetInterface(const char* module, const char* version) {
    HMODULE h = GetModuleHandleA(module);
    if (!h) return nullptr;
    auto create = reinterpret_cast<void*(__cdecl*)(const char*, int*)>(
        GetProcAddress(h, "CreateInterface"));
    if (!create) return nullptr;
    int ret = 0;
    void* iface = create(version, &ret);
    return (ret == 0) ? iface : nullptr;
}

// 在 datamap(含 baseMap 递归 + FIELD_EMBEDDED 嵌套)中找 FIELD_VECTOR 字段,
// 读实体偏移处的 float[3]. 所有指针先过可读校验(虚表索引漂移防崩溃).
bool FindVectorField(datamap_min_t* dm, const char* name, void* ent, float* out, int depth) {
    if (!dm || depth > 8) return false;
    if (!IsReadablePtr(dm)) return false;
    if (dm->dataNumFields <= 0 || dm->dataNumFields > 512) return false;
    if (!IsReadablePtr(dm->dataDesc)) return false;
    for (int i = 0; i < dm->dataNumFields; ++i) {
        typedescription_min_t* f = &dm->dataDesc[i];
        if (!IsReadablePtr(f)) return false;
        if (!f->fieldName || !IsReadablePtr(f->fieldName)) continue;
        if ((f->fieldType == kFieldVector || f->fieldType == kFieldPositionVector) &&
            strcmp(f->fieldName, name) == 0) {
            const float* v = reinterpret_cast<const float*>(
                reinterpret_cast<char*>(ent) + f->fieldOffset);
            if (!IsReadablePtr(v)) return false;
            out[0] = v[0];
            out[1] = v[1];
            out[2] = v[2];
            return true;
        }
        if (f->fieldType == kFieldEmbedded && f->td) {
            void* sub = reinterpret_cast<char*>(ent) + f->fieldOffset;
            if (FindVectorField(reinterpret_cast<datamap_min_t*>(f->td), name, sub, out,
                                depth + 1)) {
                return true;
            }
        }
    }
    return FindVectorField(dm->baseMap, name, ent, out, depth + 1);
}

// ASCII 小写(诊断用过滤, 不引 <cctype>)
char LowerAscii(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool ContainsNoCase(const char* hay, const char* needle) {
    if (!hay || !needle || !needle[0]) return false;
    const size_t nl = strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t i = 0;
        while (i < nl && p[i] && LowerAscii(p[i]) == LowerAscii(needle[i])) ++i;
        if (i == nl) return true;
    }
    return false;
}

// 在 datamap 里找字段的**实体字节偏移**(遍历规则与 FindVectorField 完全一致: 直接字段 +
// FIELD_EMBEDDED 子表 + baseMap). 第九十五轮: 眼睛高度每拍(30 Hz)要读一次, 按偏移读三个 float
// 就够了, 不该每拍把整张表递归一遍.
bool FindFieldOffset(datamap_min_t* dm, size_t base, const char* name, int type0, int type1,
                     size_t* outOff, int depth) {
    if (!dm || depth > 8) return false;
    if (!IsReadablePtr(dm)) return false;
    if (dm->dataNumFields <= 0 || dm->dataNumFields > 512) return false;
    if (!IsReadablePtr(dm->dataDesc)) return false;
    for (int i = 0; i < dm->dataNumFields; ++i) {
        typedescription_min_t* f = &dm->dataDesc[i];
        if (!IsReadablePtr(f)) break;
        if (!f->fieldName || !IsReadablePtr(f->fieldName)) continue;
        if ((f->fieldType == type0 || (type1 >= 0 && f->fieldType == type1)) &&
            strcmp(f->fieldName, name) == 0) {
            *outOff = base + static_cast<size_t>(f->fieldOffset);
            return true;
        }
        if (f->fieldType == kFieldEmbedded && f->td) {
            if (FindFieldOffset(reinterpret_cast<datamap_min_t*>(f->td),
                                base + static_cast<size_t>(f->fieldOffset),
                                name, type0, type1, outOff, depth + 1)) {
                return true;
            }
        }
    }
    return FindFieldOffset(dm->baseMap, base, name, type0, type1, outOff, depth + 1);
}

// 诊断: 只列名字里带关键词的字段(整表 dump 有 40 行上限, 想要的字段可能排在后面).
void DumpFieldsNamed(datamap_min_t* dm, const char* needle, int depth, int* budget) {
    if (!dm || depth > 8 || !budget || *budget <= 0) return;
    if (!IsReadablePtr(dm)) return;
    if (dm->dataNumFields <= 0 || dm->dataNumFields > 512) return;
    if (!IsReadablePtr(dm->dataDesc)) return;
    for (int i = 0; i < dm->dataNumFields && *budget > 0; ++i) {
        typedescription_min_t* f = &dm->dataDesc[i];
        if (!IsReadablePtr(f)) break;
        if (!f->fieldName || !IsReadablePtr(f->fieldName)) continue;
        if (ContainsNoCase(f->fieldName, needle)) {
            ConsoleMsg("P2DS:     [%d] type=%d off=%d name=%s\n",
                       i, f->fieldType, f->fieldOffset, f->fieldName);
            --*budget;
        }
        if (f->fieldType == kFieldEmbedded && f->td) {
            DumpFieldsNamed(reinterpret_cast<datamap_min_t*>(f->td), needle, depth + 1, budget);
        }
    }
    DumpFieldsNamed(dm->baseMap, needle, depth + 1, budget);
}

// 第百零六轮: 按名字收集字段(名字里含 needle 的都收, 大小写无关), 用于"精确名字猜错"时的绑定.
struct MiniField {
    char name[48];
    int  type;
    int  off;
};

void CollectFieldsNamed(datamap_min_t* dm, const char* needle, int depth,
                        MiniField* out, int cap, int* n) {
    if (!dm || depth > 8 || !out || !n || *n >= cap) return;
    if (!IsReadablePtr(dm)) return;
    if (dm->dataNumFields <= 0 || dm->dataNumFields > 512) return;
    if (!IsReadablePtr(dm->dataDesc)) return;
    for (int i = 0; i < dm->dataNumFields && *n < cap; ++i) {
        typedescription_min_t* f = &dm->dataDesc[i];
        if (!IsReadablePtr(f)) break;
        if (!f->fieldName || !IsReadablePtr(f->fieldName)) continue;
        if (ContainsNoCase(f->fieldName, needle)) {
            const char* src = f->fieldName;
            char* dst = out[*n].name;
            size_t k = 0;
            for (; src[k] && k + 1 < sizeof(out[0].name); ++k) dst[k] = src[k];
            dst[k] = '\0';
            out[*n].type = f->fieldType;
            out[*n].off  = f->fieldOffset;
            ++*n;
        }
        if (f->fieldType == kFieldEmbedded && f->td) {
            CollectFieldsNamed(reinterpret_cast<datamap_min_t*>(f->td), needle, depth + 1, out, cap, n);
        }
    }
    CollectFieldsNamed(dm->baseMap, needle, depth + 1, out, cap, n);
}
// 诊断: 列出 datamap 全部字段名与类型(定位布局/指针问题; 只打前 40 个)
void DumpVectorFields(datamap_min_t* dm, int depth) {
    if (!dm || depth > 4) return;
    if (!IsReadablePtr(dm)) {
        ConsoleMsg("P2DS:   dm@%p NOT readable, stop\n", dm);
        return;
    }
    ConsoleMsg("P2DS:   dm@%p depth=%d className=%s fields=%d baseMap=%p\n",
               dm, depth,
               (dm->dataClassName && IsReadablePtr(dm->dataClassName))
                   ? dm->dataClassName : "(null)",
               dm->dataNumFields, dm->baseMap);
    if (dm->dataNumFields <= 0 || dm->dataNumFields > 512) return;   // 异常防护
    if (!IsReadablePtr(dm->dataDesc)) {
        ConsoleMsg("P2DS:   dataDesc NOT readable, stop\n");
        return;
    }
    int shown = 0;
    for (int i = 0; i < dm->dataNumFields && shown < 40; ++i) {
        typedescription_min_t* f = &dm->dataDesc[i];
        if (!IsReadablePtr(f)) break;
        if (!f->fieldName || !IsReadablePtr(f->fieldName)) continue;
        ++shown;
        ConsoleMsg("P2DS:     [%d] type=%d off=%d name=%s\n",
                   i, f->fieldType, f->fieldOffset, f->fieldName);
        if (f->fieldType == kFieldEmbedded && f->td) {
            DumpVectorFields(reinterpret_cast<datamap_min_t*>(f->td), depth + 1);
        }
    }
    DumpVectorFields(dm->baseMap, depth + 1);
}

// 诊断: 列出 RecvTable 全部 prop 名与类型(定位网络表字段真实名字; 前 40 个)
void DumpRecvTable(void* tablePtr, int depth) {
    if (!tablePtr || depth > 4) return;
    if (!IsReadablePtr(tablePtr)) {
        ConsoleMsg("P2DS:   rt@%p NOT readable, stop\n", tablePtr);
        return;
    }
    RecvTableMin* t = reinterpret_cast<RecvTableMin*>(tablePtr);
    ConsoleMsg("P2DS:   rt@%p depth=%d name=%s props=%d\n",
               t, depth,
               (t->m_pNetTableName && IsReadablePtr(t->m_pNetTableName))
                   ? t->m_pNetTableName : "(null)",
               t->m_nProps);
    if (t->m_nProps <= 0 || t->m_nProps > 4096) return;
    if (!IsReadablePtr(t->m_pProps)) {
        ConsoleMsg("P2DS:   props NOT readable, stop\n");
        return;
    }
    int shown = 0;
    for (int i = 0; i < t->m_nProps && shown < 40; ++i) {
        RecvPropMin* p = &t->m_pProps[i];
        if (!IsReadablePtr(p)) break;
        if (!p->m_pVarName || !IsReadablePtr(p->m_pVarName)) continue;
        ++shown;
        ConsoleMsg("P2DS:     [%d] type=%d off=%d name=%s\n",
                   i, p->m_RecvType, p->m_Offset, p->m_pVarName);
        if (p->m_RecvType == kDPT_DataTable && p->m_pDataTable) {
            DumpRecvTable(p->m_pDataTable, depth + 1);
        }
    }
}

// 网络表路径: 递归 RecvTable 找玩家 origin 字段, 读实体偏移处 float[3].
// Portal 2 实测(2026-08-21 诊断日志): 字段名为 "m_vecOrigin"(不带 [0] 后缀),
// 类型 DPT_VectorXY(3)——网络只同步 XY, Z 由本地物理维护在实体内存里
// (实体偏移处 3 个 float 都有效, 第 3 个是本地算的 Z). 匹配时名字与类型
// 都做双兼容(带不带 [0]、Vector/VectorXY), 防不同版本差异.
// GetClientClass 取法: SAR 实测客户端实体多重继承, 第二张子对象虚表的第 3 槽
// (即 ((void***)ent)[2][2], 与 SAR Entity.cpp 的 GetClientClass 一致).
bool FindVecOriginRecv(void* tablePtr, size_t off, void* ent, float* out, int depth) {
    if (!tablePtr || depth > 6) return false;
    if (!IsReadablePtr(tablePtr)) return false;
    RecvTableMin* t = reinterpret_cast<RecvTableMin*>(tablePtr);
    if (t->m_nProps <= 0 || t->m_nProps > 4096) return false;   // 防护
    if (!IsReadablePtr(t->m_pProps)) return false;
    for (int i = 0; i < t->m_nProps; ++i) {
        RecvPropMin* p = &t->m_pProps[i];
        if (!IsReadablePtr(p)) return false;
        if (!p->m_pVarName || !IsReadablePtr(p->m_pVarName)) continue;
        bool isName = (strcmp(p->m_pVarName, "m_vecOrigin") == 0 ||
                       strcmp(p->m_pVarName, "m_vecOrigin[0]") == 0);
        bool isType = (p->m_RecvType == kDPT_Vector || p->m_RecvType == kDPT_VectorXY);
        if (isName && isType) {
            const float* v = reinterpret_cast<const float*>(
                reinterpret_cast<char*>(ent) + off + p->m_Offset);
            if (!IsReadablePtr(v)) return false;
            out[0] = v[0];
            out[1] = v[1];
            out[2] = v[2];
            return true;
        }
        if (p->m_RecvType == kDPT_DataTable && p->m_pDataTable) {
            if (FindVecOriginRecv(p->m_pDataTable, off + p->m_Offset, ent, out, depth + 1)) {
                return true;
            }
        }
    }
    return false;
}

// 第百三十轮(玩家 m06752 "sprite 又开始卡卡的"): 只要偏移, 不读值 —— 供缓存用.
bool FindVecOriginOffRecv(void* tablePtr, size_t off, size_t* outOff, int depth) {
    if (!tablePtr || depth > 6) return false;
    if (!IsReadablePtr(tablePtr)) return false;
    RecvTableMin* t = reinterpret_cast<RecvTableMin*>(tablePtr);
    if (t->m_nProps <= 0 || t->m_nProps > 4096) return false;
    if (!IsReadablePtr(t->m_pProps)) return false;
    for (int i = 0; i < t->m_nProps; ++i) {
        RecvPropMin* p = &t->m_pProps[i];
        if (!IsReadablePtr(p)) return false;
        if (!p->m_pVarName || !IsReadablePtr(p->m_pVarName)) continue;
        bool isName = (strcmp(p->m_pVarName, "m_vecOrigin") == 0 ||
                       strcmp(p->m_pVarName, "m_vecOrigin[0]") == 0);
        bool isType = (p->m_RecvType == kDPT_Vector || p->m_RecvType == kDPT_VectorXY);
        if (isName && isType) {
            *outOff = off + static_cast<size_t>(p->m_Offset);
            return true;
        }
        if (p->m_RecvType == kDPT_DataTable && p->m_pDataTable) {
            if (FindVecOriginOffRecv(p->m_pDataTable, off + static_cast<size_t>(p->m_Offset),
                                     outOff, depth + 1)) {
                return true;
            }
        }
    }
    return false;
}

bool GetOriginViaRecvTable(void* ent, float* out, bool verbose) {
    if (!IsReadablePtr(ent)) {
        if (verbose) ConsoleMsg("P2DS:   recv path: entity NOT readable\n");
        return false;
    }
    void*** vtbl = reinterpret_cast<void***>(ent);
    void** vnet = vtbl[2];                          // 第二张子对象虚表(IClientNetworkable)
    if (!IsReadablePtr(vnet) || !vnet[2] || !IsExecutablePtr(vnet[2])) {
        if (verbose) ConsoleMsg("P2DS:   recv path: no valid IClientNetworkable GetClientClass\n");
        return false;
    }
    auto getClientClass = reinterpret_cast<void*(__thiscall*)(void*)>(vnet[2]);
    void* cc = getClientClass(ent);
    if (verbose) ConsoleMsg("P2DS:   recv path: clientclass=%p\n", cc);
    if (!cc || !IsReadablePtr(cc)) return false;
    ClientClassMin* ccm = reinterpret_cast<ClientClassMin*>(cc);
    if (verbose) ConsoleMsg("P2DS:   recv path: networkname=%s\n",
                            (ccm->m_pNetworkName && IsReadablePtr(ccm->m_pNetworkName))
                                ? ccm->m_pNetworkName : "(null)");
    RecvTableMin* rt = ccm->m_pRecvTable;
    if (verbose) ConsoleMsg("P2DS:   recv path: recvtable=%p\n", rt);
    if (!rt || !IsReadablePtr(rt)) return false;
    bool found = FindVecOriginRecv(rt, 0, ent, out, 0);
    if (!found && verbose) {
        ConsoleMsg("P2DS:   recv path: m_vecOrigin[0] not found; dumping recv table:\n");
        DumpRecvTable(rt, 0);
    }
    return found;
}

// ---- 坐标字段偏移缓存(第百零一轮, 玩家 m01857: 采样频率要能开大) ----
// GetOnePlayer 原来每拍都用 FindVectorField 把整张 datamap 递归一遍(单次 2~4 ms),
// 所以精灵的相机位置最多只能 30 Hz, 高帧率下看得出一跳一跳. 这里把 m_vecAbsOrigin
// 的实体字节偏移解析一次缓存下来, 之后每拍就是 3 个 float 的内存读(微秒级),
// 采样频率想开多高都行. 偏移失效(NaN/离谱值/不可读)时自动回到慢路径重解析.
bool   s_OrigOffOk = false;
size_t s_OrigOff   = 0;

bool ReadOriginCached(void* ent, float* out) {
    if (!s_OrigOffOk || !ent) return false;
    const float* v = reinterpret_cast<const float*>(
        reinterpret_cast<char*>(ent) + s_OrigOff);
    if (!IsReadablePtr(v)) { s_OrigOffOk = false; return false; }
    const float x = v[0], y = v[1], z = v[2];
    if (x != x || y != y || z != z) { s_OrigOffOk = false; return false; }
    if (x < -32768.0f || x > 32768.0f || y < -32768.0f || y > 32768.0f ||
        z < -32768.0f || z > 32768.0f) {
        s_OrigOffOk = false;          // 读到的东西不像世界坐标 -> 偏移作废
        return false;
    }
    out[0] = x; out[1] = y; out[2] = z;
    return true;
}

// 解析一次 m_vecAbsOrigin 的实体偏移(datamap -> pred datamap), 成功就置缓存.
bool ResolveOriginOffset(void* ent, bool verbose) {
    size_t off = 0;
    if (GetDataDescMapFn && IsExecutablePtr(GetDataDescMapFn)) {
        void* dm = GetDataDescMapFn(ent);
        if (verbose) ConsoleMsg("P2DS:   dataDescMap=%p\n", dm);
        if (FindFieldOffset(reinterpret_cast<datamap_min_t*>(dm), 0, "m_vecAbsOrigin",
                            kFieldVector, kFieldPositionVector, &off, 0)) {
            s_OrigOff   = off;
            s_OrigOffOk = true;
            return true;
        }
    } else if (verbose) {
        ConsoleMsg("P2DS:   dataDescMap fn invalid, skipped\n");
    }
    if (GetPredDescMapFn && IsExecutablePtr(GetPredDescMapFn)) {
        void* dm = GetPredDescMapFn(ent);
        if (verbose) ConsoleMsg("P2DS:   predDescMap=%p\n", dm);
        if (FindFieldOffset(reinterpret_cast<datamap_min_t*>(dm), 0, "m_vecAbsOrigin",
                            kFieldVector, kFieldPositionVector, &off, 0)) {
            s_OrigOff   = off;
            s_OrigOffOk = true;
            return true;
        }
    } else if (verbose) {
        ConsoleMsg("P2DS:   predDescMap fn invalid, skipped\n");
    }
    return false;
}

// 第百三十轮: datamap 那条路在本机拿不到坐标字段
//   meta: datamap scan: no pure member-getter in vtable 0..63 ... keeping the blind 15/17 guess
//   dataDesc ... class="PaintableEntity" (只 1 个字段) / predDesc 才是 C_Portal_Player
// 于是 s_OrigOffOk 永远是 false: OriginFastPathReady() 恒 false, 相机位置采样被压到 60 Hz,
// 而且每次采样都要把整张网络表递归一遍(GetOriginViaRecvTable). 网络表里 m_vecOrigin 的偏移
// 同样是关卡内的常量, 这里把它求出来存进同一份缓存: 读到的值与递归路径完全同源, 只是不再递归.
bool ResolveOriginOffsetFromRecv(void* ent) {
    if (!ent || !IsReadablePtr(ent)) return false;
    void*** vtbl = reinterpret_cast<void***>(ent);
    void** vnet = vtbl[2];                          // IClientNetworkable 子对象虚表
    if (!IsReadablePtr(vnet) || !vnet[2] || !IsExecutablePtr(vnet[2])) return false;
    auto getClientClass = reinterpret_cast<void*(__thiscall*)(void*)>(vnet[2]);
    void* cc = getClientClass(ent);
    if (!cc || !IsReadablePtr(cc)) return false;
    RecvTableMin* rt = reinterpret_cast<ClientClassMin*>(cc)->m_pRecvTable;
    if (!rt || !IsReadablePtr(rt)) return false;
    size_t off = 0;
    if (!FindVecOriginOffRecv(rt, 0, &off, 0)) return false;
    s_OrigOff   = off;
    s_OrigOffOk = true;
    return true;
}

// ---- 眼睛离地高度(第九十四轮加, 第九十五轮改成 datamap 优先) ----
// 第九十四轮假设「只在网络表里」是错的: 实机日志(m00904 那一局, console.log 23607)打的是
//   view offset: m_vecViewOffset NOT in the recv table
// 而 SDK 的 c_baseentity.cpp:505 明明是 DEFINE_PRED_FIELD_TOL( m_vecViewOffset, FIELD_VECTOR,
// FTYPEDESC_INSENDTABLE, 0.25f ) —— 它在 C_BaseEntity 的 **DATADESC** 里, 和 m_vecAbsOrigin 同一张表,
// 而 datamap 那条路是实测能拿到坐标的. 所以解析顺序改成: pred datamap -> datamap -> 网络表.
// 三条都落空才用蹲下标志位(FL_DUCKING) + 源工程常量(VEC_VIEW 64 / VEC_DUCK_VIEW 28)兜底.
// 偏移只在第一次解析(30 Hz 调用, 每次整表递归不划算).
bool   s_ViewOffTried = false;   // 是否已经解析过(成功或失败都算)
bool   s_ViewOffOk    = false;   // true = s_ViewOffOff 有效
size_t s_ViewOffOff   = 0;       // 实体字节偏移(已含 FIELD_EMBEDDED 累加)
bool   s_DuckFlagOk   = false;   // true = 退到 m_fFlags 兜底, s_DuckFlagOff 有效
size_t s_DuckFlagOff  = 0;       // m_fFlags 的实体字节偏移
int    s_OnGround      = -1;      // 1 = FL_ONGROUND(1<<0) 置位, 0 = 空中, -1 = 还不知道 (第百零六轮)

// 第百零三轮(玩家 m02082: 蹲下的过程要跟着眼睛走, 不是蹲完再缓缓移动):
// FL_DUCKING 是"已经蹲到底"才置位(gamemovement.cpp:4399 FinishDuck), 拿它当信号必然晚 400 ms,
// 再叠一层线性平滑就变成"蹲完才动". 引擎真正的过渡量是 CPlayerLocalData 里的两个网络布尔:
//   下蹲 m_bDucking && !m_bDucked : 400 ms, frac = SimpleSpline(t/0.4)
//   起身 m_bDucking &&  m_bDucked : 200 ms, frac = SimpleSpline(1 - t/0.2)
//   蹲到底 !m_bDucking &&  m_bDucked, 站直两个都 false
//   eye = 64 + (28 - 64) * frac     (SetDuckedEyeOffset; 玩家站立/蹲下 hull 下限都是 0, 差项为 0)
bool   s_DuckStateOk    = false;  // true = 下面两个偏移有效
size_t s_DuckDuckedOff  = 0;      // m_bDucked  的实体字节偏移
size_t s_DuckDuckingOff = 0;      // m_bDucking 的实体字节偏移
float  s_DuckPre        = 0.0f;   // 曲线前的进度 0..1(再过 spline 才是引擎的高度分数)
ULONGLONG s_DuckTick0      = 0;      // 上一拍的 tick, 算 dt 用
int    s_EyeSource      = 0;      // 1 = m_vecViewOffset 2 = 蹲下状态模型 3 = FL_DUCKING 兜底

// 从客户端实体取网络表: 与 GetOriginViaRecvTable 同一条路(第二张子对象虚表的第 3 槽是
// IClientNetworkable::GetClientClass, 再取 m_pRecvTable), 但不需要它那些逐行诊断日志.
RecvTableMin* GetRecvTableMin(void* ent) {
    if (!IsReadablePtr(ent)) return nullptr;
    void*** vtbl = reinterpret_cast<void***>(ent);
    if (!IsReadablePtr(vtbl)) return nullptr;
    void** vnet = vtbl[2];
    if (!IsReadablePtr(vnet) || !vnet[2] || !IsExecutablePtr(vnet[2])) return nullptr;
    auto getClientClass = reinterpret_cast<void*(__thiscall*)(void*)>(vnet[2]);
    void* cc = getClientClass(ent);
    if (!cc || !IsReadablePtr(cc)) return nullptr;
    RecvTableMin* rt = reinterpret_cast<ClientClassMin*>(cc)->m_pRecvTable;
    if (!rt || !IsReadablePtr(rt)) return nullptr;
    return rt;
}

// 递归找 m_vecViewOffset 的实体偏移. 两种注册写法都认: 整条 Vector 一个 Prop,
// 或者 [0]/[1]/[2] 三个 Float Prop(取 [0] 即可, 三个分量在实体里连续).
bool FindViewOffsetProps(void* tablePtr, size_t off, size_t* outOff, int depth) {
    if (!tablePtr || depth > 6) return false;
    if (!IsReadablePtr(tablePtr)) return false;
    RecvTableMin* t = reinterpret_cast<RecvTableMin*>(tablePtr);
    if (t->m_nProps <= 0 || t->m_nProps > 4096) return false;
    if (!IsReadablePtr(t->m_pProps)) return false;
    for (int i = 0; i < t->m_nProps; ++i) {
        RecvPropMin* p = &t->m_pProps[i];
        if (!IsReadablePtr(p)) return false;
        if (!p->m_pVarName || !IsReadablePtr(p->m_pVarName)) continue;
        const bool nameOk = (strcmp(p->m_pVarName, "m_vecViewOffset") == 0 ||
                             strcmp(p->m_pVarName, "m_vecViewOffset[0]") == 0);
        const bool typeOk = (p->m_RecvType == kDPT_Vector || p->m_RecvType == kDPT_Float);
        if (nameOk && typeOk) {
            *outOff = off + static_cast<size_t>(p->m_Offset);
            return true;
        }
        if (p->m_RecvType == kDPT_DataTable && p->m_pDataTable) {
            if (FindViewOffsetProps(p->m_pDataTable, off + static_cast<size_t>(p->m_Offset),
                                    outOff, depth + 1)) {
                return true;
            }
        }
    }
    return false;
}

// 取单个玩家(entindex)的名字与坐标; 名字非空才算有效玩家.
// 注意: GetPlayerInfo 写入完整 player_info_t(约 140 字节), 缓冲必须够大(防越界).
bool GetOnePlayer(int entnum, char* nameOut, size_t nameCap, float* pos, bool* hasPos,
                  float* angOut, bool* hasAng, bool verbose) {
    char infoBuf[256];
    memset(infoBuf, 0, sizeof(infoBuf));
    *hasPos = false;
    *hasAng = false;
    nameOut[0] = 0;
    if (!GetPlayerInfoFn || !GetPlayerInfoFn(g_EngineClient, entnum, infoBuf)) {
        if (verbose) ConsoleMsg("P2DS: GetPlayerInfo(%d) failed\n", entnum);
        return false;
    }
    snprintf(nameOut, nameCap, "%s", infoBuf + 8);   // player_info_t: xuid(8) 后跟 name
    if (!nameOut[0]) {
        if (verbose) ConsoleMsg("P2DS: player %d has empty name\n", entnum);
        return false;
    }
    if (verbose) ConsoleMsg("P2DS: player %d name=%s\n", entnum, nameOut);

    if (GetClientEntityFn && g_EntityList) {
        void* ent = GetClientEntityFn(g_EntityList, entnum);
        if (verbose) ConsoleMsg("P2DS: player %d entity=%p\n", entnum, ent);
        if (ent && IsReadablePtr(ent)) {
            float v[3];
            // 第百零一轮: 偏移已缓存就只读 3 个 float(每帧调用也几乎零成本);
            // 缓存没有/失效才做整表解析, 解析成功顺手把偏移记下来给下一拍用.
            bool found = ReadOriginCached(ent, v);
            if (!found) {
                if (ResolveOriginOffset(ent, verbose)) found = ReadOriginCached(ent, v);
            }
            // 第百三十轮: datamap 拿不到就退到网络表求偏移(仍然只解析一次, 之后同样是 3 个 float)
            if (!found) {
                if (ResolveOriginOffsetFromRecv(ent)) found = ReadOriginCached(ent, v);
            }
            // 退化路径: 网络表 m_vecOrigin[0](datamap 解析失败时的独立兜底)
            if (!found) {
                found = GetOriginViaRecvTable(ent, v, verbose);
            }
            if (found) {
                pos[0] = v[0];
                pos[1] = v[1];
                pos[2] = v[2];
                *hasPos = true;
                if (verbose) ConsoleMsg("P2DS:   origin=%.2f,%.2f,%.2f\n", v[0], v[1], v[2]);
            } else if (verbose) {
                ConsoleMsg("P2DS:   m_vecAbsOrigin NOT found; dumping vector fields:\n");
                if (GetDataDescMapFn && IsExecutablePtr(GetDataDescMapFn)) {
                    void* dm = GetDataDescMapFn(ent);
                    DumpVectorFields(reinterpret_cast<datamap_min_t*>(dm), 0);
                }
            }
        } else if (verbose) {
            ConsoleMsg("P2DS: player %d entity invalid, skipped\n", entnum);
        }
    }

    // 视角角(2026-08-24, autoplay 规划 <<A:look>> 用): 引擎 GetViewAngles
    // (虚表 18, SAR 9568, Win/Linux 均 18) 只返回本地玩家视角, QAngle 布局为
    // (pitch, yaw, roll) —— 输出 ang=(pitch,yaw) **符合 Source 引擎 QAngle
    // 规范(x=pitch 俯仰, y=yaw 水平)**. 曾输出 (yaw,pitch) 与规范相反, 已按
    // 用户要求改回规范顺序(2026-08-24). 仅当前玩家 == 本地玩家
    // (GetLocalPlayer 索引 12, 此前已取未用) 时才附加; 数值做 NaN/范围校验
    // 防垃圾值. 多人模式下远程玩家段不带 ang(引擎无此通道; 未来必要时走
    // RecvTable m_angEyeAngles 扩展, 与坐标同款网络表路径).
    if (GetLocalPlayerFn && GetViewAnglesFn && IsExecutablePtr(GetViewAnglesFn)) {
        int localIdx = GetLocalPlayerFn(g_EngineClient);
        if (localIdx == entnum) {
            float va[3] = {0, 0, 0};
            int ok = GetViewAnglesFn(g_EngineClient, va);
            // QAngle: va[0]=pitch, va[1]=yaw, va[2]=roll(引擎规范)
            if (ok && va[0] == va[0] && va[1] == va[1] &&
                va[0] > -180.0f && va[0] < 180.0f &&
                va[1] > -360.0f && va[1] < 360.0f) {
                angOut[0] = va[0];   // pitch(俯仰角, **正=下俯/低头, 负=上仰/抬头**, 0=水平)
                                     // —— Source QAngle 规范 x 位(2026-08-29 修正注释:
                                     // 曾误写"正=上仰", 与引擎相反, 提示词同步修过)
                angOut[1] = va[1];   // yaw(水平角, **正=左转/顺时针, 负=右转/逆时针**;
                                     // yaw=0 面向 x 增加, 90 面向 y 增加, 180 面向 x 减少,
                                     // -90 面向 y 减少——2026-08-29 用户实测) —— 规范 y 位
                *hasAng = true;
                if (verbose) {
                    ConsoleMsg("P2DS:   view pitch=%.2f yaw=%.2f\n", angOut[0], angOut[1]);
                }
            } else if (verbose) {
                ConsoleMsg("P2DS:   view angles invalid (ok=%d)\n", ok);
            }
        }
    }
    return true;
}

} // namespace

bool Init(void* engineClient) {
    g_EngineClient = engineClient;
    if (g_EngineClient) {
        GetPlayerInfoFn  = reinterpret_cast<FnGetPlayerInfo>(VMT(g_EngineClient, 8));
        GetMaxClientsFn  = reinterpret_cast<FnGetMaxClients>(VMT(g_EngineClient, 20));
        GetLocalPlayerFn = reinterpret_cast<FnGetLocalPlayer>(VMT(g_EngineClient, 12));
        // 视角角(2026-08-24): SAR 9568 GetViewAngles=18(Win/Linux 均 18);
        // 槽位先过可执行校验再存, 防版本漂移拿到垃圾指针(与 datamap 同款纪律)
        void* f18 = VMT(g_EngineClient, 18);
        if (IsExecutablePtr(f18)) {
            GetViewAnglesFn = reinterpret_cast<FnGetViewAngles>(f18);
        }
    }
    g_EntityList = GetInterface("client.dll", "VClientEntityList003");
    if (g_EntityList) {
        GetClientEntityFn = reinterpret_cast<FnGetClientEntity>(VMT(g_EntityList, 3));
        void* ml = VMT(g_EntityList, 0);
        if (IsExecutablePtr(ml)) GetClientNetworkableFn = reinterpret_cast<FnGetClientNetworkable>(ml);
    }
    // 实体主虚表 datamap 函数: 从任意一个玩家实体上取虚表槽位, 但实体只在
    // 关卡内存在; 延迟到 BuildMeta 每次取(若已取到则跳过)
    GetDataDescMapFn = nullptr;
    GetPredDescMapFn = nullptr;

    // (2026-08-22 简洁控制台: 初始化状态打印已移除; 需要时看 p2ds_ui_status 的
    //  player meta 相关输出或 BuildMeta 诊断)
    return GetPlayerInfoFn != nullptr;
}

// 诊断: datamap 的字段数(读不到/布局不对返回 -1).
int DmFieldCount(void* dmPtr) {
    if (!dmPtr || !IsReadablePtr(dmPtr)) return -1;
    datamap_min_t* dm = reinterpret_cast<datamap_min_t*>(dmPtr);
    if (!IsReadablePtr(dm->dataDesc)) return -1;
    return dm->dataNumFields;
}

// ---- datamap 槽位按机器码形状解析(第百一十六轮) ----
// 实机日志(2026-11-19 p2ds_sprite_diag)里 local player 的 vtable 15 / 17 返回的两张
// "datamap" 只有 1 与 18 个字段, m_vecViewOffset / m_iFOV / m_bDucking 一个都查不到,
// 而 public/datamap.h 的布局与我们完全一致 —— 说明这两个槽位在这个 build 里不是
// GetDataDescMap / GetPredDescMap. 老写法是"槽位里可执行就调用", 既读不到, 又平白冒
// 调用风险(槽位 36 就是这么把游戏打死的).
// 新写法不调用任何函数: 只解码机器码, 认出纯成员 getter
//     8B 41 xx C3   mov eax,[ecx+off]; ret   -> 解一次指针
//     8D 41 xx C3   lea eax,[ecx+off]; ret   -> 就是实体自身加偏移(&m_DataMap 的写法)
// (另有 81 的 disp32 版与 /INCREMENTAL 的 E9 jmp 转发), 用 ecx = 实体算出返回值, 再按
// datamap_t 的形状校验. 只有形状对得上的槽位才会被当成 datamap 函数使用.
int  s_DmShapeTries    = 0;      // 形状扫描次数(500ms 一次, 有上限)
bool s_DmShapeResolved = false;  // 这两张 datamap 是按机器码形状认出来的(而不是盲取 15/17)

// 读代码页前 8 字节(只读, 不执行).
bool DmPeekCode(const void* fn, unsigned char* out, int n) {
    if (!IsExecutablePtr(fn)) return false;
    __try {
        memcpy(out, fn, static_cast<size_t>(n));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

// 认 getter 形状; 命中给出"读法"(deref=false 表示返回值就是 this+off).
bool DmDecodeGetter(const void* fn, int* outOff, bool* outDeref) {
    const void* cur = fn;
    for (int hop = 0; hop < 3; ++hop) {
        unsigned char c[8];
        if (!DmPeekCode(cur, c, 8)) return false;
        if (c[0] == 0xE9) {   // jmp rel32(增量链接转发)
            const int rel = *reinterpret_cast<const int*>(c + 1);
            cur = reinterpret_cast<const unsigned char*>(cur) + 5 + rel;
            continue;
        }
        int off = -1;
        bool deref = true;
        if (c[0] == 0x8B && c[1] == 0x41 && (c[3] == 0xC3 || c[3] == 0xC2)) {
            off = static_cast<int>(static_cast<signed char>(c[2]));
        } else if (c[0] == 0x8D && c[1] == 0x41 && (c[3] == 0xC3 || c[3] == 0xC2)) {
            off = static_cast<int>(static_cast<signed char>(c[2]));
            deref = false;
        } else if (c[0] == 0x8B && c[1] == 0x81 && (c[6] == 0xC3 || c[6] == 0xC2)) {
            off = *reinterpret_cast<const int*>(c + 2);
        } else if (c[0] == 0x8D && c[1] == 0x81 && (c[6] == 0xC3 || c[6] == 0xC2)) {
            off = *reinterpret_cast<const int*>(c + 2);
            deref = false;
        } else if (c[0] == 0x8B && c[1] == 0x01 && (c[2] == 0xC3 || c[2] == 0xC2)) {
            off = 0;
        } else if (c[0] == 0x8D && c[1] == 0x01 && (c[2] == 0xC3 || c[2] == 0xC2)) {
            off = 0;
            deref = false;
        } else {
            return false;
        }
        if (off < -64 || off > 8192) return false;
        *outOff = off;
        *outDeref = deref;
        return true;
    }
    return false;
}

// 读实体虚表第 slot 项(只读, SEH 保护: 表项越过 vtable 末端时不至于段错误).
void* DmSafeVmt(void* ent, int slot) {
    void* fn = nullptr;
    __try {
        void** vt = *reinterpret_cast<void***>(ent);
        fn = vt[slot];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
    return fn;
}

// 按形状算 getter 的返回值(不调用).
void* DmSlotValue(void* ent, int off, bool deref) {
    char* p = reinterpret_cast<char*>(ent) + off;
    if (!deref) return p;
    if (!IsReadablePtr(p)) return nullptr;
    return *reinterpret_cast<void**>(p);
}

// datamap 类名(不可读/非打印时给空串).
const char* DmSafeName(void* dmPtr, char* buf, size_t cap) {
    buf[0] = 0;
    if (!dmPtr || !IsReadablePtr(dmPtr)) return buf;
    datamap_min_t* dm = reinterpret_cast<datamap_min_t*>(dmPtr);
    const char* nm = dm->dataClassName;
    if (!nm || !IsReadablePtr(nm)) return buf;
    size_t i = 0;
    for (; i + 1 < cap; ++i) {
        const char c = nm[i];
        if (c == 0) break;
        if (c < 0x20 || c > 0x7E) { buf[0] = 0; return buf; }
        buf[i] = c;
    }
    buf[i] = 0;
    return buf;
}

// datamap_t 形状: 字段数合理 + dataDesc 可读 + 类名是字母开头的可打印串.
bool DmShapeOk(void* dmPtr, int* outFields) {
    if (!dmPtr || !IsReadablePtr(dmPtr)) return false;
    datamap_min_t* dm = reinterpret_cast<datamap_min_t*>(dmPtr);
    const int n = dm->dataNumFields;
    if (n < 1 || n > 1024) return false;
    if (!IsReadablePtr(dm->dataDesc)) return false;
    char nm[32];
    DmSafeName(dmPtr, nm, sizeof(nm));
    if (nm[0] == 0) return false;
    const char c0 = nm[0];
    if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z'))) return false;
    if (outFields) *outFields = n;
    return true;
}

// datamap(含 baseMap / FIELD_EMBEDDED)里有没有这个字段名.
bool DmHasField(void* dmPtr, const char* name, int depth) {
    if (!dmPtr || depth > 8 || !IsReadablePtr(dmPtr)) return false;
    datamap_min_t* dm = reinterpret_cast<datamap_min_t*>(dmPtr);
    if (dm->dataNumFields <= 0 || dm->dataNumFields > 1024) return false;
    if (!IsReadablePtr(dm->dataDesc)) return false;
    for (int i = 0; i < dm->dataNumFields; ++i) {
        typedescription_min_t* f = &dm->dataDesc[i];
        if (!IsReadablePtr(f)) return false;
        if (f->fieldName && IsReadablePtr(f->fieldName) && strcmp(f->fieldName, name) == 0) {
            return true;
        }
        if (f->fieldType == kFieldEmbedded && f->td &&
            DmHasField(f->td, name, depth + 1)) {
            return true;
        }
    }
    return DmHasField(dm->baseMap, name, depth + 1);
}

// 在实体主虚表 0..63 里按形状找 datamap, 命中就装上 GetDataDescMapFn / GetPredDescMapFn.
// 判分: 含 m_bDucking/m_nDuckTimeMsecs 的表 = 预测表(pred), 含 m_vecViewOffset 的 = 数据表.
bool ResolveDatamapsByShape(void* ent) {
    struct Cand {
        int  slot;
        int  off;
        bool deref;
        int  fields;
        bool view;
        bool fov;
        bool duck;
    };
    Cand cand[12];
    int n = 0;
    for (int slot = 0; slot < 64 && n < 12; ++slot) {
        void* fn = DmSafeVmt(ent, slot);
        if (!fn) continue;
        int off = 0;
        bool deref = true;
        if (!DmDecodeGetter(fn, &off, &deref)) continue;
        void* dm = DmSlotValue(ent, off, deref);
        int fields = 0;
        if (!DmShapeOk(dm, &fields)) continue;
        cand[n].slot   = slot;
        cand[n].off    = off;
        cand[n].deref  = deref;
        cand[n].fields = fields;
        cand[n].view   = DmHasField(dm, "m_vecViewOffset", 0);
        cand[n].fov    = DmHasField(dm, "m_iFOV", 0) || DmHasField(dm, "m_flFOVRate", 0);
        cand[n].duck   = DmHasField(dm, "m_bDucking", 0) ||
                         DmHasField(dm, "m_nDuckTimeMsecs", 0) ||
                         DmHasField(dm, "m_flDucktime", 0);
        ++n;
    }
    if (n == 0) return false;
    int pred = -1;
    int data = -1;
    for (int i = 0; i < n; ++i) {
        if (cand[i].duck || cand[i].fov) { pred = i; break; }
    }
    for (int i = 0; i < n; ++i) {
        if (i != pred && cand[i].view) { data = i; break; }
    }
    // 严格判据: 预测表必须带蹲下/缩放字段, 数据表必须带 m_vecViewOffset.
    // 缺一个就当作没认出来(继续用老的盲取 15/17), 免得把子对象的 datamap 当成玩家的.
    if (pred < 0 || data < 0) {
        return false;
    }
    void* fData = DmSafeVmt(ent, cand[data].slot);
    void* fPred = DmSafeVmt(ent, cand[pred].slot);
    if (!IsExecutablePtr(fData) || !IsExecutablePtr(fPred)) return false;
    GetDataDescMapFn = reinterpret_cast<FnGetDataDescMap>(fData);
    GetPredDescMapFn = reinterpret_cast<FnGetDataDescMap>(fPred);
    return true;
}

// datamap 函数指针懒初始化(第九十六轮从 BuildMeta 抽出): 原本只有 BuildMeta 会去取,
// 而普通模式只挂个世界精灵时 BuildMeta 可能一整局都不跑 -> 指针恒为空, 眼睛高度采样静默
// 返回 false. 现在采样函数自己也会调一次, 谁先到都能拿到.
void EnsureDatamapFns() {
    // 盲取 15/17 先成功时也要继续试着升级成形状扫描的结果, 所以这里多一个 resolved 条件
    if (GetDataDescMapFn && GetPredDescMapFn && s_DmShapeResolved) return;
    if (!GetClientEntityFn || !g_EntityList) return;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetClientEntityFn))) return;
    int maxClients = 1;
    if (GetMaxClientsFn && g_EngineClient &&
        IsExecutablePtr(reinterpret_cast<const void*>(GetMaxClientsFn))) {
        maxClients = GetMaxClientsFn(g_EngineClient);
    }
    if (maxClients < 1) maxClients = 1;
    if (maxClients > 8) maxClients = 8;
    // 第百一十六轮: 扫描只读不调用, 但也不必每拍都扫 —— 500ms 节流,
    // 换图/实体晚就绪都能自己重试(没有硬上限, 免得一次早扫失败就永久放弃)
    static ULONGLONG s_DmShapeLast = 0;
    const ULONGLONG dmNow = GetTickCount64();
    if (s_DmShapeLast != 0 && dmNow - s_DmShapeLast < 500) return;
    if (s_DmShapeTries >= 40) return;   // ~20 秒还没认出来就不再扫, 走盲取
    s_DmShapeLast = dmNow;
    ++s_DmShapeTries;
    for (int i = 1; i <= maxClients; ++i) {
        void* ent = GetClientEntityFn(g_EntityList, i);
        if (!ent || !IsReadablePtr(ent)) continue;
        // 先按机器码形状找(零调用); 找不到才退回盲取 15/17
        if (ResolveDatamapsByShape(ent)) {
            s_DmShapeResolved = true;
            return;
        }
        void* f15 = VMT(ent, 15);
        void* f17 = VMT(ent, 17);
        if (!GetDataDescMapFn && IsExecutablePtr(f15)) {
            GetDataDescMapFn = reinterpret_cast<FnGetDataDescMap>(f15);
        }
        if (!GetPredDescMapFn && IsExecutablePtr(f17)) {
            GetPredDescMapFn = reinterpret_cast<FnGetDataDescMap>(f17);
        }
        if (GetDataDescMapFn && GetPredDescMapFn) return;
    }
}

void BuildMeta(char* out, size_t cap) {
    out[0] = 0;
    if (!g_EngineClient || !GetPlayerInfoFn || !GetMaxClientsFn) return;

    // 第百四十一轮(玩家 m01289/m01291): 启动期不再有任何诊断输出. verbose 保留成
    // 常量开关, 需要重建 Meta 链的现场时改成 true 再编一版; 平时看 p2ds_ui_status.
    const bool verbose = false;

    // 本地玩家索引(单人取自己; 多人遍历 1..maxClients 收集所有有效玩家)
    int maxClients = GetMaxClientsFn(g_EngineClient);
    if (maxClients < 1) maxClients = 1;
    if (maxClients > 8) maxClients = 8;   // 防护

    // 懒初始化 datamap 函数指针(第九十六轮抽成 EnsureDatamapFns, 精灵采样也会调).
    EnsureDatamapFns();

    char seg[256];
    size_t used = 0;
    for (int i = 1; i <= maxClients; ++i) {
        char pname[64];
        float pos[3];
        bool hasPos = false;
        float ang[2] = {0, 0};
        bool hasAng = false;
        if (!GetOnePlayer(i, pname, sizeof(pname), pos, &hasPos, ang, &hasAng,
                          verbose)) {
            continue;
        }
        if (used > 0 && used + 2 < cap) {
            out[used++] = ';';
            out[used++] = ' ';
        }
        // 坐标/角度保留两位小数(%.2f 自动四舍五入), 与系统提示词 §2 说明一致
        int n;
        if (hasPos && hasAng) {
            n = snprintf(seg, sizeof(seg),
                         "player=%s pos=(%.2f,%.2f,%.2f) ang=(%.2f,%.2f)",
                         pname, pos[0], pos[1], pos[2], ang[0], ang[1]);
        } else if (hasPos) {
            n = snprintf(seg, sizeof(seg), "player=%s pos=(%.2f,%.2f,%.2f)",
                         pname, pos[0], pos[1], pos[2]);
        } else if (hasAng) {
            n = snprintf(seg, sizeof(seg), "player=%s ang=(%.2f,%.2f)",
                         pname, ang[0], ang[1]);
        } else {
            n = snprintf(seg, sizeof(seg), "player=%s", pname);
        }
        if (n <= 0) continue;
        if (used + (size_t)n >= cap) break;
        memcpy(out + used, seg, (size_t)n + 1);
        used += (size_t)n;
    }
}

// 仅本地玩家的元数据段(2026-08-24+, autoplay 静止观察专用, 见 PlayerMeta.hpp 注释):
// 复用 GetOnePlayer 但只取本地玩家——合作模式下 BuildMeta 的远程玩家段随网络
// 同步变化, 队友移动会导致 PollAutoPlayWatch 的 1.5 秒静止计时被无限重置.
// 调用前校验 GetLocalPlayerFn 可执行(虚表索引漂移防护, 与 datamap 同款纪律).
void BuildLocalMeta(char* out, size_t cap) {
    out[0] = 0;
    if (!g_EngineClient || !GetPlayerInfoFn || !GetLocalPlayerFn) return;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetLocalPlayerFn))) return;
    int localIdx = GetLocalPlayerFn(g_EngineClient);
    if (localIdx < 1) return;   // 主菜单/无本地玩家
    char pname[64];
    float pos[3];
    bool hasPos = false;
    float ang[2] = {0, 0};
    bool hasAng = false;
    if (!GetOnePlayer(localIdx, pname, sizeof(pname), pos, &hasPos, ang, &hasAng,
                      false)) {
        return;
    }
    if (hasPos && hasAng) {
        snprintf(out, cap, "player=%s pos=(%.2f,%.2f,%.2f) ang=(%.2f,%.2f)",
                 pname, pos[0], pos[1], pos[2], ang[0], ang[1]);
    } else if (hasPos) {
        snprintf(out, cap, "player=%s pos=(%.2f,%.2f,%.2f)",
                 pname, pos[0], pos[1], pos[2]);
    } else if (hasAng) {
        snprintf(out, cap, "player=%s ang=(%.2f,%.2f)", pname, ang[0], ang[1]);
    } else {
        snprintf(out, cap, "player=%s", pname);
    }
}

// 仅本地玩家的坐标(2026-08-29+, autoplay 撞墙检测用, 见 PlayerMeta.hpp 注释):
// 复用 GetOnePlayer 只取本地玩家; GetLocalPlayerFn 调用前校验可执行(同款纪律).
bool GetLocalPos(float* x, float* y, float* z) {
    if (!g_EngineClient || !GetPlayerInfoFn || !GetLocalPlayerFn) return false;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetLocalPlayerFn))) return false;
    int localIdx = GetLocalPlayerFn(g_EngineClient);
    if (localIdx < 1) return false;   // 主菜单/无本地玩家
    char pname[64];
    float pos[3];
    bool hasPos = false;
    float ang[2] = {0, 0};
    bool hasAng = false;
    if (!GetOnePlayer(localIdx, pname, sizeof(pname), pos, &hasPos, ang, &hasAng,
                      false)) {
        return false;
    }
    if (!hasPos) return false;
    *x = pos[0];
    *y = pos[1];
    *z = pos[2];
    return true;
}

// 坐标快速路径是否就绪(第百零一轮): true = m_vecAbsOrigin 的实体偏移已缓存,
// 之后调 GetLocalPos / GetLocalView 只剩几个 float 的读, 每帧采样也可以.
// false = 每次调用还得把 datamap 递归一遍(2~4 ms), 调用方应把采样频率压回 30 Hz.
bool OriginFastPathReady() {
    return s_OrigOffOk;
}

// 仅本地玩家的视角角(第七十三轮, 世界精灵投影用): 与 GetLocalPos 同源,
// 只是多要 hasAng. 引擎 GetViewAngles 只对本地玩家有效(多人里远程玩家没有),
// 所以这里同样只查本地玩家.
bool GetLocalAng(float* pitch, float* yaw) {
    if (!g_EngineClient || !GetPlayerInfoFn || !GetLocalPlayerFn) return false;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetLocalPlayerFn))) return false;
    int localIdx = GetLocalPlayerFn(g_EngineClient);
    if (localIdx < 1) return false;
    char pname[64];
    float pos[3];
    bool hasPos = false;
    float ang[2] = {0, 0};
    bool hasAng = false;
    if (!GetOnePlayer(localIdx, pname, sizeof(pname), pos, &hasPos, ang, &hasAng,
                      false)) {
        return false;
    }
    if (!hasAng) return false;
    *pitch = ang[0];
    *yaw   = ang[1];
    return true;
}

// 一次遍历同时给位置和视角角(第八十二轮, 玩家 m08892 实测 990 -> 200 fps):
// GetLocalPos 与 GetLocalAng 的差别只在于返回哪一半, 却各自完整走一遍
// GetOnePlayer(内部是 datamap/RecvTable 递归, 单次约 2~4 ms). 世界精灵每帧要两样,
// 于是每帧两次重遍历 = 掉帧的真正来源(与 2026-08-29 撞墙检测那次 300->9 fps 同源).
// 这里一次拿全, 调用方(精灵)再按 30 Hz 缓存, 每帧开销趋零.
bool GetLocalView(float* pos, float* ang) {
    if (!g_EngineClient || !GetPlayerInfoFn || !GetLocalPlayerFn) return false;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetLocalPlayerFn))) return false;
    int localIdx = GetLocalPlayerFn(g_EngineClient);
    if (localIdx < 1) return false;
    char pname[64];
    float p[3];
    bool hasPos = false;
    float a[2] = {0, 0};
    bool hasAng = false;
    if (!GetOnePlayer(localIdx, pname, sizeof(pname), p, &hasPos, a, &hasAng,
                      false)) {
        return false;
    }
    if (!hasPos || !hasAng) return false;
    if (pos) {
        pos[0] = p[0];
        pos[1] = p[1];
        pos[2] = p[2];
    }
    if (ang) {
        ang[0] = a[0];
        ang[1] = a[1];
    }
    return true;
}

// 引擎的蹲起曲线 SimpleSpline(x) = x*x*(3-2x)(shareddefs.h:103 FractionDucked, 结果喂 SetDuckedEyeOffset).
float DuckSpline(float x) {
    if (x <= 0.0f) return 0.0f;
    if (x >= 1.0f) return 1.0f;
    return x * x * (3.0f - 2.0f * x);
}

// 读一个 FIELD_BOOLEAN / FIELD_CHARACTER 字节. 读不到就 false(调用方当这一拍没数据).
bool ReadBoolField(void* ent, size_t off, bool* out) {
    if (!ent || !out) return false;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(ent) + off;
    if (!IsReadablePtr(p)) return false;
    *out = (*p != 0);
    return true;
}

// 网络表兜底(第百零三轮): 眼睛高度的精确值拿不到时, 两个蹲下布尔也可能只在网络表里
// (客户端实体都有 recv 表). 名字完全一致, 类型按 DPT_Int(bool 就是 int).
bool FindBoolRecv(RecvTableMin* rt, size_t off, const char* name, size_t* out, int depth) {
    if (!rt || depth > 8) return false;
    if (!IsReadablePtr(rt)) return false;
    if (rt->m_nProps <= 0 || rt->m_nProps > 512) return false;
    if (!IsReadablePtr(rt->m_pProps)) return false;
    for (int i = 0; i < rt->m_nProps; ++i) {
        RecvPropMin* pr = &rt->m_pProps[i];
        if (!IsReadablePtr(pr)) break;
        if (!pr->m_pVarName || !IsReadablePtr(pr->m_pVarName)) continue;
        if (strcmp(pr->m_pVarName, name) == 0 && pr->m_RecvType == kDPT_Int) {
            *out = off + static_cast<size_t>(pr->m_Offset);
            return true;
        }
        if (pr->m_RecvType == kDPT_DataTable && pr->m_pDataTable) {
            if (FindBoolRecv(reinterpret_cast<RecvTableMin*>(pr->m_pDataTable),
                             off + static_cast<size_t>(pr->m_Offset),
                             name, out, depth + 1)) {
                return true;
            }
        }
    }
    return false;
}
// 第百零八轮: 网络表里找 kDPT_Int 字段的偏移 —— FindBoolRecv 干的就是这件事(它按 DPT_Int 匹配,
// 只是当初为布尔写的), 这里留个正名的别名, 免得读代码时以为 m_iFOV 是个 bool.
bool FindIntRecv(RecvTableMin* rt, size_t off, const char* name, size_t* out, int depth) {
    return FindBoolRecv(rt, off, name, out, depth);
}

// 蹲下过渡模型: 两个网络布尔决定方向, dt 推进曲线前的进度, 再过引擎那条 spline.
bool DuckModelEyeHeight(void* ent, float* outZ) {
    if (!s_DuckStateOk || !ent || !outZ) return false;
    bool ducked = false, ducking = false;
    if (!ReadBoolField(ent, s_DuckDuckedOff, &ducked)) return false;
    if (!ReadBoolField(ent, s_DuckDuckingOff, &ducking)) return false;
    const ULONGLONG now = GetTickCount64();
    float dt = (s_DuckTick0 != 0 && now > s_DuckTick0)
             ? static_cast<float>(now - s_DuckTick0) / 1000.0f : 0.0f;
    if (dt < 0.0f || dt > 0.1f) dt = 0.1f;    // 卡帧/切图封顶 100 ms, 免得一跳到底
    s_DuckTick0 = now;
    // 第百零六轮(玩家 m02453): 空中按蹲不算数. 引擎在 bInAir 时直接 FinishDuck(眼睛瞬间到 28),
    // 玩家要的是"没落地就蹲不下", 所以空中冻结进度, 落地后再接着走.
    if (s_OnGround == 0) {
        *outZ = 64.0f - 36.0f * DuckSpline(s_DuckPre);
        return true;
    }
    if (ducked && !ducking) {
        s_DuckPre = 1.0f;                                            // 已经蹲到底
    } else if (!ducked && !ducking) {
        s_DuckPre = 0.0f;                                            // 站直
    } else if (ducking && !ducked) {
        s_DuckPre += dt / 0.4f;                                      // 下蹲 400 ms
        if (s_DuckPre > 1.0f) s_DuckPre = 1.0f;
    } else {
        s_DuckPre -= dt / 0.2f;                                      // 起身 200 ms
        if (s_DuckPre < 0.0f) s_DuckPre = 0.0f;
    }
    *outZ = 64.0f - 36.0f * DuckSpline(s_DuckPre);
    return true;
}

// 本地玩家手上有没有东西(第百九十七轮, 玩家 m03591「能不能插件判断是否手持东西以信息发给AI」):
// 直接读游戏自己的 m_bIsHoldingSomething —— portal2_src: game\server\portal\portal_player.h:459
//   CNetworkVar( bool, m_bIsHoldingSomething );   // 服务端每帧 SetIsHoldingObject(IsHoldingEntity(NULL))
//   game\server\portal\portal_player.cpp:329  SendPropBool( SENDINFO( m_bIsHoldingSomething ) )
//   game\client\portal\c_portal_player.cpp:389 RecvPropBool( RECVINFO( m_bIsHoldingSomething ) )
// 也就是说客户端实体里就有一个字节, 是引擎同步过来的**真值**, 不用我们自己猜(准星射线/动作历史都不可靠).
// 为什么要给 AI: 观察上下文只有坐标和位移时, 它分不清"手上已经拿着方块"还是"方块在别处", 于是反复
//   <<A:+use>> 抓/放, 一轮好几秒, 还可能把方块扔进沟里. 有了这一行, 拿/放各一步就够.
// 偏移首次解析后缓存(类布局常量, 换图不变); 这个 build 里名字对不上就永远返回 false, 调用方当"不知道".
static bool   s_HoldOk   = false;
static size_t s_HoldOff  = 0;
bool IsHoldingSomething(bool* out) {
    if (!out) return false;
    if (!g_EngineClient || !g_EntityList || !GetLocalPlayerFn || !GetClientEntityFn) return false;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetLocalPlayerFn))) return false;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetClientEntityFn))) return false;
    const int localIdx = GetLocalPlayerFn(g_EngineClient);
    if (localIdx < 1) return false;                       // 主菜单/无本地玩家
    void* ent = GetClientEntityFn(g_EntityList, localIdx);
    if (!ent || !IsReadablePtr(ent)) return false;
    if (!s_HoldOk) {
        RecvTableMin* rt = GetRecvTableMin(ent);
        if (!rt) return false;                            // 实体还没就绪(关卡加载中), 下一拍再来
        size_t off = 0;
        if (!FindBoolRecv(rt, 0, "m_bIsHoldingSomething", &off, 0)) return false;
        s_HoldOff = off;
        s_HoldOk  = true;
        ConsoleMsg("P2DS: hand: m_bIsHoldingSomething at +%u (networked server state, 1 byte)\n",
                   static_cast<unsigned>(off));
    }
    return ReadBoolField(ent, s_HoldOff, out);
}

// 精灵的眼睛高度来源, 状态页/日志用: 0 未知 1 m_vecViewOffset 2 蹲下模型 3 FL_DUCKING 兜底.
int GetEyeHeightSource() { return s_EyeSource; }

// 本地玩家的眼睛离地高度: out[0..2] = m_vecViewOffset, 站立 (0,0,64), 蹲下 z 变小.
// 世界精灵的手工投影拿 out[2] 当相机高度 —— 写死 64 时蹲下整幅精灵不动就是这个.
// 解析顺序(第九十五轮): pred datamap -> datamap -> 网络表 -> FL_DUCKING + 常量兜底.
int GetLocalOnGround() {
    return s_OnGround;
}

bool GetLocalViewOffset(float* out) {
    if (!out) return false;
    if (!g_EngineClient || !GetLocalPlayerFn) return false;
    if (!g_EntityList || !GetClientEntityFn) return false;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetLocalPlayerFn))) return false;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetClientEntityFn))) return false;
    const int localIdx = GetLocalPlayerFn(g_EngineClient);
    if (localIdx < 1) return false;
    void* ent = GetClientEntityFn(g_EntityList, localIdx);
    if (!ent || !IsReadablePtr(ent)) return false;
    // 第九十六轮: 两个 datamap 函数指针可能还是空(见 EnsureDatamapFns 的注释) ——
    // 第九十五轮那句 "pred datamap / datamap / recv table all missed" 就是它们为空的情况,
    // 前两条根本没被调用. 这里先补一次.
    EnsureDatamapFns();
    const bool predOk = GetPredDescMapFn &&
                        IsExecutablePtr(reinterpret_cast<const void*>(GetPredDescMapFn));
    const bool descOk = GetDataDescMapFn &&
                        IsExecutablePtr(reinterpret_cast<const void*>(GetDataDescMapFn));
    if (!s_ViewOffTried) {
        size_t off = 0;
        const char* src = nullptr;
        if (predOk &&
            FindFieldOffset(reinterpret_cast<datamap_min_t*>(GetPredDescMapFn(ent)), 0,
                            "m_vecViewOffset", kFieldVector, kFieldPositionVector, &off, 0)) {
            src = "pred datamap";
        }
        if (!src && descOk &&
            FindFieldOffset(reinterpret_cast<datamap_min_t*>(GetDataDescMapFn(ent)), 0,
                            "m_vecViewOffset", kFieldVector, kFieldPositionVector, &off, 0)) {
            src = "datamap";
        }
        if (!src) {
            // 网络表拿不到 = 实体还没就绪(关卡加载中), 不算解析过, 下一拍再来.
            RecvTableMin* rt = GetRecvTableMin(ent);
            if (!rt) return false;
            if (FindViewOffsetProps(rt, 0, &off, 0)) src = "recv table";
        }
        s_ViewOffTried = true;
        if (src) {
            s_ViewOffOff = off;
            s_ViewOffOk  = true;
        }
        if (!s_ViewOffOk) {
            // 第百零三轮: 精确值拿不到时, 退到引擎自己的蹲下状态(两个网络布尔), 由它们推曲线.
            // 先 pred datamap, 再网络表 —— 两条任一命中都够.
            datamap_min_t* pdm = predOk
                ? reinterpret_cast<datamap_min_t*>(GetPredDescMapFn(ent)) : nullptr;
            size_t doff = 0, uoff = 0;
            // 第百零五轮: 实测 m_bDucked 找到了、m_bDucking 没找到 —— 同一张表里两个相邻的蹲下布尔
            // 不可能只差类型以外的写法, 所以按 BOOLEAN / CHARACTER / INTEGER 三种都试一遍(读的是首字节,
            // 引擎把 bool 存成 int 时同样有效).
            static const int kDuckTypes[3] = { kFieldBoolean, kFieldCharacter, kFieldInteger };
            bool okDucked = false, okDucking = false;
            for (int t = 0; t < 3 && !(okDucked && okDucking); ++t) {
                if (!okDucked) {
                    okDucked = FindFieldOffset(pdm, 0, "m_bDucked", kDuckTypes[t], -1, &doff, 0);
                }
                if (!okDucking) {
                    okDucking = FindFieldOffset(pdm, 0, "m_bDucking", kDuckTypes[t], -1, &uoff, 0);
                }
            }
            // 第百零六轮(玩家: 游戏万年不更新, 怎么最好怎么来): 精确名字靠不住 ——
            // 上一版 m_bDucked 命中、m_bDucking 没命中, 同一张表里两个相邻布尔不可能只差类型.
            // 所以把 pred datamap 里名字含 "duck" 的字段全收出来, 按子串绑定, 顺便打真实名字.
            if (!okDucked || !okDucking) {
                MiniField df[8];
                int ndf = 0;
                CollectFieldsNamed(pdm, "duck", 0, df, 8, &ndf);
                for (int i = 0; i < ndf; ++i) {
                    if (!okDucked && ContainsNoCase(df[i].name, "bDucked")) {
                        doff = static_cast<size_t>(df[i].off);
                        okDucked = true;
                    }
                    if (!okDucking && ContainsNoCase(df[i].name, "bDucking")) {
                        uoff = static_cast<size_t>(df[i].off);
                        okDucking = true;
                    }
                }
            }
            if (okDucked && okDucking) {
                s_DuckDuckedOff  = doff;
                s_DuckDuckingOff = uoff;
                s_DuckStateOk    = true;
            } else if (RecvTableMin* rt = GetRecvTableMin(ent)) {
                size_t doff2 = 0, uoff2 = 0;
                if (FindBoolRecv(rt, 0, "m_bDucked", &doff2, 0) &&
                    FindBoolRecv(rt, 0, "m_bDucking", &uoff2, 0)) {
                    s_DuckDuckedOff  = doff2;
                    s_DuckDuckingOff = uoff2;
                    s_DuckStateOk    = true;
                }
            }
        }
        if (!s_DuckFlagOk) {
            // 兜底 + 闸门: m_fFlags 里的 FL_DUCKING(眼睛阶跃) 与 FL_ONGROUND(空中不许蹲),
            // 与 m_vecAbsOrigin 同一张 datamap. 第百零六轮起即使蹲下状态已找到也要解析它:
            // 蹲下模型/曲线都要靠 FL_ONGROUND 判断"脚有没有碰到地".
            size_t foff = 0;
            const bool flagFound =
                (predOk && FindFieldOffset(reinterpret_cast<datamap_min_t*>(GetPredDescMapFn(ent)), 0,
                                           "m_fFlags", kFieldInteger, -1, &foff, 0)) ||
                (descOk && FindFieldOffset(reinterpret_cast<datamap_min_t*>(GetDataDescMapFn(ent)), 0,
                                           "m_fFlags", kFieldInteger, -1, &foff, 0));
            if (flagFound) {
                s_DuckFlagOff = foff;
                s_DuckFlagOk  = true;
            } else {
                ConsoleMsg("P2DS: view offset: m_fFlags not found either; eye height stays 64 "
                           "(crouch will not be followed). Fields mentioning view/flag:\n");
                int budget = 12;
                if (predOk) {
                    DumpFieldsNamed(reinterpret_cast<datamap_min_t*>(GetPredDescMapFn(ent)),
                                    "view", 0, &budget);
                }
                budget = 8;
                if (predOk) {
                    DumpFieldsNamed(reinterpret_cast<datamap_min_t*>(GetPredDescMapFn(ent)),
                                    "flag", 0, &budget);
                } else if (descOk) {
                    DumpFieldsNamed(reinterpret_cast<datamap_min_t*>(GetDataDescMapFn(ent)),
                                    "flag", 0, &budget);
                }
            }
        }
    }
    // 第百零六轮: 每拍先把 FL_ONGROUND 取出来(一次可读性检查 + 一次读 int), 三档取值都靠它.
    if (s_DuckFlagOk) {
        const int* fp = reinterpret_cast<const int*>(
            reinterpret_cast<char*>(ent) + s_DuckFlagOff);
        if (IsReadablePtr(fp)) s_OnGround = ((*fp & 0x1) != 0) ? 1 : 0;
    }
    if (s_ViewOffOk) {
        const float* v = reinterpret_cast<const float*>(
            reinterpret_cast<char*>(ent) + s_ViewOffOff);
        if (!IsReadablePtr(v)) return false;
        const float z = v[2];
        if (!(z == z) || z < -10.0f || z > 200.0f) return false;   // 垃圾值/布局不符就不信
        out[0] = v[0];
        out[1] = v[1];
        out[2] = z;
        s_EyeSource = 1;
        return true;
    }
    if (s_DuckStateOk) {
        float z = 0.0f;
        if (DuckModelEyeHeight(ent, &z)) {
            s_EyeSource = 2;
            out[0] = 0.0f;
            out[1] = 0.0f;
            out[2] = z;
            return true;
        }
    }
    if (s_DuckFlagOk) {
        const int* fp = reinterpret_cast<const int*>(
            reinterpret_cast<char*>(ent) + s_DuckFlagOff);
        if (!IsReadablePtr(fp)) return false;
        const bool duck = ((*fp & 0x2) != 0);          // FL_DUCKING(1<<1)
        s_OnGround = ((*fp & 0x1) != 0) ? 1 : 0;       // FL_ONGROUND: 空中蹲不下, 精灵那边要冻结蹲下进度
        out[0] = 0.0f;
        out[1] = 0.0f;
        out[2] = duck ? 28.0f : 64.0f;
        s_EyeSource = 3;
        return true;
    }
    return false;
}

// ---- 缩放状态(第百零八轮) ----
// 玩家 m02787: 这游戏的 +zoom 是"按一下切换"(+zoom 一按进入缩放, 再按一次退出, -zoom 无效),
// +zoom_in / +zoom_out 才是"任意状态强制进入/退出" —— 插件去猜按键按没按住必然错.
// 真值在网络字段 m_iFOV 上(c_baseplayer.cpp:281 RecvPropInt(RECVINFO(m_iFOV))):
// 0 = 没缩放, 45 = 缩放中. 引擎显示的 fov 见 C_BasePlayer::GetFOV()(:2471)
// fFOV = (m_iFOV == 0) ? 默认值 : m_iFOV, 并在 m_Local.m_flFOVRate 秒内从 m_iFOVStart
// 用 SimpleSpline 过渡过去(:2499). 下面把这三样都交出去, 过渡由精灵那边按 dt 复现.
static bool   s_FovTried = false;
static bool   s_FovOk    = false;
static size_t s_FovOff   = 0;
static size_t s_FovStartOff = 0;
static bool   s_FovRateOk = false;
static size_t s_FovRateOff = 0;

bool GetLocalFovState(int* outIFov, int* outIFovStart, float* outRate) {
    if (outRate) *outRate = 0.0f;
    if (!outIFov) return false;
    if (!g_EngineClient || !GetLocalPlayerFn) return false;
    if (!g_EntityList || !GetClientEntityFn) return false;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetLocalPlayerFn))) return false;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetClientEntityFn))) return false;
    const int localIdx = GetLocalPlayerFn(g_EngineClient);
    if (localIdx < 1) return false;
    void* ent = GetClientEntityFn(g_EntityList, localIdx);
    if (!ent || !IsReadablePtr(ent)) return false;
    EnsureDatamapFns();
    const bool predOk = GetPredDescMapFn &&
                        IsExecutablePtr(reinterpret_cast<const void*>(GetPredDescMapFn));
    const bool descOk = GetDataDescMapFn &&
                        IsExecutablePtr(reinterpret_cast<const void*>(GetDataDescMapFn));
    if (!s_FovTried) {
        size_t off  = 0;
        size_t soff = 0;
        const char* src = nullptr;
        // 第百一十一轮: 先走 datamap. 这个 build 的玩家**网络表**一直什么都查不到
        // (m_vecViewOffset / m_iFOV 都是), 而 m_iFOV / m_iFOVStart 在 c_baseplayer.cpp:365/368
        // 是 DEFINE_PRED_FIELD(FIELD_INTEGER), 与实机验证可读的 m_fFlags 同一张表.
        if (predOk && FindFieldOffset(reinterpret_cast<datamap_min_t*>(GetPredDescMapFn(ent)), 0,
                                      "m_iFOV", kFieldInteger, -1, &off, 0)) {
            src = "pred datamap";
            FindFieldOffset(reinterpret_cast<datamap_min_t*>(GetPredDescMapFn(ent)), 0,
                            "m_iFOVStart", kFieldInteger, -1, &soff, 0);
        } else if (descOk &&
                   FindFieldOffset(reinterpret_cast<datamap_min_t*>(GetDataDescMapFn(ent)), 0,
                                   "m_iFOV", kFieldInteger, -1, &off, 0)) {
            src = "datamap";
            FindFieldOffset(reinterpret_cast<datamap_min_t*>(GetDataDescMapFn(ent)), 0,
                            "m_iFOVStart", kFieldInteger, -1, &soff, 0);
        } else {
            RecvTableMin* rt = GetRecvTableMin(ent);   // 空 = 实体还没就绪, 不算解析过
            if (!rt) return false;
            if (FindIntRecv(rt, 0, "m_iFOV", &off, 0)) {
                src = "recv table";
                FindIntRecv(rt, 0, "m_iFOVStart", &soff, 0);
            }
        }
        s_FovTried = true;
        if (src) {
            s_FovOff      = off;
            s_FovStartOff = soff;
            s_FovOk       = true;
        }
        // 过渡时长: FIELD_FLOAT m_flFOVRate(在 m_Local 里). 拿不到就留给调用方默认 0.2 s.
        if (predOk) {
            size_t roff = 0;
            if (FindFieldOffset(reinterpret_cast<datamap_min_t*>(GetPredDescMapFn(ent)), 0,
                                "m_flFOVRate", kFieldFloat, -1, &roff, 0)) {
                s_FovRateOff = roff;
                s_FovRateOk  = true;
            }
        }
        if (!s_FovRateOk && descOk) {
            size_t roff = 0;
            if (FindFieldOffset(reinterpret_cast<datamap_min_t*>(GetDataDescMapFn(ent)), 0,
                                "m_flFOVRate", kFieldFloat, -1, &roff, 0)) {
                s_FovRateOff = roff;
                s_FovRateOk  = true;
            }
        }
    }
    if (!s_FovOk) return false;
    const int* fp = reinterpret_cast<const int*>(
        reinterpret_cast<char*>(ent) + s_FovOff);
    if (!IsReadablePtr(fp)) return false;
    const int fov = *fp;
    if (fov < 0 || fov > 179) return false;          // 布局不符/垃圾值就不信
    *outIFov = fov;
    if (outIFovStart) {
        int start = fov;
        if (s_FovStartOff != 0) {
            const int* sp = reinterpret_cast<const int*>(
                reinterpret_cast<char*>(ent) + s_FovStartOff);
            if (IsReadablePtr(sp)) {
                const int sv = *sp;
                if (sv >= 0 && sv <= 179) start = sv;
            }
        }
        *outIFovStart = start;
    }
    if (outRate && s_FovRateOk) {
        const float* rp = reinterpret_cast<const float*>(
            reinterpret_cast<char*>(ent) + s_FovRateOff);
        if (IsReadablePtr(rp)) {
            float r = *rp;
            if (!(r == r) || r < 0.0f || r > 5.0f) r = 0.0f;
            *outRate = r;
        }
    }
    return true;
}

// ---- datamap 字段普查(第百一十一轮) ----
// DumpFieldsNamed 打的是 fieldOffset(相对嵌入表的偏移), 遇到 m_Local 这种嵌套表会误导;
// 这里一路累加 base, 打出来的是**实体上的绝对偏移**, 可以照着直接读.
void DumpFieldsAbs(datamap_min_t* dm, size_t base, const char* needle, int depth, int* budget) {
    if (!dm || depth > 8 || !budget || *budget <= 0) return;
    if (!IsReadablePtr(dm)) return;
    if (dm->dataNumFields <= 0 || dm->dataNumFields > 512) return;
    if (!IsReadablePtr(dm->dataDesc)) return;
    for (int i = 0; i < dm->dataNumFields && *budget > 0; ++i) {
        typedescription_min_t* fd = &dm->dataDesc[i];
        if (!IsReadablePtr(fd)) break;
        if (!fd->fieldName || !IsReadablePtr(fd->fieldName)) continue;
        if (ContainsNoCase(fd->fieldName, needle)) {
            ConsoleMsg("P2DS: fields: type=%2d off=%4u name=%s\n", fd->fieldType,
                       static_cast<unsigned>(base + static_cast<size_t>(fd->fieldOffset)),
                       fd->fieldName);
            --*budget;
        }
        if (fd->fieldType == kFieldEmbedded && fd->td) {
            DumpFieldsAbs(reinterpret_cast<datamap_min_t*>(fd->td),
                          base + static_cast<size_t>(fd->fieldOffset), needle, depth + 1, budget);
        }
    }
    DumpFieldsAbs(dm->baseMap, base, needle, depth + 1, budget);
}

bool DumpPlayerFields(const char* needle) {
    if (!needle || !*needle) return false;
    if (!g_EngineClient || !GetLocalPlayerFn || !g_EntityList || !GetClientEntityFn) return false;
    const int localIdx = GetLocalPlayerFn(g_EngineClient);
    if (localIdx < 1) return false;
    void* ent = GetClientEntityFn(g_EntityList, localIdx);
    if (!ent || !IsReadablePtr(ent)) return false;
    EnsureDatamapFns();
    int budget = 24;
    ConsoleMsg("P2DS: fields: \"%s\" -- absolute entity offsets\n", needle);
    if (GetPredDescMapFn && IsExecutablePtr(reinterpret_cast<const void*>(GetPredDescMapFn))) {
        DumpFieldsAbs(reinterpret_cast<datamap_min_t*>(GetPredDescMapFn(ent)), 0, needle, 0, &budget);
    }
    if (budget > 0 && GetDataDescMapFn &&
        IsExecutablePtr(reinterpret_cast<const void*>(GetDataDescMapFn))) {
        DumpFieldsAbs(reinterpret_cast<datamap_min_t*>(GetDataDescMapFn(ent)), 0, needle, 0, &budget);
    }
    if (budget <= 0) ConsoleMsg("P2DS: fields: (%d line budget hit, some matches were not listed)\n", 24);
    return true;
}

// ---- 客户端实体表扫描(2026-11-16, 诊断精灵真实体) ----
// 目的: ent_create 之后没有引擎输出, 无法判断"实体没建出来"还是"建出来了但不显示".
// 这里直接枚举 IClientEntityList, 把类名打出来 —— 类名出现 = 实体确实存在(服务端+客户端两侧都要有).
// 索引上限用固定 2047(MAX_EDICTS 量级); GetClientEntity 对无效索引返回空, 不会越界.
// 前向: 本文件里这三个定义在 ScanEntityClasses 之后, 但过滤要按 map classname 匹配.
RecvTableMin* EntityRecvTable(void* ent);
bool EntContainsNoCase(const char* hay, const char* needle);
bool EntReadSignifier(void* ent, RecvTableMin* rt, char* out, size_t cap);

int ScanEntityClasses(const char* needle, char* out, size_t cap) {
    if (out && cap) out[0] = 0;
    if (!g_EntityList || !GetClientEntityFn) return -1;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetClientEntityFn))) return -1;
    char names[64][48];
    int  counts[64];
    int  n = 0;
    const bool wantAll = (needle == nullptr || needle[0] == '\0');
    for (int i = 0; i < 2047; ++i) {
        void* ent = GetClientEntityFn(g_EntityList, i);
        if (!ent || !IsReadablePtr(ent)) continue;
        char cname[48];
        cname[0] = '\0';
        __try {
            void*** vtbl = reinterpret_cast<void***>(ent);
            void** vnet = vtbl[2];
            if (vnet && vnet[2] && IsExecutablePtr(reinterpret_cast<const void*>(vnet[2]))) {
                auto getClientClass = reinterpret_cast<void*(__thiscall*)(void*)>(vnet[2]);
                void* cc = getClientClass(ent);
                if (cc && IsReadablePtr(cc)) {
                    ClientClassMin* ccm = reinterpret_cast<ClientClassMin*>(cc);
                    if (ccm->m_pNetworkName && IsReadablePtr(ccm->m_pNetworkName)) {
                        snprintf(cname, sizeof(cname), "%s", ccm->m_pNetworkName);
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            cname[0] = '\0';
        }
        if (!cname[0]) continue;
        if (!wantAll && !EntContainsNoCase(cname, needle)) {
            // 网络类名没命中时再按 map classname(m_iSignifierName) 试一次, 大小写不敏感.
            char sig[96];
            if (!EntReadSignifier(ent, EntityRecvTable(ent), sig, sizeof(sig)) || !EntContainsNoCase(sig, needle)) continue;
        }
        int found = -1;
        for (int k = 0; k < n; ++k) {
            if (strcmp(names[k], cname) == 0) { found = k; break; }
        }
        if (found < 0) {
            if (n >= 64) continue;
            snprintf(names[n], sizeof(names[n]), "%s", cname);
            counts[n] = 1;
            ++n;
        } else {
            ++counts[found];
        }
    }
    size_t used = 0;
    for (int k = 0; k < n; ++k) {
        const size_t room = (cap > used) ? (cap - used) : 0;
        if (room == 0) break;
        const int w = snprintf(out + used, room, "%s%s x%d", (used > 0) ? ", " : "", names[k], counts[k]);
        if (w <= 0 || static_cast<size_t>(w) >= room) break;
        used += static_cast<size_t>(w);
    }
    return n;
}


// ============================================================================
// 第百七十八轮(玩家 m04421): 实体数据导出(p2ds_ent)
//
// 玩家要的是"坐标 / 角度 / Solid / CollisionGroup 这类平时看不见的数据".
// 全部从客户端读: IClientEntityList 拿实体 -> 实体的 GetClientClass() 拿网络表(RecvTable)
// -> 按字段名递归找绝对偏移, 和 m_vecOrigin / m_iFOV 那几条路同一套机制(只读, 不 hook).
// 每次读都过 IsReadablePtr + SEH: 这个 build 里没有的字段打印 n/a, 不会带走游戏.
// ============================================================================

bool EntAsciiPtr(const char* p);   // 前向: 名字像不像真字符串(定义在 raw 探针那段)
bool EntPropProxyOnly(const RecvPropMin* pr);   // 前向: 定义在 all 遍历那段, 本类字段处先用到

// 网络表里找任意类型的字段(FindBoolRecv 只认 DPT_Int, 这里要连 Vector/String 一起找).
bool EntFindProp(RecvTableMin* rt, size_t base, const char* name, size_t* off, int* type, int depth, int* strSize = nullptr) {
    if (!rt || !name || depth > 8) return false;
    if (!IsReadablePtr(rt)) return false;
    if (rt->m_nProps <= 0 || rt->m_nProps > 512) return false;
    if (!IsReadablePtr(rt->m_pProps)) return false;
    for (int i = 0; i < rt->m_nProps; ++i) {
        RecvPropMin* pr = &rt->m_pProps[i];
        if (!IsReadablePtr(pr)) break;
        // 第百七十九轮(玩家 m04520 实测: DT_PropFloorButton 只有 2 个字段, 其余全 n/a):
        // 基类子表在这张表里是**无名**的 DPT_DataTable(名字为空, 偏移 0) —— 必须先递归再判名字.
        // 以前先判名字, 名字为空就 continue, 整条继承链(DT_BaseEntity / DT_BaseAnimating ...)被整段跳过.
        if (pr->m_RecvType == kDPT_DataTable && pr->m_pDataTable) {
            if (EntFindProp(reinterpret_cast<RecvTableMin*>(pr->m_pDataTable),
                            base + static_cast<size_t>(pr->m_Offset), name, off, type, depth + 1, strSize)) {
                return true;
            }
        }
        if (!pr->m_pVarName || !IsReadablePtr(pr->m_pVarName)) continue;
        if (strcmp(pr->m_pVarName, name) == 0) {
            if (off)  *off  = base + static_cast<size_t>(pr->m_Offset);
            if (type) *type = pr->m_RecvType;
            if (strSize) *strSize = pr->m_StringBufferSize;
            return true;
        }
    }
    return false;
}

const char* EntTypeName(int t) {
    switch (t) {
        case kDPT_Int:       return "int";
        case kDPT_Float:     return "float";
        case kDPT_Vector:    return "vec3";
        case kDPT_VectorXY:  return "vec2";
        case kDPT_String:    return "string";
        case kDPT_Array:     return "array";
        case kDPT_DataTable: return "table";
        case kDPT_Quaternion:return "quat";
        case kDPT_Int64:     return "int64";
        default:             return "?";
    }
}

// 打印一个字段的值. 标签里只放短名, 调用方负责缩进.
void EntPrintValue(void* ent, size_t off, int type, const char* label, int strSize) {
    if (!ent || !label) return;
    const unsigned char* base = reinterpret_cast<const unsigned char*>(ent) + off;
    if (!IsReadablePtr(base)) { ConsoleMsg("P2DS: ent:   %-16s <unreadable>\n", label); return; }
    if (type == kDPT_Int) {
        int v = 0;
        __try { v = *reinterpret_cast<const int*>(base); }
        __except (EXCEPTION_EXECUTE_HANDLER) { ConsoleMsg("P2DS: ent:   %-16s <fault>\n", label); return; }
        // 第百八十二轮: 小于 4 字节的网络整数(枚举/标志位)只写了低位字节, 上面几个字节是邻居数据 ——
        // 所以高字节有货时把低字节单独列出来, 例如 m_nSolidType 的低字节才是真值.
        const unsigned uv = static_cast<unsigned>(v);
        if (v > 0 && uv > 0xFFFFu) {
            const unsigned char* pb = reinterpret_cast<const unsigned char*>(base);
            ConsoleMsg("P2DS: ent:   %-16s %d  (0x%08X)  bytes %02X %02X %02X %02X\n",
                       label, v, uv, pb[0], pb[1], pb[2], pb[3]);
        } else {
            ConsoleMsg("P2DS: ent:   %-16s %d  (0x%08X)\n", label, v, uv);
        }
    } else if (type == kDPT_Float) {
        float f = 0.0f;
        __try { f = *reinterpret_cast<const float*>(base); }
        __except (EXCEPTION_EXECUTE_HANDLER) { ConsoleMsg("P2DS: ent:   %-16s <fault>\n", label); return; }
        ConsoleMsg("P2DS: ent:   %-16s %.4f\n", label, f);
    } else if (type == kDPT_Vector || type == kDPT_VectorXY) {
        float v[3] = {0.0f, 0.0f, 0.0f};   // Vector 要 3 个, VectorXY 只用前 2 个
        __try {
            v[0] = *reinterpret_cast<const float*>(base);
            v[1] = *reinterpret_cast<const float*>(base + 4);
            if (type == kDPT_Vector) v[2] = *reinterpret_cast<const float*>(base + 8);
        } __except (EXCEPTION_EXECUTE_HANDLER) { ConsoleMsg("P2DS: ent:   %-16s <fault>\n", label); return; }
        if (type == kDPT_Vector) ConsoleMsg("P2DS: ent:   %-16s (%.2f, %.2f, %.2f)\n", label, v[0], v[1], v[2]);
        else                     ConsoleMsg("P2DS: ent:   %-16s (%.2f, %.2f)\n", label, v[0], v[1]);
    } else if (type == kDPT_String) {
        if (strSize > 0) {
            // SendPropString: 字符串直接写进实体里的固定缓冲区(m_StringBufferSize > 0), 那个位置不是指针 ——
            // 按指针读会把头 4 个字符当地址(第百八十二轮: m_iSignifierName 就是这么喷出乱码的).
            ConsoleMsg("P2DS: ent:   %-16s \"%.60s\" (buffer %d)\n", label,
                       reinterpret_cast<const char*>(base), strSize);
            return;
        }
        const char* str = nullptr;
        __try { str = *reinterpret_cast<const char* const*>(base); }
        __except (EXCEPTION_EXECUTE_HANDLER) { ConsoleMsg("P2DS: ent:   %-16s <fault>\n", label); return; }
        if (str && EntAsciiPtr(str)) ConsoleMsg("P2DS: ent:   %-16s \"%.60s\"\n", label, str);
        else if (str)               ConsoleMsg("P2DS: ent:   %-16s <not a string - points at 0x%08X>\n", label, reinterpret_cast<unsigned>(str));
        else                        ConsoleMsg("P2DS: ent:   %-16s <null>\n", label);
    } else {
        ConsoleMsg("P2DS: ent:   %-16s <%s> @+%u\n", label, EntTypeName(type), static_cast<unsigned>(off));
    }
}

// 第百八十二轮(玩家 m04835): 客户端只有网络类名(CPropWeightedCube), 地图里用的是 classname
// (prop_weighted_cube). 两者的桥是 m_iSignifierName —— 服务端生成实体时 baseentity.cpp:969
// `m_iSignifierName = m_iClassname;` 直接赋的, 所以大多数实体上它就是 classname.
bool EntReadSignifier(void* ent, RecvTableMin* rt, char* out, size_t cap) {
    if (!ent || !rt || !out || cap < 4) return false;
    out[0] = '\0';
    size_t off = 0;
    int    type = 0, sz = 0;
    if (!EntFindProp(rt, 0, "m_iSignifierName", &off, &type, 0, &sz)) return false;
    const unsigned char* base = reinterpret_cast<const unsigned char*>(ent) + off;
    if (!IsReadablePtr(base)) return false;
    if (sz > 0) {
        __try { snprintf(out, cap, "%s", reinterpret_cast<const char*>(base)); }
        __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = '\0'; }
    } else if (type == kDPT_String) {
        const char* str = nullptr;
        __try { str = *reinterpret_cast<const char* const*>(base); }
        __except (EXCEPTION_EXECUTE_HANDLER) { str = nullptr; }
        if (str && EntAsciiPtr(str)) snprintf(out, cap, "%s", str);
    }
    return out[0] != '\0';
}
// ============================================================================
// 第百八十三轮(玩家 m04916): 修补 info_overlay_accessor 删除崩溃.
// 机制: 客户端 OnDataChanged(DATA_UPDATE_CREATED) 把 GetClientRenderable() 这个裸指针交给引擎
// (engine/overlay.cpp:99 m_pBindProxy), 实体被删时没人清 ⇒ 渲染盖层时
// CResultProxy::BindArgToEntity 对已释放内存做两次虚调用(game/client/functionproxy.cpp:192-196).
// 修补: 删之前把该盖层的绑定清成 NULL —— IVEngineClient::SetOverlayBindProxy(id, NULL)
// (public/cdll_int.h:548). 该槽位在本 build 未实测: 参考树里是第 116 个纯虚, 扣掉
// `#if !defined(NO_VOICE)` 与 `#if defined(REPLAY_ENABLED)` 两个条件块后落在 110 附近,
// 所以先用只读探针把槽位看清, 再显式给槽位调用.
// ============================================================================

int EntReadOverlayId(void* ent, RecvTableMin* rt) {
    if (!ent || !rt) return -1;
    size_t off = 0;
    int    type = -1;
    if (!EntFindProp(rt, 0, "m_iOverlayID", &off, &type, 0)) return -1;
    if (type != kDPT_Int) return -1;
    const unsigned char* base = reinterpret_cast<const unsigned char*>(ent) + off;
    if (!IsReadablePtr(base)) return -1;
    int v = -1;
    __try { v = *reinterpret_cast<const int*>(base); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    return v;
}

bool EntOverlayProbe(const char* spec) {
    const int idx = ResolveEntityIndex(spec);
    if (idx < 0) { ConsoleMsg("P2DS: ent: overlay: no entity\n"); return false; }
    void* ent = GetEntityByIndex(idx);
    RecvTableMin* rt = ent ? EntityRecvTable(ent) : nullptr;
    char cname[48];
    cname[0] = '\0';
    GetEntityClassName(ent, cname, sizeof(cname));
    char sig[96];
    const bool haveSig = EntReadSignifier(ent, rt, sig, sizeof(sig));
    const int overlayId = EntReadOverlayId(ent, rt);
    ConsoleMsg("P2DS: ent: overlay: [%d] %s  signifier \"%s\"  m_iOverlayID=%d\n",
               idx, cname[0] ? cname : "?", haveSig ? sig : "?", overlayId);
    if (overlayId < 0) {
        ConsoleMsg("P2DS: ent: overlay: no m_iOverlayID on this entity - not an overlay accessor, nothing to clear\n");
        return false;
    }
    if (!g_EngineClient) { ConsoleMsg("P2DS: ent: overlay: engine client not hooked\n"); return false; }
    void** vtbl = *reinterpret_cast<void***>(g_EngineClient);
    if (!vtbl) { ConsoleMsg("P2DS: ent: overlay: no engine vtable\n"); return false; }
    ConsoleMsg("P2DS: ent: overlay: IVEngineClient vtable at %p - candidates around 110 (predicted 110):\n",
               reinterpret_cast<void*>(vtbl));
    for (int slot = 106; slot <= 114; ++slot) {
        const uintptr_t fn = reinterpret_cast<uintptr_t>(vtbl[slot]);
        unsigned char b[16];
        bool ok = false;
        if (IsExecutablePtr(reinterpret_cast<const void*>(fn))) {
            __try {
                for (int i = 0; i < 16; ++i) b[i] = reinterpret_cast<const unsigned char*>(fn)[i];
                ok = true;
            } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
        }
        if (!ok) { ConsoleMsg("P2DS: ent: overlay:   slot %d -> 0x%08X <not code>\n", slot, static_cast<unsigned>(fn)); continue; }
        bool tail = false, jabs = false;
        for (int i = 0; i + 1 < 16; ++i) {
            if (b[i] == 0xE9) tail = true;
            if (b[i] == 0xFF && b[i + 1] == 0x25) jabs = true;
        }
        ConsoleMsg("P2DS: ent: overlay:   slot %d -> 0x%08X %02X %02X %02X %02X %02X %02X %02X %02X  %s%s\n",
                   slot, static_cast<unsigned>(fn), b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
                   tail ? "tailjmp " : "", jabs ? "jmpabs" : "");
    }
    ConsoleMsg("P2DS: ent: overlay: to clear: p2ds_ent overlay clear <spec> <slot>  (do it BEFORE ent_remove)\n");
    return true;
}

bool EntOverlayClear(const char* spec, const char* slotText) {
    const int idx = ResolveEntityIndex(spec);
    if (idx < 0) { ConsoleMsg("P2DS: ent: overlay: no entity\n"); return false; }
    void* ent = GetEntityByIndex(idx);
    RecvTableMin* rt = ent ? EntityRecvTable(ent) : nullptr;
    const int overlayId = EntReadOverlayId(ent, rt);
    if (overlayId < 0) { ConsoleMsg("P2DS: ent: overlay: [%d] has no m_iOverlayID - not an overlay accessor\n", idx); return false; }
    const int slot = (slotText && slotText[0]) ? atoi(slotText) : -1;
    if (slot < 0 || slot > 400) {
        ConsoleMsg("P2DS: ent: overlay: give the slot explicitly (run `p2ds_ent overlay %s` first); refusing to guess\n", spec ? spec : "");
        return false;
    }
    if (!g_EngineClient) { ConsoleMsg("P2DS: ent: overlay: engine client not hooked\n"); return false; }
    void** vtbl = *reinterpret_cast<void***>(g_EngineClient);
    if (!vtbl) { ConsoleMsg("P2DS: ent: overlay: no engine vtable\n"); return false; }
    const uintptr_t fn = reinterpret_cast<uintptr_t>(vtbl[slot]);
    if (!IsExecutablePtr(reinterpret_cast<const void*>(fn))) {
        ConsoleMsg("P2DS: ent: overlay: slot %d is not code (0x%08X) - nothing called\n", slot, static_cast<unsigned>(fn));
        return false;
    }
    ConsoleMsg("P2DS: ent: overlay: calling slot %d (0x%08X) with (id=%d, NULL) - if the log stops on this line, that slot is wrong\n",
               slot, static_cast<unsigned>(fn), overlayId);
    typedef void (__thiscall* FnSetOverlayBindProxy)(void*, int, void*);
    __try {
        reinterpret_cast<FnSetOverlayBindProxy>(fn)(g_EngineClient, overlayId, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ConsoleMsg("P2DS: ent: overlay: slot %d faulted - wrong slot, nothing changed\n", slot);
        return false;
    }
    ConsoleMsg("P2DS: ent: overlay: returned. now `ent_remove %d` should not crash (overlay %d has no bind proxy any more)\n",
               idx, overlayId);
    ConsoleMsg("P2DS: ent: overlay: the decal itself is map geometry (BSP overlay), not the entity - it keeps drawing its frame 0; `r_renderoverlayfragment 0` hides every overlay, 1 brings them back\n");
    return true;
}
// ---- 第百八十四轮: 盖层访问器(overlay accessor)的自动修补 ----------------------
// 现象: 删掉 info_overlay_accessor 会让引擎里存着的 renderable 指针悬空(§2.66 的机制),
// 谁忘了先敲 p2ds_ent overlay clear 谁就崩. 客户端删实体只有一个出口:
//   engine/cl_ents_parse.cpp:117 CL_DeleteDLLEntity -> :133 pNet->Release()
// 四个调用点(ReadDeletions / ReadLeavePVS / CopyNewEntity / ProcessPacketEntities)全走它.
// Release 是 IClientNetworkable 的第 1 槽(public/iclientnetworkable.h:48-54: 0 GetIClientUnknown,
// 1 Release, 2 GetClientClass), 而第 2 槽我们一直在用(EntityRecvTable 靠它取 RecvTable) ——
// 槽位对齐是被现有代码证明过的, 不是推算.
// 做法: 把 accessor 的 IClientNetworkable 虚表复制一份到进程内存(同一张原表只复制一份, 见下), 只换第 1 槽,
// 再把这些子对象的 vptr 指过去. 不写 client.dll 的 .rdata, 也不影响别的实体/别的类; 副本永不释放
// (与 P2dsVmtPatch 同一个理由: 引擎绝不该看到一张被释放的表).
// 第百八十八轮: 同类的所有 accessor 共用 client.dll 里同一张虚表(RTTI 与 Release 完全相同),
// 所以「每个实例复制一份」纯属浪费 —— 第百八十五轮那版只有 16 格备忘, 一张图 41 个 accessor
// 就把格位轮换光了, 于是每 500 ms 全部当成新的重装一次(玩家 m00734 的刷屏), 每次还漏一页.
// 现在按原表去重: 一张原表只复制一份, 同类实例共用; 实例备忘只记「谁指向哪份副本」.
static const int kOverlayNetVtblSlots = 14;          // IClientNetworkable 的纯虚函数个数
static const int kOverlayVtblMaxSlots = 64;          // 复制虚表时最多扫多少项
static const int kOverlayMaxTables    = 8;           // 最多复制几张不同的原表(每个类一张)
static const int kOverlayMaxPatched   = 256;         // 记住多少个装过钩的实例(一张图的 accessor 个数)
static bool  s_OverlayGuardOn         = true;        // 默认开(玩家 m05288「这次完全没有问题 那就默认开启吧」; 第一版曾因虚表缺 RTTI 那一格进图崩, 第二版已修)
static void* s_OverlayOrigRelease     = nullptr;     // 原始 Release(所有 accessor 是同一个)
static int   s_OverlayGuardCount      = 0;           // 装上钩子的实例数(诊断)
static int   s_OverlayGuardClears     = 0;           // 钩子里清掉的绑定数(诊断)
static void** s_OverlayTableOrig[kOverlayMaxTables]  = { nullptr };
static void** s_OverlayTableClone[kOverlayMaxTables] = { nullptr };
static void** s_OverlayTableHead[kOverlayMaxTables]  = { nullptr };   // 那一页的头(head[-1] 是 RTTI 定位器)
static int    s_OverlayTableCount    = 0;
static void*  s_OverlayPatchedNet[kOverlayMaxPatched]   = { nullptr };
static void** s_OverlayPatchedTable[kOverlayMaxPatched] = { nullptr };   // vptr 指向的副本
static void** s_OverlayPatchedOrig[kOverlayMaxPatched]  = { nullptr };   // 这个实例原本的表
static int    s_OverlayPatchedCount  = 0;
static int    s_OverlayNextSlot      = 0;   // 备忘满时轮换(只换记录; 副本复用, 不再复制)
static int    s_OverlayScanAttached  = 0;   // 本次扫描新挂上/指回的实例数, 扫描末尾汇总成一行

// 引擎侧 SetOverlayBindProxy = IVEngineClient 第 111 槽(第百八十三轮实测, 见 §2.66).
static void OverlaySetBindNull(int overlayId) {
    if (overlayId < 0 || !g_EngineClient) return;
    void** vtbl = *reinterpret_cast<void***>(g_EngineClient);
    if (!vtbl) return;
    const uintptr_t fn = reinterpret_cast<uintptr_t>(vtbl[111]);
    if (!IsExecutablePtr(reinterpret_cast<const void*>(fn))) return;
    typedef void (__thiscall* FnSetOverlayBindProxy)(void*, int, void*);
    __try {
        reinterpret_cast<FnSetOverlayBindProxy>(fn)(g_EngineClient, overlayId, nullptr);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    ++s_OverlayGuardClears;
}

// 钩子里只有 IClientNetworkable 子对象指针, 用实体表反查实体(不碰对象内存, 只比指针).
static void* EntByNetworkable(void* net) {
    if (!net || !g_EntityList || !GetClientNetworkableFn || !GetClientEntityFn) return nullptr;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetClientNetworkableFn))) return nullptr;
    void* found = nullptr;
    __try {
        for (int i = 0; i < 2048 && !found; ++i) {
            if (GetClientNetworkableFn(g_EntityList, i) == net) found = GetClientEntityFn(g_EntityList, i);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    return found;
}

static void __fastcall Hooked_AccessorRelease(void* self, void* /*edx*/) {
    __try {
        if (s_OverlayGuardOn) {
            void* ent = EntByNetworkable(self);
            RecvTableMin* rt = ent ? EntityRecvTable(ent) : nullptr;
            const int id = rt ? EntReadOverlayId(ent, rt) : -1;
            if (id >= 0) {
                OverlaySetBindNull(id);
                ConsoleMsg("P2DS: overlay guard: accessor %p about to be deleted - cleared overlay %d's bind proxy\n", self, id);
                // 第两百零二轮: 这一笔就在引擎拆除 accessor 的调用栈里, 顺手结一次账
                p2dsheap::CheckStageNow("overlay clear");
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { }
    if (s_OverlayOrigRelease) {
        reinterpret_cast<void (__fastcall*)(void*, void*)>(s_OverlayOrigRelease)(self, nullptr);
    }
}

// 表长按「连续可执行项」扫(最多 64): 引擎真实存在的槽位一个都不能落到空处.
static int OverlayVtblLength(void** cur) {
    int len = 0;
    while (len < kOverlayVtblMaxSlots) {
        if (!IsExecutablePtr(reinterpret_cast<const void*>(cur[len]))) break;
        ++len;
    }
    return len;
}

// 一张原表只复制一次, 同类实例共用这份副本. 失败返回 nullptr(原因各打一行, 只在这张表第一次出现时).
static void** OverlayCloneTable(void** orig) {
    for (int i = 0; i < s_OverlayTableCount; ++i) {
        if (s_OverlayTableOrig[i] == orig) return s_OverlayTableClone[i];
    }
    if (s_OverlayTableCount >= kOverlayMaxTables) {
        ConsoleMsg("P2DS: overlay guard: already hold %d cloned class tables - not patching this one\n", kOverlayMaxTables);
        return nullptr;
    }
    const int len = OverlayVtblLength(orig);
    if (len < kOverlayNetVtblSlots) {
        ConsoleMsg("P2DS: overlay guard: table %p: only %d code entries in the networkable table - not patching\n", orig, len);
        return nullptr;
    }
    if (!IsReadablePtr(orig - 1)) {
        ConsoleMsg("P2DS: overlay guard: table %p: the entry before the table (RTTI) is unreadable - not patching\n", orig);
        return nullptr;
    }
    // 复制虚表时**连 orig[-1] 一起复制**: MSVC 的 vftable[-1] 是 RTTI 的 CompleteObjectLocator,
    // dynamic_cast / typeid 会读它. 第百八十四轮第一版只复制了槽位本身(玩家 m05223 进图 3~4 秒后崩),
    // 那一格留在 VirtualAlloc 的零页里 ⇒ 任何一次 dynamic_cast 都是空指针解引用.
    void** head = reinterpret_cast<void**>(VirtualAlloc(nullptr, sizeof(void*) * (size_t)(len + 1),
                                                      MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!head) return nullptr;
    bool copied = true;
    __try {
        for (int i = 0; i <= len; ++i) head[i] = (orig - 1)[i];   // head[-1] = RTTI, 其余 = 全部槽位
    } __except (EXCEPTION_EXECUTE_HANDLER) { copied = false; }
    if (!copied) {
        VirtualFree(head, 0, MEM_RELEASE);
        ConsoleMsg("P2DS: overlay guard: table %p: copying the table faulted - not patching\n", orig);
        return nullptr;
    }
    if (!s_OverlayOrigRelease) s_OverlayOrigRelease = orig[1];
    head[1 + 1] = reinterpret_cast<void*>(&Hooked_AccessorRelease);   // 槽位 1 = Release
    void** table = head + 1;
    const int slot = s_OverlayTableCount++;
    s_OverlayTableOrig[slot]  = orig;
    s_OverlayTableClone[slot] = table;
    s_OverlayTableHead[slot]  = head;
    ConsoleMsg("P2DS: overlay guard: hooked Release (slot 1) on table %p - table len %d, RTTI 0x%08X, orig 0x%08X; every accessor of this class shares this copy\n",
               orig, len, static_cast<unsigned>(reinterpret_cast<uintptr_t>(orig[-1])),
               static_cast<unsigned>(reinterpret_cast<uintptr_t>(orig[1])));
    return table;
}

// cur 是不是我们自己造的副本? 是则返回它对应的原表, 否则 nullptr.
static void** OverlayOrigOfClone(void** clone) {
    for (int i = 0; i < s_OverlayTableCount; ++i) {
        if (s_OverlayTableClone[i] == clone) return s_OverlayTableOrig[i];
    }
    return nullptr;
}

// 给一个实例装上(或指回)副本. 返回 true = 这次确实改了指针(只为汇总日志计数).
static bool OverlayPatchInstance(void* net) {
    if (!net || !IsReadablePtr(net)) return false;
    void** cur = nullptr;
    __try { cur = *reinterpret_cast<void***>(net); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (!cur) return false;
    int at = -1;
    for (int i = 0; i < s_OverlayPatchedCount; ++i) {
        if (s_OverlayPatchedNet[i] == net) { at = i; break; }
    }
    if (at >= 0) {
        void** mine = s_OverlayPatchedTable[at];
        if (cur == mine) return false;                    // 已经装好: 每一轮静默走的就是这一条
        if (cur == s_OverlayPatchedOrig[at]) {            // 中途被别人还回原表: 只改指针, 不再复制
            __try { *reinterpret_cast<void***>(net) = mine; }
            __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
            ++s_OverlayScanAttached;
            return true;
        }
    } else {
        if (s_OverlayPatchedCount < kOverlayMaxPatched) {
            at = s_OverlayPatchedCount++;
        } else {
            at = s_OverlayNextSlot++ % kOverlayMaxPatched;   // 备忘满: 换掉最老的一格(副本会复用, 不再复制)
        }
    }
    void** orig = OverlayOrigOfClone(cur);
    if (orig) {                                  // 已经指着我们的副本(备忘那格曾被换掉): 只补一条备忘, 不改指针
        s_OverlayPatchedNet[at]   = net;
        s_OverlayPatchedTable[at] = cur;
        s_OverlayPatchedOrig[at]  = orig;
        return false;
    }
    void** table = OverlayCloneTable(cur);
    if (!table) return false;
    __try { *reinterpret_cast<void***>(net) = table; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    s_OverlayPatchedNet[at]   = net;
    s_OverlayPatchedTable[at] = table;
    s_OverlayPatchedOrig[at]  = cur;
    ++s_OverlayGuardCount;
    ++s_OverlayScanAttached;
    return true;
}

// 第百八十八轮之二(玩家 m00801): 以前是「每 500 ms 一口气扫完 2048 个槽」, 每个实体都要走
// GetEntityByIndex / GetEntityClassName / EntityRecvTable —— 这三个每调一次就 VirtualQuery 好几遍
// (IsReadablePtr / IsExecutablePtr), 2000 个实体 ≈ 一万多次内核查询 ≈ 5~10 ms, 正好是玩家看到的
// 「200 掉到 100」. 现在改成每帧只扫 kOverlayScanSlice 个槽(整轮 2048/128 = 16 帧), 并且自己读
// ClientClass, 不再用会验指针的那几个 helper(整段在 __try 里, 真读到坏地址也会被接住).
// 第百八十八轮之四(玩家 m00868「加载某个存档之后 很快删一个这个实体还是崩溃了 但是如果加载后过了会
// 再删就不会」): 上一版扫到一轮没有新的就睡(3 秒预热 + 10 秒安全网). 但读档是 server 先 LevelInit,
// 客户端实体要过一会儿才陆续建出来, 预热期常常在实体出生之前就用完, 那个 accessor 于是成了「没挂上钩」
// 的状态 —— 没钩的 accessor 一被删就是整个进程没了, 所以扫描不能停. 现在永远按切片扫, 最坏延迟 = 16 帧.
static const int kOverlayScanSlice = 128;
static int s_OverlayScanCursor = 0;

// 一次拿到 类名 + RecvTable; 失败返回 false.
static bool OverlayEntityClass(void* ent, const char** name, RecvTableMin** rt) {
    bool ok = false;
    __try {
        void*** vtbl = reinterpret_cast<void***>(ent);
        void** vnet = vtbl[2];
        if (vnet && vnet[2]) {
            auto getClientClass = reinterpret_cast<void*(__thiscall*)(void*)>(vnet[2]);
            ClientClassMin* ccm = reinterpret_cast<ClientClassMin*>(getClientClass(ent));
            if (ccm) {
                *name = ccm->m_pNetworkName;
                *rt   = ccm->m_pRecvTable;
                ok = (*name != nullptr) && (*rt != nullptr);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    return ok;
}

bool OverlayGuardTick() {
    if (!s_OverlayGuardOn) return false;
    if (!g_EntityList || !GetClientNetworkableFn || !GetClientEntityFn) return false;
    int end = s_OverlayScanCursor + kOverlayScanSlice;
    if (end > 2048) end = 2048;
    for (; s_OverlayScanCursor < end; ++s_OverlayScanCursor) {
        const int i = s_OverlayScanCursor;
        void* net = nullptr;
        __try { net = GetClientNetworkableFn(g_EntityList, i); }
        __except (EXCEPTION_EXECUTE_HANDLER) { net = nullptr; }
        if (!net) continue;
        void* ent = nullptr;
        __try { ent = GetClientEntityFn(g_EntityList, i); }
        __except (EXCEPTION_EXECUTE_HANDLER) { ent = nullptr; }
        if (!ent) continue;
        const char* cname = nullptr;
        RecvTableMin* rt = nullptr;
        if (!OverlayEntityClass(ent, &cname, &rt)) continue;
        if (strstr(cname, "Overlay") == nullptr) continue;   // CInfoOverlayAccessor(以及同类变体)
        if (EntReadOverlayId(ent, rt) < 0) continue;
        OverlayPatchInstance(net);
    }
    if (s_OverlayScanCursor >= 2048) {          // 一轮扫完才打汇总行
        s_OverlayScanCursor = 0;
        if (s_OverlayScanAttached > 0) {
            ConsoleMsg("P2DS: overlay guard: attached %d accessor(s) - %d tracked, %d class table(s) cloned\n",
                       s_OverlayScanAttached, s_OverlayPatchedCount, s_OverlayTableCount);
        }
        s_OverlayScanAttached = 0;
    }
    return true;
}

// 第百八十八轮(玩家 m00831「一个地图不是只有固定的 accessor 不可能再出现新的呀」)曾据此让扫描睡过一觉;
// 第百八十八轮之四(玩家 m00868: 读档后立刻删还是在崩, 过一会再删就不崩)把睡觉去掉了 —— 读档和
// ent_create 都会在进图之后再造出 accessor, 而未挂上钩的 accessor 一删就是整个进程. 这里只把切片游标
// 拨回 0, 让新一轮立刻从头开始(实体槽一建出来, 最坏 16 帧内会被挂上钩).
void OverlayGuardOnLevelInit() {
    if (!s_OverlayGuardOn) return;
    s_OverlayScanCursor = 0;
    s_OverlayScanAttached = 0;
}

// 只还原「还活着」的实例: 已经删掉的对象内存不属于我们, 不能再往上写.
static void OverlayRestoreLive() {
    if (!GetClientNetworkableFn || !GetClientEntityFn) { s_OverlayPatchedCount = 0; return; }
    int n = 0;
    for (int i = 0; i < s_OverlayPatchedCount; ++i) {
        void* net = s_OverlayPatchedNet[i];
        if (!net || !IsReadablePtr(net)) continue;
        if (EntByNetworkable(net) == nullptr) continue;
        bool ours = false;
        __try { ours = (*reinterpret_cast<void***>(net) == s_OverlayPatchedTable[i]); }
        __except (EXCEPTION_EXECUTE_HANDLER) { ours = false; }
        if (!ours) continue;   // 别人换过的表不要再往上写
        bool done = false;
        __try { *reinterpret_cast<void***>(net) = s_OverlayPatchedOrig[i]; done = true; }
        __except (EXCEPTION_EXECUTE_HANDLER) { done = false; }
        if (done) ++n;
    }
    if (n > 0) ConsoleMsg("P2DS: overlay guard: restored %d live accessor(s) to the original vtable\n", n);
    s_OverlayPatchedCount = 0;
    s_OverlayTableCount   = 0;   // 副本页仍留在进程里(引擎绝不该看到一张被释放的表), 只是不再使用
    s_OverlayOrigRelease  = nullptr;
    s_OverlayNextSlot     = 0;
}

bool OverlayGuardEnabled() { return s_OverlayGuardOn; }

void OverlayGuardSetEnabled(bool on) {
    if (s_OverlayGuardOn == on) return;
    s_OverlayGuardOn = on;
    if (on) {
        OverlayGuardOnLevelInit();     // 打开时从头扫一遍
    } else {
        s_OverlayScanCursor = 0;
        OverlayRestoreLive();          // 关掉立刻把 vptr 还回去, 不用等卸载
    }
    ConsoleMsg("P2DS: overlay guard: auto repair %s\n", on ? "ON - deleting an overlay accessor clears its bind proxy first"
                                                          : "OFF - use p2ds_ent overlay clear <spec> 111 before ent_remove");
}

int OverlayGuardCount() { return s_OverlayGuardCount; }
int OverlayGuardClears() { return s_OverlayGuardClears; }

void OverlayGuardShutdown() { OverlayRestoreLive(); }
// 按名字找字段并打印; 找不到只返回 false, 由调用方汇总成一行(第百七十九轮: 以前每个字段
// 各打一行 n/a, 玩家 m04520 「好多数据 但对我感觉没用」—— 真正的原因不是字段少, 是基类表
// 根本没被走到; 顺带把噪声收掉).
bool EntShow(void* ent, RecvTableMin* rt, const char* name) {
    size_t off = 0;
    int    type = 0;
    int sz = 0;
    if (!EntFindProp(rt, 0, name, &off, &type, 0, &sz)) return false;
    EntPrintValue(ent, off, type, name, sz);
    return true;
}

void EntMissAdd(char* buf, size_t cap, const char* name) {
    if (!buf || cap == 0 || !name) return;
    const size_t len = strlen(buf);
    const size_t add = strlen(name);
    if (len + add + 3 >= cap) return;
    if (len > 0) { buf[len] = ','; buf[len + 1] = ' '; buf[len + 2] = 0; }
    strcat(buf, name);
}

bool EntHas(RecvTableMin* rt, const char* name) {
    size_t off = 0;
    int    type = 0;
    return EntFindProp(rt, 0, name, &off, &type, 0);
}

bool EntHasAny(RecvTableMin* rt, const char* const* names, int n) {
    for (int i = 0; i < n; ++i) {
        if (EntHas(rt, names[i])) return true;
    }
    return false;
}

// 本类自己声明的字段(不含基类链) —— DT_PropFloorButton 的 m_bButtonState 就在这里,
// 也是玩家最想看到的那一类. 返回打印条数.
int EntDumpOwnFields(void* ent, RecvTableMin* rt, int* bad) {
    if (bad) *bad = 0;
    if (!ent || !rt || !IsReadablePtr(rt)) return 0;
    if (rt->m_nProps <= 0 || rt->m_nProps > 512) return 0;
    if (!rt->m_pProps || !IsReadablePtr(rt->m_pProps)) return 0;
    int n = 0;
    for (int i = 0; i < rt->m_nProps; ++i) {
        RecvPropMin* pr = &rt->m_pProps[i];
        if (!IsReadablePtr(pr)) break;
        if (pr->m_RecvType == kDPT_DataTable) continue;   // 无名基类链, 不是本类字段
        // 第百八十轮: 这个 build 里有少数项按我们的结构读出来的是代码指针而不是名字 ——
        // 直接跳过并计数, 免得把机器码当字段名打到控制台(玩家 m04574 那段乱码).
        if (!EntAsciiPtr(pr->m_pVarName)) { if (bad) ++(*bad); continue; }
        if (EntPropProxyOnly(pr)) {
            ConsoleMsg("P2DS: ent:   %-16s <proxy only - the client table keeps no offset for this field>\n", pr->m_pVarName);
            ++n;
            continue;
        }
        EntPrintValue(ent, static_cast<size_t>(pr->m_Offset), pr->m_RecvType, pr->m_pVarName, pr->m_StringBufferSize);
        ++n;
    }
    return n;
}


// 第百八十二轮: 客户端表里有些字段是「代理字段」—— 名字在, 但 m_Offset 是 0, 值由
// 代理函数搬走(源码: game/client/c_baseentity.cpp:583 `RecvPropInt( "movetype", 0, SIZEOF_IGNORE, 0, RecvProxy_MoveType )`).
// 这种字段没有地址可读, 读到的是实体第一个 dword(vtable), 必须明说而不是打一个垃圾值.
bool EntPropProxyOnly(const RecvPropMin* pr) {
    return pr && pr->m_RecvType != kDPT_DataTable && pr->m_Offset == 0;
}

// 数组子表(m_flPoseParameter / m_flEncodedController)的元素名是 "000" "001" ...
bool EntArrayElementName(const char* n) {
    return n && n[0] >= '0' && n[0] <= '9' && n[1] >= '0' && n[1] <= '9' && n[2] >= '0' && n[2] <= '9' && n[3] == '\0';
}

// 只读取数值字段, 供数组折叠时判断"全零"; 读不到返回 false.
bool EntReadNumber(void* ent, size_t off, int type, double* out) {
    if (!ent || !out) return false;
    const unsigned char* base = reinterpret_cast<const unsigned char*>(ent) + off;
    if (!IsReadablePtr(base)) return false;
    if (type == kDPT_Float) {
        float f = 0.0f;
        __try { f = *reinterpret_cast<const float*>(base); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        *out = static_cast<double>(f);
        return true;
    }
    if (type == kDPT_Int) {
        int v = 0;
        __try { v = *reinterpret_cast<const int*>(base); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
        *out = static_cast<double>(v);
        return true;
    }
    return false;
}

// 整棵网络表遍历(all 模式): 名字带缩进, 行数有上限.
void EntDumpTableWalk(void* ent, RecvTableMin* rt, size_t base, int depth, int* lines, int limit) {
    if (!ent || !rt || !lines || depth > 5) return;
    if (!IsReadablePtr(rt) || rt->m_nProps <= 0 || rt->m_nProps > 512) return;
    if (!IsReadablePtr(rt->m_pProps)) return;
    for (int i = 0; i < rt->m_nProps; ++i) {
        if (*lines >= limit) { ConsoleMsg("P2DS: ent:   ... (%d line budget hit, use a field name with p2ds_ent all to narrow it)\n", limit); return; }
        RecvPropMin* pr = &rt->m_pProps[i];
        if (!IsReadablePtr(pr)) return;
        const size_t off = base + static_cast<size_t>(pr->m_Offset);
        if (pr->m_RecvType == kDPT_DataTable) {
            // 基类子表没有名字(见 EntFindProp 的注释), 用表自己的名字标出来.
            const char* tn = EntAsciiPtr(pr->m_pVarName) ? pr->m_pVarName : nullptr;
            if (!tn && pr->m_pDataTable) {
                RecvTableMin* child = reinterpret_cast<RecvTableMin*>(pr->m_pDataTable);
                if (IsReadablePtr(child) && child->m_pNetTableName && IsReadablePtr(child->m_pNetTableName)) {
                    tn = child->m_pNetTableName;   // 无名 = 基类链: 打子表自己的名字(DT_BaseEntity 之类)
                }
            }
            if (!tn) tn = "<base>";

            // 数组子表: 元素名是 000/001/... , 展开会把控制台灌满(玩家 m04751 太多了),
            // 收成一行: 元素个数 + 非零项(最多 4 个).
            RecvTableMin* child = pr->m_pDataTable ? reinterpret_cast<RecvTableMin*>(pr->m_pDataTable) : nullptr;
            if (child && IsReadablePtr(child) && child->m_nProps > 0 && child->m_nProps <= 512 &&
                IsReadablePtr(child->m_pProps) && EntArrayElementName(child->m_pProps[0].m_pVarName)) {
                char nz[192];
                int  nzUsed = 0;
                int  nonZero = 0;
                nz[0] = '\0';
                for (int k = 0; k < child->m_nProps; ++k) {
                    const RecvPropMin* el = &child->m_pProps[k];
                    double val = 0.0;
                    if (!EntReadNumber(ent, off + static_cast<size_t>(el->m_Offset), el->m_RecvType, &val)) continue;
                    if (val > -1e-6 && val < 1e-6) continue;
                    ++nonZero;
                    if (nonZero <= 4 && nzUsed < static_cast<int>(sizeof(nz)) - 40) {
                        nzUsed += snprintf(nz + nzUsed, sizeof(nz) - nzUsed, " %s=%.3f", el->m_pVarName, val);
                    }
                }
                if (nonZero == 0) ConsoleMsg("P2DS: ent:   %*s%s : array[%d] all zero\n", depth * 2, "", tn, child->m_nProps);
                else              ConsoleMsg("P2DS: ent:   %*s%s : array[%d] %d non-zero:%s\n", depth * 2, "", tn, child->m_nProps, nonZero, nz);
                ++(*lines);
                continue;
            }
            ConsoleMsg("P2DS: ent:   %*s%s : table\n", depth * 2, "", tn);
            ++(*lines);
            if (pr->m_pDataTable) {
                EntDumpTableWalk(ent, reinterpret_cast<RecvTableMin*>(pr->m_pDataTable), off, depth + 1, lines, limit);
            }
            continue;
        }
        if (EntPropProxyOnly(pr)) {
            ConsoleMsg("P2DS: ent:   %*s%s <proxy only - no offset in the client table>\n", depth * 2, "", pr->m_pVarName);
            ++(*lines);
            continue;
        }
        if (!EntAsciiPtr(pr->m_pVarName)) {
            ConsoleMsg("P2DS: ent:   %*s(entry skipped - name does not read as text)\n", depth * 2, "");
            ++(*lines);
            continue;
        }
        ++(*lines);
        // all 模式带上绝对偏移: 值看着不对时能立刻比出是偏移问题还是字节宽度问题.
        char lbl[160];
        snprintf(lbl, sizeof(lbl), "%s@+%u", pr->m_pVarName, static_cast<unsigned>(off));
        EntPrintValue(ent, off, pr->m_RecvType, lbl, pr->m_StringBufferSize);
    }
}

// ---- 公开接口 --------------------------------------------------------------

void* GetEntityByIndex(int index) {
    if (!g_EntityList || !GetClientEntityFn) return nullptr;
    if (index < 0 || index > 2047) return nullptr;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetClientEntityFn))) return nullptr;
    void* ent = nullptr;
    __try { ent = GetClientEntityFn(g_EntityList, index); }
    __except (EXCEPTION_EXECUTE_HANDLER) { ent = nullptr; }
    return (ent && IsReadablePtr(ent)) ? ent : nullptr;
}

// 实体自己的 GetClientClass()(IClientNetworkable 虚表 2 槽), 再取 RecvTable.
RecvTableMin* EntityRecvTable(void* ent) {
    if (!ent || !IsReadablePtr(ent)) return nullptr;
    RecvTableMin* rt = nullptr;
    __try {
        void*** vtbl = reinterpret_cast<void***>(ent);
        void** vnet = vtbl[2];
        if (vnet && vnet[2] && IsExecutablePtr(reinterpret_cast<const void*>(vnet[2]))) {
            auto getClientClass = reinterpret_cast<void*(__thiscall*)(void*)>(vnet[2]);
            void* cc = getClientClass(ent);
            if (cc && IsReadablePtr(cc)) {
                ClientClassMin* ccm = reinterpret_cast<ClientClassMin*>(cc);
                if (ccm->m_pRecvTable && IsReadablePtr(ccm->m_pRecvTable)) {
                    rt = ccm->m_pRecvTable;
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        rt = nullptr;
    }
    return rt;
}

void GetEntityClassName(void* ent, char* out, size_t cap) {
    if (out && cap) out[0] = '\0';
    if (!out || cap == 0 || !ent || !IsReadablePtr(ent)) return;
    __try {
        void*** vtbl = reinterpret_cast<void***>(ent);
        void** vnet = vtbl[2];
        if (vnet && vnet[2] && IsExecutablePtr(reinterpret_cast<const void*>(vnet[2]))) {
            auto getClientClass = reinterpret_cast<void*(__thiscall*)(void*)>(vnet[2]);
            void* cc = getClientClass(ent);
            if (cc && IsReadablePtr(cc)) {
                ClientClassMin* ccm = reinterpret_cast<ClientClassMin*>(cc);
                if (ccm->m_pNetworkName && IsReadablePtr(ccm->m_pNetworkName)) {
                    snprintf(out, cap, "%s", ccm->m_pNetworkName);
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        out[0] = '\0';
    }
}

// m_vecOrigin / m_angRotation 的偏移按类表缓存(near / aim 要遍历几千个实体, 不能每次递归找表).
static bool   s_EntOriginTried = false;
static bool   s_EntOriginOk    = false;
static size_t s_EntOriginOff   = 0;
static int    s_EntOriginType  = kDPT_Vector;
static bool   s_EntAnglesTried = false;
static bool   s_EntAnglesOk    = false;
static size_t s_EntAnglesOff   = 0;

static void EntResolveOffset(const char* name, bool* tried, bool* ok, size_t* off, int* type) {
    if (*tried) return;
    *tried = true;
    if (!GetLocalPlayerFn || !g_EngineClient) return;
    const int li = GetLocalPlayerFn(g_EngineClient);
    if (li < 0) return;
    void* ent = GetEntityByIndex(li);
    if (!ent) return;
    RecvTableMin* rt = EntityRecvTable(ent);
    if (!rt) return;
    size_t o = 0;
    int    t = 0;
    if (!EntFindProp(rt, 0, name, &o, &t, 0)) return;
    *off = o;
    if (type) *type = t;
    *ok = true;
}

bool ReadEntityOrigin(void* ent, float* out3) {
    if (!ent || !out3) return false;
    EntResolveOffset("m_vecOrigin", &s_EntOriginTried, &s_EntOriginOk, &s_EntOriginOff, &s_EntOriginType);
    if (!s_EntOriginOk) return false;
    const unsigned char* base = reinterpret_cast<const unsigned char*>(ent) + s_EntOriginOff;
    if (!IsReadablePtr(base)) return false;
    __try {
        out3[0] = *reinterpret_cast<const float*>(base);
        out3[1] = *reinterpret_cast<const float*>(base + 4);
        out3[2] = *reinterpret_cast<const float*>(base + 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

bool ReadEntityAngles(void* ent, float* out3) {
    if (!ent || !out3) return false;
    EntResolveOffset("m_angRotation", &s_EntAnglesTried, &s_EntAnglesOk, &s_EntAnglesOff, nullptr);
    if (!s_EntAnglesOk) return false;
    const unsigned char* base = reinterpret_cast<const unsigned char*>(ent) + s_EntAnglesOff;
    if (!IsReadablePtr(base)) return false;
    __try {
        out3[0] = *reinterpret_cast<const float*>(base);
        out3[1] = *reinterpret_cast<const float*>(base + 4);
        out3[2] = *reinterpret_cast<const float*>(base + 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

bool EntToInt(const char* s, int* out) {
    if (!s || !*s || !out) return false;
    long v = 0;
    for (const char* p = s; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        v = v * 10 + (*p - '0');
        if (v > 100000) return false;
    }
    *out = static_cast<int>(v);
    return true;
}

int EntLower(int c) { return (c >= 'A' && c <= 'Z') ? (c - 'A' + 'a') : c; }

// 类名子串匹配(不区分大小写): 玩家敲 "floor_button" 就能找到 C_PropFloorButton.
bool EntContainsNoCase(const char* hay, const char* needle) {
    // 大小写不敏感的子串匹配(替代 strstr, 玩家 m04835 用 map classname 小写查找).
    if (!hay || !needle || !needle[0]) return false;
    const size_t n = strlen(needle);
    for (const char* p = hay; *p; ++p) {
        size_t i = 0;
        while (i < n && p[i] &&
               EntLower(static_cast<unsigned char>(p[i])) ==
               EntLower(static_cast<unsigned char>(needle[i]))) {
            ++i;
        }
        if (i == n) return true;
    }
    return false;
}

// 离本地玩家最近的实体; radius <= 0 = 不限距离.
int NearestEntityIndex(float radius) {
    float me[3] = {0.0f, 0.0f, 0.0f};
    const bool haveMe = GetLocalPos(&me[0], &me[1], &me[2]);
    // 第百八十五轮(玩家 2026-12-02 实测): near 把你算成"离你最近"(距离 0), 永远只回你自己;
    // 这里跳过本地玩家下标, 其余逻辑不动.
    int   localIdx = -1;
    if (g_EngineClient && GetLocalPlayerFn && IsExecutablePtr(reinterpret_cast<const void*>(GetLocalPlayerFn)))
        localIdx = GetLocalPlayerFn(g_EngineClient);
    int   best = -1;
    float bestD = 0.0f;
    for (int i = 0; i < 2047; ++i) {
        if (i == localIdx) continue;
        void* ent = GetEntityByIndex(i);
        if (!ent) continue;
        float o[3];
        if (!ReadEntityOrigin(ent, o)) continue;
        float d = 0.0f;
        if (haveMe) {
            const float dx = o[0] - me[0], dy = o[1] - me[1], dz = o[2] - me[2];
            d = dx * dx + dy * dy + dz * dz;
        }
        if (best >= 0 && d >= bestD) continue;
        if (radius > 0.0f && haveMe && d > radius * radius) continue;
        best = i;
        bestD = d;
    }
    return best;
}

int ResolveEntityIndex(const char* spec) {
    if (!g_EntityList || !GetClientEntityFn) return -1;
    if (!spec || !spec[0]) {
        if (!GetLocalPlayerFn || !g_EngineClient) return -1;
        const int li = GetLocalPlayerFn(g_EngineClient);
        return (li >= 0 && GetEntityByIndex(li)) ? li : -1;
    }
    int idx = 0;
    if (EntToInt(spec, &idx)) return GetEntityByIndex(idx) ? idx : -1;
    if (strncmp(spec, "near", 4) == 0) {
        float radius = 0.0f;
        if (spec[4] == ':' && spec[5]) {
            radius = static_cast<float>(atof(spec + 5));
        }
        return NearestEntityIndex(radius);
    }
    for (int i = 0; i < 2047; ++i) {
        void* ent = GetEntityByIndex(i);
        if (!ent) continue;
        char cname[48];
        GetEntityClassName(ent, cname, sizeof(cname));
        if (cname[0] && EntContainsNoCase(cname, spec)) return i;
        // 也认 map classname(存在 m_iSignifierName 里), 这样 p2ds_ent prop_weighted_cube 也能选中.
        char sig[96];
        if (EntReadSignifier(ent, EntityRecvTable(ent), sig, sizeof(sig)) && EntContainsNoCase(sig, spec)) return i;
    }
    return -1;
}

// 第百八十轮(玩家 m04556 实测): RecvProp 的字段偏移/结构大小在这个 build 上和
// 我们写死的 RecvPropMin 不完全一致 —— 名字读得对, 但类型与偏移有错位的迹象
// (m_flPoseParameter 被当成 table 递归、数组元素打出 <?> @+63537868)。
// 先只读地量一次: 按几种候选步长数"名字像不像真字符串", 再把头 4 项的原始 dword 打出来.
bool EntAsciiPtr(const char* p) {
    if (!p || !IsReadablePtr(p)) return false;
    __try {
        for (int i = 0; i < 40; ++i) {
            const char c = p[i];
            if (c == '\0') return i >= 2;
            if (c < 32 || c > 126) return false;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

void EntDumpRecvLayout(const char* spec) {
    const int idx = ResolveEntityIndex(spec);
    if (idx < 0) { ConsoleMsg("P2DS: ent: raw: no entity\n"); return; }
    void* ent = GetEntityByIndex(idx);
    RecvTableMin* rt = ent ? EntityRecvTable(ent) : nullptr;
    if (!rt) { ConsoleMsg("P2DS: ent: raw: no recv table\n"); return; }
    ConsoleMsg("\nP2DS: ent: raw: [%d] table=%s props=%p nProps=%d\n",
               idx,
               (rt->m_pNetTableName && IsReadablePtr(rt->m_pNetTableName)) ? rt->m_pNetTableName : "?",
               reinterpret_cast<void*>(rt->m_pProps), rt->m_nProps);
    const int strides[] = { 40, 44, 48, 52, 56, 60, 64 };
    for (int k = 0; k < 7; ++k) {
        const int st = strides[k];
        int good = 0;
        char first[40];
        first[0] = '\0';
        const int n = (rt->m_nProps < 6) ? rt->m_nProps : 6;
        for (int i = 0; i < n; ++i) {
            const char* nm = nullptr;
            __try {
                nm = *reinterpret_cast<const char* const*>(
                    reinterpret_cast<const unsigned char*>(rt->m_pProps) + i * st);
            } __except (EXCEPTION_EXECUTE_HANDLER) { nm = nullptr; }
            if (EntAsciiPtr(nm)) {
                ++good;
                if (first[0] == '\0') snprintf(first, sizeof(first), "%s", nm);
            }
        }
        ConsoleMsg("P2DS: ent: raw:   stride %2d -> %d/%d names, first=\"%s\"\n", st, good, n, first);
    }
    // 第百八十二轮: 步长 60 已经用名字命中数定死了(玩家 m04643: 48 -> 2/6, 60 -> 6/6),
    // 这里按 60 打前 5 项的 15 个 dword, 用来定位 type / 表指针 / 偏移各在哪一列.
    const int rows = (rt->m_nProps < 5) ? rt->m_nProps : 5;
    for (int i = 0; i < rows; ++i) {
        const unsigned int* d = reinterpret_cast<const unsigned int*>(
            reinterpret_cast<const unsigned char*>(rt->m_pProps) + i * 60);
        if (!IsReadablePtr(d)) break;
        ConsoleMsg("P2DS: ent: raw:   e%d +0=%08X %08X %08X %08X %08X %08X %08X\n", i, d[0], d[1], d[2], d[3], d[4], d[5], d[6]);
        ConsoleMsg("P2DS: ent: raw:      +28=%08X %08X %08X %08X %08X %08X %08X %08X\n", d[7], d[8], d[9], d[10], d[11], d[12], d[13], d[14]);
    }
    ConsoleMsg("P2DS: ent: raw: (read-only probe; nothing was called or written)\n");
}

int DumpEntity(const char* spec, bool allFields) {
    const int idx = ResolveEntityIndex(spec);
    if (idx < 0) return -1;
    void* ent = GetEntityByIndex(idx);
    if (!ent) return -1;
    RecvTableMin* rt = EntityRecvTable(ent);
    char cname[48];
    GetEntityClassName(ent, cname, sizeof(cname));

    float o[3], a[3];
    const bool haveO = ReadEntityOrigin(ent, o);
    const bool haveA = ReadEntityAngles(ent, a);
    float me[3] = {0.0f, 0.0f, 0.0f};
    float dist = -1.0f;
    if (haveO && GetLocalPos(&me[0], &me[1], &me[2])) {
        const float dx = o[0] - me[0], dy = o[1] - me[1], dz = o[2] - me[2];
        dist = sqrtf(dx * dx + dy * dy + dz * dz);
    }

    char sig[96];
    const bool haveSig = EntReadSignifier(ent, rt, sig, sizeof(sig)) && (!cname[0] || strcmp(sig, cname) != 0);
    ConsoleMsg("\nP2DS: ent: [%d] %s\n", idx, cname[0] ? cname : "<unknown class>");
    if (haveSig) ConsoleMsg("P2DS: ent:   map classname (signifier) \"%s\"\n", sig);
    if (dist >= 0.0f) ConsoleMsg("P2DS: ent:   distance from you %.1f units\n", dist);
    if (rt && rt->m_pNetTableName && IsReadablePtr(rt->m_pNetTableName)) {
        ConsoleMsg("P2DS: ent:   network table \"%s\" (%d props)\n", rt->m_pNetTableName, rt->m_nProps);
    }

    if (allFields) {
        if (!rt) { ConsoleMsg("P2DS: ent:   no recv table - nothing to walk\n"); return idx; }
        ConsoleMsg("P2DS: ent:   -- every networked field (offset is absolute inside the entity object) --\n");
        int lines = 0;
        EntDumpTableWalk(ent, rt, 0, 0, &lines, 300);
        return idx;
    }

    // 本类自己的字段(基类链之外): 按钮的 m_bButtonState 这类"真正有用的"都在这里
    ConsoleMsg("P2DS: ent:   -- fields declared by %s --\n", cname[0] ? cname : "this class");
    int ownBad = 0;
    const int ownN = EntDumpOwnFields(ent, rt, &ownBad);
    if (ownN == 0 && ownBad == 0) ConsoleMsg("P2DS: ent:   (none at this level)\n");
    if (ownBad > 0) ConsoleMsg("P2DS: ent:   (%d entry(ies) skipped here - the recv-prop layout does not match; p2ds_ent raw measures it)\n", ownBad);

    if (haveO) ConsoleMsg("P2DS: ent:   origin           (%.2f, %.2f, %.2f)\n", o[0], o[1], o[2]);
    if (haveA) ConsoleMsg("P2DS: ent:   angles           (%.2f, %.2f, %.2f)  pitch yaw roll\n", a[0], a[1], a[2]);

    char miss[512];
    miss[0] = '\0';

    // 位置/速度(基类 DT_BaseEntity 那一层)
    const char* const kMotion[] = { "m_vecAbsOrigin", "m_vecVelocity", "m_vecAbsVelocity", "m_vecViewOffset" };
    if (EntHasAny(rt, kMotion, 4)) {
        for (int i = 0; i < 4; ++i) {
            if (!EntShow(ent, rt, kMotion[i])) EntMissAdd(miss, sizeof(miss), kMotion[i]);
        }
    }

    // 碰撞(大多挂在 m_Collision 子表下; 这件实体没有就整段不出现)
    const char* const kSolid[] = { "m_CollisionGroup", "m_nSolidType", "m_usSolidFlags",
                                   "m_nSurroundType", "m_vecMins", "m_vecMaxs" };
    if (EntHasAny(rt, kSolid, 6)) {
        ConsoleMsg("P2DS: ent:   -- solid / collision --\n");
        for (int i = 0; i < 6; ++i) {
            if (!EntShow(ent, rt, kSolid[i])) EntMissAdd(miss, sizeof(miss), kSolid[i]);
        }
    }

    const char* const kFlags[] = { "m_fFlags", "m_iEFlags", "m_fEffects", "m_iTeamNum", "m_nSkin",
                                   "m_iHealth", "m_iMaxHealth", "m_clrRender", "m_nModelIndex",
                                   "m_hOwnerEntity", "m_hMoveParent", "m_iName" };
    if (EntHasAny(rt, kFlags, 12)) {
        ConsoleMsg("P2DS: ent:   -- flags / identity --\n");
        for (int i = 0; i < 12; ++i) {
            if (!EntShow(ent, rt, kFlags[i])) EntMissAdd(miss, sizeof(miss), kFlags[i]);
        }
    }

    if (miss[0]) ConsoleMsg("P2DS: ent:   not networked in this build: %s\n", miss);
    ConsoleMsg("P2DS: ent:   (p2ds_ent %d all  = the whole network table, up to 300 lines)\n", idx);
    return idx;
}


void Shutdown() {
    s_ViewOffTried  = false;
    s_ViewOffOk     = false;
    s_ViewOffOff    = 0;
    s_DuckFlagOk    = false;
    s_DuckFlagOff   = 0;
    s_OnGround      = -1;
    s_DuckStateOk    = false;
    s_DuckDuckedOff  = 0;
    s_DuckDuckingOff = 0;
    s_DuckPre        = 0.0f;
    s_DuckTick0      = 0;
    s_EyeSource      = 0;
    s_OrigOffOk     = false;
    s_OrigOff       = 0;
    s_FovTried      = false;
    s_FovOk         = false;
    s_FovOff        = 0;
    s_FovStartOff   = 0;
    s_FovRateOk     = false;
    s_FovRateOff    = 0;
    s_EntOriginTried = false;   // 第百七十八轮: p2ds_ent 的偏移缓存
    s_EntOriginOk    = false;
    s_EntOriginOff   = 0;
    s_EntAnglesTried = false;
    s_EntAnglesOk    = false;
    s_EntAnglesOff   = 0;
    g_EngineClient  = nullptr;
    OverlayGuardShutdown();   // 第百八十四轮: 先把还活着的 accessor 的 vptr 还回去(要用实体表), 再放掉全局
    g_EntityList    = nullptr;
    GetPlayerInfoFn = nullptr;
    GetMaxClientsFn = nullptr;
    GetLocalPlayerFn = nullptr;
    GetViewAnglesFn  = nullptr;
    GetClientEntityFn = nullptr;
    GetClientNetworkableFn = nullptr;
    GetDataDescMapFn = nullptr;
    GetPredDescMapFn = nullptr;
    s_DmShapeTries    = 0;   // 下次加载重新按形状找 datamap
    s_DmShapeResolved = false;
}

// ---- 第百二十一轮(玩家 m04679): 实体指针, 世界精灵的实体遮挡用 ----
// 本地玩家的 C_BaseEntity*: GetLocalPlayer 给索引, GetClientEntity 给实体; 都只做指针校验.
void* GetLocalEntity() {
    if (!g_EngineClient || !GetLocalPlayerFn) return nullptr;
    if (!g_EntityList || !GetClientEntityFn) return nullptr;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetLocalPlayerFn))) return nullptr;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetClientEntityFn))) return nullptr;
    const int localIdx = GetLocalPlayerFn(g_EngineClient);
    if (localIdx < 1) return nullptr;
    void* ent = GetClientEntityFn(g_EntityList, localIdx);
    if (!ent || !IsReadablePtr(ent)) return nullptr;
    return ent;
}


// ---- 第百三十三轮(玩家 m08419 / m08453 / m08469): 客户端实体成员按名字反查 ----
// SAR 的 sar_hud_velang 走的是服务端 IEntityInfo::GetAbsVelocity()(public\game\server\ientityinfo.h:68),
// 那是游戏 DLL 里的 C++ 方法, 客户端插件调不到. 客户端实体上同一个量叫 m_vecAbsVelocity,
// 而 client.dll 给自己留了一张 dataDesc 表: 每项 60 字节, +0 字段类型 / +4 名字指针 / +8 成员偏移
// (本 build: m_vecAbsVelocity 0x90, m_vecViewOffset 0xFC, m_bDucked 0x78, m_iFOV 0x1578).
// 表项里存的是名字串的绝对地址 ⇒ 运行时就地找"字符串 -> 指向它的表项", 一个偏移都不写死,
// 换 build 照旧成立; 找不到就返回 false, 调用方退回自己推的那套(绝不影响原有行为).
namespace {

struct DataMemberCache {
    const char* name;
    int         off;
    int         state;   // 0 = 没找过, 1 = 找到了, -1 = 这个 build 里没有
};

DataMemberCache s_DataMemberCache[] = {
    { "m_vecAbsVelocity", 0, 0 },
    { "m_vecViewOffset",  0, 0 },
    { "m_bDucked",        0, 0 },
    { "m_iFOV",           0, 0 },
};

bool ModuleImage(const char* module, unsigned char** outBase, size_t* outSize) {
    HMODULE h = GetModuleHandleA(module);
    if (!h) return false;
    unsigned char* base = reinterpret_cast<unsigned char*>(h);
    const IMAGE_DOS_HEADER* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const IMAGE_NT_HEADERS32* nt =
        reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
    if (nt->OptionalHeader.SizeOfImage < 0x1000) return false;
    *outBase = base;
    *outSize = nt->OptionalHeader.SizeOfImage;
    return true;
}

// 尾部必须是 '\0': 否则 "m_vecVelocity" 会命中 "m_vecVelocity[0]" 这种前缀
size_t FindExactString(const unsigned char* base, size_t size, const char* s) {
    const size_t n = strlen(s);
    if (n == 0 || size <= n) return (size_t)-1;
    for (size_t i = 0; i + n < size; ++i) {
        if (base[i] != (unsigned char)s[0]) continue;
        if (memcmp(base + i, s, n) != 0) continue;
        if (base[i + n] == 0) return i;
    }
    return (size_t)-1;
}

// 一个"像表项"的东西: 类型 1..16 / 名字指针落在模块镜像里 / 偏移 0..0x2000.
// 表项每 60 字节一条, 所以相邻一条也成立才算数 —— code 段里 push 立即数那种引用
// (实测前一个 dword 是 0x6a1008)连第一条都过不了.
bool DataEntryShapeOk(const unsigned char* b, size_t sz, unsigned int lo, unsigned int hi, size_t at) {
    if (at < 4 || at + 12 > sz) return false;
    int t = 0;
    int o = 0;
    unsigned int np = 0;
    memcpy(&t, b + at, 4);
    memcpy(&np, b + at + 4, 4);
    memcpy(&o, b + at + 8, 4);
    if (t < 1 || t > 16) return false;
    if (o < 0 || o > 0x2000) return false;
    if (np < lo || np >= hi) return false;
    return true;
}

// 名字串 -> 指向它的表项 -> 表项里的 fieldOffset. 只认形状对得上的表项:
// 类型 1..16(fieldtype_t 的有效范围), 偏移 0..0x2000(C_BasePlayer 不到 6 KB).
// code 段里 push 立即数那种引用, 前一个 dword 是指令字节(实测 0x6a1008), 会被这两道闸挡掉.
bool ResolveDataMember(const char* name, int* outOff) {
    const int n = (int)(sizeof(s_DataMemberCache) / sizeof(s_DataMemberCache[0]));
    for (int i = 0; i < n; ++i) {
        DataMemberCache& c = s_DataMemberCache[i];
        if (!c.name || _stricmp(c.name, name) != 0) continue;
        if (c.state == 1) {
            if (outOff) *outOff = c.off;
            return true;
        }
        if (c.state == -1) return false;
        unsigned char* base = nullptr;
        size_t size = 0;
        if (!ModuleImage("client.dll", &base, &size)) { c.state = -1; return false; }
        const size_t at = FindExactString(base, size, name);
        if (at == (size_t)-1) { c.state = -1; return false; }
        const unsigned int va = (unsigned int)(size_t)(base + at);
        const unsigned int imgLo = (unsigned int)(size_t)base;
        const unsigned int imgHi = imgLo + (unsigned int)size;
        for (size_t p = 4; p + 8 <= size; p += 4) {
            unsigned int v = 0;
            memcpy(&v, base + p, 4);
            if (v != va) continue;
            const size_t entry = p - 4;
            if (!DataEntryShapeOk(base, size, imgLo, imgHi, entry)) continue;
            // 名字不能叫 near: windef.h 把 near / far 定义成空宏(16 位遗留), 这里会变成 const bool =
            const bool adjacent =
                (entry >= 60 && DataEntryShapeOk(base, size, imgLo, imgHi, entry - 60)) ||
                DataEntryShapeOk(base, size, imgLo, imgHi, entry + 60);
            if (!adjacent) continue;
            int foff = 0;
            memcpy(&foff, base + p + 4, 4);
            c.off = foff;
            c.state = 1;
            if (outOff) *outOff = foff;
            return true;
        }
        c.state = -1;
        return false;
    }
    return false;
}

} // namespace

// 引擎给的本帧速度(与 sar_hud_velang 同一个量). 读不到 / 不是数字 = false.
bool GetLocalVelocity(float* out) {
    if (!out) return false;
    int off = 0;
    if (!ResolveDataMember("m_vecAbsVelocity", &off)) return false;
    void* ent = GetLocalEntity();
    if (!ent) return false;
    const float* v = reinterpret_cast<const float*>(reinterpret_cast<const char*>(ent) + off);
    if (!IsReadablePtr(v)) return false;
    for (int i = 0; i < 3; ++i) {
        if (!(v[i] == v[i])) return false;
        if (v[i] > 20000.0f || v[i] < -20000.0f) return false;
    }
    out[0] = v[0];
    out[1] = v[1];
    out[2] = v[2];
    return true;
}
// 1..maxclients 里能读到的实体指针(含本地玩家, 调用方自己去重). 返回写进 out 的个数.
int GetPlayerEntities(void** out, int cap) {
    if (!out || cap <= 0) return 0;
    if (!g_EntityList || !GetClientEntityFn) return 0;
    if (!IsExecutablePtr(reinterpret_cast<const void*>(GetClientEntityFn))) return 0;
    int maxClients = 1;
    if (g_EngineClient && GetMaxClientsFn &&
        IsExecutablePtr(reinterpret_cast<const void*>(GetMaxClientsFn))) {
        maxClients = GetMaxClientsFn(g_EngineClient);
    }
    if (maxClients < 1) maxClients = 1;
    if (maxClients > 32) maxClients = 32;
    int n = 0;
    for (int i = 1; i <= maxClients && n < cap; ++i) {
        void* ent = GetClientEntityFn(g_EntityList, i);
        if (!ent || !IsReadablePtr(ent)) continue;
        out[n++] = ent;
    }
    return n;
}

} // namespace p2dmeta
