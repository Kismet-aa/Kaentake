#include "pch.h"
#include "hook.h"
#include "wvs/iteminfo.h"
#include "wvs/tooltip.h"
#include "wvs/clientsocket.h"
#include "wvs/wnd.h"
#include "wvs/secure.h"
#include "ztl/ztl.h"
#include "SetItemInfo.h"
#include <cstdlib>
#include <cstring>
#include <intrin.h>
#include <map>

// ============================================================
// 角色信息面板（CUIUserInfoDetail）增强：
//   1. 悬停其他玩家装备时，发自定义包请求服务端真实属性（scrolls/potential）
//   2. 收包后用真实属性覆盖 WZ 基础属性，显示完整 tooltip
//
// 对应服务端（gms-server PacketCreator.userInfoExResult）：
//   RecvOpcode.USERINFOEX_REQUEST = 0x3716
//   SendOpcode.USERINFOEX_RESULT  = 0x3716
//   编码顺序：type(1) / targetCharID(4) / nItemID(4) / nAnvilItemID(4)
//             / niSTR..niJump(short) / nRUC(byte)
// ============================================================

// ---- GW_ItemSlotEquip 加密字段偏移（Angel build，见 tooltip.cpp / iteminfo.h）----
// nRUC  @0x28 = ZtlSecurePacked<unsigned char>  (pack1: uchar at[2]+uint cs)
// niXXX @0x34 = ZtlSecure<short>  (short at[2]+uint cs, 每字段 8 字节)
// 游戏读取时走 ZtlSecureFuse：value = v1 ^ v2（short 时无旋转），并校验 cs。
// 因此：
//   1. 不能直接写裸 short/char —— 只覆盖 at[0]，at[1]/cs 仍是垃圾，游戏解出乱码；
//   2. 不能用 MEMBER_AT(ZtlSecure<short>,...).set(value) —— setter 形参是
//      const ZtlSecure<short>&，short 无法隐式转换（C2665）；
//   3. secure.h 里 ZtlSecure::operator= 写的是 ZtlSecureTear(at, t)，t 未定义，
//      该运算符从未被用过，不能依赖。
// 这里按 ZtlSecureTear 算法手写加密写入。
static const unsigned int kOff_nRUC    = 0x28;
static const unsigned int kOff_niSTR   = 0x34;
static const unsigned int kOff_niDEX   = 0x3C;
static const unsigned int kOff_niINT   = 0x44;
static const unsigned int kOff_niLUK   = 0x4C;
static const unsigned int kOff_niMaxHP = 0x54;
static const unsigned int kOff_niMaxMP = 0x5C;
static const unsigned int kOff_niPAD   = 0x64;
static const unsigned int kOff_niMAD   = 0x6C;
static const unsigned int kOff_niPDD   = 0x74;
static const unsigned int kOff_niMDD   = 0x7C;
static const unsigned int kOff_niACC   = 0x84;
static const unsigned int kOff_niEVA   = 0x8C;
static const unsigned int kOff_niCraft = 0x94;
static const unsigned int kOff_niSpeed = 0x9C;
static const unsigned int kOff_niJump  = 0xA4;

// 写 ZtlSecure<short>：at[0]=rand, at[1]=value^rand, cs=校验和
static void WriteSecShort(void* pItemSlot, unsigned int nOffset, short nValue) {
    unsigned char* pAt = reinterpret_cast<unsigned char*>(pItemSlot) + nOffset;
    const unsigned char* pVal = reinterpret_cast<const unsigned char*>(&nValue);
    unsigned int uChecksum = 0xBAADF00D;
    for (int i = 0; i < 2; ++i) {
        unsigned char v1 = static_cast<unsigned char>(rand());
        unsigned char v2 = static_cast<unsigned char>(pVal[i] ^ v1);
        pAt[i] = v1;
        pAt[2 + i] = v2;
        uChecksum = v2 + _rotr(v1 ^ uChecksum, 5);
    }
    memcpy(pAt + 4, &uChecksum, sizeof(uChecksum));
}

// 写 ZtlSecurePacked<unsigned char>：pack(1)，cs 未对齐用 memcpy
static void WriteSecByte(void* pItemSlot, unsigned int nOffset, unsigned char nValue) {
    unsigned char* pAt = reinterpret_cast<unsigned char*>(pItemSlot) + nOffset;
    unsigned char v1 = static_cast<unsigned char>(rand());
    unsigned char v2 = static_cast<unsigned char>(nValue ^ v1);
    pAt[0] = v1;
    pAt[1] = v2;
    unsigned int uChecksum = v2 + _rotr(v1 ^ 0xBAADF00Du, 5);
    memcpy(pAt + 2, &uChecksum, sizeof(uChecksum));
}

