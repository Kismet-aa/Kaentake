#pragma warning(disable:4819)
// equipview.cpp  在游戏设置窗口"装备查看"开关，注入一个自定义复选按钮。
//
// 功能：在游戏设置窗 CUIGameOpt 里的"学院大乱斗"下方，注入一个"装备查看"复选框（带直标签），
//       当勾选/取消时，发送 0x3717 (EQUIP_VIEW_TOGGLE) 包给服务端，
//       由 EquipViewToggleHandler 翻转 allowViewEquip。
//
// 设定（与"允许他人查看我装备属性"一起，）：
//   * allowViewEquip=true（默认）：选框勾选，打开装备时能看到装备的真实属性（STR/DEX/PAD/MAD...）。
//   * allowViewEquip=false（取消）：打开别人装备时只能看"穿了什么装备"图标/物品名（itemID 拼接），
//     不会收到服务端真实属性，userInfoExResult 服务器字段写 0，客户端 tooltip 值显示/0 禁用。
//   * "关闭"=重新打开装备属性，看不到别人装备真实属性。
//
// 细节：
//   * 游戏设置窗口 CUIGameOpt::OnCreate @ 0x993a30，OnChildNotify @ 0x993f2c 已被 hook。
//   * 原版复选框 CCtrlCheckBox 构造流程为：
//     "ZAlloc(108) -> ctor(0x46A367) -> sub_4739BA(位移=parent+0x84, a2=checkbox) -> CreateCtrl(parent,id,128,y,&cp)" 二进制。
//   * 关键：IDA 字节实现 CUIGameOpt::OnCreate @0x993a30 / sub_4739BA @0x4739BA，
//     注意游戏 ZAllocEx<ZAllocAnonSelector>::Alloc(108) 分配（108==sizeof(CCtrlCheckBox)==0x6C），
//     不能当 C++ new，游戏内存/对象体系不一样。
//     sub_4739BA 是 thiscall，this(ecx) = CUIGameOpt+0x84 的位移，栈参数 a2 = checkbox 指针，
//     retn 4 是 callee 清栈，注意位移[1](parent+0x88) 作为 checkbox 位移的 this。
//     注意可能把 checkbox 当 this 传 sub_473E31 的 Release 位移+4 值（pCheck+4 的 ctor 与全局变量 off_AF1DA4 ->
//     只用于读数据，不要改写，在 step3 前要注意）。
//     0x4739BA 的 E8 24 07 跳转字节实现，注意 sub_4284FF(CCtrlButton 的) 也可能。
//     CreateCtrl 原函数是 checkbox 的 vtable+32(index 8) 取函数指针，不是 C++ 虚函数帧。
//     CreateCtrl 内部 sub_4DFBFE 把 checkbox 挂到 CUIGameOpt 控件树，draw/消息路由从控件树找到。
//   * 控件 ID=1013，Y=249，在另一个原控件 ID=1012 Y=231 之下，隔 18 像素，写直标签。
//   * CreateCtrl 内部自动挂到 CUIGameOpt 控件树，所以"原控件追踪"无固定位置/循环依赖。
//   * 在 OnChildNotify(a3==200, a2==1013) 中 toggle g_bAllowViewEquip + 置脏标记。
//   * g_bAllowViewEquip 初始 true，登录时由服务器 0x3718 (EQUIP_VIEW_STATE) 包下发真实状态（PacketDispatcher 收包 SetAllowViewEquip），
//     翻转时 EquipViewToggle 包同步为 0x3718 刷新，所以重开游戏/切频道选状态保持一致。
//
// 持久化存储位置：IDA 未标注
//   * 原版游戏把复选状态存于 WZ/img，或 CConfig（CConfig::GetOpt_BOOL 等），底层是 Windows 注册表（HKEY）。
//   * CConfig 的 CONFIG_GAMEOPT 是固定 0x44 字节结构，不能把全部字段，
//     所以本修改用全局变量 + 服务器下发/登录状态，不发注册表/WZ。
//
// 编码：本文件 GBK(ANSI) 编码，注释中文，标识符英文。

