#include "pch.h"
#include "hook.h"
#include "wvs/tempstat.h"
#include "wvs/statusbar.h"
#include "wvs/util.h"
#include "ztl/ztl.h"


static IWzPropertyPtr g_pPropSecond;

void DrawDuration(IWzCanvasPtr pCanvas, int nSeconds, int nX = 0, int nY = 0) {
    // only draw the seconds countdown when <= 60s remain (no minute display)
    if (nSeconds <= 0 || nSeconds > 60) {
        return;
    }
    if (!g_pPropSecond) {
        g_pPropSecond = get_rm()->GetObjectA(L"UI/UIWindow.img/SkillCooldownNumber/2").GetUnknown();
    }
    int nValue = nSeconds;
    int nOffsetX = nValue >= 10 ? 6 : 11;
    int nOffsetY = 10;
    // draw_number_by_image(pCanvas, nOffsetX, nOffsetY, nValue, g_pPropSecond, 0);
    reinterpret_cast<int(__cdecl*)(IWzCanvasPtr, int, int, int, IWzPropertyPtr, int)>(0x00988345)(pCanvas, nX + nOffsetX, nY + nOffsetY, nValue, g_pPropSecond, 0);
}


static auto TEMPORARY_STAT__UpdateShadowIndex = 0x007B44F4;
void __fastcall TEMPORARY_STAT__UpdateShadowIndex_hook(CTemporaryStatView::TEMPORARY_STAT* pThis, void* _EDX) {
    if (pThis->bNoShadow) {
        return;
    }
    int nSeconds = pThis->tLeft / 1000;
    if (nSeconds == pThis->nIndexShadow) {
        return;
    }
    pThis->nIndexShadow = nSeconds; // hijack nIndexShadow to redraw every second

    int nShadowIndex = 0;
    if (pThis->tLeftUnit) {
        nShadowIndex = pThis->tLeft / pThis->tLeftUnit;
        if (nShadowIndex < 0) {
            nShadowIndex = 0;
        } else if (nShadowIndex > 15) {
            nShadowIndex = 15;
        }
    }

    pThis->pLayerShadow->RemoveCanvas(-2);
    IWzCanvasPtr pCanvas;
    PcCreateObject<IWzCanvasPtr>(L"Canvas", pCanvas, nullptr);
    pCanvas->Create(32, 32);
    pCanvas->Copy(0, 0, CUIStatusBar::GetInstance()->get_m_aCanvasSkillCooltime()[nShadowIndex]);

    if (pThis->nID != 5221006) {
        DrawDuration(pCanvas, nSeconds);
    }
    pThis->pLayerShadow->InsertCanvas(pCanvas, 500, 210, 64);
}


struct CUIStatusBar__DrawSkillCooltime_stack {
    MEMBER_AT(int, 0x64, nCanvasX)
    MEMBER_AT(int, 0x68, nCanvasY)
    MEMBER_AT(int*, 0x74, pnLastIndex)
    MEMBER_AT(IWzCanvas*, 0x7C, pCanvas)
};

void __stdcall CUIStatusBar__DrawSkillCooltime_helper(CUIStatusBar__DrawSkillCooltime_stack* p, int nSeconds, int nIndex) {
    // hijack pnLastIndex (m_aFuncKeyMappedSkillCooltime[i]) to store nSeconds
    if (nIndex < 0 || *p->pnLastIndex == nSeconds) {
        return;
    }
    *p->pnLastIndex = nSeconds;
    p->pCanvas->Copy(p->nCanvasX, p->nCanvasY, CUIStatusBar::GetInstance()->get_m_aCanvasSkillCooltime()[nIndex]);
    DrawDuration(p->pCanvas, nSeconds, p->nCanvasX, p->nCanvasY);
}

static auto CUIStatusBar__DrawSkillCooltime_ret = 0x008E0990;
void __declspec(naked) CUIStatusBar__DrawSkillCooltime_hook() {
    __asm {
        push    esi                                     ; computed shadow index
        push    ebx                                     ; remaining cooltime in seconds
        lea     eax, [ ebp - 0x8C ]                     ; starting address of stack
        push    eax
        call    CUIStatusBar__DrawSkillCooltime_helper
        jmp     [ CUIStatusBar__DrawSkillCooltime_ret ]
    }
}


