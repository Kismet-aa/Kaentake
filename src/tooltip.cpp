#include "pch.h"
#include "hook.h"
#include "wvs/secure.h"
#include "wvs/tooltip.h"
#include "wvs/iteminfo.h"
#include "ztl/ztl.h"
#include "SetItemInfo.h"
#include <cstring>
#include <excpt.h>


class GW_ItemSlotEquip {
public:
    MEMBER_AT(TSecType<int>, 0xC, nItemID)
    MEMBER_AT(ZtlSecurePacked<unsigned char>, 0x28, nRUC)
    MEMBER_AT(ZtlSecure<short>, 0x34, niSTR)
    MEMBER_AT(ZtlSecure<short>, 0x3C, niDEX)
    MEMBER_AT(ZtlSecure<short>, 0x44, niINT)
    MEMBER_AT(ZtlSecure<short>, 0x4C, niLUK)
    MEMBER_AT(ZtlSecure<short>, 0x54, niMaxHP)
    MEMBER_AT(ZtlSecure<short>, 0x5C, niMaxMP)
    MEMBER_AT(ZtlSecure<short>, 0x64, niPAD)
    MEMBER_AT(ZtlSecure<short>, 0x6C, niMAD)
    MEMBER_AT(ZtlSecure<short>, 0x74, niPDD)
    MEMBER_AT(ZtlSecure<short>, 0x7C, niMDD)
    MEMBER_AT(ZtlSecure<short>, 0x84, niACC)
    MEMBER_AT(ZtlSecure<short>, 0x8C, niEVA)
    MEMBER_AT(ZtlSecure<short>, 0x94, niCraft)
    MEMBER_AT(ZtlSecure<short>, 0x9C, niSpeed)
    MEMBER_AT(ZtlSecure<short>, 0xA4, niJump)
    MEMBER_AT(ZtlSecure<short>, 0xAC, nAttribute)
};


// ==================== 套装运行时数据 ====================
// SetToolTip_Equip_Basic_hook 中设置，MakeLayer_hook 中读取并在装备 tooltip 的
// canvas 右侧直接绘制套装内容（吸附到同一 layer，零生命周期问题）。
const SetItemData* g_pSetData = nullptr;  // 与 g_runtimeData.pSet 指向同一对象

// 诊断计数器：记录本 hook 被调用次数，用于排查现金+装备同槽崩溃。
static int g_nToolTipEquipCallCount = 0;

// SEH 崩溃日志（异常过滤函数，参数全 POD，可安全放在 __except 中）
static int LogToolTipEquipCrash(EXCEPTION_POINTERS* ep) {
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    void* addr = ep->ExceptionRecord->ExceptionAddress;
    uintptr_t target = 0;
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2) {
        target = ep->ExceptionRecord->ExceptionInformation[1];
    }
    LOG_ERROR("SetToolTip_Equip_Basic crash swallowed: code=0x%08X addr=0x%08X target=0x%08X",
              static_cast<unsigned>(code),
              static_cast<unsigned>(reinterpret_cast<uintptr_t>(addr)),
              static_cast<unsigned>(target));
    return EXCEPTION_EXECUTE_HANDLER;
}