#include "pch.h"
#include "hook.h"
#include "debug.h"
#include "wvs/packet.h"      // COutPacket
#include "wvs/wnd.h"         // CWnd
#include "wvs/clientsocket.h" // CClientSocket::GetInstance()->SendPacket
#include "wvs/ctrlwnd.h"     // CCtrlCheckBox
#include "wvs/wndman.h"      // CWndMan
#include "ztl/ztl.h"

#include <windows.h>

// ---------------------------------------------------------------------------
// 状态
// ---------------------------------------------------------------------------
static bool g_bAllowViewEquip = true;  // 业务状态（发包/显示判定；由服务端 0x3718 与点击同步）
static bool g_bEquipViewDirty = false;  // 当 checkbox 改动未上报，在 SaveGlobal/CUIGameOpt 关闭时统一上报（模拟原生"确认按钮"）
static void* s_pEquipViewCheck = nullptr;  // 我们注入的复选框对象（服务端下发 0x3718 时同步勾选视觉）
static void* s_pEquipViewWnd = nullptr;    // [2026-09-27 直注] 已注入复选框的窗口对象（去重）

void EquipView_RequestDeferredRecheck();   // 前置声明（定义见本文件下方）

// ---------------------------------------------------------------------------
// [2026-09-27 扩槽] 接入原生"全局设置缓存 ↔ 窗口配置槽 ↔ 控件"链路。
//   已挖清的原生链路（逐指令核对）：
//     * 全局设置缓存单例 [0x00BEBF9C]，其 +0x20 起为 17 个设置槽
//       （前 12 槽对应 12 个原生复选框，含被收集/写回跳过的保留槽）。
//     * CUIGameOpt::OnCreate 用 rep movsd(17 dwords) 把"全局+0x20 → 窗口+0x138"
//       （窗口 +0x138 起即窗口配置槽数组）。
//     * 收集函数(0x9940BD)/写回函数(0x993FFD) 对前 12 槽中的 11 组做
//       "控件[+0x88+8k].+0x48 ↔ 配置[+0x138+4k]" 双向搬运（第 7 组被原生跳过）。
//   扩槽做法：使用"最后一个保留槽 +0x60"作为"装备查看"的持久槽：
//     * 点击（收集）：控件状态 → 全局槽 +0x60；
//     * 打开窗口（写回/初始化）：全局槽 +0x60 → SetChecked。
//   原函数一行不改；该槽在被 OnCreate 拷贝的 17 dwords 内，跨窗口自动生效。
// ---------------------------------------------------------------------------
static int* EquipView_GlobalSlot() {
    void* pGlobal = *reinterpret_cast<void**>(0x00BEBF9C);
    if (!pGlobal || IsBadReadPtr(pGlobal, 0x80)) {
        return nullptr;
    }
    return reinterpret_cast<int*>(reinterpret_cast<char*>(pGlobal) + 0x60);
}
// 供 resolution.cpp（源头捕获/写回 hook）写入/读取该槽
void EquipView_SetGlobalSlot(int v) {
    if (int* p = EquipView_GlobalSlot()) { *p = v ? 1 : 0; }
    LOG_INFO("[EquipView] [slot] write global+0x60 -> %d", v ? 1 : 0);
}
int EquipView_GetGlobalSlot() {
    if (int* p = EquipView_GlobalSlot()) { return (*p) ? 1 : 0; }
    return g_bAllowViewEquip ? 1 : 0;   // 兜底
}