// ============================================================================================
// v95 双刀移植技能 buff 位（全局 bit82/83）客户端解码补丁
// --------------------------------------------------------------------------------------------
// 背景：客户端 CSecondaryStat 解码入口 sub_781D0E (0x781D0E~0x7869F5) 的位遍历表是
//       写死的 81 位（bit0..bit81，对应 84 个 16 字节槽中除 3 个特殊槽外的 81 个）。
//       服务端若下发列表外的位，客户端不会消费该位的 8 字节
//       （short value + int skillId + int duration），其后的 buff 数据将整体错位。
//       故新增位只能在两端同时"追加"到末尾，顺序必须一致。
//
// 契约（必须与 gms-server 的 BuffStat 严格一致）：
//       THORNS_EFFECT = 全局 bit82 = 第 2 段 bit18 = 掩码 0x00040000   (4341007 荆棘)
//       FINAL_CUT     = 全局 bit83 = 第 2 段 bit19 = 掩码 0x00080000   (4341002 终极斩)
//
// ABI（逐条由 IDA 静态确认）：
//   sub_781D0E(this, a2=输出 mask, a3=CInPacket*, a4=变化记录表)
//     0x7869D8: lea eax,[ebp-0x40] (4B) + push eax (1B) = 恰好 5 字节 → 作为 jmp 落点
//     此时 [ebp-0x40] = 已读入的 128 位 mask 副本，[ebp+0x0C] = a3 (CInPacket*)
//     0x7869DC 为 call UINT128::UINT128(a2, &mask, 0x80) —— 拷回输出，跳到此处继续
//   CTemporaryStatView 实例 = *(CWvsContext**)0xBE7918 + 0x2EA8
//   SetTemporary(0x7B24D5)(this, type, nID, nValue, UINT128 按值, ZXString 按值)
//     type=2 → 走技能图标分支（sub_7B3176 内按 skillId 取 icon）
// ============================================================================================

// ★ 注意指令长度：lea eax,[ebp-0x40] 只有 3 字节(8D 45 C0)，push eax 1 字节 = 共 4 字节，
//   不足 5 字节的 jmp。故 hook 点前移到 0x7869D0（mov ecx,[ebp+arg_0] 3B + push 80h 5B = 8B），
//   naked 中重放这两条原指令后跳回 0x7869D8。
static auto const kDecodeTempStat_PatchAddr = 0x007869D0;   // mov ecx,[ebp+arg_0] + push 80h (8 字节)
static constexpr size_t kDecodeTempStat_PatchSize = 8;
static auto const kDecodeTempStat_ExitAddr = 0x007869D8;    // 跳回 lea eax,[ebp-0x40]
static auto const kCWvsContext_Instance = 0x00BE7918;       // CWvsContext* 单例
static constexpr uintptr_t kTempStatView_Offset = 0x2EA8;   // CTemporaryStatView 内嵌偏移

static constexpr uintptr_t kCInPacket_Decode2 = 0x0042470C; // unsigned short CInPacket::Decode2()
static constexpr uintptr_t kCInPacket_Decode4 = 0x00406629; // unsigned int   CInPacket::Decode4()
static constexpr uintptr_t kSetTemporaryAddr = 0x007B24D5;  // CTemporaryStatView::SetTemporary

static constexpr uint32_t kExtraStatBitThornsEffect = 0x00040000u; // 全局 bit82
static constexpr uint32_t kExtraStatBitFinalCut = 0x00080000u;     // 全局 bit83
static constexpr uint32_t kExtraStatBitsAll = kExtraStatBitThornsEffect | kExtraStatBitFinalCut;

static auto CInPacket_Decode2 = reinterpret_cast<int(__thiscall*)(void*)>(kCInPacket_Decode2);
static auto CInPacket_Decode4 = reinterpret_cast<unsigned int(__thiscall*)(void*)>(kCInPacket_Decode4);