// 实际工作体（含 ZXString<char> 等析构对象，不含 __try）
static void DoSetToolTipEquip(CUIToolTip* pThis, GW_ItemSlotEquip* pe) {
    // 先清残留套装数据，避免上一次（可能失败的）解析留脏指针到 MakeLayer_hook
    g_pSetData = nullptr;
    g_nHoveredItemId = 0;
    int nItemID = pe->nItemID;
    auto pEquipItem = CItemInfo::GetInstance()->GetEquipItem(nItemID);
    if (!pEquipItem) {
        return;
    }
    // get_weapon_category_name
    ZXString<char> sWeaponCategory;
    reinterpret_cast<ZXString<char>*(__cdecl*)(ZXString<char>*, int)>(0x005C99FC)(&sWeaponCategory, nItemID);
    if (!sWeaponCategory.IsEmpty()) {
        pThis->AddInfoEx(14, 15, "武器分类 :", sWeaponCategory, 1, 1001);
    }
    // get_item_category_name
    ZXString<char> sItemCategory;
    reinterpret_cast<ZXString<char>*(__cdecl*)(ZXString<char>*, int)>(0x005C9E61)(&sItemCategory, nItemID);
    if (!sItemCategory.IsEmpty()) {
        pThis->AddInfoEx(14, 15, "装备分类 :", sItemCategory, 1, 1001);
    }
    // get_weapon_attack_speed
    ZXString<char> sAttackSpeed;
    reinterpret_cast<ZXString<char>*(__cdecl*)(ZXString<char>*, int)>(0x005C9AFA)(&sAttackSpeed, nItemID);
    if (!sAttackSpeed.IsEmpty()) {
        pThis->AddInfoEx(14, 15, "攻击速度 :", sAttackSpeed, 1, 1001);
    }

    pThis->PrintValueEx(CUIToolTip::PT_INC, pe->niSTR, pEquipItem->niSTR, "力量 :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_INC, pe->niDEX, pEquipItem->niDEX, "敏捷 :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_INC, pe->niINT, pEquipItem->niINT, "智力 :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_INC, pe->niLUK, pEquipItem->niLUK, "运气 :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_INC, pe->niMaxHP, pEquipItem->niMaxHP, "HP :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_INC, pe->niMaxMP, pEquipItem->niMaxMP, "MP :", 0);

    pThis->PrintValueEx(CUIToolTip::PT_VALUE, pe->niPAD, pEquipItem->niPAD, "攻击力 :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_VALUE, pe->niMAD, pEquipItem->niMAD, "魔法攻击力 :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_VALUE, pe->niPDD, pEquipItem->niPDD, "物理防御力 :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_VALUE, pe->niMDD, pEquipItem->niMDD, "魔法防御力 :", 0);

    pThis->PrintValueEx(CUIToolTip::PT_INC, pe->niACC, pEquipItem->niACC, "命中率 :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_INC, pe->niEVA, pEquipItem->niEVA, "回避率 :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_INC, pe->niCraft, pEquipItem->niCraft, "手技 :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_INC, pe->niSpeed, pEquipItem->niSpeed, "移动速度 :", 0);
    pThis->PrintValueEx(CUIToolTip::PT_INC, pe->niJump, pEquipItem->niJump, "跳跃力 :", 0);

    pThis->PrintValue(CUIToolTip::PT_PERCENT, pEquipItem->nKnockback, "击退概率 :", 0);
    if (pe->nAttribute & 2) {
        pThis->AddInfoEx(14, 15, "增加防滑", "", 1, 1001);
    }
    if (pe->nAttribute & 4) {
        pThis->AddInfoEx(14, 15, "增加抗寒", "", 1, 1001);
    }
    if (pEquipItem->nRUC) {
        pThis->PrintValue(CUIToolTip::PT_VALUE, pe->nRUC, "装备可升级次数 :", 1);
    }

    // ========== 套装信息 - 吸附到装备 tooltip canvas 右侧 ==========
    // 仅存储数据指针，Layer 和绘制在 MakeLayer_hook 中处理（等主 tooltip 位置/尺寸确定后
    // 扩展 canvas 并在右侧直接绘制）。
    g_pSetData = GetSetByItemId(nItemID);
    g_nHoveredItemId = nItemID;
    if (g_pSetData) {
        // 用 SEH 保护的安全重算：裸赋值 GetSetItemRuntime() 在 SafeSetToolTipEquip 的
        // __try 内，若内部 AV（查看他人时访问 0x00BEDCCC）会中断整个 DoSetToolTipEquip，
        // 导致 g_runtimeData 赋值失败、保持旧值(0) -> 套装面板显示 0 件。
        SafeRecalcSetRuntime(g_pSetData->setId);
    }
}

// SEH 外包壳：参数全 POD（CUIToolTip* 原始指针无析构），安全包裹 __try
static void SafeSetToolTipEquip(CUIToolTip* pThis, GW_ItemSlotEquip* pe) {
    __try {
        DoSetToolTipEquip(pThis, pe);
    } __except (LogToolTipEquipCrash(GetExceptionInformation())) {
        // 吞掉异常，阻止进程崩溃
    }
}

void CUIToolTip::SetToolTip_Equip_Basic_hook(GW_ItemSlotEquip* pe) {
    g_nToolTipEquipCallCount++;
    // 不再调用原生 SetToolTip_Equip_Basic：原生会画一遍装备属性
    // （分类/STR/DEX/INT/LUK/HP/MP/攻击/魔攻/物防/魔防/命中/回避/手技/速度/跳跃/击退/防滑/抗寒/升级次数），
    // 而下方 DoSetToolTipEquip 又用中文标签完整画一遍
    // -> 装备 tooltip 属性显示两遍（2026-08-06 用户反馈“装备属性写了两次”）。
    // DoSetToolTipEquip 的中文属性（“装备分类:”/“力量:”
    // 等，含潜能/强化括号值）已完整覆盖原生内容，
    // 故跳过原生、只画一遍中文增强版
    // （套装面板仍由 MakeLayer_hook 在右侧绘制）。
    // CUIToolTip::SetToolTip_Equip_Basic(this, pe);
    // 防悬垂 pe 读取崩溃：pe->nItemID 也包进 __try（注释）
    __try {
        if (!pe) {
            LOG_ERROR("SetToolTip_Equip_Basic #%d: pe is NULL, skip", g_nToolTipEquipCallCount);
            return;
        }
        int nItemID = pe->nItemID;
        // 限制日志刷屏（前 30 次），避免掩盖崩溃前真实日志
        if (g_nToolTipEquipCallCount <= 30) {
            LOG_INFO("SetToolTip_Equip_Basic #%d: pe=0x%08X nItemID=0x%X", g_nToolTipEquipCallCount,
                static_cast<unsigned>(reinterpret_cast<uintptr_t>(pe)), nItemID);
        }
    } __except (LogToolTipEquipCrash(GetExceptionInformation())) {
        return;  // 吐异常，防产生悬垂崩溃
    }
    SafeSetToolTipEquip(this, pe);
}

// ==================== 装备有效期限日期格式修复 ====================

DWORD fixDateFormatRtnAddr = 0x008EBF65;
__declspec(naked) void fixDateFormat() {
    __asm {
        movzx   ecx, word ptr[ebp - 16h]
        push    ecx
        movzx   ecx, word ptr[ebp - 1Ah]
        push    ecx
        movzx   ecx, word ptr[ebp - 1Ch]
        jmp fixDateFormatRtnAddr
    }
}

DWORD fixDateFormat2RtnAddr = 0x008EBFAF;
__declspec(naked) void fixDateFormat2() {
    __asm {
        movzx   ecx, word ptr[ebp - 16h]
        push    ecx
        movzx   ecx, word ptr[ebp - 1Ah]
        push    ecx
        movzx   ecx, word ptr[ebp - 1Ch]
        jmp fixDateFormat2RtnAddr
    }
}

DWORD fixDateFormat3RtnAddr = 0x008EC328;
__declspec(naked) void fixDateFormat3() {
    __asm {
        movzx   ecx, word ptr[ebp - 1Eh]
        push    ecx
        movzx   ecx, word ptr[ebp - 22h]
        push    ecx
        movzx   ecx, word ptr[ebp - 24h]
        jmp fixDateFormat3RtnAddr
    }
}

DWORD fixDateFormat4RtnAddr = 0x008EBF13;
__declspec(naked) void fixDateFormat4() {
    __asm {
        movzx   ecx, word ptr[ebp - 16h]
        push    ecx
        movzx   ecx, word ptr[ebp - 1Ah]
        push    ecx
        movzx   ecx, word ptr[ebp - 1Ch]
        jmp fixDateFormat4RtnAddr
    }
}

// ==================== 装备类型中文修复 ====================

DWORD getItemType2Addr = 0x005CFAC2;
__declspec(naked) void getItemType1() {
    __asm {
        jmp getItemType2Addr
    }
}

DWORD getItemType2ErrRtnAddr = 0x005CFAA8;
DWORD getItemType2RtnAddr = 0x005CFADD;
__declspec(naked) void getItemType2() {
    __asm {
        dec eax
        jz label_eqp
        dec eax
        jz label_use
        dec eax
        jz label_ins
        dec eax
        jz label_etc
        dec eax
        jz label_cash
        jmp getItemType2ErrRtnAddr
    label_cash:
        push 0x159C
        jmp getItemType2RtnAddr
    label_etc:
        push 0x6DD
        jmp getItemType2RtnAddr
    label_ins:
        push 0x0B
        jmp getItemType2RtnAddr
    label_use:
        push 0x6E3
        jmp getItemType2RtnAddr
    label_eqp:
        push 0x6D9
        jmp getItemType2RtnAddr
    }
}
//中文换行
int charLen = 55;
void calcCharLen(const char* word) {
    // std::cout << "文字 " << word << std::endl;
    const std::string str = std::string(word);
    auto firstByte = static_cast<unsigned char>(str[0]);
    // auto secondByte = static_cast<unsigned char>(str[55]);

    if (str.length() < 55) {
        charLen = 55;
        return;
    }
    for (int i = 0; i < 60; i++) {
        firstByte = static_cast<unsigned char>(str[i]);
        if (firstByte >= 0x81 && firstByte <= 0xFE) {
            i++; // 是中文字符跳过双字节
            continue;
        }
        if (i >= 55) {
            charLen = i;
            break;
        }
    }
}

constexpr DWORD skillToolTipNewRtn = 0x008F3844;
__declspec(naked) void skillToolTipNew() {
    __asm {
                mov eax, [ebp + 0Ch]
                push eax
                call calcCharLen
                pop eax
                mov eax, charLen
                mov[ebp - 1Ch], eax
                lea eax, [ebp - 30h]
                jmp skillToolTipNewRtn
    }
}
// ==================== ClearToolTip 联动 ====================
// 装备 tooltip 清除时，清空套装数据指针和运行时数据。
void CUIToolTip::ctClearToolTip_hook() {
    ctClearToolTip(this);
    g_pSetData = nullptr;
    g_nHoveredItemId = 0;
    // 注意：不清 g_runtimeData！套装件数由 SetToolTip_Equip_Basic_hook 路径
    // (SafeRecalcSetRuntime) 计算，绘制路径(MakeLayer/Draw) 直接读取。
    // 若在此清空，tooltip 反复 Clear/重建会把件数清成 0 -> 面板显示 0 件。
}

void AttachToolTipMod() {
    ATTACH_HOOK(CUIToolTip::SetToolTip_Equip_Basic, CUIToolTip::SetToolTip_Equip_Basic_hook);
    ATTACH_HOOK(CUIToolTip::ctClearToolTip, CUIToolTip::ctClearToolTip_hook);
    // 装备有效期限日期格式修复
    CodeCave(0x008EBF57, fixDateFormat, 14);  // StringPool 5273
    CodeCave(0x008EBFA1, fixDateFormat2, 14); // StringPool 655
    CodeCave(0x008EC31A, fixDateFormat3, 14); // StringPool 679
    CodeCave(0x008EBF05, fixDateFormat4, 14); // StringPool 3138

    // 装备类型中文修复
    CodeCave(0x005CFA99, getItemType1, 15);
    CodeCave(getItemType2Addr, getItemType2, 27);

   //中文换行乱码
    CodeCave(0x008F383E, skillToolTipNew, 6);
}

