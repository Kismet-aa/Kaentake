// dualblade_tab.cpp
// 双刀职业技能窗口(K) tab 修复。
//
// 背景（IDA v83 Angel.exe 确认）：
//   技能窗口 tab 项数 = get_skill_root_from_job(job) 结果数组长度
//     （sub_8AD238 还会在头部 InsertBefore 新手 root，故实际 +1）：
//     普通 4 转职业 = 4~5 个 tab（I/II/III/IV）
//     双刀 434 = 7 个 tab（新手/I/II/II+/III/III+/IV，每转职阶段一个）
//   而 v83 的 UI.wz/UIWindow.img/Skill/tab/enabled/{0..3} 只有 4 张图片，
//   433/434 的 tab 读第 5/6 张（enabled/4、/5）时资源为空 -> 崩溃。
//
// 修复：detour CUISkill::sub_8AD2D1（tab 项设置），按角色 job 切换：
//   - job 430-434：把 StringPool[2666]/[2667]（tab/enabled、tab/disabled 路径）
//     换成双刀专用目录（I/II/II+/III/III+/IV）。
//   - 其它职业：还原原生路径（无影响）。
//
// 附加：tab enabled 上限 dword_BE2C68=5（sub_8AD2D1 内 v44=i<BE2C68），
//   双刀 7 个 tab（新手/I/II/II+/III/III+/IV）中 i=5(III+)/i=6(IV) 被置为禁用，
//   点击处理 sub_4DD822 检查 result[7]!=0 而拦截 -> III+/IV 点不动。
//   将其 patch 为 8（>=7），双刀全启用；普通职业 tab 数<=4 不受影响。
//
// 关键实现点（IDA 反汇编确认）：
//   - detour 命中 0x8ad2d1（mov eax,offset 5 字节），EH_prolog 在 +5 保留。
//   - CharacterData = *(CWvsContext + 0x20B8)（GetCharacterData 内部 mov eax,[ecx+20B8h]）。
//   - job 用 _ZtlSecureFuse<short>(CD+0x39, *(CD+0x3D)) 加密存储，真实算法（0x4746dd 机器码）：
//       v=0xBAADF00D; 对 i=0,1: v = _rotr(b[i]^v, 5) + b[2+i]; 明文 = b[0]^b[2] | (b[1]^b[3]<<8)
//     （对应字节 XOR，非链式。曾在副本上按链式复现导致校验失败 job=0。）
//   - StringPool 条目技能窗口首次打开时懒初始化（此时必然就绪）。
//   - 全部地址由特征码定位，不写死 RVA。

#include "pch.h"
#include "hook.h"
#include "ztl/ztl.h"
#include "dualblade_common.h"   // 双刀统一职业判断入口

extern void EncodeString(int nIdx, const char* sSource, char* sDestination);

// ============================================================
// ★★★ 用户填写：双刀专用 tab 图片目录（相对客户端 Data/ 根目录）★★★
// 目录下需有 0..6 共 7 张图（含新手 tab）：
//   0=新手、1=I(400)、2=II(430)、3=II+(431)、4=III(432)、5=III+(433)、6=IV(434)
// ============================================================
static const char* g_kDualTabEnabledDir  = "UI/UIWindow.img/Skill/DualTab/enabled";   // TODO 用户改
static const char* g_kDualTabDisabledDir = "UI/UIWindow.img/Skill/DualTab/disabled";  // TODO 用户改

// StringPool：ms_aString = *(char**)0xBDC9D4（数组），SP_2666/2667 = tab 路径
static constexpr uintptr_t kStringPoolArray = 0x00BDC9D4;
static constexpr int       kSP_TabEnabled  = 2666;   // UI/UIWindow.img/Skill/tab/enabled
static constexpr int       kSP_TabDisabled = 2667;   // UI/UIWindow.img/Skill/tab/disabled

// 角色 job：CWvsContext 单例 -> CharacterData(+0x20B8) -> 加密 job(_ZtlSecureFuse<short>)
static volatile bool g_bTabStringsReady = false;
static char* g_pTabEnabledOriginal  = nullptr;
static char* g_pTabDisabledOriginal = nullptr;
static char  g_szDualTabEnabled[96];
static char  g_szDualTabDisabled[96];

static char* GetStringPoolEntry(int nIdx) {
    // ms_aString 数组基址 = 0xBDC9D4 本身（GetString 用 &off_BDC9D4 + nIdx 直接索引）
    return reinterpret_cast<char**>(kStringPoolArray)[nIdx];
}