bool IsAllowViewEquip() { return g_bAllowViewEquip; }
void SetAllowViewEquip(bool b) {
    // [2026-09-27 修复] 只更新内部状态，绝不直接回写控件视觉！
    //   视觉统一由"点击源头 / 写回 hook / 延迟校正"三条路径走 SetChecked。
    LOG_INFO("[EquipView] SetAllowViewEquip(%d) [no visual override]", b ? 1 : 0);
    g_bAllowViewEquip = b;
    EquipView_SetGlobalSlot(b ? 1 : 0);   // [扩槽] 同步进原生持久槽（跨窗口生效）
    EquipView_RequestDeferredRecheck();   // 窗口若开着，延迟把视觉对齐（内含空指针/SEH 防护）
}

// 新控件 ID（原版上一格为 1012）
static constexpr unsigned int kCheckEquipView = 1013;
// 新控件位置（Y=249 在"学院大乱斗"ID=1012 Y=231 之下，隔 18 像素）
static constexpr int kCheckEquipView_X = 128;
static constexpr int kCheckEquipView_Y = 249;
// 发包 opcode（对应 EquipViewToggleHandler 接收）
static constexpr int kOpcode_EquipViewToggle = 0x3717;

// 本文件不写任何直标签/复选框文本，UI 文本由游戏原有的直标签负责，本修改只注入控件、不写文本。

// ---------------------------------------------------------------------------
// 发包
// ---------------------------------------------------------------------------
static void SendEquipViewToggle(bool bOn) {
    // [2026-09-27] 一次点击 = 一次发包（不做任何频率限制）。
    //   协议语义 = "目标状态"（0=关闭 1=开启），服务端幂等处理。
    COutPacket o(kOpcode_EquipViewToggle);
    o.Encode1(bOn ? 1 : 0);
    CClientSocket::GetInstance()->SendPacket(o);
    LOG_INFO("[EquipView] sent toggle req -> %d", (int)bOn);
}

// ---------------------------------------------------------------------------
// Hook：CUIGameOpt::OnCreate 末尾追加"装备查看"复选框
// ---------------------------------------------------------------------------
// 注意：本文件不负责 ATTACH_HOOK，实际"游戏设置窗"挂在 resolution.cpp 的 CUIGameOpt hook 调用本文件的函数。
// OnCreate / OnChildNotify 由 resolution.cpp 的 CUIGameOpt hook 调用本文件的实现。

