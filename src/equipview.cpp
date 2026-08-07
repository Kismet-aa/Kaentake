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
static bool g_bAllowViewEquip = true;  // 是否允许他人查看装备详情（由服务端下发/切换）
static bool g_bEquipViewDirty = false;  // 当 checkbox 改动未上报，在 SaveGlobal/CUIGameOpt 关闭时统一上报（模拟原生"确认按钮"）

bool IsAllowViewEquip() { return g_bAllowViewEquip; }
void SetAllowViewEquip(bool b) { g_bAllowViewEquip = b; }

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
static void SendEquipViewToggle() {
    COutPacket o(kOpcode_EquipViewToggle);
    CClientSocket::GetInstance()->SendPacket(o);
    LOG_INFO("[EquipView] sent toggle req, local state now=%d", (int)g_bAllowViewEquip);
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
void EquipView_AddCheckBox(CWnd* pParent) {
    if (!pParent) return;
    LOG_INFO("[EquipView] AddCheckBox: enter, parent=%p check=%u y=%d init=%d",
             (void*)pParent, kCheckEquipView, kCheckEquipView_Y, (int)g_bAllowViewEquip);

    // 习惯：局部变量标志，用 __try 包住，防止在调用原版函数展开时的 SEH，
    // 写直标签 CREATEPARAM 用游戏 ctor 取默认可点文本，不写的文本。

    // 复现原版 CUIGameOpt::OnCreate 的 CheckBox 构造流程，IDA 字节实现：
    //   v3 = ZAllocEx<ZAllocAnonSelector>::Alloc(108);   // 108 == sizeof(CCtrlCheckBox)=0x6C
    //   v4 = CCtrlCheckBox::CCtrlCheckBox(v3);           // 在 ZAlloc 内存上构造
    //   v5 = sub_4739BA(v4);                             // 控件尾初始化
    //   (*(**(v5+4)+32))(v5+4, this, id, 128, y, &cp);   // vtable+32 = CreateCtrl
    // 关键点：必须用游戏 ZAlloc 分配，不能当 C++ new，否则破坏游戏内存/对象体系。
    CCtrlCheckBox* pCheck = (CCtrlCheckBox*)ZAllocEx<ZAllocAnonSelector>::s_Alloc(0x6C);
    LOG_INFO("[EquipView] step1: ZAlloc CCtrlCheckBox = %p", (void*)pCheck);
    if (!pCheck) { LOG_WARN("[EquipView] ZAlloc failed"); return; }
    // placement new：在已分配内存上调用游戏原版 ctor（0x46A367）
    new (pCheck) CCtrlCheckBox();
    LOG_INFO("[EquipView] step1b: ctor done");

    // CREATEPARAM 用游戏原版 ctor（ctrlwnd.h 里的 0x46A2CF）初始化全部字段。
    // 注意：CREATEPARAM 实际大小 0x30，在 ctrlwnd.h 里由偏移字段和指针，
    // 但 ctor 越写越结构，栈溢出/越界可能性，所以让 ctor 初始化全部。
    CCtrlCheckBox::CREATEPARAM cp;
    LOG_INFO("[EquipView] step2: CREATEPARAM ready (%p)", (void*)&cp);
    // 原版 OnCreate(0x993a4e v48[1]=0) 表示 sDefaultRaw(+4) 的 ctor 值 -1(0xFFFFFFFF)，
    // 让 CreateCtrl 后续因为 checkbox+0x3C 的 Draw(0x4C1A83) 用该值选背景色
    // -> 复选框背景渲染成半透明色(0xFFFFFFFF)，即原版背景透明，与原版一致。
    *(unsigned int*)cp.sDefaultRaw = 0;

    // sub_4739BA：把 checkbox 注册到 CUIGameOpt 的位移(parent+0x84)，并初始化位移，
    // 注意：这里是 thiscall(this 在 ecx) + callee 用 retn 4 清 1 个栈参数(a2=checkbox)，
    //      不是标准 C++ __thiscall/__stdcall 能准确调用，所以用 inline asm。
    //      必须精确匹配 0x4739BA 的 E8 24 07 跳转字节实现，注意 sub_4284FF 的区别。
    static void* s_pSub4739BA = nullptr;
    static bool s_bScanned = false;
    if (!s_bScanned) {
        s_pSub4739BA = GetAddressByPatternQuiet(NULL,
            "55 8B EC 51 51 8B 45 08 56 8B F1 8D 48 08 F7 D8 1B C0 23 C1 8B C8 83 C0 F8 F7 D9 1B C9 23 C8 89 4D FC 8D 4D F8 E8 24 07");
        s_bScanned = true;
        LOG_INFO("[EquipView] sub_4739BA scan = %p", s_pSub4739BA);
    }
    if (s_pSub4739BA) {
        // 关键：IDA 字节实现 OnCreate @0x993a89，sub_4739BA 是 thiscall，
        //   * this(ecx) = 位移 = CUIGameOpt + 0x84（原版 lea ecx,[ebx+84h]，ebx=this）
        //   * 栈参数 a2 = checkbox 指针（原版 push eax，eax=ZAlloc 结果）
        //   * retn 4 = callee 清栈，所以 call 后不用 add esp
        //   * 然后 this[1](位移+4) 作为 checkbox，所以后续用 [this+4] 取 checkbox
        // 之前的 pCheck 当 this(ecx) 是传错的，现在内部 sub_473E31 的 Release 位移+4 值
        // 把 pCheck+4 的 ctor 与全局变量 off_AF1DA4 -> 只用于读数据，不要改写，在 step3 前要注意。
        // a2=checkbox 当 0 时内部把 checkbox+12(控件树) 做 InterlockedIncrement，ZAlloc 在游戏里。
        __asm {
            push pCheck         ; a2 = checkbox
            mov ecx, pParent
            add ecx, 0x84       ; this = CUIGameOpt+0x84 位移
            call s_pSub4739BA
            ; retn 4 清掉了 push 的 pCheck，不用 add esp
        }
        LOG_INFO("[EquipView] step3: sub_4739BA OK");
    } else {
        LOG_WARN("[EquipView] sub_4739BA not found, skip");
    }

    // 创建控件原函数(OnCreate @0x993a95)，vtable+32 是 CreateCtrl：
    //   eax = [位移+4] = checkbox;  edx = [eax] = vtable;  call [edx+32](checkbox, parent, id, 128, y, &cp)
    // 不是 C++ 虚函数，游戏用 vtable 位移调原版 vtable[8] 取函数指针。
    // CreateCtrl 内部 sub_4DFBFE 把 checkbox 挂到 CUIGameOpt 控件树，draw/消息路由从控件树找到。
    LOG_INFO("[EquipView] step4: before CreateCtrl, cp=%p", (void*)&cp);
    void** ppVt = *(void***)pCheck;   // checkbox 虚表
    typedef void(__thiscall* fnCreateCtrl)(void* pThis, CWnd* pParent, unsigned int nId, int l, int t, void* pData);
    fnCreateCtrl pCreateCtrl = (fnCreateCtrl)ppVt[8];   // vtable+32 == index 8
    pCreateCtrl(pCheck, pParent, kCheckEquipView, kCheckEquipView_X, kCheckEquipView_Y, &cp);
    LOG_INFO("[EquipView] step5: after CreateCtrl");
    pCheck->SetChecked(g_bAllowViewEquip ? 1 : 0);
    LOG_INFO("[EquipView] AddCheckBox: created check %u at y=%d, init=%d",
             kCheckEquipView, kCheckEquipView_Y, (int)g_bAllowViewEquip);
}

// 游戏设置窗 OnChildNotify，响应"装备查看"复选框
// 注意：原版 OnChildNotify 由 resolution.cpp 的 CUIGameOpt::OnChildNotify_hook 调用本函数。
void EquipView_OnChildNotify(CWnd* pThis, int a2, int a3, int a4) {
    // a3==200 是复选框状态变更通知；a2 是被点击控件的 ID
    if (a3 == 200 && (unsigned int)a2 == kCheckEquipView) {
        // 原版逻辑是 checkbox 直接翻转+发包，缺：CUIGameOpt 没"确认"按钮，所以没确认。
        // 改为：只翻转本地状态 + 置脏标记，等 CUIGameOpt 关闭/SaveGlobal hook 时统一上报，
        // 模拟原版 CUISysOpt "确认按钮" 语义。
        g_bAllowViewEquip = !g_bAllowViewEquip;
        g_bEquipViewDirty = true;
        LOG_INFO("[EquipView] toggled UI (pending flush) -> %d", (int)g_bAllowViewEquip);
    }
}

// CUIGameOpt 关闭/SaveGlobal hook 调用时统一上报 toggle 状态
void EquipView_FlushIfDirty() {
    if (g_bEquipViewDirty) {
        SendEquipViewToggle();
        g_bEquipViewDirty = false;
        LOG_INFO("[EquipView] flushed toggle on close");
    }
}