// ---- 服务端返回的装备真实属性（与 userInfoExResult 编码一致）----
struct GW_ItemEquipUI {
    void clear() {
        targetCharID = -1; nItemID = 0; nAnvilItemID = 0;
        niSTR = niDEX = niINT = niLUK = 0;
        niMaxHP = niMaxMP = 0; niPAD = niMAD = niPDD = niMDD = 0;
        niACC = niEVA = niCraft = niSpeed = niJump = 0; nRUC = 0;
    }
    int targetCharID = -1;
    int nItemID = 0;
    int nAnvilItemID = 0;
    short niSTR = 0, niDEX = 0, niINT = 0, niLUK = 0;
    short niMaxHP = 0, niMaxMP = 0;
    short niPAD = 0, niMAD = 0, niPDD = 0, niMDD = 0;
    short niACC = 0, niEVA = 0, niCraft = 0, niSpeed = 0, niJump = 0;
    unsigned char nRUC = 0;
};

// ---- CClientSocket（SendPacket 0x49637B）----
class CClientSocketUI : public TSingleton<CClientSocketUI, 0x00BE7914> {
public:
    void SendPacket(const COutPacket& packet) {
        reinterpret_cast<void(__thiscall*)(CClientSocketUI*, const COutPacket&)>(0x0049637B)(this, packet);
    }
};

// ---- 目标类与 hook ----
class CUIUserInfoDetailUI {
public:
    MEMBER_HOOK(int, 0x00424446, CWnd_OnMouseMove, int x, int y)
    MEMBER_HOOK(void*, 0x008FD4C0, Draw, int arg0)
    MEMBER_HOOK(void, 0x008FF36F, DestructorOnCreate)
};

// 全局状态
static bool g_bIfCreate = false;
static int g_nLastEquipRow = -1;
static GW_ItemEquipUI g_stItemEquip;
// 发包去重限流
static int g_nLastReqCharID = -1;
static int g_nLastReqItemID = 0;
static DWORD g_dwLastReqTick = 0;
// 每次打开面板只打一次诊断日志
static bool g_bDiagLogged = false;
// 服务端下发的被查看玩家套装件数缓存（0x3716 回包套装块解析，setId->件数）
// [2026-09-23] Intentional leak: as a plain static this std::map registers a destructor that
//   runs during DLL_PROCESS_DETACH, and THAT is where the client died
//   (VEH: ACCESS_VIOLATION at kaentake.dll+0x98470 == the thunk for g_targetSetCounts,
//   called from ucrtbase's exit table via dllmain_crt_process_detach; ecx was garbage, so the
//   teardown walked a corrupt/freed node). Allocating it once and never freeing it removes the
//   teardown entirely - behaviour is identical, we just leak a few KB at process exit.
static std::map<int, int>& g_targetSetCounts = *new std::map<int, int>();
static int g_targetSetCharID = -1;

// tooltip 相关（BurgerKing 参考实现已验证，Angel 同 build）
static auto CItemInfo_GetItemSlot = reinterpret_cast<void* (__thiscall*)(void*, void*, int)>(0x005D5D95);
static auto ItemToolTipParam_ctor = reinterpret_cast<void(__thiscall*)(void*)>(0x00483EED);
static auto _TSecTypeGetData = reinterpret_cast<int(__thiscall*)(void*, int)>(0x0042873D);
static auto _sub_64BCCC = reinterpret_cast<void* (__thiscall*)(void*, int)>(0x0064BCCC);
static auto _sub_64B1A1 = reinterpret_cast<int(__thiscall*)(void*)>(0x0064B1A1);
// [2026-09-27 关键修复] CUIToolTip 实际对象大小 >= 0x450（ctor 初始化到 +0x44C，
//   Clear 写 +0x420）；全项目其它模块统一用 0x600 缓冲（cashshopwnd/worldmapinfo/
//   damageskin）。本文件此前只有 0x280 —— 每次"查看他人装备"悬停（ctor/Clear/Show）
//   都会把 g_tooltipMem 之后约 0x1D0 字节的相邻静态变量写零，破坏其它模块状态：
//   实测 = 查看他人装备后贴图成片消失、几秒后渲染路径（WzFlashRenderer/GR2D）崩。
static char g_tooltipMem[0x600] = {};
static bool g_bToolTipInit = false;
static bool g_bToolTipShown = false;
static auto _CUIToolTip_ctor = reinterpret_cast<void(__thiscall*)(void*)>(0x008E49B5);
static auto _CUIToolTip_Clear = reinterpret_cast<void(__thiscall*)(void*)>(0x008E6E23);
static auto _CUIToolTip_Show = reinterpret_cast<void(__thiscall*)(
    void*, int, int, void*, void*, int, int, int, unsigned int)>(0x008F5B20);