// 在游戏设置窗（CUIGameOpt，真实游戏窗）末尾追加"装备查看"复选框
//
// 关键：原版 CUIGameOpt::OnCreate 原逻辑，原每格复选框为：
// "new CCtrlCheckBox() -> sub_4739BA(ctrl位移,a2=0) -> CreateCtrl(parent,...)" 二进制。
// sub_4739BA 的 this 是 CCtrlCheckBox 位移，a2=0 时内部字段+注册订阅。
// 然后由 parent+偏移 CreateCtrl 内部 sub_4DFBFE 自动把 ctrl 挂到 CUIGameOpt 控件树，
// 原版 Draw/消息路由从控件树找到，所以/响应来自字段的 parent 成员也无固定位置依赖。
void EquipView_RequestDeferredRecheck();   // [2026-09-27] 前置声明（定义见本文件下方）
void EquipView_AddCheckBox(CWnd* pParent) {
    if (!pParent) return;
    // [2026-09-27 直注去重] OnCreate 钩子（若生效）与 CreateWnd 直注（新增直注路径）可能各调用
    //   一次 —— 同一窗口对象只注入一个复选框。
    if (pParent == s_pEquipViewWnd && s_pEquipViewCheck &&
        !IsBadReadPtr(s_pEquipViewCheck, 0x6C)) {
        LOG_INFO("[EquipView] AddCheckBox skipped (already injected for window %p)", (void*)pParent);
        return;
    }

    CCtrlCheckBox* pCheck = (CCtrlCheckBox*)ZAllocEx<ZAllocAnonSelector>::s_Alloc(0x6C);
    if (!pCheck) { LOG_WARN("[EquipView] ZAlloc failed"); return; }

    new (pCheck) CCtrlCheckBox();

    CCtrlCheckBox::CREATEPARAM cp;
    *(unsigned int*)cp.sDefaultRaw = 0;

    static void* s_pSub4739BA = nullptr;
    static bool s_bScanned = false;
    if (!s_bScanned) {
        s_pSub4739BA = GetAddressByPatternQuiet(NULL,
            "55 8B EC 51 51 8B 45 08 56 8B F1 8D 48 08 F7 D8 1B C0 23 C1 8B C8 83 C0 F8 F7 D9 1B C9 23 C8 89 4D FC 8D 4D F8 E8 24 07");
        s_bScanned = true;
    }
    if (s_pSub4739BA) {
        void* pReg = nullptr;
        __asm {
            push pCheck
            mov ecx, pParent
            add ecx, 0x84
            call s_pSub4739BA
            mov pReg, eax
        }
        const unsigned uNext = pReg ? *(unsigned*)((char*)pReg + 4) : 0u;
        if (uNext) {
            pCheck = (CCtrlCheckBox*)(uintptr_t)uNext;
        }
    } else {
        LOG_WARN("[EquipView] sub_4739BA not found, skip");
    }

    void** ppVt = *(void***)pCheck;
    typedef void(__thiscall* fnCreateCtrl)(void* pThis, CWnd* pParent, unsigned int nId, int l, int t, void* pData);
    fnCreateCtrl pCreateCtrl = (fnCreateCtrl)ppVt[8];
    pCreateCtrl(pCheck, pParent, kCheckEquipView, kCheckEquipView_X, kCheckEquipView_Y, &cp);
    s_pEquipViewCheck = pCheck;   // 记下对象：服务端下发状态时同步勾选视觉
    s_pEquipViewWnd = pParent;    // [2026-09-27 直注] 记录所在窗口（去重）
    // [2026-09-27 扩槽] 初始勾选以"原生全局槽(0xBEBF9C+0x60)"为准（它是服务端下发/
    //   点击收集的汇聚点），无槽时兜底用 g_bAllowViewEquip。
    const int nWantInit = EquipView_GetGlobalSlot();
    pCheck->SetChecked(nWantInit);
    g_bAllowViewEquip = (nWantInit != 0);   // [2026-09-27] 开窗时让 业务值 g 与"槽/控件"同源对齐
    // [诊断] 回读控件状态，验证 SetChecked 是否真的落在本控件对象上
    LOG_INFO("[EquipView] AddCheckBox want=%d readback=%d", nWantInit, *(int*)((char*)pCheck + 0x48));
    EquipView_RequestDeferredRecheck();   // [2026-09-27] 控件挂载就绪后延迟重设一次，确保视觉正确
}

