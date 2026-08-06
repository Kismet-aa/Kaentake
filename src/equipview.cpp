// equipview.cpp —— 游戏设置窗口"装备查看"开关（类似组队邀请的许可按钮）
//
// 功能：在游戏设置（CUIGameOpt）窗口的"学院招待"下方加一个"装备查看"勾选框（无文字标签，仅框本身），
//       玩家勾选/取消时立即发 0x3717 (EQUIP_VIEW_TOGGLE) 包给服务端，
//       服务端 EquipViewToggleHandler 翻转 allowViewEquip。
//
// 语义（与帖子里"别人可查看具体装备属性"一致）：
//   * allowViewEquip=true（默认，勾选）：其他玩家悬停你装备时能看到完整增强属性（STR/DEX/PAD/MAD...）。
//   * allowViewEquip=false（取消）：其他玩家仍能看到你"有什么装备"（图标/物品名，itemID 照常下发），
//     但看不到具体属性数值（服务端 userInfoExResult 对属性字段写 0，客户端 tooltip 数值显示空/0）。
//   * 即"关闭"=看不到装备属性，不是看不到装备本身。
//
// 设计：
//   * 游戏设置窗口是 CUIGameOpt（OnCreate @ 0x993a30，OnChildNotify @ 0x993f2c）。
//   * 原生复选框用 CCtrlCheckBox 创建，每个都走
//     "ZAlloc(108) -> ctor(0x46A367) -> sub_4739BA(槽位=parent+0x84, a2=checkbox) -> CreateCtrl(parent,id,128,y,&cp)" 序列。
//   * 关键（IDA 逐字节坐实 CUIGameOpt::OnCreate @0x993a30 / sub_4739BA @0x4739BA）：
//     ① 必须用游戏 ZAllocEx<ZAllocAnonSelector>::Alloc(108) 分配（108==sizeof(CCtrlCheckBox)==0x6C），
//        不能用 C++ new（与游戏内存/引用计数体系不兼容会崩）；
//     ② sub_4739BA 是 thiscall：this(ecx) = CUIGameOpt+0x84 的槽位对象，栈参数 a2 = checkbox 指针，
//        retn 4 由 callee 清理栈参数。函数把 槽位[1](parent+0x88) 设为 checkbox，返回 this。
//        绝不能把 checkbox 当 this 传：sub_473E31 会 Release 槽位+4 旧值，pCheck+4 是 ctor 设的
//        全局常量 off_AF1DA4 -> 解引用只读数据段崩溃（日志停在 step3 前）。特征码须精确到
//        0x4739BA（E8 24 07 终结字节区分），误命中 sub_4284FF(CCtrlButton 版) 也会崩。
//     ③ CreateCtrl 照原生从 checkbox 虚表 vtable+32(index 8) 取函数指针调用，不依赖 C++ 虚表布局。
//        CreateCtrl 内部会调 sub_4DFBFE 把 checkbox 挂进 CUIGameOpt 控件链表，draw/消息路由据此找到它。
//   * 本框 ID=1013，Y=249（最后一个原生框 ID=1012 Y=231，间隔 18），不写文字标签。
//   * 因 CreateCtrl 内部自动挂进 CUIGameOpt 控件链表，本框是"原生控件追加"，无槽位/循环上限约束。
//   * 点击由 OnChildNotify(a3==200, a2==1013) 捕获，toggle g_bAllowViewEquip + 发包。
//   * g_bAllowViewEquip 初始 true，登录时由服务端 0x3718 (EQUIP_VIEW_STATE) 包下发真实状态（PacketDispatcher 接收并 SetAllowViewEquip），
//     翻转时 EquipViewToggle 回包同为 0x3718 刷新，故重开游戏/切频道后勾选框状态与服务端一致。
//
// 关于持久化存储位置（IDA 已查）：
//   * 原生游戏设置复选框状态不走 WZ/img，而是走 CConfig（CConfig::GetOpt_BOOL 等），底层是 Windows 注册表（HKEY）。
//   * CConfig 的 CONFIG_GAMEOPT 是固定 0x44 字节结构，不能安全塞入新字段，
//     故本开关用全局变量 + 发包给服务端持久化（DB 列 allow_view_equip），不写注册表/WZ。
//
// 编码：本文件 GBK(ANSI)，中文注释，英文标识符。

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
static bool g_bAllowViewEquip = true;  // 能否被他人查看装备详情（由服务端下发/切换）

