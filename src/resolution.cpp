#pragma warning(disable:4819)
#include "pch.h"
#include "hook.h"

#include "constants.h"
#include "wvs/config.h"
#include "wvs/wnd.h"
// 装备查看勾选框逻辑（实现见 equipview.cpp，挂在真实游戏设置窗 CUIGameOpt 上）
void EquipView_AddCheckBox(CWnd* pParent);
void EquipView_OnChildNotify(CWnd* pThis, int a2, int a3, int a4);
void EquipView_FlushIfDirty();
void EquipView_ReassertChecked();   // [2026-09-27] 原版"配置->控件"写回后校正我们的复选框
void EquipView_OnWindowDestroyed(); // [2026-09-27] 窗口销毁时清空控件指针（防悬空指针崩溃）
void EquipView_RequestDeferredRecheck();  // [2026-09-27] 请求窗口就绪后的延迟视觉校正
void EquipView_PollDeferredRecheck();     // [2026-09-27] 由消息循环 hook 每帧轮询执行
void EquipView_SetGlobalSlot(int v);      // [2026-09-27 扩槽] 写入原生持久槽 [0xBEBF9C]+0x60
int  EquipView_GetGlobalSlot();           // [2026-09-27 扩槽] 读取原生持久槽（无槽时兜底 g）
#include "wvs/wndman.h"
#include "wvs/tooltip.h"
#include "wvs/tempstat.h"
#include "wvs/statusbar.h"
#include "wvs/ctrlwnd.h"
#include "FixIme.h"
#include "FixBuddy.h"
#include "wvs/stage.h"
#include "wvs/field.h"
#include "wvs/rtti.h"
#include "wvs/util.h"
#include "wvs/wvsapp.h"
#include "wvs/iteminfo.h"
#include "ztl/ztl.h"
#include "KeyboardLayoutInit.h"
#include "ClientConfig.h"
#include "uiDamageRank.h"
#include "SetItemInfo.h"
#include <windows.h>
#include <strsafe.h>
#include <intrin.h>
#include <excpt.h>
#define SCREEN_WIDTH_MAX     1920
#define SCREEN_HEIGHT_MAX    1080
#define SCREEN_MESSAGE_WIDTH 400
DWORD apDetailBtn_ret = 0x008C4E22;
__declspec(naked) void apDetailBtn() {
    __asm {
        push    144h
        push    99h
        jmp     apDetailBtn_ret
    }
}
DWORD faceRtn = 0x005C95BF;
DWORD hairRtn = 0x005C958D;
DWORD faceHairCaveRtn = 0x005C9505;
__declspec(naked) void faceHairCave() {
    __asm {
		cmp  eax, 2
		jz label_face
		cmp  eax, 3
		jz label_hair
		cmp  eax, 4
		jz label_hair
		cmp  eax, 5
		jz label_face
		cmp  eax, 6
		jz label_hair
		jmp faceHairCaveRtn
		label_face:
		jmp faceRtn
		label_hair:
		jmp hairRtn
    }
}
DWORD canSendPkgTimeCaveRtn = 0x00485C32;
__declspec(naked) void canSendPkgTimeCave() {
    __asm {
		sub eax, [esi + 20A8h]
		cmp eax, 200
		jmp canSendPkgTimeCaveRtn
    }
}
void SomeFunction() {
    // ?????????
    PatchStr(0x00AF2B28, "??????     ");
    // 调整界面元素位??
    Patch1(0x008E55ED + 1, 0x0B);
    // 调整界面元素位??
    Patch1(0x008E557A + 1, 0x0B);
    Patch1(0x008E565E + 1, 0x0B);
    // 调整界面元素位??
    Patch1(0x0090142E + 1, 0x5E); //  60->5E
    Patch1(0x00901400 + 1, 1);    //  type
    // ???????x
    Patch4(0x008C485A + 1, 192);
    // ??????
    Patch4(0x008C4AB3 + 1, 210);
    // ??????????x
    Patch4(0x008C510A + 1, 218);
    // ?????????x
    Patch4(0x008C4EA2 + 1, 205);
    // 调整界面元?? X 坐??
    Patch4(0x008C5760 + 1, 205);
    // ????????x
    Patch4(0x008C7AD9 + 1, 185);
    // ???????????x
    Patch4(0x008C2754 + 1, 195);
    // ???????????x
    Patch4(0x008C6C72 + 1, 205);
    // AP 明细按钮位??
    CodeCave(0x008C4E1B, apDetailBtn, 7);
    Patch4(0x0045A5BE + 1, 9999); // ????
    // 调整界面元素坐??
    Patch4(0x009A3D81, 480);
    // ????????????????????
    Patch1(0x008EC4A7 + 1, 0x23); // ??
    Patch1(0x008EC53C + 1, 0x4D); // ????
    Patch1(0x008EC5D1 + 1, 0x7A); // ??????
    Patch1(0x008EC660 + 1, 0xA9); // ????
    Patch1(0x008EC6CF + 1, 0xC8); // ????
    // CodeCave：改造脸??/发型选择逻??
    CodeCave(0x005C94F3, faceHairCave, 18);
    CodeCave(0x00485C28, canSendPkgTimeCave, 10);
    // ??????????
    Patch1(0x004905ED + 1, 5);
    Patch4(0x0049064B + 2, 2000);
}
static ZRef<CCtrlComboBox> g_cbResolution;
static int g_nResolution = 0;
int g_nScreenWidth = 1600;   // ?? static，?? system.cpp AttachSystemHooks 提? patch
int g_nScreenHeight = 900;
static int g_nAdjustCenterY = 0;
static int g_nBossBarStartX = 0; // Boss 血条起? X
void set_screen_resolution(int nResolution, bool bSave);
int get_screen_width() {
    return g_nScreenWidth;
}
int get_screen_height() {
    return g_nScreenHeight;
}
int get_adjust_cy() {
    return g_nAdjustCenterY;
}
void get_default_position(int nUIType, int* pnDefaultX, int* pnDefaultY) {
    int nDefaultX;
    int nDefaultY;
    switch (nUIType) {
    case 4:
        nDefaultX = 8;
        nDefaultY = 8;
        break;
    case 8:
        nDefaultX = 500;
        nDefaultY = 50;
        break;
    case 9:
    case 22:
        nDefaultX = (nUIType == 9) ? 250 : 500;
        nDefaultY = 100;
        break;
    case 14:
        nDefaultX = 600;
        nDefaultY = 35;
        break;
    case 15:
        nDefaultX = 730;
        nDefaultY = 400;
        break;
    case 18:
        nDefaultX = 11;
        nDefaultY = 24;
        break;
    case 20:
        nDefaultX = 720;
        nDefaultY = 80;
        break;
    case 23:
    case 31:
    case 33:
        nDefaultX = 100;
        nDefaultY = 100;
        break;
    case 24:
    case 25:
    case 26:
    case 27:
    case 29:
    case 32:
        nDefaultX = 244;
        nDefaultY = 105;
        break;
    case 30:
        nDefaultX = 769;
        nDefaultY = 343;
        break;
    default:
        nDefaultX = 8 * (3 * nUIType + 3);
        nDefaultY = nDefaultX;
        break;
    }
    if (pnDefaultX) {
        *pnDefaultX = nDefaultX;
    }
    if (pnDefaultY) {
        *pnDefaultY = nDefaultY;
    }
}
static auto set_stage = reinterpret_cast<void(__cdecl*)(CStage*, void*)>(0x00777347);
// [2026-09-27] dualblade.cpp：race-row 缓存生命周期（见该文件的 DualBlade_RaceStageSet）。
void DualBlade_RaceStageSet(bool bLoginFamily);

