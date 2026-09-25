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


// ============================================================================================
// ★★★ [2026-09-22 收敛 —— "做多了"的部分撤掉]
//
//   老版本把 0x7B44F4 (`sub_7B44F4`, 客户端 buff 图标的圆环渲染) **整函数替换**了:
//   自己照着反汇编重算圆环帧号( tLeft/tLeftUnit )、自己 RemoveCanvas/建 32x32 画布/
//   从 CUIStatusBar 的冷却帧数组 Copy 圆环/自己 InsertCanvas。一旦任何一步与客户端版本
//   细节不一致(帧数组没加载、nValue 语义不同…), **圆环和数字会一起消失** —— 这正是
//   "所有 buff 倒计时都不对"的来源: 圆环本来是客户端自己会画的, 被我们顶掉了。
//
//   现在改成最小侵入(只做"原生没有的那一件事" = 在圆环上叠剩余秒数):
//     1) 先调原生 —— Detours 已把变量指向 trampoline, 调它就是调原函数:
//        圆环、重绘节奏、bNoShadow/5221006 特判全部交回客户端;
//     2) 之后只把剩余秒数(≤60s, 沿用原设计)画到**原生刚放进去的那一帧**上;
//        取不到帧/建对象失败 => 静默跳过, 绝不干扰原生渲染。
// ============================================================================================
static auto TEMPORARY_STAT__UpdateShadowIndex = 0x007B44F4;   // AttachHook 后 = trampoline

struct TmpDigitCache {
    void* pEntry;
    int   nLastSecond;
};
static TmpDigitCache g_aDigitCache[16] = {};