// 按客户端 SetTemporary 的真实栈布局手工压栈：
//   [esp+0] = type, [esp+4] = nID, [esp+8] = nValue,
//   [esp+0xC..0x18] = UINT128(4 dword), [esp+0x1C] = ZXString
void TempStat_CallSetTemporary(void* pView, int nType, int nID, int nValue, uint32_t uMask) {
    const uint32_t aStat[4] = { 0u, 0u, uMask, 0u };
    __asm {
        push    0                       // ZXString（空串）
        sub     esp, 16                 // UINT128 占位
        mov     eax, aStat
        mov     ecx, [eax]
        mov     [esp], ecx
        mov     ecx, [eax + 4]
        mov     [esp + 4], ecx
        mov     ecx, [eax + 8]
        mov     [esp + 8], ecx
        mov     ecx, [eax + 12]
        mov     [esp + 12], ecx
        push    nValue                  // a4
        push    nID                     // a3
        push    nType                   // a2
        mov     ecx, pView              // this
        mov     eax, kSetTemporaryAddr
        call    eax
        add     esp, 32                 // 调用方清理（3 push + 16 字节结构 + 1 push）
    }
}

void TempStat_ProcessExtraBits(void* pMask, void* pPacket) {
    const uint32_t* pMaskWords = reinterpret_cast<const uint32_t*>(pMask);
    const uint32_t uSegHi = pMaskWords[2];   // 第 2 段（bit64..95）

    if ((uSegHi & kExtraStatBitsAll) == 0) {
        return;
    }

    const uintptr_t pWvsContext = *reinterpret_cast<const uintptr_t*>(kCWvsContext_Instance);
    if (pWvsContext == 0) {
        return;
    }
    void* pView = reinterpret_cast<void*>(pWvsContext + kTempStatView_Offset);

    for (const uint32_t uBit : { kExtraStatBitThornsEffect, kExtraStatBitFinalCut }) {
        if ((uSegHi & uBit) == 0) {
            continue;
        }
        // 与服务端写入顺序一致：writeShort(value) + writeInt(buffid) + writeInt(bufflength)
        CInPacket_Decode2(pPacket);                                          // value（本地不用，消费掉即可）
        const int nSkillId = static_cast<int>(CInPacket_Decode4(pPacket));   // skillId
        const int nDuration = static_cast<int>(CInPacket_Decode4(pPacket));  // duration
        if (nSkillId <= 0) {
            continue;
        }
        TempStat_CallSetTemporary(pView, 2, nSkillId, nDuration, uBit);
        LOG_INFO("TempStatExtra - mask=0x%05X skill=%d duration=%d", uBit, nSkillId, nDuration);
    }
}

static auto DecodeTempStat_ExitAddr = kDecodeTempStat_ExitAddr;
void __declspec(naked) DecodeTemporaryStat_ExtraBits_hook() {
    __asm {
        pushad
        push    [ ebp + 0x0C ]          // a3 = CInPacket*（[ebp+arg_4]）
        lea     eax, [ ebp - 0x40 ]     // &mask（函数内读入副本）
        push    eax
        call    TempStat_ProcessExtraBits
        add     esp, 8
        popad
        mov     ecx, [ ebp + 0x08 ]     // ★ 重放被覆盖的原指令1: mov ecx,[ebp+arg_0]
        push    80h                     // ★ 重放被覆盖的原指令2: push 80h
        jmp     [ DecodeTempStat_ExitAddr ]   // 回到 0x7869D8 (lea eax,[ebp-0x40])
    }
}

void AttachTempStatMod() {
    ATTACH_HOOK(TEMPORARY_STAT__UpdateShadowIndex, TEMPORARY_STAT__UpdateShadowIndex_hook);
    PatchJmp(0x008E085B, &CUIStatusBar__DrawSkillCooltime_hook); // CUIStatusBar::DrawSkillCooltime

    // v95 双刀新 buff 位解码（bit82/83）—— 必须与服务端 BuffStat 新增位同步启用
    // 覆盖 8 字节: mov ecx,[ebp+arg_0](3) + push 80h(5)；naked 内重放这两条原指令后跳回 0x7869D8
    CodeCave(kDecodeTempStat_PatchAddr, &DecodeTemporaryStat_ExtraBits_hook, kDecodeTempStat_PatchSize);
}