void __cdecl set_stage_hook(CStage* pStage, void* pParam) {
    const bool isField =
            pStage &&
            pStage->IsKindOf(reinterpret_cast<const CRTTI*>(0x00BED758)); // CField
    const bool isInterStage =
            pStage &&
            pStage->IsKindOf(reinterpret_cast<const CRTTI*>(0x00BED874)); // CInterStage
    // [2026-09-27 已废弃->改用窗口 hook] 本调用（set_stage 时机退役）会提前释放 WZ
    // 资源，导致"选完角色进游戏闪退"。现改由 dualblade.cpp 的窗口析构 hook
    // （RaceWndSlot0_Hook）在 CUINewCharRaceSelect 销毁瞬间退役，保留此注释备查。
    // [2026-09-27 恢复] 上一版失败的真正原因是"退役里 Release 了 WZ 资源"；现在
    // DualBlade_RaceCachesRetire 只做 Detach（不 Release）——无提前释放风险。
    // 经日志实锤（caches retired (paint fault)，进游戏 15s 后）根治：进入 CField/中转
    // 瞬间退役 race 缓存并清闸门，杜绝"游戏内每帧补画已销毁窗口"踩内存。
    DualBlade_RaceStageSet(!isField && !isInterStage && pStage != nullptr);
    if (isField) {
        set_screen_resolution(g_nResolution, 0);
        set_stage(pStage, pParam);
        CUIDamageRank::Show();
        return;
    }
    if (isInterStage || !pStage) {
        set_stage(pStage, pParam);
        return;
    }
    CUIDamageRank::GetInstance().SetVisible(false);
    CDamageRankData::GetInstance().Reset();
    set_stage(pStage, pParam);
    set_screen_resolution(0, 0);
}
void CConfig::GetUIWndPos_hook(int nUIType, int* x, int* y, int* op) {
    CConfig::GetUIWndPos(this, nUIType, x, y, op);
    if (*x < -5 || *x > get_screen_width() - 6 || *y < -5 || *y > get_screen_height() - 6) {
        get_default_position(nUIType, x, y);
    }
}
void CConfig::LoadCharacter_hook(int nWorldID, unsigned int dwCharacterId) {
    //log_info("CConfig::LoadCharacter_hook - WorldID: %d, CharacterId: 0x%08X", nWorldID, dwCharacterId);
    CConfig::LoadCharacter(this, nWorldID, dwCharacterId);
    //log_info("CConfig::LoadCharacter_hook - Loading UI positions for %d types", 34);
    for (size_t i = 0; i < 34; ++i) {
        int nDefaultX;
        int nDefaultY;
        get_default_position(i, &nDefaultX, &nDefaultY);
        char sBuffer[1024];
        sprintf_s(sBuffer, 1024, "uiWndX%d", i);
        reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(this) + 0xCC)[i] = GetOpt_Int(GLOBAL_OPT, sBuffer, nDefaultX, -5, get_screen_width() - 6);
        sprintf_s(sBuffer, 1024, "uiWndY%d", i);
        reinterpret_cast<int*>(reinterpret_cast<uintptr_t>(this) + 0x154)[i] = GetOpt_Int(GLOBAL_OPT, sBuffer, nDefaultY, -5, get_screen_height() - 6);
    }
    //log_info("CConfig::LoadCharacter_hook - Complete");
}
void CConfig::LoadGlobal_hook() {
    CConfig::LoadGlobal(this);
    g_nResolution = GetOpt_Int(GLOBAL_OPT, "soScreenResolution", 0, 0, 4);
}
void CConfig::SaveGlobal_hook() {
    CConfig::SaveGlobal(this);
    SetOpt_Int(GLOBAL_OPT, "soScreenResolution", g_nResolution);
    // 游戏设置窗关闭时会走 SaveGlobal：在此统一 flush "装备查看"开关的延迟上报
    // （CUIGameOpt 没有"确认"按钮，故不在每次点击时发包，见 equipview.cpp）
    EquipView_FlushIfDirty();
}
void CConfig::ApplySysOpt_hook(void* pSysOpt, int bApplyVideo) {
    CConfig::ApplySysOpt(this, pSysOpt, bApplyVideo);
    if (pSysOpt && bApplyVideo && g_cbResolution) {
        set_screen_resolution(g_cbResolution->m_nSelect, true);
    }
}
class CUISysOpt : public CWnd {
public:
    MEMBER_HOOK(void, 0x00994163, OnCreate, void* pData)
    MEMBER_HOOK(void, 0x007FF4AA, Destructor)
    // [2026-09-27 关键修复] 原为 0x00993F2C —— 那是 CUIGameOpt(游戏设置窗) 的 OnChildNotify！
    //   CUISysOpt(系统设置窗) 的通知函数在 vtable 0xB38B18 = 0x009948EC。
    //   挂错地址 -> 玩家在系统设置窗里的一切勾选/点击都收不到（探针全静默的根因）。
    MEMBER_HOOK(void, 0x009948EC, OnChildNotify, int a2, int a3, int a4)
};
void CUISysOpt::OnCreate_hook(void* pData) {
    LOG_INFO("[EquipView] CUISysOpt::OnCreate FIRED ptr=%p", (void*)CUISysOpt::OnCreate);
    // [2026-09-27 崩溃防护] 原函数指针异常(0)时跳过调用，避免 call 0 闪退
    if (CUISysOpt::OnCreate) {
        CUISysOpt::OnCreate(this, pData);
    } else {
        LOG_ERROR("[EquipView] CUISysOpt::OnCreate ptr NULL, native call skipped");
    }
    CCtrlComboBox::CREATEPARAM paramComboBox;
    paramComboBox.nBackColor = 0xFFEEEEEE;
    paramComboBox.nBackFocusedColor = 0xFFA5A198;
    paramComboBox.nBorderColor = 0xFF999999;
    g_cbResolution = new CCtrlComboBox();
    g_cbResolution->CreateCtrl(this, 2000, 0, 76, 338, 166, 18, &paramComboBox);
    const char* asResolution[] = {
        "800 x 600",
        "1024 x 768",
        "1366 x 768",
        "1600 x 900",
        "1920 x 1080",
    };
    unsigned int dwResolutionParam = 0;
    for (auto sResolution : asResolution) {
        g_cbResolution->AddItem(sResolution, dwResolutionParam++);
    }
    g_cbResolution->SetSelect(g_nResolution);

    // [2026-09-27 修复] "装备查看"复选框同时注入系统设置窗（玩家实际操作的多半是这个窗口）
    EquipView_AddCheckBox(this);
}
void CUISysOpt::Destructor_hook() {
    CUISysOpt::Destructor(this);
    g_cbResolution = nullptr;
    EquipView_OnWindowDestroyed();   // [2026-09-27] 清空我们的复选框指针，防写回路径悬空访问
}
void CUISysOpt::OnChildNotify_hook(int a2, int a3, int a4) {
    LOG_INFO("[EquipView] sysopt-notify a2=%d a3=%d a4=%d", a2, a3, a4);
    // 原生 OnChildNotify（MEMBER_HOOK 已跳到真原版），保证分辨率下拉等控件通知不丢。
    CUISysOpt::OnChildNotify(this, a2, a3, a4);
    // [2026-09-27 修复] 系统设置窗的"装备查看"复选框点击也走同一处理
    EquipView_OnChildNotify(this, a2, a3, a4);
}

// ---------------------------------------------------------------------------
// CUIGameOpt（真实的"游戏设置"窗口，OnCreate @ 0x993a30 / OnChildNotify @ 0x993f2c）
// 装备查看勾选框挂在这里（见 equipview.cpp）。
// ---------------------------------------------------------------------------
class CUIGameOpt : public CWnd {
public:
    MEMBER_HOOK(void, 0x00993A30, OnCreate, void* pData)
    MEMBER_HOOK(void, 0x00993F2C, OnChildNotify, int a2, int a3, int a4)
};

// [2026-09-27 修复] 原版"配置字段 -> 控件"写回函数（重开窗口时恢复复选框状态的原生机制）：
//   CUISysOpt(系统设置窗) = 0x00994A41（12槽: 0x124..0x150 -> 0x80..0xE8）
//   CUIGameOpt(游戏设置窗) = 0x00993FFC（11槽: 0x138..0x164 -> 0x88..0xE0）
//   我们的复选框不在这些槽位内，原生不会恢复它 -> 在写回之后校正一次。
class CUISysOptWritebackProbe {
public:
    // [2026-09-27 崩溃修复] 原写 0x00994A41 —— 那是前一个函数 ret 4 的尾部（错 8 字节）！
    //   真正入口 = 0x00994A49（56 8B F1 FF B6 24 = push esi;mov esi,ecx;push [esi+0x124]）。
    MEMBER_HOOK(void, 0x00994A49, Writeback)
};
void CUISysOptWritebackProbe::Writeback_hook() {
    CUISysOptWritebackProbe::Writeback(this);
    EquipView_ReassertChecked();
}
class CUIGameOptWritebackProbe {
public:
    // [2026-09-27 崩溃修复] 原写 0x00993FFC —— 那是前一个函数 ret 4 的尾部（错 1 字节）！
    //   真正入口 = 0x00993FFD（56 8B F1 FF B6 38 = push esi;mov esi,ecx;push [esi+0x138]）。
    MEMBER_HOOK(void, 0x00993FFD, Writeback)
};
void CUIGameOptWritebackProbe::Writeback_hook() {
    CUIGameOptWritebackProbe::Writeback(this);
    EquipView_ReassertChecked();
}

// [2026-09-27 诊断] 复选框"状态变更通知"发送函数探针（0x4C1D31）。
//   任何窗口里任何复选框被"用户点击"都会经过这里；打印 控件ID/控件指针/父窗口/父窗口vtable，
//   用于定位"玩家实际操作的复选框到底属于哪个窗口"。
//   参考：我们注入复选框的窗口（CUIGameOpt）vtable 基址 = 0x00B3F71C。
class CCheckBoxNotifyProbe {
public:
    MEMBER_HOOK(void, 0x004C1D31, Notify)
};
void CCheckBoxNotifyProbe::Notify_hook() {
    const int nId = *reinterpret_cast<int*>((char*)this + 0x14);
    const int nChecked = *reinterpret_cast<int*>((char*)this + 0x48);
    void* pParent = *reinterpret_cast<void**>((char*)this + 0x24);
    void* pParentVtbl = pParent ? *reinterpret_cast<void**>(pParent) : nullptr;
    LOG_INFO("[EquipView] checkbox-notify id=%d checked=%d ctrl=%p parent=%p parentVtbl=%p",
             nId, nChecked, this, pParent, pParentVtbl);
    // [2026-09-27 链路修复] 0x4C1D31 是"用户点击复选框"的唯一必经源头
    //   （唯一调用者 0x4C1C9E = 鼠标处理；程序化 SetChecked 不经过这里）。
    //   窗口的 OnChildNotify 链存在不确定性 —— 业务处理直接挂在源头：
    //   命中我们的控件 ID(1013) 即处理。EquipView_OnChildNotify 内部已做
    //   "值未变则跳过"，双路重复投递不会重复发包。
    if (nId == 1013) {
        // [2026-09-27 扩槽] 收集：控件状态 → 原生全局持久槽 +0x60（跨窗口，
        //   等价于原生收集函数 0x9940BD 的"控件 → 配置"搬运，只是槽位是我们的）。
        EquipView_SetGlobalSlot(nChecked);
        EquipView_OnChildNotify(nullptr, nId, 200, nChecked);
    }
    CCheckBoxNotifyProbe::Notify(this);
}