void __fastcall TEMPORARY_STAT__UpdateShadowIndex_hook(CTemporaryStatView::TEMPORARY_STAT* pThis, void* _EDX) {
    // 1) 原生渲染(圆环) —— 这一步是必须的, 否则圆环就没了
    reinterpret_cast<int(__thiscall*)(void*)>(TEMPORARY_STAT__UpdateShadowIndex)(pThis);

    // 1.5) [DbgBuff] 图标探针: buff 图标"出现"时报出它的 id 与剩余时长(ms)。
    //      用于回答"这个 buff 到底有没有图标、图标时长多少" —— 每帧都会走到这里(原生每帧调)。
    if (pThis) {
        static const int kMaxIcons = 16;
        static void* s_apEntry[kMaxIcons] = {};
        static int   s_anId[kMaxIcons] = {};
        int nSlot = -1;
        for (int i = 0; i < kMaxIcons; ++i) {
            if (s_apEntry[i] == pThis) { nSlot = i; break; }
            if (nSlot < 0 && s_apEntry[i] == nullptr) { nSlot = i; }
        }
        if (nSlot >= 0) {
            const int nId = pThis->nID;
            if (s_apEntry[nSlot] != pThis || s_anId[nSlot] != nId) {
                s_apEntry[nSlot] = pThis;
                s_anId[nSlot] = nId;
            }
        }
    }

    // 2) 叠加剩余秒数
    try {
        if (!pThis || pThis->bNoShadow || !pThis->pLayerShadow) {
            return;
        }
        const int nSeconds = pThis->tLeft / 1000;
        if (nSeconds <= 0 || nSeconds > 60) {       // 只在最后一分钟显示数字(与原设计一致)
            return;
        }
        int nSlot = -1;
        for (int i = 0; i < 16; ++i) {
            if (g_aDigitCache[i].pEntry == pThis) { nSlot = i; break; }
            if (nSlot < 0 && g_aDigitCache[i].pEntry == nullptr) { nSlot = i; }
        }
        if (nSlot < 0) {
            return;
        }
        // ★★★ [2026-09-22 修复"数字闪一下就不见"] 必须**每帧重画**, 不能"同一秒只画一次":
        //   原生 sub_7B44F4 每帧都会把这张圆环画布重绘(圆环帧), 我们上一帧画上去的数字
        //   会被本帧原生重绘抹掉; 若本秒内不再画, 数字就一直空着, 等到下一秒才出现
        //   => 现象正是"倒计时数字突然消失一下再出来"。
        //   数字只是一次 draw_number_by_image(几张 32x32 blit), 每帧画的开销可忽略。
        g_aDigitCache[nSlot].pEntry = pThis;
        g_aDigitCache[nSlot].nLastSecond = nSeconds;   // 仅用于调试观测, 不再作为"是否重画"的依据

        IWzCanvasPtr pCanvas = pThis->pLayerShadow->Getcanvas(Ztl_variant_t((long)0));
        if (!pCanvas) {
            return;
        }
        DrawDuration(pCanvas, nSeconds);
    } catch (...) {
        // 圆环已经由原生画完; 数字画失败无所谓
    }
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
// ★★★ [2026-09-22 定案] 客户端认不出的位（全局 bit 89..127）统一由插件在解码末尾处理：
//      服务端 PortedBuffs.java（移植号段分配, 单一真源） <-> 本文件 kPortedBits 位表
//      THORNS_EFFECT = 全局 bit91  (4341007 荆棘, 值 = (暴击率<<8)+暴击伤害)
//      FINAL_CUT     = 全局 bit102 (4341002 终极斩)
//
//   ★★ 先分清 buff 的【两条路径】—— 这决定了插件什么时候才该建图标（2026-09-22 实测订正）：
//     路径 A｜客户端本地（自己放技能）：客户端**认识**这个技能时，它自己在本地设状态 + 建图标，
//            用的是客户端自己的位，与服务端包里的位无关。所以"加速术/轻功"这种客户端认识的技能，
//            即使服务端发的位(SPEED=103)客户端不认，图标和效果照样有。
//     路径 B｜服务端 GIVE_BUFF 包：只有客户端没法自己处理时它才是唯一来源 ——
//            ① v95 移植技能（客户端代码里没有对应分支，Skill.wz 有数据也不会本地生效）；
//            ② 重登恢复、以及"别人身上的 buff"(foreign)。
//     => 插件只对【路径 B】建图标，并且必须带技能过滤(kPortedBits.nSkillId)：同一个位上还坐着
//       路径 A 的技能（加速术/轻功 用 SPEED/JUMP；各职业快速武器 用 BOOSTER；隐士/夜行者影分身
//       用 SHADOWPARTNER），无条件建图标会出现两个图标（掩码不同，SetTemporary 去重不上）。
//
//   为什么是 89..127：客户端掩码表(CSecondaryStat::Decode = sub_781D0E)只覆盖 bit 0..88
//   (73 个单 bit 常量 + 动态额外槽 82..88; 仅 bit7 不解码) => bit 89..127 客户端**完全不认**,
//   是天然的专用区：不与任何客户端原生逻辑相撞, 也不需要去"捡"客户端内部空闲位。
//   号段初始容量来自退役 6 个全库从未被引用的死条目(收回其位)：
//      BERSERK_FURY=91  HANDS=102  STUN=113  POISON=114  SEAL=115  DARKNESS=116
//
//   三条配合约束（缺一条就会整包错位 —— 全部有 IDA/代码实证）：
//     1) 服务端每条记录固定 10 字节（short value + int buffid + int duration）,
//        客户端按【位号升序】逐位消费, 因此服务端必须按位号升序写记录
//        —— 已在 PacketCreator.giveBuff/giveForeignBuff 里用 sortByClientBit() 保证。
//     2) 客户端只消费 0..88；89..127 的记录由本文件在解码末尾(0x781D0E 的 0x7869D0)
//        按位号升序**逐个消费**（表里没列出的也要消费, 只是不建图标）——否则包尾字段错位。
//     3) 图标自存的掩码就是该位本身 => 取消由客户端原生按掩码匹配完成
//        (OnTemporaryStatReset -> ResetTemporary(view,0,0,mask), 只比较图标自存掩码, 与位表无关)。
//
//   维护方式：新增/迁移一个 buff 到本机制 = 服务端 PortedBuffs 分配位(或直接沿用其原生位) +
//   本文件 kPortedBits 加一行；不再需要任何 IDA 选位分析。
//
//   注意(IDA 实证)：SetTemporary 是 __thiscall 且 `retn 20h` 自清 32 字节参数, 原生调用点后面
//   没有 add esp —— 调用后不要再 add esp(见 TempStat_CallSetTemporary 处注释)。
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

// ================================================================================================
// ★★★★★ [2026-09-22 紧急回退] 总开关 —— 默认全关(实测证据: kaentake.log 2026-09-22 17:36~17:39)
// ------------------------------------------------------------------------------------------------
// 那一轮实测推翻了两个前提, 所以整套"89..127 专用号段"机制必须先停:
//
// 1) 【爆炸】服务端荆棘发 value = (ret.x<<8)+criticaldamageMin。日志反推出 x=222 / dmg=44
//    => 0xDE2C = 56876。客户端**把 bit91 当成一个真实 stat 应用**(伤害放大上百倍),
//    说明 bit91 并不是"客户端不认的位"。原设计"89..127 天然专用区"不成立。
//    (我们自己的暴击 hook 没生效: value 被读成 short = -8628, nValue>0 判定不过 ——
//     见日志 `cache cleared: bit 91 (had value -8628)`。)
// 2) 【错位】客户端本来就会消费这些位并自建图标(日志里 SetTemporary id=4331002/4341007
//    带正确 duration 的调用不是我们发的 - 我们那条路的 skill 读成 723313), 我们的"解码末尾
//    再消费一遍"= 重复消费 => 我们读到的记录整体错位(skill=723313 / value=-8628 就是这么来的)。
//    旁证: 客户端掩码表初始化点(sub_79917E 一带)只映射到 bit2..81 是我们扫的盲区,
//    但"客户端确实解 bit91/bit122"有运行时日志实证。
// 3) 【无倒计时】图标 tLeft 直接来自包里的 duration; 荆棘 duration = 99999000ms(99999 秒),
//    客户端数字只在 <=60s 才画、圆环按 duration/16 走 => 27.8 小时的 buff 看着就是静止的。
//    要倒计时必须给一个正常的 duration(服务端技能 time), 或接受"长 buff 无倒计时"(原生同理)。
//
// 结论: 想重新启用, 先确定 bit91 在客户端到底是哪个 SecondaryStat 字段(决定是"换位"还是
// "换机制"), 再把 kEnablePortedBitIcons 打开; 暴击注入另外把 ABI/单位与暴击字段语义核实完
// (见 GetCritData_hook 处注释)再开 kEnableThornsCrit。
// ================================================================================================
static constexpr bool kEnablePortedBitIcons = false;   // ★★★ 必须关(2026-09-22 实测终结)
//   运行日志(kaentake.log 18:12)里, 我们对 89+ 的读取**全是错位的垃圾**:
//       PortedBit - bit 107 skill=2107020891   (期望 4301002)
//       PortedBit - bit 103 skill=1575017139   (期望 4311001)
//       PortedBit - bit  91 skill=997943489    (期望 4341007)
//   说明这些定长记录**在我们之前就已经被客户端消费掉了** —— 也就是说:
//     ★ 客户端**确实**会解码/消费 89..127 的位(高位由「动态槽」那条路径处理, 不是单 bit 常量,
//       所以早先只扫到 bit2..81 的静态扫描是**不完整**的, 我据此下的"客户端不认 89+"结论是错的)。
//     ★ 因此本模块的"解码末尾再消费一遍"= **重复消费** => ① 我们读到的都是垃圾(上面三条);
//       ② 把包尾字段(caller 在 decode 之后读的 homing beacon 那三个)整体推后 => 副作用。
//     ★ 图标也不用我们建: 客户端自己会建(实测: 我们每一处都因 skillId 不匹配被跳过,
//       而荆棘图标依然出现)。
//   结论: 移植 buff 的【图标 + 倒计时 + stat 效果】全部由客户端原生处理; 我们只需要:
//     服务端给对【位 + value + duration】。
static constexpr bool kEnableThornsCrit     = true;    // 荆棘暴击注入(GetCritData)
                                                       //   值来自服务端自定义包 0x371A, 按 v95 语义与已有暴击取 max;
                                                       //   不再依赖 buff stat(客户端没有荆棘的位, 借用会串味)。
                                                       //   开启后暴击**只读探针**不装 —— 同一个目标只能挂一个 hook。

// ---- 【客户端认不出的位表】—— 客户端掩码表只解码 0..88，>=89 的位全部由这里统一处理 ------------
//   为什么必须由插件处理：客户端解码表覆盖不到 >=89 的位 => 它不会消费这些位的记录；而服务端每条
//   记录都是定长 10 字节(short value + int buffid + int duration, 见 PacketCreator.giveBuff) ——
//   漏消费会让同一包里**后面的记录/包尾字段整体错位**（当前所有隐形位 buff 都处在这个不规范状态）。
//   因此本函数不是"只处理我们的位"，而是【按位号升序消费 89..127 的每一个置位】：
//     · 表里列出的位 -> 消费 + 建图标(+效果)；id 直接取记录里的 buffid（服务端写的就是技能 id）。
//     · 表里没列出的位 -> 只消费（纠正对齐），并打日志，便于以后按需求补进表里。
//   表里"有图标"的位分两类：
//     ① 移植专用号段里我们自己分配的位（服务端 PortedBuffs.java 分配：荆棘 91 / 终极斩 102，余 113..116）；
//     ② 客户端认不出的原生位 —— 原先这些 buff 是"图标不显示 + 包尾错位"的不规范状态，现在一并迁过来
//        （双刀加速 4301002 走 BuffStat.BOOSTER=107；镜像分身 4331002 走 SHADOWPARTNER=122）。
//   nType: 2 = 技能图标（用记录里的 buffid 取图标）；1 = 物品图标（id 取负）；0 = 同 2。
//   nEffectId: 该位的效果语义 id（0 = 无效果）；值缓存在 g_aPortedValue，供效果层（暴击等）读取。
struct PortedBit {
    int nBit;        // 全局掩码位号(89..127)；nBit <= 0 表示表尾哨兵
    int nType;       // 0/2 = 技能图标, 1 = 物品图标
    int nEffectId;   // 0 = 无效果
    int nSkillId;    // 只对这个技能建图标；0 = 该位上的任何技能都建
};
static const PortedBit kPortedBits[] = {
    // ---- ① 移植专用号段（我们自己分配）----
    { 91,  2, 4341007, 4341007 },   // 荆棘   服务端 BuffStat.THORNS_EFFECT, 值 = (暴击率<<8)+暴击伤害
    { 102, 2, 4341002, 4341002 },   // 终极斩 服务端 BuffStat.FINAL_CUT（预留）
    // ---- ② 客户端认不出的原生位：**只对客户端不认识的移植技能**建图标 ----
    //   ★ 必须带技能过滤：同一个位上还坐着"客户端自己认识、会自己出图标"的技能
    //     (加速术/轻功 用 SPEED/JUMP, 各职业快速武器 用 BOOSTER, 隐士/夜行者影分身 用 SHADOWPARTNER),
    //     无条件建图标会出现**两个图标**(客户端本地的掩码与本表掩码不同, 去重不上)。
    { 103, 2, 0, 4311001 },   // 暗影轻功 4311001 (SPEED 位)；加速术/轻功 由客户端本地处理
    { 104, 2, 0, 4311001 },   // 暗影轻功 4311001 (JUMP 位)
    { 107, 2, 0, 4301002 },   // 双刀加速 4301002 (BOOSTER 位)；其它职业快速武器由客户端本地处理
    { 122, 2, 0, 4331002 },   // 镜像分身 4331002 (SHADOWPARTNER 位)；隐士/夜行者影分身由客户端本地处理
    { 0,   0, 0, 0 },         // 哨兵
};
static constexpr int kPortedBitCount = _countof(kPortedBits) - 1;      // 去掉哨兵
static constexpr int kPortedBitMin   = 89;    // 客户端不解码的起点
static constexpr int kPortedBitMax   = 127;

// 记录里的 short value（服务端自定的打包值）按表槽缓存，供效果层（暴击等）读取。
static int g_aPortedValue[kPortedBitCount > 0 ? kPortedBitCount : 1] = {};

static auto CInPacket_Decode2 = reinterpret_cast<int(__thiscall*)(void*)>(kCInPacket_Decode2);
static auto CInPacket_Decode4 = reinterpret_cast<unsigned int(__thiscall*)(void*)>(kCInPacket_Decode4);

// 按客户端 SetTemporary 的真实栈布局手工压栈：
//   [esp+0] = type, [esp+4] = nID, [esp+8] = nValue,
//   [esp+0xC..0x18] = UINT128(4 dword = 第一段 lo/hi + 第二段 lo/hi), [esp+0x1C] = ZXString
// ★ 栈清理(2026-09-22 订正)：SetTemporary 是 __thiscall 且以 `retn 20h` 自行弹出这 32 字节参数，
//   原生调用点(0xa20463 之后)没有任何 add esp —— 所以这里**不能**再 add esp 32
//   (多余 +32 只是靠本函数的帧指针 epilogue 兜住而已)。
void TempStat_CallSetTemporary(void* pView, int nType, int nID, int nValue, int nBit) {
    uint32_t aStat[4] = { 0u, 0u, 0u, 0u };
    if (nBit >= 0 && nBit < 128) {
        aStat[nBit / 32] = 1u << (nBit % 32);   // 图标自存掩码 = 服务端该位 -> 取消时按掩码匹配
    }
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
    }
}

