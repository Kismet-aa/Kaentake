#include "pch.h"
#include "hook.h"
#include "wvs/iteminfo.h"
#include "wvs/util.h"
#include "ztl/ztl.h"
#include <memory>
#include <excpt.h>

// 现金覆盖层绘制崩溃防护
// 现象：任意装备槽同时穿戴"现金装备 + 普通装备"时，游戏静默崩溃（无日志、进程直接死）。
// 单现金 / 单装备都正常，仅"现金 + 装备同槽"崩，且崩溃在渲染期、不走我们挂的异常过滤器。
// 根因：游戏自身 DrawItemIconForSlot（0x005D6458，原 __thiscall）在画现金覆盖层分支
//       （bHideCashIcon==0 表示要画现金图标覆盖层）时访问违规。
// 防护：仅对 bHideCashIcon==0 的绘制用 SEH 包裹；异常时记录崩溃地址并吞掉，避免进程崩溃。
//       普通绘制（bHideCashIcon!=0）走原生路径，零开销、零行为变化。
//
// C2712 规避：IWzCanvasPtr（COM 智能指针有析构）不得跟 __try 同处一个函数。
// 方案：SafeDraw（含 __try）参数全部 POD；DoDraw 接收 IWzCanvas* 原始指针并在内部构造
//       IWzCanvasPtr——构造和析构完全发生在一个不含 __try 的函数里。
// __thiscall 规避：MSVC 不允许自由函数声明 __thiscall，用 __fastcall 模拟（参1=ECX=this，参2=EDX）。

static void* g_pfnDrawItemIconForSlot = reinterpret_cast<void*>(0x005D6458);

// 原函数是 __thiscall（this(CItemInfo*) 在 ECX，见 wvs/iteminfo.h:38）。
// 自由函数不能用 __thiscall，改用 __fastcall 模拟：第1参=ECX(this)，第2参=EDX(无用/置空)。
typedef void (__fastcall* DrawItemIconForSlot_t)(void* pThis, void* edx,
    IWzCanvasPtr pCanvas, int nItemID, int x, int y, int bProtectedItem,
    int bMag2, int bPetDead, int bHideCashIcon, int nEquipItemQuality, int bHideQualityIcon);

static int LogCashIconCrash(int nItemID, EXCEPTION_POINTERS* ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    void* addr = ep->ExceptionRecord->ExceptionAddress;
    uintptr_t target = 0;
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
        target = ep->ExceptionRecord->ExceptionInformation[1];
    }
    LOG_ERROR("DrawItemIconForSlot cash-overlay crash swallowed: nItemID=0x%X code=0x%08X addr=0x%08X target=0x%08X",
              nItemID, static_cast<unsigned>(code),
              static_cast<unsigned>(reinterpret_cast<uintptr_t>(addr)),
              static_cast<unsigned>(target));
    return EXCEPTION_EXECUTE_HANDLER;
}

// 不含 __try，在此函数内部构造 IWzCanvasPtr（安全，无 SEH 冲突）。
// pRawCanvas 为 IWzCanvas 原始接口指针，此函数负责 AddRef/Release 生命周期。
static void __fastcall DoDrawItemIconForSlot(void* pThis, void* edx,
    IWzCanvas* pRawCanvas, int nItemID, int x, int y, int bProtectedItem,
    int bMag2, int bPetDead, int bHideCashIcon, int nEquipItemQuality, int bHideQualityIcon) {
    auto pfn = reinterpret_cast<DrawItemIconForSlot_t>(g_pfnDrawItemIconForSlot);
    IWzCanvasPtr canvas(pRawCanvas);
    pfn(pThis, nullptr, canvas, nItemID, x, y, bProtectedItem, bMag2, bPetDead,
        bHideCashIcon, nEquipItemQuality, bHideQualityIcon);
}

// 仅此函数含 __try，参数全为 POD（void*/IWzCanvas*/int），无任何析构对象 —— 规避 C2712。
// pRawCanvas 为原始接口指针，传入 DoDraw 由其内部构造智能指针。
static int SafeDrawItemIconForSlot(void* pThis, IWzCanvas* pRawCanvas,
    int nItemID, int x, int y, int bProtectedItem, int bMag2, int bPetDead,
    int bHideCashIcon, int nEquipItemQuality, int bHideQualityIcon) {
    __try {
        DoDrawItemIconForSlot(pThis, nullptr, pRawCanvas, nItemID, x, y,
            bProtectedItem, bMag2, bPetDead, bHideCashIcon, nEquipItemQuality, bHideQualityIcon);
    } __except (LogCashIconCrash(nItemID, GetExceptionInformation())) {
        return 1;
    }
    return 0;
}

// 诊断计数器：记录本 hook 被调用的次数（仅 cash 覆盖分支），确认 hook 活跃性。
static int g_nCashSlotDrawCount = 0;
static int g_nCashSlotDrawLogged = 0;

// Hook 入口（__fastcall 模拟 __thiscall），无 __try —— IWzCanvasPtr 参数在此安全。
static void __fastcall DrawItemIconForSlot_hook(void* pThis, void* edx,
    IWzCanvasPtr pCanvas, int nItemID, int x, int y, int bProtectedItem,
    int bMag2, int bPetDead, int bHideCashIcon, int nEquipItemQuality, int bHideQualityIcon) {

    if (bHideCashIcon == 0) {
        // 诊断：每 100 次现金覆盖层绘制打印一次，确认 hook 在崩溃链中被调到。
        g_nCashSlotDrawCount++;
        if (g_nCashSlotDrawCount > g_nCashSlotDrawLogged + 99) {
            g_nCashSlotDrawLogged = g_nCashSlotDrawCount;
            LOG_INFO("DrawItemIconForSlot_hook: cash-overlay hit #%d, nItemID=0x%X", g_nCashSlotDrawCount, nItemID);
        }
        // 现金覆盖层分支：用 SEH 包裹（经 SafeDraw → DoDraw 链路），阻止崩溃。
        SafeDrawItemIconForSlot(pThis, static_cast<IWzCanvas*>(pCanvas), nItemID, x, y,
            bProtectedItem, bMag2, bPetDead, bHideCashIcon, nEquipItemQuality, bHideQualityIcon);
    } else {
        // 普通绘制：直调原函数，零开销。
        auto pfn = reinterpret_cast<DrawItemIconForSlot_t>(g_pfnDrawItemIconForSlot);
        pfn(pThis, nullptr, pCanvas, nItemID, x, y,
            bProtectedItem, bMag2, bPetDead, bHideCashIcon, nEquipItemQuality, bHideQualityIcon);
    }
}

void AttachIconIconMod() {
    ATTACH_HOOK(g_pfnDrawItemIconForSlot, DrawItemIconForSlot_hook);
}