bool IsAllowViewEquip() { return g_bAllowViewEquip; }
void SetAllowViewEquip(bool b) { g_bAllowViewEquip = b; }

// 新复选框 ID（原生最后一个为 1012）
static constexpr unsigned int kCheckEquipView = 1013;
// 新复选框坐标（Y=249 在"学院招待"ID=1012 Y=231 之下，间隔 18）
static constexpr int kCheckEquipView_X = 128;
static constexpr int kCheckEquipView_Y = 249;
// 发包 opcode（与服务端 EquipViewToggleHandler 对应）
static constexpr int kOpcode_EquipViewToggle = 0x3717;

// 本文件不写任何文字标签：勾选框本身即 UI，框旁无文案（用户要求只整框、不写文字）。

// ---------------------------------------------------------------------------
// 发包
// ---------------------------------------------------------------------------
static void SendEquipViewToggle() {
    COutPacket o(kOpcode_EquipViewToggle);
    CClientSocket::GetInstance()->SendPacket(o);
    LOG_INFO("[EquipView] sent toggle req, local state now=%d", (int)g_bAllowViewEquip);
}

// ---------------------------------------------------------------------------
// Hook：CUIGameOpt::OnCreate —— 末尾追加"装备查看"复选框
// ---------------------------------------------------------------------------
// 注意：本文件不再自行 ATTACH_HOOK。真实的"游戏设置"窗口是 CUIGameOpt（OnCreate @ 0x00993a30，
// OnChildNotify @ 0x00993f2c）。为避免重复挂同一地址导致冲突/崩溃，装备查看的
// OnCreate / OnChildNotify 由 resolution.cpp 的 CUIGameOpt hook 调用本文件导出的纯函数。