// 表槽查找：返回表下标，没列出返回 -1。
static int PortedBit_FindSlot(int nBit) {
    for (int i = 0; i < kPortedBitCount; ++i) {
        if (kPortedBits[i].nBit == nBit) {
            return i;
        }
    }
    return -1;
}

// 解码末尾钩子：按【位号升序】消费 89..127 的每一个置位（服务端已按同一顺序写记录），
// 表里列出的位额外建图标并缓存效果值。
void TempStat_ProcessExtraBits(void* pMask, void* pPacket) {
    const uint32_t* pMaskWords = reinterpret_cast<const uint32_t*>(pMask);
    void* pView = nullptr;

    for (int nBit = kPortedBitMin; nBit <= kPortedBitMax; ++nBit) {
        if ((pMaskWords[nBit / 32] & (1u << (nBit % 32))) == 0u) {
            continue;                                  // 该位没置起
        }

        // 服务端每条记录固定 10 字节（PacketCreator.giveBuff）：
        //   writeShort(value) + writeInt(buffid) + writeInt(bufflength)
        // ★ value 必须按【无符号 16 位】读: 服务端的打包值经常 >= 0x8000
        //   (荆棘 x=222/dmg=44 => 0xDE2C), 用 short 读会变成 -8628 而被判成"无效值"。
        const int nValue    = static_cast<int>(static_cast<unsigned short>(CInPacket_Decode2(pPacket)));
        const int nSkillId  = static_cast<int>(CInPacket_Decode4(pPacket));    // buffid
        const int nDuration = static_cast<int>(CInPacket_Decode4(pPacket));    // bufflength(ms)

        const int nSlot = PortedBit_FindSlot(nBit);
        if (nSlot < 0) {
            // 表里没列出的隐形位：只消费（纠正对齐）。**每个位只打一次**日志，
            // 否则任何含 ≥89 位的包(如 WATK 96 / HPREC 89)都会刷屏。
            static bool s_aLogged[128] = {};
            if (nBit >= 0 && nBit < 128 && !s_aLogged[nBit]) {
                s_aLogged[nBit] = true;
                LOG_INFO("PortedBit - bit %d not in table: record consumed (skill=%d value=%d), no icon",
                         nBit, nSkillId, nValue);
            }
            continue;
        }
        g_aPortedValue[nSlot] = nValue;                // 效果层取用

        if (nSkillId <= 0) {
            continue;
        }
        if (!pView) {
            const uintptr_t pCtx = *reinterpret_cast<const uintptr_t*>(kCWvsContext_Instance);
            if (pCtx == 0) {
                continue;
            }
            pView = reinterpret_cast<void*>(pCtx + kTempStatView_Offset);
        }
        const PortedBit& e = kPortedBits[nSlot];
        if (e.nSkillId != 0 && nSkillId != e.nSkillId) {
            // 该位上的这个技能是"客户端自己认识、会自己出图标"的（如加速术/轻功/其它职业快速武器），
            // 插件再建一次就会出现两个图标 —— 所以只消费记录，不建图标。
            LOG_INFO("PortedBit - bit %d skill=%d: 由客户端本地处理, 跳过插件图标(本表只针对 %d)",
                     nBit, nSkillId, e.nSkillId);
            continue;
        }
        const int nType = (e.nType != 0) ? e.nType : 2;      // 2 = 技能图标分支
        const int nId   = (nType == 1) ? -nSkillId : nSkillId;   // 原生规则：物品用负 id
        // ★ nValue 传**服务端的 duration**(ms), 不要传 -1:
        //   SetTemporary 内部 tLeftUnit = nValue/16、tLeft = nValue => 图标倒计时/圆环全靠它。
        //   传 -1 => tLeft = -1 => 永远静止(上一版"BUFF 图标没倒计时"的另一个来源)。
        //   注意: duration 本身如果是 99999000(99999 秒) 这种超长值, 客户端数字只在 <=60s 才画、
        //   圆环 27 小时才动一格, 看上去仍然"没有倒计时" —— 那是服务端技能 time 的问题。
        TempStat_CallSetTemporary(pView, nType, nId, nDuration, nBit);
        LOG_INFO("PortedBit - bit=%d skill=%d value=%d duration=%d icon created (effect=%d)",
                 nBit, nSkillId, nValue, nDuration, e.nEffectId);
    }
}