// ---- 发包：请求某玩家某件装备的真实属性 ----
void SendUserInfoExRequest(int charID, int itemID) {
    CClientSocketUI* pSock = CClientSocketUI::GetInstance();
    if (!pSock) {
        return;
    }
    COutPacket p(0x3716);
    p.Encode1(1);          // type=1
    p.Encode4(charID);
    p.Encode4(itemID);
    pSock->SendPacket(p);
}

// ---- 收包：处理 0x3716 USERINFOEX_RESULT（由 PacketDispatcher 调用）----
void UserInfoEx_HandleInbound(CInPacket* p) {
    if (!p) {
        return;
    }
    size_t off = p->GetOffset();
    unsigned short op = p->Peek2Public();
    if (op != 0x3716) {
        return;
    }
    p->SetOffset(off + 2);
    unsigned char type = p->Decode<unsigned char>();
    if (type != 1) {
        return;
    }
    g_stItemEquip.clear();
    g_stItemEquip.targetCharID = p->Decode<int>();
    g_stItemEquip.nItemID = p->Decode<int>();
    g_stItemEquip.nAnvilItemID = p->Decode<int>();
    g_stItemEquip.niSTR = p->Decode<short>();
    g_stItemEquip.niDEX = p->Decode<short>();
    g_stItemEquip.niINT = p->Decode<short>();
    g_stItemEquip.niLUK = p->Decode<short>();
    g_stItemEquip.niMaxHP = p->Decode<short>();
    g_stItemEquip.niMaxMP = p->Decode<short>();
    g_stItemEquip.niPAD = p->Decode<short>();
    g_stItemEquip.niMAD = p->Decode<short>();
    g_stItemEquip.niPDD = p->Decode<short>();
    g_stItemEquip.niMDD = p->Decode<short>();
    g_stItemEquip.niACC = p->Decode<short>();
    g_stItemEquip.niEVA = p->Decode<short>();
    g_stItemEquip.niCraft = p->Decode<short>();
    g_stItemEquip.niSpeed = p->Decode<short>();
    g_stItemEquip.niJump = p->Decode<short>();
    g_stItemEquip.nRUC = p->Decode<unsigned char>();
    LOG_INFO("[UserInfoDetail] inbound charID=%d itemID=%d STR=%d DEX=%d PAD=%d RUC=%d",
             g_stItemEquip.targetCharID, g_stItemEquip.nItemID,
             g_stItemEquip.niSTR, g_stItemEquip.niDEX, g_stItemEquip.niPAD,
             (int)g_stItemEquip.nRUC);

    // 解析末尾套装块：setCount(int) + 每条{setId(int), count(int)}
    // 仅当回包 charID 与目标一致时更新缓存，避免脏覆盖。
    // CanRead 保护：旧服务端未下发套装块时 setCount 读 0，不越界。
    if (g_stItemEquip.targetCharID != g_targetSetCharID) {
        g_targetSetCounts.clear();
        g_targetSetCharID = g_stItemEquip.targetCharID;
    }
    int setCount = 0;
    if (p->CanRead(4)) {
        setCount = p->Decode<int>();
    }
    for (int i = 0; i < setCount && i < 64; ++i) {
        if (!p->CanRead(8)) break;
        int setId = p->Decode<int>();
        int cnt = p->Decode<int>();
        if (setId > 0 && cnt >= 0) {
            g_targetSetCounts[setId] = cnt;
        }
    }
    LOG_INFO("[UserInfoDetail] target setCount=%d (charID=%d)", setCount, g_targetSetCharID);
}

// 查看他人时查询服务端下发的套装件数（查不到返回 -1）
int UID_GetTargetSetCount(int setId) {
    auto it = g_targetSetCounts.find(setId);
    if (it == g_targetSetCounts.end()) return -1;
    return it->second;
}

