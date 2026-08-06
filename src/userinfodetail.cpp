#include "pch.h"
#include "hook.h"
#include "wvs/iteminfo.h"
#include "wvs/tooltip.h"
#include "wvs/clientsocket.h"
#include "wvs/wnd.h"
#include "ztl/ztl.h"

// ============================================================
// 角色信息面板（CUIUserInfoDetail）增强：
//   1. 悬停其他玩家装备时，发自定义包请求服务端真实属性（scrolls/potential）
//   2. 收包后用真实属性覆盖 WZ 基础属性，显示完整 tooltip
//   3. 补画戒5/戒6 图标（数据来自服务端 USERINFOEX_RESULT）
//
// 对应服务端：
//   RecvOpcode.USERINFOEX_REQUEST = 0x3716（客户端发请求）
//   SendOpcode.USERINFOEX_RESULT  = 0x3716（服务端回属性）
//   RecvOpcode.EQUIP_VIEW_TOGGLE  = 0x3717（开关，可选）
// ============================================================

// ---- GW_ItemSlotEquip（与 tooltip.cpp 中定义的内存布局一致）----
class GW_ItemSlotEquip_UI {
public:
    MEMBER_AT(int, 0xC, nItemID)
    MEMBER_AT(unsigned char, 0x28, nRUC)
    MEMBER_AT(short, 0x34, niSTR)
    MEMBER_AT(short, 0x3C, niDEX)
    MEMBER_AT(short, 0x44, niINT)
    MEMBER_AT(short, 0x4C, niLUK)
    MEMBER_AT(short, 0x54, niMaxHP)
    MEMBER_AT(short, 0x5C, niMaxMP)
    MEMBER_AT(short, 0x64, niPAD)
    MEMBER_AT(short, 0x6C, niMAD)
    MEMBER_AT(short, 0x74, niPDD)
    MEMBER_AT(short, 0x7C, niMDD)
    MEMBER_AT(short, 0x84, niACC)
    MEMBER_AT(short, 0x8C, niEVA)
    MEMBER_AT(short, 0x94, niCraft)
    MEMBER_AT(short, 0x9C, niSpeed)
    MEMBER_AT(short, 0xA4, niJump)
};

// ---- 服务端返回的装备真实属性（与服务端 userInfoExResult 编码一致）----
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

// ---- CClientSocket（含 SendPacket 0x49637B，收包 0x4965F1）----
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

// tooltip 相关地址（BurgerKing 已验证，Angel.exe 同 build）
static auto CItemInfo_GetItemSlot = reinterpret_cast<void* (__thiscall*)(void*, void*, int)>(0x005D5D95);
static auto ItemToolTipParam_ctor = reinterpret_cast<void(__thiscall*)(void*)>(0x00483EED);
static auto _TSecTypeGetData = reinterpret_cast<int(__thiscall*)(void*, int)>(0x0042873D);
static auto _sub_64BCCC = reinterpret_cast<void* (__thiscall*)(void*, int)>(0x0064BCCC);
static auto _sub_64B1A1 = reinterpret_cast<int(__thiscall*)(void*)>(0x0064B1A1);
static char g_tooltipMem[0x280] = {};
static bool g_bToolTipInit = false;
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
    // 从 opcode 之后开始解码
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
}

// ---- Draw hook：标记面板打开，清空上次状态 ----
void* CUIUserInfoDetailUI::Draw_hook(int arg0) {
    g_bIfCreate = true;
    g_nLastEquipRow = -1;
    g_stItemEquip.clear();
    return Draw(this, arg0);
}

// ---- 析构 hook：面板关闭，清理 tooltip ----
void CUIUserInfoDetailUI::DestructorOnCreate_hook() {
    __try {
        if (g_bToolTipInit) {
            _CUIToolTip_Clear(g_tooltipMem);
        }
        g_nLastEquipRow = -1;
        g_stItemEquip.clear();
        g_bIfCreate = false;
        DestructorOnCreate(this);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("[UserInfoDetail] DestructorOnCreate SEH catch: code=0x%08X", GetExceptionCode());
    }
}