void CUIGameOpt::OnCreate_hook(void* pData) {
    LOG_INFO("[EquipView] CUIGameOpt::OnCreate FIRED (window created) ptr=%p", (void*)CUIGameOpt::OnCreate);
    // [2026-09-27 崩溃防护] 原函数指针异常(0)时跳过调用，避免 call 0 闪退
    if (CUIGameOpt::OnCreate) {
        CUIGameOpt::OnCreate(this, pData);
    } else {
        LOG_ERROR("[EquipView] CUIGameOpt::OnCreate ptr NULL, native call skipped");
    }
    // 装备查看勾选框（由 equipview.cpp 提供，挂在真实游戏设置窗 CUIGameOpt 上）
    EquipView_AddCheckBox(this);   // [2026-09-27] 恢复：功能必须保留（禁止止血），真因正在用 IDA83 对照修复
}
void CUIGameOpt::OnChildNotify_hook(int a2, int a3, int a4) {
    LOG_INFO("[EquipView] wnd-notify a2=%d a3=%d a4=%d", a2, a3, a4);   // [诊断] 任何控件通知无条件记录
    // 先调原生 OnChildNotify（会调 CConfig::ApplyGameOpt），保证其它控件通知不丢。
    CUIGameOpt::OnChildNotify(this, a2, a3, a4);
    // 再交给装备查看逻辑（命中 ID 1013 时仅做 toggle+置脏标记，不重复调原版）
    EquipView_OnChildNotify(this, a2, a3, a4);
}
class CInputSystem : public TSingleton<CInputSystem, 0x00BEC33C> {
public:
    MEMBER_AT(HWND, 0x0, m_hWnd)
    MEMBER_AT(IWzVector2DPtr, 0x9B0, m_pVectorCursor)
    MEMBER_HOOK(void, 0x0059A0CB, SetCursorVectorPos, int x, int y)
    MEMBER_HOOK(int, 0x0059A887, SetCursorPos, int x, int y)
    int GetCursorPos(POINT* lpPoint) {
        return ::GetCursorPos(lpPoint) && ::ScreenToClient(m_hWnd, lpPoint);
    }
};
void CInputSystem::SetCursorVectorPos_hook(int x, int y) {
    // 修复滚??/UI 光标飘??(根??):
    //   游戏旧逻??(800x600 原??)在滚??/UI 里??"真实光?? - (115,82)逻辑偏??"直接调本函??,
    //   把精灵光标拉到错误位??(如屏? 648,345), 而真? OS 光标仍?? 925,492 -> 视觉飘??;
    //   点击后系统用真实坐标重??, 光标又回?? 925,492。漂移量恒为屏幕物??(277,147)=逻??(115,82)??
    //   本机日志实??: 正确路??(UpdateMouse)传入?? x/y 即真实光标的客户区坐??,
    //   故窗口模式下直接把传入坐标对齐到真实光标即??:
    //     - 正确路??: 传入本??=真实光?? -> 对齐为恒等操??, 无副作??;
    //     - 漂移路??: 传入错误偏?? -> 对齐后立即纠正??
    //   关??: 必须??"客户??(client-area)坐??"而非屏幕绝对坐??! 游? UI 命中测试与精灵居??
    //   (get_screen_width()/2) 都基于客户区坐??; 若?? ::GetCursorPos 的原始屏幕坐??, 窗口不??
    //   屏幕原点时会多算一个窗口偏?? -> 光标范围被限、点击点不到按钮。故用成? GetCursorPos
    //   (内?? ScreenToClient 已转客户??)??
    //   全屏分?(SetCursorPos_hook 传缩放物理坐??)?? this+3!=0, 不进入此纠??, 避免破坏有?? warp??
    if (*(reinterpret_cast<const int*>(this) + 3) == 0) {
        POINT pt = {0, 0};
        if (GetCursorPos(&pt)) { x = pt.x; y = pt.y; }   // 成员??: 屏?->客户??
    }
    m_pVectorCursor->RelMove(x - get_screen_width() / 2, y - get_screen_height() / 2 - get_adjust_cy());
}
int CInputSystem::SetCursorPos_hook(int x, int y) {
    // 原?? SetCursorPos 工作?? 800x600 逻辑坐??(内?? clamp ?? [0,800]/[0,600])??
    // 调用?? CWndMan::SetCursorPos 传入的也是逻辑坐??(滚??/UI列??SetCursorToPlate??)??
    // ?? SetCursorVectorPos_hook ?? UpdateMouse 都按实际屏幕物理坐标处??(?? screen/2 居??)??
    // 必须把逻辑坐标?? (屏??/800, 屏??/600) 缩放到物理再驱动精灵光标??
    // 否则高分辨率下逻辑坐标被当物?? -> 精灵光标锁在左半??, 每次滚??/定位就被拉?? -> 跳位??
    // 关??: 原版全屏模式只更新精灵光标、绝不调?? Win32 SetCursorPos(OS光标??DirectInput管??)??
    // 因此这里严禁再?? ::SetCursorPos, 否则与游戏内部光标打架导?? OS 箭头乱跳??
    const int nLogX = zclamp(x, 0, 800);
    const int nLogY = zclamp(y, 0, 600);
    const int nPhysX = (int)((double)nLogX * get_screen_width()  / 800.0);
    const int nPhysY = (int)((double)nLogY * get_screen_height() / 600.0);
    // 窗口模?(*(this+3)==0)委托原??(?? DirectInput 轴同?? + 逻辑光标存??)
    if (*(reinterpret_cast<const int*>(this) + 3) == 0)
        return SetCursorPos(this, x, y);   // 原版指??(0x59A887)
    // 全屏模?: 必须用逻辑坐标写回游戏逻辑光??(this+590/591), 否?? OnMouseMove / 提示框??
    // 读到的逻辑光标恒为初始?(0,0) -> 提示框被锁在顶??(表现为垂直上??)。原?? 0x59A8c9/0x59A8cf
    // 正是这两处存??; 之后单独用物理坐标驱动精灵光??, 高分辨率下不锁左半屏??
    // 全屏模式: 原版 SetCursorPos 写入 this+0x938/0x93C(物理坐标),
    // 不写 this+590/591(逻辑光标)。逻辑光标由 UpdateMouse 通过 DInput 维护,
    // 我们只需用物理坐标驱动精灵光标即可。
    // 写回 this+0x938/0x93C, 与原版 SetCursorPos 一致(0x59A8c9/0x59A8cf)
    *(reinterpret_cast<int*>(this) + 590) = nLogX;   // this+0x938 = 逻辑 X
    *(reinterpret_cast<int*>(this) + 591) = nLogY;   // this+0x93C = 逻辑 Y
    SetCursorVectorPos_hook(nPhysX, nPhysY);   // 物理坐标, 居中(screen/2)正确
    return 1;
}
// 分辨?? >800x600 时鼠标可移动范围会被硬编码限制??
// CInputSystem::UpdateMouse 内部把光标范围硬编码? 800x600??mov ecx, 320h / 258h）??
// 在高分辨率下鼠标一旦越?? 800/600 就会被卡住，导致界面右下区域无法点击??
// 强制卡?? (800,600) 内的老逻辑会让鼠标无法到达屏幕右下角??
// 与实际窗口尺寸、伤害皮?? Apply 逻辑都不冲突??
// 因此把这两个立即数改成实际屏幕尺寸即可，光标边缘同步为屏幕原尺寸??
static void PatchCursorBounds() {
    BYTE* pX = reinterpret_cast<BYTE*>(0x0059AC09); // mov ecx, 320h (B9 20 03 00 00)
    BYTE* pY = reinterpret_cast<BYTE*>(0x0059AC22); // mov ecx, 258h (B9 58 02 00 00)
    DWORD flOld = 0;
    // 做安全校验：仅当预期?? mov ecx, imm32 仍?? 800/600 时才打补??
    if (pX[0] == 0xB9 && *reinterpret_cast<int*>(pX + 1) == 0x320 &&
        pY[0] == 0xB9 && *reinterpret_cast<int*>(pY + 1) == 0x258) {
        VirtualProtect(pX, 5, PAGE_EXECUTE_READWRITE, &flOld);
        *reinterpret_cast<int*>(pX + 1) = g_nScreenWidth;
        VirtualProtect(pX, 5, flOld, &flOld);
        VirtualProtect(pY, 5, PAGE_EXECUTE_READWRITE, &flOld);
        *reinterpret_cast<int*>(pY + 1) = g_nScreenHeight;
        VirtualProtect(pY, 5, flOld, &flOld);
    }
}
void CWndMan::Constructor_hook(HWND hWnd) {
    CWndMan::Constructor(this, hWnd);
    for (int i = 0; i < UIOrigin::Origin_NUM; ++i) {
        PcCreateObject<IWzVector2DPtr>(L"Shape2D#Vector2D", ms_pOrgWindowEx[i], nullptr);
    }
    PcCreateObject<IWzVector2DPtr>(L"Shape2D#Vector2D", ms_pOrgStatusBar, nullptr);
    PcCreateObject<IWzVector2DPtr>(L"Shape2D#Vector2D", ms_pOrgScreenMsg, nullptr);
    PcCreateObject<IWzVector2DPtr>(L"Shape2D#Vector2D", ms_pOrgQuickSlot, nullptr);
    ResetOrgWindow();
}
void CWndMan::Destructor_hook() {
    CWndMan::Destructor(this);
    for (int i = 0; i < UIOrigin::Origin_NUM; ++i) {
        ms_pOrgWindowEx[i] = nullptr;
    }
    ms_pOrgStatusBar = nullptr;
    ms_pOrgScreenMsg = nullptr;
    ms_pOrgQuickSlot = nullptr;
}
IWzVector2DPtr* CWndMan::GetOrgWindow_hook(IWzVector2DPtr* result) {
    auto ret = reinterpret_cast<uintptr_t>(_ReturnAddress());
    switch (ret) {
    case 0x005555B7: // CField_Dojang::OnClock
    case 0x0058C91C: // CFloatNotice::CreateFloatNotice
    case 0x006CD787: // CNoticeQuestProgress::CNoticeQuestProgress
        result->GetInterfacePtr() = GetOrgWindowEx(CWnd::UIOrigin::Origin_CT);
        break;
    case 0x009603F2: // CUserLocal::DrawCombo
        result->GetInterfacePtr() = GetOrgWindowEx(CWnd::UIOrigin::Origin_RT);
        break;
    case 0x0053502B: // CField::ShowScreenEffect
        result->GetInterfacePtr() = GetOrgWindowEx(CWnd::UIOrigin::Origin_CC);
        break;
    case 0x008DEB75: // CUIStatusBar::FlashHPBar
    case 0x008DEE11: // CUIStatusBar::FlashMPBar
        result->GetInterfacePtr() = ms_pOrgStatusBar;
        break;
    case 0x0089AF82: // CUIScreenMsg::CUIScreenMsg
        result->GetInterfacePtr() = ms_pOrgScreenMsg;
        break;
    case 0x008D15EE: // CUIStatusBar::OnCreate - CQuickSlot
        result->GetInterfacePtr() = ms_pOrgQuickSlot;
        break;
    default:
        if (ret >= 0x00554005 && ret <= 0x0055478F) { // CField_Dojang::Init
            result->GetInterfacePtr() = GetOrgWindowEx(Origin_CT);
        } else if (ret >= 0x008D01B2 && ret <= 0x008D3ADF) { // CUIStatusBar::OnCreate
            result->GetInterfacePtr() = ms_pOrgStatusBar;
        } else {
            result->GetInterfacePtr() = m_pOrgWindow;
        }
        break;
    }
    result->AddRef();
    return result;
}
void CWnd::CreateWnd_hook(int l, int t, int w, int h, int z, int bScreenCoord, void* pData, int bSetFocus) {
    // [2026-09-27 全量监测] 记录所有窗口创建事件（含 vtable），用于定位"玩家实际打开的是哪个窗口"。
    //   实测（20:08 日志）：游戏设置窗 vtable=0x00B3F710（158x302）。
    //   注：0xB3F71C = 0xB3F710 + 0xC（同一张表 +0xC 偏移视图），此前误记 0xB3F71C 为 vtable 起点。
    void* pVt = *reinterpret_cast<void**>(this);
    {
        const char* sTag = "";
        if (reinterpret_cast<uintptr_t>(pVt) == 0x00B3F710) { sTag = " [>>> CUIGameOpt 游戏设置窗]"; }
        else if (reinterpret_cast<uintptr_t>(pVt) == 0x00B38B08 || reinterpret_cast<uintptr_t>(pVt) == 0x00B38AFC) { sTag = " [>>> CUISysOpt 系统设置窗]"; }
        LOG_INFO("[WndTrace] create wnd=%p vt=%p rect=(%d,%d %dx%d) scr=%d%s",
                 (void*)this, pVt, l, t, w, h, bScreenCoord, sTag);
    }
    CWnd::CreateWnd(this, l, t, w, h, z, bScreenCoord, pData, bSetFocus);
    // [2026-09-27 直注] 设置窗创建完成 -> 直接注入"装备查看"复选框。
    //   背景：OnCreate(0x993A30) 钩子在 20:08 运行中全程未触发（原因未彻底定位），
    //   而本 CreateWnd 钩子已被实测证明有效（WndTrace 每次都打印）——
    //   不再依赖 OnCreate，在窗口创建完成、原函数返回点直接注入。
    {
        const uintptr_t vt = reinterpret_cast<uintptr_t>(pVt);
        if (vt == 0x00B3F710 || vt == 0x00B38B08 || vt == 0x00B38AFC) {
            // 诊断：打印 OnCreate 槽当前值与 0x993A30 头部字节（判断 Detours jmp 是否存在）
            uint32_t uOnCreateSlot = reinterpret_cast<uint32_t*>(pVt)[3];
            const unsigned char* pGame = reinterpret_cast<const unsigned char*>(0x00993A30);
            LOG_INFO("[WndTrace] >>> settings window vt=%p vtbl[3]=0x%08X gamehead=%02X %02X %02X %02X %02X",
                     pVt, uOnCreateSlot, pGame[0], pGame[1], pGame[2], pGame[3], pGame[4]);
            EquipView_AddCheckBox(this);
        }
    }
    if (!bScreenCoord) {
        return;
    }
    auto ret = reinterpret_cast<uintptr_t>(_ReturnAddress());
    switch (ret) {
    case 0x005362BC: // CField::OnClock(CField*, int)
    case 0x0053638B: // CField::OnClock(CField*, int)
    case 0x00545D24: // CField_Battlefield::OnClock(CField*, int)
    case 0x0056042E: // CField_Massacre::OnClock(CField*, int)
    case 0x00578B30: // CField_SpaceGAGA::OnClock(CField*, int)
    case 0x00A24D15: // CWvsContext::SetEventTimer(CWvsContext*, int)
        m_pLayer->origin = static_cast<IUnknown*>(CWndMan::GetInstance()->GetOrgWindowEx(CWnd::UIOrigin::Origin_CT));
        return;
    case 0x0045A5EF: // CAvatarMegaphone::CAvatarMegaphone
        m_pLayer->origin = static_cast<IUnknown*>(CWndMan::GetInstance()->GetOrgWindowEx(CWnd::UIOrigin::Origin_RT));
        return;
    case 0x004EDAEB: // CDialog::CreateDlg(CDialog*, int, int, int, void*)
    case 0x004EDB9A: // CDialog::CreateDlg(CDialog*, const wchar_t*, int, void*)
    case 0x004EDAB3: // CDialog::CreateDlg(CDialog*, int, int, int, int, int, int, void*)
    case 0x007F202C: // CUISkillEffectChange::CUISkillEffectChange
    case 0x00897BD8: // CUIRevive::CUIRevive
    case 0x00994CB8: // CUIChannelShift::CUIChannelShift
        m_pLayer->origin = static_cast<IUnknown*>(CWndMan::GetInstance()->GetOrgWindowEx(CWnd::UIOrigin::Origin_CC));
        return;
    case 0x0051FA03: // CFadeWnd::CreateFadeWnd
    case 0x008CFD65: // CUIStatusBar::CUIStatusBar
        m_pLayer->origin = static_cast<IUnknown*>(CWndMan::ms_pOrgStatusBar);
        return;
    }
}
static auto CWnd__OnMoveWnd = reinterpret_cast<void(__thiscall*)(CWnd*, int, int)>(0x009DEB57);
void MoveWndToAbsPos(CWnd* pWnd, int l, int t) {
    IWzVector2DPtr pAbsOrigin = CWndMan::GetInstance()->m_pOrgWindow;
    IWzVector2DPtr pWndOrigin = static_cast<IUnknown*>(pWnd->m_pLayer->origin);
    int nOffsetX = pAbsOrigin->x - pWndOrigin->x;
    int nOffsetY = pAbsOrigin->y - pWndOrigin->y;
    pWnd->m_pLayer->RelMove(l + nOffsetX, t + nOffsetY);
}
void __fastcall CWnd__OnMoveWnd_hook(CWnd* pThis, void* _EDX, int l, int t) {
    int nLeft = pThis->GetAbsLeft();
    int nTop = pThis->GetAbsTop();
    int nWidth = pThis->m_pLayer->width;
    int nHeight = pThis->m_pLayer->height;
    // Save m_ptCursorRel
    POINT pt;
    CInputSystem::GetInstance()->GetCursorPos(&pt);
    POINT ptRel;
    ptRel.x = pt.x - nLeft;
    ptRel.y = pt.y - nTop;
    if (pThis->m_ptCursorRel.x == -1 && pThis->m_ptCursorRel.y == -1) {
        pThis->m_ptCursorRel.x = ptRel.x;
        pThis->m_ptCursorRel.y = ptRel.y;
    }
    // Iterate ZList<CWnd*> for window snapping
    RECT rcThis;
    SetRect(&rcThis, nLeft, nTop, nLeft + nWidth, nTop + nHeight);
    auto pos = CWndMan::ms_lpWindow.GetHeadPosition();
    while (pos) {
        auto pNext = CWndMan::ms_lpWindow.GetNext(pos);
        if (pNext == pThis || pThis->IsMyAddOn(pNext) ||
                pNext == CUIStatusBar::GetInstance()) {
            continue;
        }
        int nNextLeft = pNext->GetAbsLeft();
        int nNextTop = pNext->GetAbsTop();
        int nNextWidth = pNext->m_pLayer->width;
        int nNextHeight = pNext->m_pLayer->height;
        RECT rcNext, rcIntersect;
        SetRect(&rcNext, nNextLeft - 10, nNextTop - 10, nNextLeft + nNextWidth + 10, nNextTop + nNextHeight + 10);
        if (!IntersectRect(&rcIntersect, &rcThis, &rcNext)) {
            continue;
        }
        if (abs(nLeft - nNextLeft - nNextWidth) <= 10) {
            MoveWndToAbsPos(pThis, nNextLeft + nNextWidth, nTop);
        }
        if (abs(nLeft - nNextLeft + nWidth) <= 10) {
            MoveWndToAbsPos(pThis, nNextLeft - nWidth, nTop);
        }
        if (abs(nTop - nNextTop - nNextHeight) <= 10) {
            MoveWndToAbsPos(pThis, nLeft, nNextTop + nNextHeight);
        }
        if (abs(nTop - nNextTop + nHeight) <= 10) {
            MoveWndToAbsPos(pThis, nLeft, nNextTop - nHeight);
        }
    }
    // Window snapping to screen border
    if (abs(nLeft) <= 10) {
        MoveWndToAbsPos(pThis, 0, nTop);
    }
    if (abs(nTop) <= 10) {
        MoveWndToAbsPos(pThis, nLeft, 0);
    }
    if (abs(nLeft + nWidth - get_screen_width()) <= 10) {
        MoveWndToAbsPos(pThis, get_screen_width() - nWidth, nTop);
    }
    if (abs(nTop + nHeight - get_screen_height()) <= 10) {
        MoveWndToAbsPos(pThis, nLeft, get_screen_height() - nHeight);
    }
    // Handle m_ptCursorRel
    if (abs(pThis->m_ptCursorRel.x - ptRel.x) > 15) {
        MoveWndToAbsPos(pThis, pt.x - pThis->m_ptCursorRel.x, nTop);
    }
    if (abs(pThis->m_ptCursorRel.y - ptRel.y) > 15) {
        MoveWndToAbsPos(pThis, nLeft, pt.y - pThis->m_ptCursorRel.y);
    }
}
class CUtilDlgEx : public CWnd { // CDialog
public:
    MEMBER_AT(int, 0x98, m_wndWidth)
    MEMBER_AT(int, 0x9C, m_wndHeight)
    MEMBER_HOOK(void, 0x009A3E38, CreateUtilDlgEx)
};
static RECT& sRectQuestDlg = *reinterpret_cast<RECT*>(0x00BE2DF0);
void CUtilDlgEx::CreateUtilDlgEx_hook() {
    int nLeft = zclamp<int>(sRectQuestDlg.left - m_wndWidth / 2, 0, get_screen_width());
    int nTop = zclamp<int>(sRectQuestDlg.top - m_wndHeight / 2, 0, get_screen_height());
    // CDialog::CreateDlg(this, nLeft, nTop, m_wndWidth, m_wndHeight, 10, 1, 0);
    CWnd::CreateWnd(this, nLeft, nTop, m_wndWidth, m_wndHeight, 10, 1, nullptr, 1);
}
extern const SetItemData* g_pSetData;