// [2026-09-27 视觉修复] 疑因：AddCheckBox 里 SetChecked 执行时控件刚创建（尚未挂入窗口树），
//   原生 SetChecked 的视觉刷新分支走"降级路径"（[esi+0x34] = 2/3），重开窗口显示不出勾选。
//   对策：请求窗口创建后一次延迟校正（由消息循环 hook 每帧轮询驱动），
//   届时控件已完全就绪，无条件重设一次勾选状态（含视觉刷新）。
static DWORD s_dwRecheckAtTick = 0;
void EquipView_RequestDeferredRecheck() {
    s_dwRecheckAtTick = GetTickCount() + 300;
}
void EquipView_OnChildNotify(CWnd* pThis, int a2, int a3, int a4);   // 前置声明（定义在本文件下方）
void EquipView_PollDeferredRecheck() {
    const DWORD dwNow = GetTickCount();

    // ---- (1) 挂起标记检查（仅诊断；不再 SetChecked）----
    //   [2026-09-27 统一原则] 控件状态 = 唯一真相源（用户点击/直注写它）；
    //   槽 = 持久镜像（只跟随控件）。此路径与写回路径一律不再写控件，杜绝"取消用户点击"。
    if (s_dwRecheckAtTick && dwNow >= s_dwRecheckAtTick) {
        s_dwRecheckAtTick = 0;
        if (s_pEquipViewCheck && !IsBadReadPtr(s_pEquipViewCheck, 0x6C)) {
            __try {
                void* pObj = s_pEquipViewCheck;
                void* pVt = *reinterpret_cast<void**>(pObj);
                const uintptr_t vt = reinterpret_cast<uintptr_t>(pVt);
                if (vt >= 0x400000 && vt <= 0x10000000) {
                    const int cur = (*reinterpret_cast<int*>((char*)pObj + 0x48) != 0) ? 1 : 0;
                    const int want = EquipView_GetGlobalSlot();
                    LOG_INFO("[EquipView] recheck inspect: ctrl=%d slot=%d (sync via poll)", cur, want);
                } else { s_pEquipViewCheck = nullptr; s_pEquipViewWnd = nullptr; }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                LOG_ERROR("[EquipView] recheck SEH caught -> pointer cleared");
                s_pEquipViewCheck = nullptr; s_pEquipViewWnd = nullptr;
            }
        }
    }

    // ---- (2) 常驻双向同步：控件状态 vs 持久槽 不一致 -> 以"控件"为准 ----
    //   [2026-09-27 点击必达] 用户点击会让控件 [+0x48] 立刻翻转；本轮询 300ms 内必捕获，
    //   收集进持久槽并走业务(EquipView_OnChildNotify 内部幂等去重)。
    //   不依赖 OnCreate/OnChildNotify/0x4C1D31 任何钩子链路 —— 彻底消除"点了自动取消"。
    static DWORD s_dwSlotPoll = 0;
    if (dwNow - s_dwSlotPoll >= 300) {
        s_dwSlotPoll = dwNow;
        if (s_pEquipViewCheck && !IsBadReadPtr(s_pEquipViewCheck, 0x6C)) {
            __try {
                void* pObj = s_pEquipViewCheck;
                void* pVt = *reinterpret_cast<void**>(pObj);
                const uintptr_t vt = reinterpret_cast<uintptr_t>(pVt);
                if (vt >= 0x400000 && vt <= 0x10000000) {
                    const int cur = (*reinterpret_cast<int*>((char*)pObj + 0x48) != 0) ? 1 : 0;
                    const int slot = EquipView_GetGlobalSlot();
                    if (cur != slot) {
                        LOG_INFO("[EquipView] poll caught click ctrl=%d slot=%d", cur, slot);
                        EquipView_SetGlobalSlot(cur);                        // 收集：控件 -> 槽
                        EquipView_OnChildNotify(nullptr, 1013, 200, cur);    // 业务（幂等去重+发包）
                    }
                } else { s_pEquipViewCheck = nullptr; s_pEquipViewWnd = nullptr; }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                LOG_ERROR("[EquipView] poll SEH caught -> pointer cleared");
                s_pEquipViewCheck = nullptr; s_pEquipViewWnd = nullptr;
            }
        }
    }
}