// 在设置窗口（CUIGameOpt，真实游戏设置）末尾追加"装备查看"复选框
//
// 关键（对照 CUIGameOpt::OnCreate 原生反编译）：原生每个复选框都走
// "new CCtrlCheckBox() -> sub_4739BA(ctrl自身,a2=0) -> CreateCtrl(parent,...)" 序列。
// sub_4739BA 的 this 必须是 CCtrlCheckBox 对象自身（a2=0 时仅清内部字段+引用计数注册），
// 不可传 parent+偏移。CreateCtrl 内部调 sub_4DFBFE 自动把 ctrl 挂进 CUIGameOpt 控件链表，
// 原生 Draw/消息路由据此找到它并绘制/响应，无需手动填 parent 成员、也无槽位上限。
void EquipView_AddCheckBox(CWnd* pParent) {
    if (!pParent) return;
    LOG_INFO("[EquipView] AddCheckBox: enter, parent=%p check=%u y=%d init=%d",
             (void*)pParent, kCheckEquipView, kCheckEquipView_Y, (int)g_bAllowViewEquip);

    // 诊断版：分步裸日志（不用 __try，因项目禁止在含对象展开的函数用 SEH）。
    // 崩在哪一步，日志就停在哪一步，据此定位。
    // 不写文字标签：CREATEPARAM 由游戏 ctor 取默认空文本，框旁无文案。

    // 完全复刻原生 CUIGameOpt::OnCreate 的 CheckBox 创建序列（已 IDA 坐实）：
    //   v3 = ZAllocEx<ZAllocAnonSelector>::Alloc(108);   // 108 == sizeof(CCtrlCheckBox)=0x6C
    //   v4 = CCtrlCheckBox::CCtrlCheckBox(v3);           // 在 ZAlloc 内存上构造
    //   v5 = sub_4739BA(v4);                             // 单参数尾初始化
    //   (*(**(v5+4)+32))(v5+4, this, id, 128, y, &cp);   // vtable+32 = CreateCtrl
    // 关键点：必须用游戏 ZAlloc 分配（不能用 C++ new），否则与游戏内存/引用计数体系不兼容。
    CCtrlCheckBox* pCheck = (CCtrlCheckBox*)ZAllocEx<ZAllocAnonSelector>::s_Alloc(0x6C);
    LOG_INFO("[EquipView] step1: ZAlloc CCtrlCheckBox = %p", (void*)pCheck);
    if (!pCheck) { LOG_WARN("[EquipView] ZAlloc failed"); return; }
    // placement new：在已分配内存上调游戏原生 ctor（0x46A367）
    new (pCheck) CCtrlCheckBox();
    LOG_INFO("[EquipView] step1b: ctor done");

    // CREATEPARAM 走游戏原生 ctor（ctrlwnd.h 内调用 0x46A2CF），完整初始化全部字段。
    // 注意：CREATEPARAM 实际大小 0x30（见 ctrlwnd.h），不可手改局部字段后传指针，
    // 否则 ctor 越界写穿结构体 → 栈损坏崩溃。这里让它自己 ctor 初始化即可。
    CCtrlCheckBox::CREATEPARAM cp;
    LOG_INFO("[EquipView] step2: CREATEPARAM ready (%p)", (void*)&cp);

    // sub_4739BA：把 checkbox 注册进 CUIGameOpt 的槽位(parent+0x84)，并返回槽位对象。
    // 注意：调用约定是 thiscall(this 走 ecx) + callee 用 retn 4 清理 1 个栈参数(a2=checkbox)，
    //       非标准混合，C++ __thiscall/__stdcall 都无法精确表达，必须用 inline asm。
    //       特征码须精确匹配 0x4739BA（E8 24 07 终结字节区分），误命中 sub_4284FF 会崩。
    static void* s_pSub4739BA = nullptr;
    static bool s_bScanned = false;
    if (!s_bScanned) {
        s_pSub4739BA = GetAddressByPatternQuiet(NULL,
            "55 8B EC 51 51 8B 45 08 56 8B F1 8D 48 08 F7 D8 1B C0 23 C1 8B C8 83 C0 F8 F7 D9 1B C9 23 C8 89 4D FC 8D 4D F8 E8 24 07");
        s_bScanned = true;
        LOG_INFO("[EquipView] sub_4739BA scan = %p", s_pSub4739BA);
    }
    if (s_pSub4739BA) {
        // 关键（IDA 逐字节坐实，OnCreate @0x993a89）：sub_4739BA 是 thiscall，但
        //   * this(ecx) = 槽位对象 = CUIGameOpt + 0x84（原生 lea ecx,[ebx+84h]，ebx=this）
        //   * 栈参数 a2 = checkbox 指针（原生 push eax，eax=ZAlloc结果）
        //   * retn 4 = callee 清理该栈参数，call 后不可再 add esp
        //   * 函数把 this[1](槽位+4) 设为 checkbox，返回 this；调用方再 [this+4] 取 checkbox。
        // 之前把 pCheck 当 this(ecx) 传是错的：函数内部 sub_473E31 会 Release 槽位+4 旧值，
        // 而 pCheck+4 是 ctor 设的全局常量 off_AF1DA4 -> 解引用只读数据段崩溃（日志停在 step3 前）。
        // a2=checkbox 非0 时函数对 checkbox+12(引用计数)做 InterlockedIncrement，ZAlloc 对象合法。
        __asm {
            push pCheck         ; a2 = checkbox
            mov ecx, pParent
            add ecx, 0x84       ; this = CUIGameOpt+0x84（槽位）
            call s_pSub4739BA
            ; retn 4 已清理 push 的 pCheck，勿加 add esp
        }
        LOG_INFO("[EquipView] step3: sub_4739BA OK");
    } else {
        LOG_WARN("[EquipView] sub_4739BA not found, skip");
    }

    // 创建控件。原生(OnCreate @0x993a95)用 vtable+32 调 CreateCtrl：
    //   eax = [槽位+4] = checkbox;  edx = [eax] = vtable;  call [edx+32](checkbox, parent, id, 128, y, &cp)
    // 不从 C++ 虚表调用（避免插件类布局与游戏 vtable 槽位错位），照原生从 vtable[8] 取函数指针。
    // CreateCtrl 内部会调 sub_4DFBFE 把 checkbox 挂进 CUIGameOpt 控件链表，draw/消息路由据此找到它。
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

// 设置窗口 OnChildNotify：处理"装备查看"复选框点击
// 注意：原版 OnChildNotify 已由 resolution.cpp 的 CUIGameOpt::OnChildNotify_hook 先行调用，
//       本函数只负责"命中 1013 时 toggle + 发包"，绝不重复调原版（避免 detour 同一地址递归）。
void EquipView_OnChildNotify(CWnd* pThis, int a2, int a3, int a4) {
    // a3==200 是复选框状态变更通知；a2 是被点击控件的 ID
    if (a3 == 200 && (unsigned int)a2 == kCheckEquipView) {
        g_bAllowViewEquip = !g_bAllowViewEquip;
        SendEquipViewToggle();
        LOG_INFO("[EquipView] toggled via UI -> %d", (int)g_bAllowViewEquip);
    }
}