// ========== MakeLayer_hook 缓存变量（文件作用域，?? SEH 辅助函数访问??==========
static IWzCanvasPtr s_cacheCanvas;
static int s_sigSet = -1, s_sigHover = -1, s_sigEq = -1;
static int s_sigW = -1, s_sigH = -1;
static unsigned int s_sigColor = 0;
static int s_cacheW = 0, s_cacheH = 0;

// SEH 崩溃日志（异常过滤函数，参数? POD，可安全放?? __except 中??
static int LogMakeLayerCrash(EXCEPTION_POINTERS* ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    void* addr = ep->ExceptionRecord->ExceptionAddress;
    uintptr_t target = 0;
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
        target = ep->ExceptionRecord->ExceptionInformation[1];
    }
    LOG_ERROR("MakeLayer crash swallowed: code=0x%08X addr=0x%08X target=0x%08X",
              static_cast<unsigned>(code),
              static_cast<unsigned>(reinterpret_cast<uintptr_t>(addr)),
              static_cast<unsigned>(target));
    return EXCEPTION_EXECUTE_HANDLER;
}

// 实际工作体（?? IWzCanvasPtr ?? COM 智能指针，不?? __try??
static void DoMakeLayerPostProcess(CUIToolTip* pThis, IWzCanvasPtr* result,
    int& nLeft, int& nTop, int nOrigWidth, int nOrigHeight, unsigned int uColor,
    bool bNeedSetPanel) {
    int nDisplayW = nOrigWidth;
    // 套装禁用或不存在时清缓存，防止残??
    if (!bNeedSetPanel) {
        s_cacheCanvas = nullptr;
    }
    if (bNeedSetPanel && result && *result && pThis->m_pLayer) {
        // 不在此重算：g_runtimeData 由 SetToolTip 路径稳定计算（已验证每次成功）。
        // 此处重算在绘制时刻 UID_GetTargetSetRuntime 会提前 return(空 rt) -> 件数变 0。
        const int sigSet   = g_pSetData->setId;
        const int sigHover = g_nHoveredItemId;
        const int sigEq    = g_runtimeData.nEquippedCount;
        const bool bCacheHit = s_cacheCanvas &&
            s_sigSet == sigSet && s_sigHover == sigHover && s_sigEq == sigEq &&
            s_sigColor == uColor && s_sigW == nOrigWidth && s_sigH == nOrigHeight;
        if (bCacheHit) {
            try {
                pThis->m_pLayer->RemoveCanvas(0);
                pThis->m_pLayer->InsertCanvas(s_cacheCanvas, 0, 255, 255, 100, 100);
                pThis->m_pLayer->width  = s_cacheW;
                pThis->m_pLayer->height = s_cacheH;
                *result = s_cacheCanvas;
                nDisplayW = s_cacheW;
            } catch (...) {}
        } else {
            IWzCanvasPtr oldCanvas = *result;
            int nSetPanelHeight = setpanel::CalculateHeight(g_pSetData);
            int nNewWidth = nOrigWidth + setpanel::SEP_GAP + setpanel::PANEL_W;
            int nNewHeight = (nSetPanelHeight > nOrigHeight) ? nSetPanelHeight : nOrigHeight;
            try {
                IWzCanvasPtr newCanvas;
                PcCreateObject<IWzCanvasPtr>(L"Canvas", newCanvas, nullptr);
                if (newCanvas) {
                    newCanvas->Create(nNewWidth, nNewHeight, vtMissing, vtMissing);
                    // 透明清底：新画布创建后默认底色不透明（白），
                    // tooltip 半透明 icon 区叠加后泛白，先全透明填充再 Blit。
                    newCanvas->DrawRectangle(0, 0, nNewWidth, nNewHeight, 0x00000000);
                    // 先复制原始装备信息到新画布左上??
                    setpanel::BlitCanvas(newCanvas, oldCanvas, 0, 0);
                    // 把套装面板绘制到右侧扩展??
                    pThis->m_pLayer->RemoveCanvas(0);
                    pThis->m_pLayer->InsertCanvas(newCanvas, 0, 255, 255, 100, 100);
                    pThis->m_pLayer->width = nNewWidth;
                    pThis->m_pLayer->height = nNewHeight;
                    *result = newCanvas;
                    nDisplayW = nNewWidth;
                    // 在右侧扩展区绘制套装面板（含未激活预览??
                    setpanel::Draw(newCanvas, nOrigWidth + setpanel::SEP_GAP, nNewHeight, g_pSetData, uColor);
                    // update cache
                    s_cacheCanvas = newCanvas;
                    s_cacheW = nNewWidth; s_cacheH = nNewHeight;
                    s_sigSet = sigSet; s_sigHover = sigHover; s_sigEq = sigEq;
                    s_sigColor = uColor; s_sigW = nOrigWidth; s_sigH = nOrigHeight;
                }
            } catch (...) {
                // 创建失败时回退到? canvas
            }
        }
    }


    // 屏幕边界校正：使提示框不超出屏?
    if (nLeft < 0) {
        nLeft = 0;
    }
    if (nTop < 0) {
        nTop = 0;
    }
    // tooltip 工作?? 800x600 逻辑坐??(nLeft/nTop 是逻辑?)，边界必须按逻?? 800x600??
    // 不能?? get_screen_width()(物理像??)，否则高分辨率下右??/底部夹取条件永远不成立??
    // 提示框会溢出逻辑画布而跑到屏幕外??
    int nBoundX = get_screen_width() - 1;
    if (nLeft + nDisplayW > nBoundX) {
        nLeft = nBoundX - nDisplayW;
    }
    int nBoundY = get_screen_height() - 1;
    int nTotalH = pThis->m_pLayer ? pThis->m_pLayer->height : nOrigHeight;
    if (nTop + nTotalH > nBoundY) {
        nTop = nBoundY - nTotalH;
    }
    pThis->m_pLayer->RelMove(nLeft, nTop);
}