// 游戏设置窗 OnChildNotify，响应"装备查看"复选框
// 注意：原版 OnChildNotify 由 resolution.cpp 的 CUIGameOpt::OnChildNotify_hook 调用本函数。
void EquipView_OnChildNotify(CWnd* pThis, int a2, int a3, int a4) {
    // a3==200 是复选框状态变更通知；a2 是被点击控件的 ID
    if (a3 == 200 && (unsigned int)a2 == kCheckEquipView) {
        // [2026-09-27 幂等修复] a4 = 原生 0x4C1D31 传入的"控件翻转后真实状态"（m_bChecked）。
        //   旧实现客户端 !g_bAllowViewEquip 与服务端 !isAllowViewEquip() 双重盲翻转：
        //   只要本地与服务端不同步一次（0x3718 未达/丢包），两边就永久错开，
        //   表现为"勾选后重开仍未勾选 / 提示已开启却看不到"。
        //   现在每次通知都把控件真实状态作为目标值上报（服务端幂等，重复/乱序都收敛）。
        const bool bNew = (a4 != 0);
        LOG_INFO("[EquipView] notify a4=%d local=%d", a4, (int)g_bAllowViewEquip);
        EquipView_SetGlobalSlot(bNew ? 1 : 0);   // [扩槽] 收集（幂等；源头捕获已写，此处双保险）
        if (bNew == g_bAllowViewEquip) {
            // [2026-09-27] 点击源头(0x4C1D31)与窗口 OnChildNotify 链可能各投递一次；
            //   值未变化 → 不发包（去重，防止重复聊天提示；也是幂等收敛点）。
            LOG_INFO("[EquipView] state unchanged, skip send");
            return;
        }
        g_bAllowViewEquip = bNew;
        g_bEquipViewDirty = false;
        SendEquipViewToggle(bNew);
        LOG_INFO("[EquipView] toggled + sent -> %d", (int)bNew);
    }
}

// CUIGameOpt 关闭/SaveGlobal hook 调用时统一上报 toggle 状态
void EquipView_FlushIfDirty() {
    if (g_bEquipViewDirty) {
        SendEquipViewToggle(g_bAllowViewEquip);
        g_bEquipViewDirty = false;
        LOG_INFO("[EquipView] flushed toggle on close");
    }
}

// [2026-09-27 修复] 原版"配置字段 -> 控件"写回函数执行后调用：
//   原版复选框重开保持靠"窗口对象里的配置字段（收集 0x994B1B / 写回 0x994A41）"，
//   我们的复选框（第 15 个创建，槽 0xF0）不在其 12 个槽位内，不会被原版恢复。
//   在写回函数（CUISysOpt 0x994A41 / CUIGameOpt 0x993FFC）之后校正我们的控件，
//   即可让勾选状态像原生一样"重开保持"。
void EquipView_ReassertChecked() {
    if (!s_pEquipViewCheck) return;
    // [2026-09-27 崩溃修复] 写回函数可能在"窗口销毁/清理"路径上被执行，
    //   此时控件对象可能已失效 -> SetChecked 内部 `call [eax+0x20]` 会跳到垃圾地址
    //   （实测闪退：eip=0x21071000, GR2D_DX8 栈）。三重防护：可读性 + vtable 范围 + SEH。
    __try {
        void* pObj = s_pEquipViewCheck;
        if (IsBadReadPtr(pObj, 0x6C)) { s_pEquipViewCheck = nullptr; return; }
        void* pVt = *reinterpret_cast<void**>(pObj);
        const uintptr_t vt = reinterpret_cast<uintptr_t>(pVt);
        if (vt < 0x400000 || vt > 0x10000000) { s_pEquipViewCheck = nullptr; return; }
        const int cur = (*reinterpret_cast<int*>((char*)pObj + 0x48) != 0) ? 1 : 0;
        const int want = EquipView_GetGlobalSlot();
        // [2026-09-27 取消器修复] 写回路径不再 SetChecked —— 写回在开窗流程内执行，
        //   若此刻槽尚未被点击链更新，无条件重设会把状态改回（症状："点了自动取消"）。
        //   状态同步统一由 直注 AddCheckBox（槽->控件） + 常驻轮询（控件<->槽，300ms）负责。
        LOG_INFO("[EquipView] reassert inspect: cur=%d slot=%d (no visual touch)", cur, want);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_ERROR("[EquipView] ReassertChecked SEH caught -> pointer cleared");
        s_pEquipViewCheck = nullptr;
    }
}

// [2026-09-27] 窗口销毁时清空控件指针，防止后续写回路径使用悬空指针。
void EquipView_OnWindowDestroyed() {
    s_pEquipViewCheck = nullptr;
    s_pEquipViewWnd = nullptr;   // [2026-09-27 直注] 一并清窗口记录
}