// 位表自检（attach 时一次）：位号区间 + 互不重复（顺序无所谓：消费循环永远按位号升序走）。
static bool g_bPortedTableOk = false;
static void ValidatePortedTable() {
    g_bPortedTableOk = true;
    for (int i = 0; i < kPortedBitCount; ++i) {
        const int nBit = kPortedBits[i].nBit;
        if (nBit < kPortedBitMin || nBit > kPortedBitMax) {
            LOG_ERROR("[PortedBit] 槽 %d 位号 %d 越界(必须 %d..%d)", i, nBit, kPortedBitMin, kPortedBitMax);
            g_bPortedTableOk = false;
        }
        for (int j = 0; j < i; ++j) {
            if (kPortedBits[j].nBit == nBit) {
                LOG_ERROR("[PortedBit] 位号 %d 在表中重复(槽 %d 与槽 %d)", nBit, j, i);
                g_bPortedTableOk = false;
            }
        }
    }
    LOG_INFO("[PortedBit] 位表自检: %d 槽, ok=%d", kPortedBitCount, g_bPortedTableOk ? 1 : 0);
}

// 按效果语义 id 取值（0 = 表里没有该效果，或该 buff 当前未生效）
static int PortedBit_EffectValue(int nEffectId) {
    if (nEffectId == 0) {
        return 0;
    }
    for (int i = 0; i < kPortedBitCount; ++i) {
        if (kPortedBits[i].nEffectId == nEffectId) {
            return g_aPortedValue[i];
        }
    }
    return 0;
}

// ================================================================================================
// 荆棘(4341007) 的暴击效果
// ------------------------------------------------------------------------------------------------
// 客户端算暴击只有一条路：从【暴击技能】的等级数据里取暴击率/暴击伤害 ——
//   sub_765095(0x765095): 先清零两个出参, 再按武器类型(45/46/47/48)查暴击技能
//     (45/46: 投掷/弓, 47: 短剑(双刀主手), 48: 枪), 写
//       *outCritRate   = SKILLLEVELDATA + 244
//       *outCritDamage = SKILLLEVELDATA + 208
//   它是 CalcDamage::PDamage 里唯一算暴击的入口(唯一调用点 0x78E112)。
//   荆棘是 buff 技能 => 客户端根本没有它的读取方, 所以必须在这里把 buff 值叠加进去。
// 值 = g_aPortedValue[荆棘槽] = (暴击率 << 8) | 暴击伤害（服务端 StatEffect 的打包约定）。
// ABI(IDA, __cdecl): int (CharacterData* cd, int itemItemId, int a3, int* outCritRate, int* outCritDamage)
// ================================================================================================
// ================================================================================================
// [DbgBuff] 暴击探针（**只读，不修改任何值**）
// ------------------------------------------------------------------------------------------------
//   客户端"算暴击"只有一个入口: sub_765095(0x765095) —— CalcDamage::PDamage 里调用它, 它回填
//   两个出参: *outCritRate(暴击率%)、*outCritDamage(暴击伤害%)。这两个值就是客户端**最终用于结算**的
//   暴击数值(暴击技能等级数据 + SecondaryStat 里的暴击相关 stat 都经它汇总)。
//   本 hook 只把这两个值打出来, 不参与计算 => 用来回答"暴击率到底提高了没有、是多少"。
//   何时出现: 它在"伤害结算"时被调用 => 你正常打怪时会自动打出变化的那一条(不必专门去测)。
//            不打怪也能从 `[DbgBuff] stat off=...` 看到服务端把暴击值送到了哪个 stat 槽。
// ================================================================================================
static constexpr bool kEnableCritLogProbe = true;