// SEH 外包壳（参数? POD，安全包?? __try??
static void SafeMakeLayerPostProcess(CUIToolTip* pThis, IWzCanvasPtr* result,
    int& nLeft, int& nTop, int nOrigWidth, int nOrigHeight, unsigned int uColor,
    bool bNeedSetPanel) {
    __try {
        DoMakeLayerPostProcess(pThis, result, nLeft, nTop, nOrigWidth, nOrigHeight,
                               uColor, bNeedSetPanel);
    } __except (LogMakeLayerCrash(GetExceptionInformation())) {
        // 吞掉异常，阻止进程崩??
    }
}

IWzCanvasPtr* CUIToolTip::MakeLayer_hook(IWzCanvasPtr* result, int nLeft, int nTop, int bDoubleOutline, int bLogin, int bCharToolTip, unsigned int uColor) {
    const bool bNeedSetPanel = !bCharToolTip && g_pSetData &&
                               !IsSetItemKnownDisabled(g_pSetData->setId);
    const int nOrigWidth = m_nWidth;
    const int nOrigHeight = m_nHeight;
    // 保?? m_nWidth/m_nHeight 不变，?? MakeLayer 生成原始装备信息?? canvas
    CUIToolTip::MakeLayer(this, result, nLeft, nTop, bDoubleOutline, bLogin, bCharToolTip, uColor);
    if (!bCharToolTip) {
        SafeMakeLayerPostProcess(this, result, nLeft, nTop, nOrigWidth, nOrigHeight,
                                 uColor, bNeedSetPanel);
    }
    return result;
}
class CUIContextMenu : public CWnd { // CDialog
public:
    MEMBER_AT(int, 0xCC, m_nBtNumber)
};
void __fastcall CUIContextMenu__CreateDlg_hook(CUIContextMenu* pThis, void* _EDX, int l, int t, int w, int h, int z, int bScreenCoord, void* pData) {
    POINT ptCursor;
    CInputSystem::GetInstance()->GetCursorPos(&ptCursor);
    int nWidth = 100;
    int nHeight = 15 * (pThis->m_nBtNumber + 2);
    if (ptCursor.x + nWidth > get_screen_width()) {
        ptCursor.x = get_screen_width() - nWidth;
    }
    if (ptCursor.y + nHeight > get_screen_height()) {
        ptCursor.y = get_screen_height() - nHeight;
    }
    CWnd::CreateWnd(pThis, ptCursor.x, ptCursor.y, nWidth, nHeight, 10, 1, pData, 1);
}
void CTemporaryStatView::AdjustPosition_hook() {
    int nOffsetX = (get_screen_width() / 2) - 3 + (-32 * m_lTemporaryStat.GetCount());
    int nOffsetY = (get_screen_height() / 2) + get_adjust_cy() - 23;
    auto pos = m_lTemporaryStat.GetHeadPosition();
    while (pos) {
        auto pNext = m_lTemporaryStat.GetNext(pos);
        pNext->pLayer->RelMove((32 - pNext->pLayer->width) / 2 + nOffsetX, (32 - pNext->pLayer->height) / 2 - nOffsetY);
        pNext->pLayerShadow->RelMove((32 - pNext->pLayerShadow->width) / 2 + nOffsetX, (32 - pNext->pLayerShadow->height) / 2 - nOffsetY);
        nOffsetX += 32;
    }
}
int CTemporaryStatView::ShowToolTip_hook(CUIToolTip& uiToolTip, const POINT& ptCursor, int rx, int ry) {
    POINT ptAdjust = { ptCursor.x + 800 - get_screen_width(), ptCursor.y };
    return CTemporaryStatView::ShowToolTip(this, uiToolTip, ptAdjust, rx, ry);
}
int CTemporaryStatView::FindIcon_hook(const POINT& ptCursor, int& nType, int& nID) {
    POINT ptAdjust = { ptCursor.x + 800 - get_screen_width(), ptCursor.y };
    return CTemporaryStatView::FindIcon(this, ptAdjust, nType, nID);
}
int CUIStatusBar::GetShortCutIndexByPos_hook(int x, int y) {
    // 保护：分辨率切换/窗口重创中间态下 ms_pOrgStatusBar/ms_pOrgQuickSlot 可能为 null
    // （CWndMan::Destructor 会把它们置 null），直接解引用 -> 访问违例崩。
    if (!CWndMan::ms_pOrgStatusBar || !CWndMan::ms_pOrgQuickSlot) {
        return CUIStatusBar::GetShortCutIndexByPos(this, x, y);
    }
    x = x + CWndMan::ms_pOrgStatusBar->x - CWndMan::ms_pOrgQuickSlot->x;
    y = y + CWndMan::ms_pOrgStatusBar->y - CWndMan::ms_pOrgQuickSlot->y;
    return CUIStatusBar::GetShortCutIndexByPos(this, x, y);
}