// ---- Draw hook：标记面板打开 ----
// 关键：Draw 每帧都会被调用，这里绝不能清空 g_stItemEquip！
// 旧版在此无条件 clear()，服务端回包刚存进来就被下一帧抹掉，
// OnMouseMove 里 g_stItemEquip.nItemID == itemID 永远不成立 -> 属性覆盖从不执行。
// 只在面板"由关变开"的那一帧做一次初始化。
void* CUIUserInfoDetailUI::Draw_hook(int arg0) {
    if (!g_bIfCreate) {
        g_bIfCreate = true;
        g_bDiagLogged = false;
        g_nLastEquipRow = -1;
        g_nLastReqCharID = -1;
        g_nLastReqItemID = 0;
        g_dwLastReqTick = 0;
        g_stItemEquip.clear();
    }
    return Draw(this, arg0);
}

// ---- 析构 hook：面板关闭，清理状态 ----
void CUIUserInfoDetailUI::DestructorOnCreate_hook() {
    __try {
        if (g_bToolTipShown) {
            _CUIToolTip_Clear(g_tooltipMem);
            g_bToolTipShown = false;
        }
        g_nLastEquipRow = -1;
        g_nLastReqCharID = -1;
        g_nLastReqItemID = 0;
        g_dwLastReqTick = 0;
        g_bDiagLogged = false;
        g_bIfCreate = false;
        g_targetSetCounts.clear();
        g_targetSetCharID = -1;
        DestructorOnCreate(this);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("[UserInfoDetail] DestructorOnCreate SEH catch: code=0x%08X", GetExceptionCode());
    }
}