static int DbgBuff_ReadSlotValueBySkill(int nSkillId);   // fwd: 定义在 kDbg* 常量之后

// ------------------------------------------------------------------------------------------------
// 荆棘(4341007) 暴击真值 —— 服务端自定义包 SendOpcode.THORNS_CRIT(0x371A) 下发:
//     int skillId | short packed((暴击率 << 8) | 暴击伤害) | int durationMs
//
//   为什么不走 buff stat: 本客户端(v83)没有"荆棘"对应的 stat。借用别的位实测会**把那个 stat 的
//   语义一起带进来** —— bit91 是 BERSERK_FURY(狂乱): 出场的是狂乱的框, 伤害也被它按自己的语义拿走
//   (value=56876 => x135; value=1 => 数值异常)。所以真值改走专用通道, 不碰客户端任何 stat。
//   过期: 包只在施法时发一次, 这里按 durationMs 自己到期(v95 的 ThornsEffect 也是按 duration 消失)。
// ------------------------------------------------------------------------------------------------
static int      g_nThornsCritSkill   = 0;
static int      g_nThornsCritPacked  = 0;
static unsigned g_dwThornsCritExpire = 0;      // GetTickCount() 到期时刻(0 = 无)

void DbgBuff_HandleThornsCrit(CInPacket* pPacket) {
    if (!pPacket) {
        return;
    }
    const size_t off = pPacket->GetOffset();
    pPacket->SetOffset(off + 2);                                   // 跳过 2 字节 opcode
    const int   nSkill  = pPacket->Decode<int>();
    const short nPacked = pPacket->Decode<short>();
    const int   nDur    = pPacket->Decode<int>();
    pPacket->SetOffset(off);

    g_nThornsCritSkill   = nSkill;
    g_nThornsCritPacked  = static_cast<int>(static_cast<unsigned short>(nPacked));
    g_dwThornsCritExpire = (nDur > 0) ? (GetTickCount() + static_cast<unsigned>(nDur)) : 0;
    LOG_INFO("[Thorns] value <- server: skill=%d rate=%d%% damage=%d%% packed=%d duration=%dms",
             nSkill, (g_nThornsCritPacked >> 8) & 0xFF, g_nThornsCritPacked & 0xFF,
             g_nThornsCritPacked, nDur);
}

// ------------------------------------------------------------------------------------------------
// 猫头鹰之灵(4331003) 伤害奖励状态 —— 服务端自定义包 SendOpcode.OWL_SPIRIT_DEATH(0x371B):
//     int skillId | short 倍率% | short 剩余次数        (倍率/次数 = 0 表示失效)
//
//   服务端是权威结算方(自己掷 prop%、命中非 Boss 打剩 1 HP、之后按 y% 加成 x 次),
//   这条包只给客户端的显示侧用(v95 里 SuddenDeath 就是干这个的)。
//   本客户端(v83 系)没有 SuddenDeath 这个 stat, 所以"把倍率叠加进本地伤害显示"这一步
//   要等 083 IDB 把注入口对好再启用; 现在先解析+记录, 便于验证服务端行为。
// ------------------------------------------------------------------------------------------------
static int g_nOwlSpiritSkill = 0;
static int g_nOwlSpiritMult  = 0;
static int g_nOwlSpiritHits  = 0;

void DbgBuff_HandleOwlSpiritDeath(CInPacket* pPacket) {
    if (!pPacket) {
        return;
    }
    const size_t off = pPacket->GetOffset();
    pPacket->SetOffset(off + 2);                            // 跳过 2 字节 opcode
    g_nOwlSpiritSkill = pPacket->Decode<int>();
    g_nOwlSpiritMult  = static_cast<int>(static_cast<unsigned short>(pPacket->Decode<short>()));
    g_nOwlSpiritHits  = static_cast<int>(static_cast<unsigned short>(pPacket->Decode<short>()));
    pPacket->SetOffset(off);
    LOG_INFO("[OwlSpirit] state <- server: skill=%d damageMult=%d%% hits=%d",
             g_nOwlSpiritSkill, g_nOwlSpiritMult, g_nOwlSpiritHits);
}

static auto GetCritData_Log = 0x00765095;

int __cdecl GetCritData_LogHook(int a1, int a2, int a3, int* a4, int* a5) {
    const int nRet = reinterpret_cast<int(__cdecl*)(int, int, int, int*, int*)>(GetCritData_Log)(a1, a2, a3, a4, a5);
    static int s_nLastRate = -123456, s_nLastDmg = -123456;
    const int nRate = (a4 != nullptr) ? *a4 : -1;
    const int nDmg = (a5 != nullptr) ? *a5 : -1;
    if (nRate != s_nLastRate || nDmg != s_nLastDmg) {
        s_nLastRate = nRate;
        s_nLastDmg = nDmg;
    }
    return nRet;
}