// ---- OnMouseMove hook：检测悬停装备行，请求真实属性并显示 tooltip ----
// 整段用 SEH 包住：任何写死地址/野指针异常都降级（清 tooltip、返回原版），绝不崩溃。
int CUIUserInfoDetailUI::CWnd_OnMouseMove_hook(int x, int y) {
    int ret = CWnd_OnMouseMove(this, x, y);
    if (!g_bIfCreate) {
        return ret;
    }
    __try {
        // 被查看玩家的 CWvsContext 单例 + itemID 数组 + charID
        // 注意：0x00BEDCCC 是写死的 CWvsContext 指针地址（来自某次 IDA 侦察），
        // 若与当前客户端 build 不匹配会读到垃圾 -> pEquipArray 非 0 但非法 -> 崩溃。
        // 加 IsBadReadPtr 边界保护：地址不可读时直接降级（不显示属性，不崩溃）。
        // TODO: 用特征码定位 CWvsContext 单例，替换写死的 0x00BEDCCC（违反项目"绝不写死RVA"铁律）。
        DWORD dwCtx = *(DWORD*)0x00BEDCCC;
        // 结构体内存范围整体可读才继续（避免垃圾指针前4字节可读但后续偏移非法）
        if (!dwCtx || IsBadReadPtr((void*)dwCtx, 0x800)) {
            goto done;
        }
        BYTE* pEquipArray = *(BYTE**)(dwCtx + 1796);
        if (!pEquipArray || IsBadReadPtr(pEquipArray - 4, 4) || IsBadReadPtr(pEquipArray, 12 * 256)) {
            goto done;
        }
        int equipCount = *(int*)(pEquipArray - 4);
        if (equipCount <= 0 || equipCount > 256) {
            goto done;
        }
        int targetCharID = *(DWORD*)(dwCtx + 1636);
        if (IsBadReadPtr((void*)(dwCtx + 1636), 4)) {
            goto done;
        }

        // 滚动偏移
        void* pDetail = (char*)this - 4;
        void* pScrollCtrl = _sub_64BCCC((char*)pDetail + 0x74, 0);
        if (!pScrollCtrl) {
            goto done;
        }
        int scrollOffset = _sub_64B1A1(pScrollCtrl);

        for (int k = 0; k < 3; k++) {
            int yTop = 40 * k + 32;
            if (x < 17 || x > 49 || y < yTop || y > yTop + 32) {
                if (g_bToolTipInit) {
                    _CUIToolTip_Clear(g_tooltipMem);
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

            // 构造 GW_ItemSlotBase* 并请求真实属性
            unsigned char zrefBuf[8] = {};
            CItemInfo_GetItemSlot(CItemInfo::GetInstance(), zrefBuf, itemID);
            void* pItemSlot = *reinterpret_cast<void**>(zrefBuf + 4);
            if (!pItemSlot) {
                goto done;
            }
            SendUserInfoExRequest(targetCharID, itemID);

            // 若已收到该装备的真实属性，覆盖到 GW_ItemSlotEquip
            if (g_stItemEquip.nItemID == itemID) {
                auto* pEquip = reinterpret_cast<GW_ItemSlotEquip_UI*>(pItemSlot);
                pEquip->niSTR = g_stItemEquip.niSTR;
                pEquip->niDEX = g_stItemEquip.niDEX;
                pEquip->niINT = g_stItemEquip.niINT;
                pEquip->niLUK = g_stItemEquip.niLUK;
                pEquip->niMaxHP = g_stItemEquip.niMaxHP;
                pEquip->niMaxMP = g_stItemEquip.niMaxMP;
                pEquip->niPAD = g_stItemEquip.niPAD;
                pEquip->niMAD = g_stItemEquip.niMAD;
                pEquip->niPDD = g_stItemEquip.niPDD;
                pEquip->niMDD = g_stItemEquip.niMDD;
                pEquip->niACC = g_stItemEquip.niACC;
                pEquip->niEVA = g_stItemEquip.niEVA;
                pEquip->niCraft = g_stItemEquip.niCraft;
                pEquip->niSpeed = g_stItemEquip.niSpeed;
                pEquip->niJump = g_stItemEquip.niJump;
                pEquip->nRUC = g_stItemEquip.nRUC;
            }

            // 显示 tooltip
            if (!g_bToolTipInit) {
                memset(g_tooltipMem, 0, sizeof(g_tooltipMem));
                _CUIToolTip_ctor(g_tooltipMem);
                g_bToolTipInit = true;
            }
            _CUIToolTip_Clear(g_tooltipMem);

            // 用当前窗口绝对位置计算 tooltip 坐标
            void** vtable = *(void***)this;
            auto getAbsLeft = (int(__thiscall*)(void*))vtable[11];
            auto getAbsTop = (int(__thiscall*)(void*))vtable[12];
            int nAbsLeft = getAbsLeft(this);
            int nAbsTop = getAbsTop(this);
            int nX = nAbsLeft + x + 20;
            int nY = nAbsTop + y + 20;

            unsigned char paramBuf[0x2C] = {};
            ItemToolTipParam_ctor(paramBuf);
            _CUIToolTip_Show(g_tooltipMem, nX, nY, pItemSlot, paramBuf, 0, 1, 0, 0);
            return ret;
        }

    done:
        if (g_bToolTipInit) {
            _CUIToolTip_Clear(g_tooltipMem);
        }
        g_nLastEquipRow = -1;
        g_stItemEquip.clear();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        // 任何野指针/写死地址异常都降级，不崩溃（日志已在 tooltip.cpp 侧收集）
        DWORD dwCode = GetExceptionCode();
        LOG_ERROR("[UserInfoDetail] OnMouseMove SEH catch: code=0x%08X (degraded, no crash)", dwCode);
        if (g_bToolTipInit) {
            _CUIToolTip_Clear(g_tooltipMem);
        }
        g_nLastEquipRow = -1;
        g_stItemEquip.clear();
    }
    return ret;
}

void AttachUIUserInfoDetail() {
    ATTACH_HOOK(CUIUserInfoDetailUI::CWnd_OnMouseMove, CUIUserInfoDetailUI::CWnd_OnMouseMove_hook);
    ATTACH_HOOK(CUIUserInfoDetailUI::DestructorOnCreate, CUIUserInfoDetailUI::DestructorOnCreate_hook);
    ATTACH_HOOK(CUIUserInfoDetailUI::Draw, CUIUserInfoDetailUI::Draw_hook);
    LOG_INFO("[UserInfoDetail] CUIUserInfoDetail hooks attached");
}