// ---- OnMouseMove hook：检测悬停装备行，请求真实属性并显示 tooltip ----
int CUIUserInfoDetailUI::CWnd_OnMouseMove_hook(int x, int y) {
    int ret = CWnd_OnMouseMove(this, x, y);
    if (!g_bIfCreate) {
        return ret;
    }
    __try {
        // 被查看玩家的 CWvsContext + 装备 itemID 数组 + charID
        // TODO: 0x00BEDCCC 是写死 RVA（参考实现白名单，仅本 build 验证），违反项目铁律，
        //       待用特征码定位 CWvsContext 单例替换。
        DWORD dwCtx = *(DWORD*)0x00BEDCCC;
        if (!dwCtx || IsBadReadPtr((void*)dwCtx, 0x800)) {
            if (!g_bDiagLogged) {
                g_bDiagLogged = true;
                LOG_ERROR("[UserInfoDetail] CWvsContext @0x00BEDCCC invalid (dwCtx=0x%08X) - degraded", dwCtx);
            }
            goto done;
        }
        BYTE* pEquipArray = *(BYTE**)(dwCtx + 1796);
        if (!pEquipArray || IsBadReadPtr(pEquipArray - 4, 4)) {
            goto done;
        }
        int equipCount = *(int*)(pEquipArray - 4);
        if (equipCount <= 0 || equipCount > 256) {
            goto done;
        }
        // 只校验实际用到的元素范围（旧版固定 12*256=3072 字节，数组靠近页边界会整体误判）
        if (IsBadReadPtr(pEquipArray, 12 * equipCount)) {
            goto done;
        }
        int targetCharID = *(DWORD*)(dwCtx + 1636);

        // 滚动偏移
        void* pDetail = (char*)this - 4;
        void* pScrollCtrl = _sub_64BCCC((char*)pDetail + 0x74, 0);
        if (!pScrollCtrl) {
            goto done;
        }
        int scrollOffset = _sub_64B1A1(pScrollCtrl);

        // 每次打开面板只打一次，用于定位"毫无效果"卡在哪一层
        if (!g_bDiagLogged) {
            g_bDiagLogged = true;
            LOG_INFO("[UserInfoDetail] ctx=0x%08X equipCount=%d targetCharID=%d scroll=%d",
                     dwCtx, equipCount, targetCharID, scrollOffset);
        }

        for (int k = 0; k < 3; k++) {
            int yTop = 40 * k + 32;
            if (x < 17 || x > 49 || y < yTop || y > yTop + 32) {
                if (g_bToolTipShown) {
                    _CUIToolTip_Clear(g_tooltipMem);
                    g_bToolTipShown = false;
                }
                continue;
            }
            int realRow = scrollOffset + k;
            if (realRow < 0 || realRow >= equipCount) {
                goto done;
            }
            g_nLastEquipRow = realRow;

            int itemID = _TSecTypeGetData(pEquipArray + 12 * realRow, 0);
            if (itemID == 0) {
                goto done;
            }

            // 构造 GW_ItemSlotBase*（WZ 共享模板，只读，绝不写它以免污染全局）
            // 判定流程（查看他人装备属性）：
            //   1) 自己的开关(bAllowViewEquip)关闭 -> 不请求、不显示任何属性（只左侧"穿戴了什么"列表）
            //   2) 自己开启 -> 向服务器请求被查看者是否允许(isAllowViewEquip)
            //   3) 双方都开启(收到真实属性) -> 显示真实属性
            //   4) 任一关闭(自己关 / 对方不允许服务器回全0) -> 不显示属性
            const bool bAllowViewEquip = IsAllowViewEquip();
            unsigned char zrefBuf[8] = {};
            CItemInfo_GetItemSlot(CItemInfo::GetInstance(), zrefBuf, itemID);
            void* pItemSlot = *reinterpret_cast<void**>(zrefBuf + 4);
            if (!pItemSlot) {
                goto done;
            }

            // 已收到该装备回包（仅自己开启时才会发请求并收到；对方不允许则字段全0）
            const bool bGotReal = (g_stItemEquip.nItemID == itemID);

            // 自己开启 且 已收到包 -> 把真实属性(或对方不允许的全0)写到独立副本
            void* pShowSlot = pItemSlot;
            unsigned char showBuf[0x200];
            if (bAllowViewEquip && bGotReal) {
                memcpy(showBuf, pItemSlot, sizeof(showBuf));
                pShowSlot = showBuf;
                WriteSecShort(pShowSlot, kOff_niSTR, g_stItemEquip.niSTR);
                WriteSecShort(pShowSlot, kOff_niDEX, g_stItemEquip.niDEX);
                WriteSecShort(pShowSlot, kOff_niINT, g_stItemEquip.niINT);
                WriteSecShort(pShowSlot, kOff_niLUK, g_stItemEquip.niLUK);
                WriteSecShort(pShowSlot, kOff_niMaxHP, g_stItemEquip.niMaxHP);
                WriteSecShort(pShowSlot, kOff_niMaxMP, g_stItemEquip.niMaxMP);
                WriteSecShort(pShowSlot, kOff_niPAD, g_stItemEquip.niPAD);
                WriteSecShort(pShowSlot, kOff_niMAD, g_stItemEquip.niMAD);
                WriteSecShort(pShowSlot, kOff_niPDD, g_stItemEquip.niPDD);
                WriteSecShort(pShowSlot, kOff_niMDD, g_stItemEquip.niMDD);
                WriteSecShort(pShowSlot, kOff_niACC, g_stItemEquip.niACC);
                WriteSecShort(pShowSlot, kOff_niEVA, g_stItemEquip.niEVA);
                WriteSecShort(pShowSlot, kOff_niCraft, g_stItemEquip.niCraft);
                WriteSecShort(pShowSlot, kOff_niSpeed, g_stItemEquip.niSpeed);
                WriteSecShort(pShowSlot, kOff_niJump, g_stItemEquip.niJump);
                WriteSecByte(pShowSlot, kOff_nRUC, g_stItemEquip.nRUC);
            }

            // 自己开启才发请求（限流）
            if (bAllowViewEquip) {
                DWORD dwNow = GetTickCount();
                if (targetCharID != g_nLastReqCharID || itemID != g_nLastReqItemID ||
                    dwNow - g_dwLastReqTick > 1000) {
                    g_nLastReqCharID = targetCharID;
                    g_nLastReqItemID = itemID;
                    g_dwLastReqTick = dwNow;
                    SendUserInfoExRequest(targetCharID, itemID);
                    LOG_INFO("[UserInfoDetail] request charID=%d itemID=%d row=%d",
                             targetCharID, itemID, realRow);
                }
            }

            // 仅当"自己开启 且 已收到包"才显示属性 tooltip；否则不显示（只左侧穿戴列表）
            if (bAllowViewEquip && bGotReal) {
                if (!g_bToolTipInit) {
                    memset(g_tooltipMem, 0, sizeof(g_tooltipMem));
                    _CUIToolTip_ctor(g_tooltipMem);
                    g_bToolTipInit = true;
                }
                _CUIToolTip_Clear(g_tooltipMem);

                void** vtable = *(void***)this;
                auto getAbsLeft = (int(__thiscall*)(void*))vtable[11];
                auto getAbsTop = (int(__thiscall*)(void*))vtable[12];
                int nAbsLeft = getAbsLeft(this);
                int nAbsTop = getAbsTop(this);
                int nX = nAbsLeft + x + 20;
                int nY = nAbsTop + y + 20;

                unsigned char paramBuf[0x2C] = {};
                ItemToolTipParam_ctor(paramBuf);
                _CUIToolTip_Show(g_tooltipMem, nX, nY, pShowSlot, paramBuf, 0, 1, 0, 0);
                g_bToolTipShown = true;
            } else {
                if (g_bToolTipShown) {
                    _CUIToolTip_Clear(g_tooltipMem);
                    g_bToolTipShown = false;
                }
            }
            return ret;

        }

    done:
        // 注意：不要在这里 clear() 缓存的服务端属性。
        // 鼠标移出槽位就清空的话，回包数据会被立刻丢掉，下次悬停又得等一轮，
        // 表现同样是"没效果"。只清 tooltip 与行号。
        if (g_bToolTipShown) {
            _CUIToolTip_Clear(g_tooltipMem);
            g_bToolTipShown = false;
        }
        g_nLastEquipRow = -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        DWORD dwCode = GetExceptionCode();
        LOG_ERROR("[UserInfoDetail] OnMouseMove SEH catch: code=0x%08X (degraded, no crash)", dwCode);
        if (g_bToolTipShown) {
            _CUIToolTip_Clear(g_tooltipMem);
            g_bToolTipShown = false;
        }
        g_nLastEquipRow = -1;
        g_stItemEquip.clear();
    }
    return ret;
}