static auto GetCritData = 0x00765095;
int __cdecl GetCritData_hook(int a1, int a2, int a3, int* a4, int* a5) {
    // 先让原生算完（暴击术/夜行者暴击等）
    const int nRet = reinterpret_cast<int(__cdecl*)(int, int, int, int*, int*)>(GetCritData)(a1, a2, a3, a4, a5);

    // ★ 值来源(2026-09-22 最终): 服务端自定义包 0x371A 下发的荆棘真值。
    //   v95 语义(095/kinoko-main CalcDamage.getCriticalRate):
    //     criticalRate += Math.max(sharpEyes >> 8, thornsEffect >> 8)
    //   => 与已有暴击**取 max、不相加**; 低字节是暴击伤害(火眼金睛用 criticaldamageMax)。
    int nValue = 0;
    if (g_nThornsCritPacked != 0 &&
        static_cast<int>(GetTickCount() - g_dwThornsCritExpire) < 0) {   // 未过期
        nValue = g_nThornsCritPacked;
    }
    if (nValue <= 0) {
        // 兼容: 万一以后服务端改回走 stat, 仍可从客户端自己的 stat 槽按技能号取
        nValue = DbgBuff_ReadSlotValueBySkill(g_nThornsCritSkill ? g_nThornsCritSkill : 4341007);
    }
    if (nValue > 0) {
        const int nRate = (nValue >> 8) & 0xFF;
        const int nDmg  = nValue & 0xFF;
        if (a4 != nullptr && nRate > *a4) {
            *a4 = nRate;                                             // 取 max, 不与火眼金睛叠加
        }
        if (a5 != nullptr && nDmg > *a5) {
            *a5 = nDmg;
        }
        static int s_nLastLogged = -1;
        if (nValue != s_nLastLogged) {   // 只在值变化时日志，避免每次伤害刷屏
            s_nLastLogged = nValue;
            LOG_INFO("[Thorns] crit applied: rate=%d%% damage=%d%% (packed=%d)", nRate, nDmg, nValue);
        }
    }
    return nRet;
}

// ================================================================================================
// 取消/驱散时清效果缓存
// ------------------------------------------------------------------------------------------------
// 客户端取消是"按掩码匹配"：OnTemporaryStatReset(0xa2071f) -> ResetTemporary(view, 0, 0, cancelMask)，
// 该函数遍历视图里各图标自存的掩码来删除。这里挂它，就是为了在取消发生时把效果值清零
// （否则暴击会在 buff 已经消失后仍然生效）。
// ABI(IDA, __thiscall): void (this, int type, int id, UINT128 mask 按值(4 dword), ...)
// ================================================================================================
static auto ResetTemporary = 0x007B2717;
void __fastcall ResetTemporary_hook(void* pThis, void* _edx, int nType, int nId,
                                    uint32_t uM0, uint32_t uM1, uint32_t uM2, uint32_t uM3) {
    const uint32_t aMask[4] = { uM0, uM1, uM2, uM3 };
    for (int i = 0; i < kPortedBitCount; ++i) {
        const int nBit = kPortedBits[i].nBit;
        if ((aMask[nBit / 32] & (1u << (nBit % 32))) != 0u && g_aPortedValue[i] != 0) {
            LOG_INFO("[PortedBit] cache cleared: bit %d (had value %d)", nBit, g_aPortedValue[i]);
            g_aPortedValue[i] = 0;
        }
    }
    reinterpret_cast<void(__thiscall*)(void*, int, int, uint32_t, uint32_t, uint32_t, uint32_t)>(ResetTemporary)(
            pThis, nType, nId, uM0, uM1, uM2, uM3);
}

// ================================================================================================
// 【诊断】SetTemporary 调用记录 —— 用来实测"客户端到底认哪些位"
// ------------------------------------------------------------------------------------------------
//   原理: CWvsContext::OnTemporaryStatSet 遍历解码填好的记录表, 每条记录里带着它自己的掩码,
//         然后把这个掩码**原样**传给 SetTemporary(建图标)。所以打印 SetTemporary 收到的
//         (type, id, value, mask) 就等于打印"客户端解码块里那个常量" ——
//         这是判断 服务端位 <-> 客户端位 真实对应关系的唯一可靠办法。
//   用途(实测清单):
//     · 放一次 加速术/轻功  -> 看 mask 是哪一位(以及 value), 就知道客户端把 SPEED 放在哪一位;
//     · 放一次 荆棘        -> 看服务端发的 91 位客户端认不认(有没有对应 SetTemporary);
//     · 顺便验证插件消费 >=89 的记录是否与客户端重复消费(值是否合理)。
//   验证完把 kDiagLogSetTemporary 置 false 即可(不装这个 hook)。
// ================================================================================================
static constexpr bool kDiagLogSetTemporary = false;
static auto SetTemporary_Dbg = 0x007B24D5;
void __fastcall SetTemporary_DbgHook(void* pThis, void* _edx, int nType, int nID, int nValue,
                                     uint32_t uM0, uint32_t uM1, uint32_t uM2, uint32_t uM3, void* pStr) {
    reinterpret_cast<void(__thiscall*)(void*, int, int, int, uint32_t, uint32_t, uint32_t, uint32_t, void*)>(SetTemporary_Dbg)(
            pThis, nType, nID, nValue, uM0, uM1, uM2, uM3, pStr);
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

    // 效果层：荆棘暴击注入（CalcDamage::PDamage 的暴击入口）
    // ★ [2026-09-22 紧急回退] 默认不装 —— 先确认 bit91 是客户端哪个 stat、暴击字段单位
    //   (实测那一轮伤害爆了上百倍, 就是客户端把服务端打包值当 stat 用造成的)。
    if (kEnableThornsCrit) {
        ATTACH_HOOK(GetCritData, GetCritData_hook);
        // 效果层：取消/驱散时清缓存（按掩码匹配的取消入口）
        ATTACH_HOOK(ResetTemporary, ResetTemporary_hook);
    } else if (kEnableCritLogProbe) {
        // [DbgBuff] 暴击探针（只读）—— 与上面的注入 hook 互斥，同一个目标只能挂一个
        ATTACH_HOOK(GetCritData_Log, GetCritData_LogHook);
    }

    // 诊断（实测"客户端认哪些位"用；验完把 kDiagLogSetTemporary 置 false）
    if (kDiagLogSetTemporary) {
        ATTACH_HOOK(SetTemporary_Dbg, SetTemporary_DbgHook);
    }

    // 【客户端认不出的位】解码末尾统一消费 89..127 的记录 + 按 kPortedBits 表建图标。
    // 覆盖 8 字节: mov ecx,[ebp+arg_0](3) + push 80h(5)，naked 内重放这两条原指令后跳回 0x7869D8。
    // ★ [2026-09-22 紧急回退] 默认不装: 实测显示客户端本来就会消费这些位并自建图标
    //   (运行时日志里 id=4331002/4341007 带正确 duration 的 SetTemporary 不是我们发的),
    //   我们再插一遍 = 重复消费 => 记录整体错位(skill=723313 / value=-8628)。
    //   且"客户端不认 89..127"这一前提已被 bit91 的爆炸证实为错。
    if (kEnablePortedBitIcons && kPortedBitCount > 0) {
        ValidatePortedTable();
        if (g_bPortedTableOk) {
            CodeCave(kDecodeTempStat_PatchAddr, &DecodeTemporaryStat_ExtraBits_hook, kDecodeTempStat_PatchSize);
            LOG_INFO("[PortedBit] decode-tail hook installed, slots=%d", kPortedBitCount);
        } else {
            LOG_ERROR("[PortedBit] 位表自检失败 -> 不安装, 保持原生行为", 0);
        }
    }
}