class CWvsContext : public TSingleton<CWvsContext, 0x00BE7918> {
public:
    MEMBER_AT(CTemporaryStatView, 0x2EA8, m_temporaryStatView)
};
class CWvsPhysicalSpace2D : public TSingleton<CWvsPhysicalSpace2D, 0x00BEBFA0> {
public:
    MEMBER_AT(RECT, 0x24, m_rcMBR)
};
void CMapLoadable::RestoreViewRange_hook() {
    auto pSpace2D = CWvsPhysicalSpace2D::GetInstance();
    m_rcViewRange.left = get_int32(m_pPropFieldInfo->item[L"VRLeft"], pSpace2D->m_rcMBR.left - 20) + get_screen_width() / 2;
    m_rcViewRange.top = get_int32(m_pPropFieldInfo->item[L"VRTop"], pSpace2D->m_rcMBR.top - 60) + get_screen_height() / 2;
    m_rcViewRange.right = get_int32(m_pPropFieldInfo->item[L"VRRight"], pSpace2D->m_rcMBR.right + 20) - get_screen_width() / 2;
    m_rcViewRange.bottom = get_int32(m_pPropFieldInfo->item[L"VRBottom"], pSpace2D->m_rcMBR.bottom + 190) - get_screen_height() / 2;
    if (m_rcViewRange.right - m_rcViewRange.left <= 0) {
        int mid = (m_rcViewRange.left + m_rcViewRange.right) / 2;
        m_rcViewRange.left = mid;
        m_rcViewRange.right = mid;
    }
    if (m_rcViewRange.bottom - m_rcViewRange.top <= 0) {
        int mid = (m_rcViewRange.top + m_rcViewRange.bottom) / 2;
        m_rcViewRange.top = mid;
        m_rcViewRange.bottom = mid;
    }
    m_rcViewRange.top += get_adjust_cy();
    m_rcViewRange.bottom += get_adjust_cy();
}
static auto CMapLoadable__MakeGrid_jmp = 0x0063EAD6;
static auto CMapLoadable__MakeGrid_ret = 0x0063EADC;
void __declspec(naked) CMapLoadable__MakeGrid_hook() {
    __asm {
        sar     ecx, 1                          ; overwritten instructions
        neg     eax
        sub     eax, ecx
        sub     eax, g_nAdjustCenterY           ; eax -= g_nAdjustCenterY
        jmp     [ CMapLoadable__MakeGrid_ret ]
    }
}

static uintptr_t CWzGr2D__AdjustCenterY_jmp;
static uintptr_t CWzGr2D__AdjustCenterY_ret;
void __declspec(naked) CWzGr2D__AdjustCenterY_hook() {
    __asm {
        pushfd                                  ; push flags onto stack
        sub     ecx, g_nAdjustCenterY           ; nCenterY -= nAdjustCenterY
        mov     [ ebp - 0x14 ], ecx
        lea     edx, [ esi + 0xC4 ]             ; overwritten instruction
        popfd                                   ; pop flags from stack
        jmp     [ CWzGr2D__AdjustCenterY_ret ]
    }
}