// ---- 查看他人窗口：套装件数按被查看者统计（SetItemInfo.cpp 调用）----
// g_bIfCreate 为 true 表示 CUIUserInfoDetail 面板打开（查看他人），此时
// 套装面板统计的应是"被查看者"身上的件数，而非自己（0x00BE7918）。
bool UID_IsViewingOtherUser() {
    return g_bIfCreate;
}

// 遍历 dword_BEDCCC(CUIUserInfo) 的装备数组(dwCtx+1796)，统计套装 itemIds 命中件数。
// 与 OnMouseMove_hook 相同的读取方式：TSecType<int> 经 _TSecTypeGetData 解码。
SetItemRuntimeData UID_GetTargetSetRuntime(const SetItemData* pSet) {
    SetItemRuntimeData rt;
    if (!pSet) return rt;
    rt.pSet = pSet;
    DWORD dwCtx = *(DWORD*)0x00BEDCCC;
    if (!dwCtx || IsBadReadPtr((void*)dwCtx, 0x800)) return rt;
    BYTE* pEquipArray = *(BYTE**)(dwCtx + 1796);
    if (!pEquipArray || IsBadReadPtr(pEquipArray - 4, 4)) return rt;
    int equipCount = *(int*)(pEquipArray - 4);
    if (equipCount <= 0 || equipCount > 256) return rt;
    if (IsBadReadPtr(pEquipArray, 12 * equipCount)) return rt;
    for (int i = 0; i < equipCount; ++i) {
        int itemID = _TSecTypeGetData(pEquipArray + 12 * i, 0);
        for (int sid : pSet->itemIds) {
            if (itemID == sid) {
                rt.nEquippedCount++;
                rt.equippedItemIds.insert(sid);
                break;
            }
        }
    }
    LOG_INFO("[UserInfoDetail] UID target ctx=0x%08X equipCount=%d matched=%d set=%d",
             dwCtx, equipCount, rt.nEquippedCount, pSet->setId);
    return rt;
}

void AttachUIUserInfoDetail() {
    ATTACH_HOOK(CUIUserInfoDetailUI::CWnd_OnMouseMove, CUIUserInfoDetailUI::CWnd_OnMouseMove_hook);
    ATTACH_HOOK(CUIUserInfoDetailUI::DestructorOnCreate, CUIUserInfoDetailUI::DestructorOnCreate_hook);
    ATTACH_HOOK(CUIUserInfoDetailUI::Draw, CUIUserInfoDetailUI::Draw_hook);
    LOG_INFO("[UserInfoDetail] CUIUserInfoDetail hooks attached");
}