// ================================================================================================
// 【实测探针 DbgBuff】"这些 buff 到底生效了没有 / 生效的值是多少"
// ------------------------------------------------------------------------------------------------
//   原理: 客户端把每个 stat 存进 CUser::GetSecondaryStat()(vtable[2]) 返回的 SecondaryStat 里;
//         每项 24 字节(0x18): 值在 +0, 校验密钥在 +8, 读真值必须走客户端自己的
//         `_ZtlSecureFuse<long>`(0x00416563) —— 这就是"客户端实际生效的 stat 值"。
//
//   行为: 每秒轮询全部 stat 槽, **只打印发生变化的槽**: 例如你放一次 双刀加速, 日志里新出现的
//         那一行 `stat off=0x0XX : 0 -> N` 就是客户端收到的 booster 本体及其数值。
//         同时每次都打印客户端自己的 SecondaryStat::GetSpeed()(0x008C457C) 作命名对照
//         (它是客户端"移动速度"的最终值, 用来确认"读 CTS"这条路本身没读错)。
//
//   纯读、不改任何状态; 挂点在 CWvsApp::CallUpdate_hook(每帧调用, 函数内部自带 1 秒节流)。
//   用完把 kEnableDbgBuffProbe 置 false 即可整体停掉。
// ================================================================================================
static constexpr bool kEnableDbgBuffProbe = false;

static constexpr uintptr_t kDbgLocalUserAddr = 0x00BEBF98;   // CUserLocal 单例
static constexpr uintptr_t kDbgFuseLongAddr  = 0x00416563;   // _ZtlSecureFuse<long>
static constexpr uintptr_t kDbgGetSpeedAddr  = 0x008C457C;   // SecondaryStat::GetSpeed()