HRESULT __stdcall CMapLoadable__raw_WrapClip_hook(IWzVector2D* pThis, VARIANT pOrigin, int nWrapLeft, int nWrapTop, unsigned int uWrapWidth, unsigned int uWrapHeight, VARIANT bClip) {
    nWrapLeft = nWrapLeft + 400 - (SCREEN_WIDTH_MAX / 2);
    nWrapTop = nWrapTop + 300 - (SCREEN_HEIGHT_MAX / 2) - ((SCREEN_HEIGHT_MAX - 600) / 2);
    uWrapWidth = uWrapWidth - 800 + SCREEN_WIDTH_MAX;
    uWrapHeight = uWrapHeight - 600 + SCREEN_HEIGHT_MAX;
    return pThis->raw_WrapClip(pOrigin, nWrapLeft, nWrapTop, uWrapWidth, uWrapHeight, bClip);
}
HRESULT __stdcall CField_LimitedView__raw_Copy_hook(IWzCanvas* pThis, int nDstLeft, int nDstTop, IWzCanvas* pSource, VARIANT nAlpha) {
    nDstLeft = nDstLeft + (SCREEN_WIDTH_MAX / 2) - 400;
    nDstTop = nDstTop + (SCREEN_HEIGHT_MAX / 2) - 300 + ((SCREEN_HEIGHT_MAX - 600) / 2);
    return pThis->raw_Copy(nDstLeft, nDstTop, pSource, nAlpha);
}
HRESULT __fastcall CField_LimitedView__CopyEx_hook(IWzCanvas* pThis, void* _EDX, int nDstLeft, int nDstTop, IWzCanvas* pSource, CANVAS_ALPHATYPE nAlpha, int nWidth, int nHeight, int nSrcLeft, int nSrcTop, int nSrcWidth, int nSrcHeight, const Ztl_variant_t& pAdjust) {
    nDstLeft = nDstLeft + (SCREEN_WIDTH_MAX / 2) - 400;
    nDstTop = nDstTop + (SCREEN_HEIGHT_MAX / 2) - 300 + ((SCREEN_HEIGHT_MAX - 600) / 2);
    return pThis->CopyEx(nDstLeft, nDstTop, pSource, nAlpha, nWidth, nHeight, nSrcLeft, nSrcTop, nSrcWidth, nSrcHeight, pAdjust);
}
HRESULT __stdcall CUIScreenMsg__raw_RelMove_hook(IWzVector2D* pThis, int nX, int nY, VARIANT nTime, VARIANT nType) {
    nX = nX + 290 - SCREEN_MESSAGE_WIDTH;
    if (!CONSTANTS_CENTER_STATUSBAR && get_screen_width() > 800 && CUIStatusBar::GetInstance()->m_bQuickSlotUp) {
        nY = nY + 443 - 365;
    }
    return pThis->raw_RelMove(nX, nY, nTime, nType);
}
HRESULT __fastcall CUIScreenMsg__RelMove_hook(IWzVector2D* pThis, void* _EDX, int nX, int nY, const Ztl_variant_t& nTime, const Ztl_variant_t& nType) {
    nX = nX + 290 - SCREEN_MESSAGE_WIDTH;
    if (!CONSTANTS_CENTER_STATUSBAR && get_screen_width() > 800 && CUIStatusBar::GetInstance()->m_bQuickSlotUp) {
        nY = nY + 443 - 365;
    }
    return pThis->RelMove(nX, nY, nTime, nType);
}
class CUIMiniMap : public CUIWnd, public TSingleton<CUIMiniMap, 0x00BED788> {
};
class CWzGr2D : public IWzGr2D {
public:
    struct SCREENMODE {
        unsigned char pad0[0x5C];
        MEMBER_AT(int, 0x0, nWidth)
        MEMBER_AT(int, 0x4, nHeight)
        MEMBER_AT(int, 0x58, bFullScreen)
    };
    MEMBER_AT(SCREENMODE, 0x20, m_screenMode)
    MEMBER_AT(int, 0x90, m_bInitialized)
    MEMBER_AT(int, 0x94, m_hrErrorCode)
    typedef int(__thiscall* FindScreenMode_t)(CWzGr2D*, SCREENMODE*, int, int, int, int);
    inline static FindScreenMode_t FindScreenMode;
    HRESULT ScreenResolution(int nWidth, int nHeight) {
        if (!nWidth || !nHeight) {
            return E_INVALIDARG;
        }
        if (m_screenMode.nWidth == nWidth && m_screenMode.nHeight == nHeight) {
            return S_OK;
        }
        SCREENMODE mode;
        if (!m_bInitialized || !FindScreenMode(this, &mode, m_screenMode.bFullScreen, nWidth, nHeight, 0)) {
            return E_FAIL;
        }
        m_screenMode = mode;
        m_hrErrorCode = 0x88760869; // D3DERR_DEVICENOTRESET
        PatchBossHPBar(nWidth); // 不论谁触发分辨率切换，血条宽度都跟??
        return S_OK;
    }
};
void ApplyKeyboardLayoutPatches() {
    // TODO: Addresses from BeiDou, need verification for this version
    // Patch4(0x008D155C + 1, g_nScreenHeight + 1);
    // Patch4(0x008D155C + 2, 815);
    // Patch4(0x008D182E + 1, g_nScreenHeight + 1);
    // Patch4(0x008D182E + 2, 815);
    // Patch4(0x008D1AC0 + 1, g_nScreenHeight + 1);
    // Patch4(0x008D1AC0 + 2, 815);
    // Patch4(0x009945C0 + 2, (unsigned int)(-g_nScreenHeight / 2));
    // Patch4(0x009945C8 + 2, (unsigned int)(-g_nScreenWidth / 2));
    // Patch4(0x008CCDA0 + 1, g_nScreenHeight);
    // Patch4(0x008CCDA4 + 1, g_nScreenWidth);
    // Patch4(0x008CCDA8 + 1, g_nScreenHeight);
    // Patch4(0x008CCDAE + 1, g_nScreenWidth);
    // Patch4(0x009D2E84 + 1, g_nScreenHeight - 1);
    // Patch4(0x009D2E8A + 1, g_nScreenWidth - 1);
    // Patch4(0x008EBC58 + 1, g_nScreenHeight);
    // Patch4(0x008EBC3C + 1, g_nScreenWidth);
    // Patch4(0x0089B639 + 1, g_nScreenHeight - 86);
    // Patch4(0x0089B6F7 + 1, g_nScreenWidth - 405);
    // Patch4(0x00BE2738, (unsigned int)(g_nScreenWidth / 2));
    // Patch4(0x00BE2DF4, (unsigned int)(g_nScreenHeight / 2));
    // Patch4(0x00BE2DF0, (unsigned int)(g_nScreenWidth / 2));
}
void CenterGameWindow() {
    HWND hWnd = CWvsApp::GetInstance()->m_hWnd;
    if (!hWnd) return;
    auto gr = reinterpret_cast<CWzGr2D*>(get_gr().GetInterfacePtr());
    if (gr->m_screenMode.bFullScreen) {
        return;
    }
    //Sleep(30);
    DWORD dwStyle = GetWindowLongA(hWnd, GWL_STYLE);
    if (dwStyle & (WS_MAXIMIZE | WS_MINIMIZE)) {
        ShowWindow(hWnd, SW_RESTORE);
    }
    RECT rc = { 0, 0, g_nScreenWidth, g_nScreenHeight };
    AdjustWindowRectEx(&rc, 0xCA0000, FALSE, 0);
    int nWinWidth = rc.right - rc.left;
    int nWinHeight = rc.bottom - rc.top;
    HMONITOR hMonitor = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi = { sizeof(mi) };
    GetMonitorInfoA(hMonitor, &mi);
    int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - nWinWidth) / 2;
    int y = mi.rcWork.top + (mi.rcWork.bottom - mi.rcWork.top - nWinHeight) / 2;
    if (x < mi.rcWork.left) x = mi.rcWork.left;
    if (y < mi.rcWork.top) y = mi.rcWork.top;
    SetWindowPos(hWnd, HWND_TOP, x, y, nWinWidth, nWinHeight, SWP_SHOWWINDOW | SWP_FRAMECHANGED | SWP_NOACTIVATE);
}
void set_screen_resolution(int nResolution, bool bSave) {
    int nScreenWidth = 800;
    int nScreenHeight = 600;
    switch (nResolution) {
    case 1:
        nScreenWidth = 1024;
        nScreenHeight = 768;
        break;
    case 2:
        nScreenWidth = 1366;
        nScreenHeight = 768;
        break;
    case 3:
        nScreenWidth = 1600;
        nScreenHeight = 900;
        break;
    case 4:
        nScreenWidth = 1920;
        nScreenHeight = 1080;
        break;
    }
    PatchBossHPBar(nScreenWidth); // keep boss HP bar aligned to screen width
    if (nScreenWidth != g_nScreenWidth || nScreenHeight != g_nScreenHeight) {
        auto gr = reinterpret_cast<CWzGr2D*>(get_gr().GetInterfacePtr());
        // ?????? 1080P ??????????? 1080P???????????????
        int screenX = GetSystemMetrics(SM_CXSCREEN);
        int screenY = GetSystemMetrics(SM_CYSCREEN);
        if (nScreenWidth == 1920 && nScreenHeight == 1080 && screenX == 1920 && screenY == 1080) {
            gr->m_screenMode.bFullScreen = true;
        } else {
            gr->m_screenMode.bFullScreen = false;
        }
        if (FAILED(gr->ScreenResolution(nScreenWidth, nScreenHeight))) {
            return;
        }
        g_nScreenWidth = nScreenWidth;
        g_nScreenHeight = nScreenHeight;
        // 4:3 (e.g. 800x600, 1024x768): native fill, no vertical center offset.
        // Widescreen (16:9): keep (H-600)/2 to center the 4:3 play area vertically.
        if (nScreenWidth * 600 == nScreenHeight * 800) {
            g_nAdjustCenterY = 0;
        } else {
            g_nAdjustCenterY = (g_nScreenHeight - 600) / 2;
        }
        PatchCursorBounds(); // 分辨率改变时同步光标可移动范围到实际尺??
        if (CWndMan::IsInstantiated()) {
            CWndMan::GetInstance()->ResetOrgWindow();
            // Adjust CUtilDlgEx position
            sRectQuestDlg.top = get_screen_height() / 2;
            sRectQuestDlg.left = get_screen_width() / 2;
        }
        if (CWvsContext::IsInstantiated()) {
            CWvsContext::GetInstance()->m_temporaryStatView.AdjustPosition_hook();
        }
        CField* field = get_field();
        if (field) {
            reinterpret_cast<CMapLoadable*>(field)->RestoreViewRange_hook();
            // CMapLoadable::ReloadBack
            reinterpret_cast<void(__thiscall*)(CMapLoadable*)>(0x00644491)(reinterpret_cast<CMapLoadable*>(field));
        }
        AdjustKeyboardLayoutByResolution(nScreenWidth, nScreenHeight);
        CenterGameWindow();
        CUIDamageRank::GetInstance().PositionToTopRight();
        RecenterDailyCheckinWindow();
    }
    if (bSave) {
        g_nResolution = nResolution;
    }
}