static void SetStringPoolEntry(int nIdx, char* pEntry) {
    // 客户端 GetString 懒加载也写该数组（*(4*nIdx + *this) = v13），故可写
    reinterpret_cast<char**>(kStringPoolArray)[nIdx] = pEntry;
}

// ============================================================
static void* (__thiscall* g_origTabSetup)(void* self);

static void EnsureTabStringsReady() {
    if (g_bTabStringsReady) return;
    // 原值可能为 null（未懒加载）：还原写 null 时 GetString 会自动懒加载恢复，安全
    g_pTabEnabledOriginal  = GetStringPoolEntry(kSP_TabEnabled);
    g_pTabDisabledOriginal = GetStringPoolEntry(kSP_TabDisabled);
    EncodeString(kSP_TabEnabled,  g_kDualTabEnabledDir,  g_szDualTabEnabled);
    EncodeString(kSP_TabDisabled, g_kDualTabDisabledDir, g_szDualTabDisabled);
    g_bTabStringsReady = true;
}

static void* __fastcall TabSetup_DualBlade_hook(void* self, void* /*edx*/) {
    EnsureTabStringsReady();
    if (!g_bTabStringsReady) {
        // StringPool 未就绪：直接透传，不碰任何全局
        return g_origTabSetup(self);
    }
    const int job = DualBlade_GetCurrentJob();
    const bool bDual = DualBlade_IsDualBladeJob(job);
    if (bDual) {
        SetStringPoolEntry(kSP_TabEnabled,  g_szDualTabEnabled);
        SetStringPoolEntry(kSP_TabDisabled, g_szDualTabDisabled);
    } else {
        SetStringPoolEntry(kSP_TabEnabled,  g_pTabEnabledOriginal);
        SetStringPoolEntry(kSP_TabDisabled, g_pTabDisabledOriginal);
    }
    return g_origTabSetup(self);
}

// ============================================================
void AttachDualBladeTabFix() {
    // CUISkill::sub_8AD2D1 —— 技能窗口 tab 项设置。
    // ★命中函数头 mov eax,offset（0x8ad2d1 起 5 字节），EH_prolog 在 +5 保留。
    static const char* kTabSetupPattern =
        "B8 63 E8 AC 00 E8 ?? ?? ?? ?? 81 EC A4 00 00 00 53 56 8B D9";
    void* pTabSetup = GetAddressByPatternQuiet(NULL, kTabSetupPattern);
    if (!pTabSetup) {
        LOG_WARN("[DualBladeTab] tab-setup pattern not found, skip");
        return;
    }
    g_origTabSetup = (void* (__thiscall*)(void*))pTabSetup;
    AttachHook(reinterpret_cast<void**>(&g_origTabSetup), CastHook(&TabSetup_DualBlade_hook));

    // dword_BE2C68：tab enabled 上限（sub_8AD2D1 内 `v44 = i < dword_BE2C68`）。
    // 原值 5 -> 只启用前 5 个 tab（新手/I/II/II+/III），双刀 III+(i=5)/IV(i=6) 被禁点击。
    // patch 为 8（>=7）：双刀 7 个 tab 全部启用；普通职业 tab 数 <= 4 不受影响。
    // 特征码 = 0x8AD5A0 附近 13+ 字节（xor eax,eax; cmp edi,[disp32]; setl al; push eax; push ecx; lea eax,[ebp+..]），
    //         含后随字节降低误命中；并对原值做 4..7 范围校验后才写。
    static const char* kEnabledCapPattern =
        "33 C0 3B 3D ?? ?? ?? ?? 0F 9C C0 50 51 8D 45 ??";
    void* pCmpInsn = GetAddressByPatternQuiet(NULL, kEnabledCapPattern);
    if (pCmpInsn) {
        // 特征码从 xor eax,eax 起；cmp edi,[disp32] = 3B 3D + disp32(4B)，disp32 偏移 +4
        // disp32 是运行时绝对地址（exe 基址固定，读到的即目标）
        intptr_t pCap = *reinterpret_cast<int32_t*>(reinterpret_cast<char*>(pCmpInsn) + 4);
        if (pCap) {
            const long oldCap = *reinterpret_cast<volatile long*>(pCap);
            if (oldCap >= 4 && oldCap <= 7) {
                DWORD dwOld = 0;
                VirtualProtect(reinterpret_cast<LPVOID>(pCap), sizeof(long), PAGE_READWRITE, &dwOld);
                *reinterpret_cast<volatile long*>(pCap) = 8;
                VirtualProtect(reinterpret_cast<LPVOID>(pCap), sizeof(long), dwOld, &dwOld);
            }
        }
    } else {
        LOG_WARN("[DualBladeTab] enabled-cap pattern not found, III+/IV may stay unclickable");
    }
}