// ------------------------------------------------------------------------------------------------
// 在 SecondaryStat 里按【技能 id】找到那个 stat 槽, 返回 fuse 后的真值。
//   · 块指针: CUserLocal(vtable[2]) = CUser::GetSecondaryStat()
//   · 布局: 每项 12 字节 { 值@+0, ?@+4, 密钥@+8 }, 相邻项 +0xC; 第 i 项的 +0xC 处存的是它的
//     技能 id(服务端 PacketCreator 写的 buffid)。值和 id **都是加密的**, 必须 fuse 才可读
//     (实测: 0x168 原始值 1316143188 -> fuse 后 4311001 = 轻功)。
//   纯读; 找不到返回 0。
// ------------------------------------------------------------------------------------------------
static int DbgBuff_ReadSlotValueBySkill(int nSkillId) {
    __try {
        void* pLocal = *reinterpret_cast<void**>(kDbgLocalUserAddr);
        if (!pLocal) {
            return 0;
        }
        void** vtbl = *reinterpret_cast<void***>(pLocal);
        typedef void* (__fastcall* fnGetSecondaryStat)(void*, void*);
        void* pSS = reinterpret_cast<fnGetSecondaryStat>(vtbl[2])(pLocal, nullptr);
        if (!pSS) {
            return 0;
        }
        typedef int (__cdecl* fnFuseLong)(const void*, unsigned);
        const fnFuseLong Fuse = reinterpret_cast<fnFuseLong>(kDbgFuseLongAddr);
        const char* p = reinterpret_cast<const char*>(pSS);
        for (int i = 0, off = 0x0C; i < 512; ++i, off += 0x0C) {
            const int nSid = Fuse(p + off + 0x0C, *reinterpret_cast<const unsigned*>(p + off + 0x0C + 8));
            if (nSid == nSkillId) {
                return Fuse(p + off, *reinterpret_cast<const unsigned*>(p + off + 8));
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return 0;
}

// ================================================================================================
// [DbgBuff] GIVE_BUFF 原始字节解读（**只读，不改游标**）
// ------------------------------------------------------------------------------------------------
//   挂在 PacketDispatcher 的 GIVE_BUFF(0x20) 分支上：把服务端下发的 buff 包按协议逐字段解开并打印：
//     [2] opcode | [8] 第一段掩码 | [8] 第二段掩码 |
//     每个置位各一条记录 { short value, int skillId, int duration(ms) }
//   一条日志回答"服务端到底发了什么"：
//     · 荆棘 4341007：发的位号对不对（应为 SHARP_EYES=69）、暴击值是多少、时长多少；
//     · 双刀加速 4301002：是否真的发了 BOOSTER(107) 且值非 0（值为 0 = 数据里没 booster，攻速不会变）；
//     · 其它 buff 的图标时长。
//   解析在**保存的游标上做**，结束后恢复 => 完全不影响客户端处理这个包。
// ================================================================================================
void DbgBuff_DumpGiveBuff(CInPacket* pPacket) {
    if (!kEnableDbgBuffProbe || !pPacket) {
        return;
    }
    const size_t off = pPacket->GetOffset();
    // ★ 进入就无条件打一行(放在 __try 之外): 解析阶段万一抛异常会被 __except 静默吞掉,
    //   这一行仍能证明"包确实到了这里", 不会再出现"整段没日志、无从判断"的情况。
    int  nRecords = 0;
    bool bOk = true;
    __try {
        pPacket->SetOffset(off + 2);                       // 跳过 2 字节 opcode
        const long long m0 = pPacket->Decode<long long>();  // 第一段掩码(bit0..63)
        const long long m1 = pPacket->Decode<long long>();  // 第二段掩码(bit64..127)
        for (int bit = 0; bit < 128; ++bit) {
            const bool bSet = (bit < 64) ? (((m0 >> bit) & 1LL) != 0)
                                         : (((m1 >> (bit - 64)) & 1LL) != 0);
            if (!bSet) {
                continue;
            }
            const short nValue = pPacket->Decode<short>();
            const int   nSkill = pPacket->Decode<int>();
            const int   nDur   = pPacket->Decode<int>();
            ++nRecords;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        bOk = false;                                       // 解析中途抛异常(游标/越界) =>
    }
    //   上面必有 "parsed N record(s), ok=1"; ok=0 则说明结构假设不对(例如掩码宽度/记录长度),
    //   可直接据此调整, 不必再靠猜。
    pPacket->SetOffset(off);                               // ★ 恢复游标, 交给客户端正常处理
}

void DbgBuff_PollSecondaryStat() {
    if (!kEnableDbgBuffProbe) {
        return;
    }
    static unsigned s_dwLastPoll = 0;
    const unsigned dwNow = GetTickCount();
    if (s_dwLastPoll != 0 && static_cast<int>(dwNow - s_dwLastPoll) < 1000) {
        return;
    }
    s_dwLastPoll = dwNow;

    // ★ 步长必须 12(0x0C): SecondaryStat 每个 stat = {值(4B)@+0, ??(4B)@+4, 校验密钥(4B)@+8},
    //   证据: SecondaryStat::GetSpeed(0x8C457C) 读的是 fuse(this+0x15C, *(this+0x164)) ——
    //   0x164 - 0x15C = 8, 而相邻两个 stat 的间隔 = 0x0C(解码函数里每块的 lea [esi+X] 逐个 +0xC)。
    static int  s_aPrev[512] = {};
    static bool s_bInit = false;
    static int  s_nLines = 0;
    constexpr int kSlots = 512;

    __try {
        void* pLocal = *reinterpret_cast<void**>(kDbgLocalUserAddr);
        if (!pLocal) {
            return;
        }
        void** vtbl = *reinterpret_cast<void***>(pLocal);
        typedef void* (__fastcall* fnGetSecondaryStat)(void*, void*);
        void* pSS = reinterpret_cast<fnGetSecondaryStat>(vtbl[2])(pLocal, nullptr);
        if (!pSS) {
            return;
        }
        typedef int (__cdecl*    fnFuseLong) (const void*, unsigned);
        typedef int (__thiscall* fnGetSpeed) (void*, int);
        const fnFuseLong  Fuse     = reinterpret_cast<fnFuseLong>(kDbgFuseLongAddr);
        const fnGetSpeed  GetSpeed = reinterpret_cast<fnGetSpeed>(kDbgGetSpeedAddr);
        const char* p = reinterpret_cast<const char*>(pSS);

        if (!s_bInit) {
            s_bInit = true;
            for (int i = 0, off = 0x0C; i < kSlots; ++i, off += 0x0C) {
                s_aPrev[i] = Fuse(p + off, *reinterpret_cast<const unsigned*>(p + off + 8));
            }
            return;
        }

        const int nSpeed = GetSpeed(pSS, 0);

        // ---- 命名对照: 客户端自己的"移动速度最终值" + 它读的那两个原始 stat 槽 ----
        //      SecondaryStat::GetSpeed() 内部 = fuse(0x15C) + fuse(0x150)(见 0x8C457C 反汇编),
        //      两个槽都打出来, 便于确认"读 CTS 这条路"本身是准的。
        {
            static int s_nLastSpeed = -123456, s_nLast150 = -123456, s_nLast15C = -123456;
            const int n150 = Fuse(p + 0x150, *reinterpret_cast<const unsigned*>(p + 0x158));
            const int n15C = Fuse(p + 0x15C, *reinterpret_cast<const unsigned*>(p + 0x164));
            if (nSpeed != s_nLastSpeed || n150 != s_nLast150 || n15C != s_nLast15C) {
                s_nLastSpeed = nSpeed;
                s_nLast150 = n150;
                s_nLast15C = n15C;
            }
        }

        for (int i = 0, off = 0x0C; i < kSlots; ++i, off += 0x0C) {
            const int v = Fuse(p + off, *reinterpret_cast<const unsigned*>(p + off + 8));
            if (v != s_aPrev[i]) {
                if (s_nLines < 600) {          // 防刷屏: 总共最多 600 行
                    ++s_nLines;
                    // 槽名(实测确认的两个) + 该槽的"所属技能"(值槽的 +0x0C 处就是 skillId, 实测:
                    // 暗影轻功 +40 时 off=0x15C 的 sid=4311001)。
                    const char* sName = "";
                    switch (off) {
                        case 0x15C: sName = "SPEED"; break;   // GetSpeed() 直接读它 => 移动速度
                        case 0x18C: sName = "JUMP";  break;   // 实测 暗影轻功 +30
                        default: break;
                    }
                    // ★ 下一个 12 字节槽(+0x0C)存的是这个 stat 的**技能 id**, 和值一样是加密的
                    //   (实测 轻功: off=0x15C 的值=40, 紧邻的 0x168 槽 fuse 后 = 4311001)。
                    //   这里 fused 与 raw 都打出来: 万一布局不是"值@X / 技能id@X+0xC",
                    //   一眼就能看出哪一个才是真正的技能号, 不必再猜。
                    const int nSidFused = Fuse(p + off + 0xC, *reinterpret_cast<const unsigned*>(p + off + 0xC + 8));
                    const int nSidRaw   = *reinterpret_cast<const int*>(p + off + 0xC);
                }
                s_aPrev[i] = v;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}