void AttachResolutionMod() {
    SomeFunction();
    ApplyLongQuickSlot();
    ClientConfig::Init();
    FixIme::HookNew();
    FixBuddy::Hook();
    ATTACH_HOOK(set_stage, set_stage_hook);
    ATTACH_HOOK(CConfig::GetUIWndPos, CConfig::GetUIWndPos_hook);
    ATTACH_HOOK(CConfig::LoadCharacter, CConfig::LoadCharacter_hook);
    ATTACH_HOOK(CConfig::LoadGlobal, CConfig::LoadGlobal_hook);
    ATTACH_HOOK(CConfig::SaveGlobal, CConfig::SaveGlobal_hook);
    ATTACH_HOOK(CConfig::ApplySysOpt, CConfig::ApplySysOpt_hook);
    ATTACH_HOOK(CUISysOpt::OnCreate, CUISysOpt::OnCreate_hook);
    ATTACH_HOOK(CUISysOpt::OnChildNotify, CUISysOpt::OnChildNotify_hook);
    ATTACH_HOOK(CUISysOpt::Destructor, CUISysOpt::Destructor_hook);
    // 装备查看勾选框挂在真实的"游戏设置"窗 CUIGameOpt（OnCreate @ 0x993a30）
    ATTACH_HOOK(CUIGameOpt::OnCreate, CUIGameOpt::OnCreate_hook);
    ATTACH_HOOK(CUIGameOpt::OnChildNotify, CUIGameOpt::OnChildNotify_hook);
    ATTACH_HOOK(CCheckBoxNotifyProbe::Notify, CCheckBoxNotifyProbe::Notify_hook);   // [诊断] 复选框点击通知探针
    ATTACH_HOOK(CUISysOptWritebackProbe::Writeback, CUISysOptWritebackProbe::Writeback_hook);   // [修复] 写回后校正我们的勾选
    ATTACH_HOOK(CUIGameOptWritebackProbe::Writeback, CUIGameOptWritebackProbe::Writeback_hook);
    Patch4(0x00993E48 + 1, 0x116);             // CUIGameOpt OK/Cancel button Y: 262 -> 278
    Patch4(0x009945BC + 1, 372);               // CUISysOpt::OnCreate - shift ok/cancel buttons
    Patch4(0x009F7078 + 1, SCREEN_HEIGHT_MAX); // CWvsApp::CreateWndManager - nHeight
    Patch4(0x009F707D + 1, SCREEN_WIDTH_MAX);  // CWvsApp::CreateWndManager - nWidth
    ATTACH_HOOK(CInputSystem::SetCursorVectorPos, CInputSystem::SetCursorVectorPos_hook);
    ATTACH_HOOK(CInputSystem::SetCursorPos, CInputSystem::SetCursorPos_hook);
    PatchCursorBounds(); // 分辨?? >800x600 时把光标范围?? 800x600 放??
    ATTACH_HOOK(CWndMan::Constructor, CWndMan::Constructor_hook);
    ATTACH_HOOK(CWndMan::Destructor, CWndMan::Destructor_hook);
    ATTACH_HOOK(CWndMan::GetOrgWindow, CWndMan::GetOrgWindow_hook);
    ATTACH_HOOK(CWnd::CreateWnd, CWnd::CreateWnd_hook);
    ATTACH_HOOK(CWnd__OnMoveWnd, CWnd__OnMoveWnd_hook);
    // CUtilDlgEx::CreateUtilDlgEx - adjust for screen bounds
    ATTACH_HOOK(CUtilDlgEx::CreateUtilDlgEx, CUtilDlgEx::CreateUtilDlgEx_hook);
    // CUIToolTip::MakeLayer - handle maximum bounds for CUIToolTip
    ATTACH_HOOK(CUIToolTip::MakeLayer, CUIToolTip::MakeLayer_hook);
    // CUIToolTip::SetToolTip_Equip2 - 屏幕宽高补??
    // 原指??: mov eax,800/600; cmp eax,[eax+0x1CA]
    // 问??: 800/600 硬编??, 高分辨率下工具提示位??/可见性异??
    // 修??: 不?? opcode, 只?? mov ?? imm32 为实际宽??(B8 XX XX XX XX ?? B8 实际??/??)
    //       不?? cmp(3B 80 CA 01 00 00), 其?? [实际??+0x1CA], 所有常见分辨??(<3638)都落在同? 4KB 页安?
    Patch4(0x008EBC3C + 1, g_nScreenWidth);   // mov eax, 800 ?? mov eax, 实际??
    Patch4(0x008EBC58 + 1, g_nScreenHeight);  // mov eax, 600 ?? mov eax, 实际??
    // CUIContextMenu::CUIContextMenu - reposition right click menu
    PatchCall(0x009966E3, &CUIContextMenu__CreateDlg_hook);
    // CTemporaryStatView - reposition buff display
    ATTACH_HOOK(CTemporaryStatView::AdjustPosition, CTemporaryStatView::AdjustPosition_hook);
    ATTACH_HOOK(CTemporaryStatView::ShowToolTip, CTemporaryStatView::ShowToolTip_hook);
    ATTACH_HOOK(CTemporaryStatView::FindIcon, CTemporaryStatView::FindIcon_hook);
    // CUIStatusBar - handle quickslot position
    Patch4(0x008CFD50 + 1, SCREEN_WIDTH_MAX); // CUIStatusBar::CUIStatusBar
    ATTACH_HOOK(CUIStatusBar::GetShortCutIndexByPos, CUIStatusBar::GetShortCutIndexByPos_hook);
    // CMapLoadable - handle view range
    ATTACH_HOOK(CMapLoadable::RestoreViewRange, CMapLoadable::RestoreViewRange_hook);
    PatchJmp(CMapLoadable__MakeGrid_jmp, &CMapLoadable__MakeGrid_hook);
    // CMapLoadable::TransientLayer_Weather - weather effects
    PatchCall(0x0064106B, &CMapLoadable__raw_WrapClip_hook, 6);
    Patch4(0x0064043E + 1, SCREEN_WIDTH_MAX / 2);
    Patch4(0x00640443 + 1, SCREEN_HEIGHT_MAX / 2);
    Patch4(0x00640599 + 2, SCREEN_WIDTH_MAX / 2 - 10);
    Patch4(0x006405BA + 2, SCREEN_HEIGHT_MAX - 10);
    Patch4(0x00640606 + 1, SCREEN_WIDTH_MAX);
    Patch4(0x00640618 + 1, SCREEN_HEIGHT_MAX);
    Patch4(0x00640626 + 1, SCREEN_WIDTH_MAX / 2);
    Patch4(0x00640639 + 1, SCREEN_WIDTH_MAX);
    Patch4(0x0064064B + 1, SCREEN_HEIGHT_MAX);
    Patch4(0x00640656 + 2, -SCREEN_WIDTH_MAX / 2);
    Patch4(0x006406C3 + 1, SCREEN_WIDTH_MAX);
    Patch4(0x006406D5 + 1, SCREEN_HEIGHT_MAX);
    Patch4(0x006406FA + 2, SCREEN_HEIGHT_MAX / 2);
    // CField_LimitedView::Init
    Patch4(0x0055B808 + 1, SCREEN_HEIGHT_MAX);                                      // m_pCanvasDark->raw_Create - uHeight
    Patch4(0x0055B80D + 1, SCREEN_WIDTH_MAX);                                       // m_pCanvasDark->raw_Create - uWidth
    Patch4(0x0055B884 + 1, SCREEN_HEIGHT_MAX);                                      // m_pCanvasDark->raw_DrawRectangle - uHeight
    Patch4(0x0055BB2F + 1, -SCREEN_HEIGHT_MAX / 2 - (SCREEN_HEIGHT_MAX - 600) / 2); // m_pLayerDark->raw_RelMove - nY
    Patch4(0x0055BB35 + 1, -SCREEN_WIDTH_MAX / 2);                                  // m_pLayerDark->raw_RelMove - nX
    // CField_LimitedView::DrawViewRange
    PatchCall(0x0055BEFE, &CField_LimitedView__raw_Copy_hook, 6);
    PatchCall(0x0055C08E, &CField_LimitedView__CopyEx_hook);
    PatchCall(0x0055C1DD, &CField_LimitedView__CopyEx_hook);
    // CUIScreenMsg - screen message width
    Patch4(0x0089AF33 + 1, SCREEN_MESSAGE_WIDTH);              // CUIScreenMsg::CUIScreenMsg
    Patch4(0x0089B2C6 + 1, SCREEN_MESSAGE_WIDTH);              // CUIScreenMsg::ScrMsg_Add
    PatchCall(0x0089B6FE, &CUIScreenMsg__raw_RelMove_hook, 6); // CUIScreenMsg::LayoutScrMsg
    PatchCall(0x0089BA13, &CUIScreenMsg__RelMove_hook);        // CUIScreenMsg::MoveScrMsg
    // CSlideNotice - sliding notice width
    Patch4(0x007E15BE + 1, SCREEN_WIDTH_MAX); // CSlideNotice::CSlideNotice
    Patch4(0x007E16BE + 1, SCREEN_WIDTH_MAX); // CSlideNotice::OnCreate
    Patch4(0x007E1E07 + 2, SCREEN_WIDTH_MAX); // CSlideNotice::SetMsg
    // CUIEquip::IsMyAddon - fix equip window stuttering when moving
    Patch4(0x007FDF30 + 2, 0x5B4); // offsetof(CUIEquip, m_pUIPetEquip)
    // Gr2D_DX8.dll
    CWzGr2D::FindScreenMode = reinterpret_cast<CWzGr2D::FindScreenMode_t>(GetAddressByPattern("GR2D_DX8.DLL", "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 EC 68"));
    CWzGr2D__AdjustCenterY_jmp = reinterpret_cast<uintptr_t>(GetAddressByPattern("GR2D_DX8.DLL", "8D 96 C4 00 00 00"));
    CWzGr2D__AdjustCenterY_ret = CWzGr2D__AdjustCenterY_jmp + 6;
    PatchJmp(CWzGr2D__AdjustCenterY_jmp, &CWzGr2D__AdjustCenterY_hook);
}

