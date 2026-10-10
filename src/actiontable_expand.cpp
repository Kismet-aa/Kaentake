// ============================================================================
// actiontable_expand.cpp
// 角色动作表扩容（原表搬迁 + 扩容 + ACTIONINFO 备用槽映射 + 技能路由）
//
// 目的：让 v83 客户端支持"超出原生 162 项"的角色动作，把 Character/00002000.img
//       里已经做好的自定义动作节点（如双刀 swingD1/tripleStab）注册成可用动作码。
//
// 全部运行时 patch，磁盘上的 exe 一个字节都不改；重启即回滚。
//
// 执行顺序（严格按此顺序，见 bypass.cpp）：
//   [DllMain]        AttachActionTableExpand()     仅解析模块基址
//   [Init 之前]      ActionTableExpand_Prepare()   探测名字 -> 搬表 -> 引用搬迁 ->
//                                                  Init 上限 -> 门禁 -> cave -> 技能路由
//   [Init 之后]      ActionTableExpand_AfterInit() 校验新项可用性并收缩注册数
//
// 关键机制（均经 IDA 核实）：
//   * CActionMan::Init 顺序遍历表项，按 bsName 去 Character/00002000.img 取同名节点建帧；
//     中间任何一项取不到节点都会 _com_issue_error 抛异常 ---- 所以只注册"真实存在且带帧 0"
//     的名字，且遇到不合格立即停止（保证已注册项连续），Init 上限 = 162 + 注册数。
//   * 技能动作码来源：TryDoingMeleeAttack 调 get_random_melee_attack_action 并把返回值
//     直接当动作码用（0x950F19 mov edi,eax / 0x950F1D mov [ebp+nAction],edi），
//     所以 hook 该函数即可决定技能（及普攻）用哪个动作码。
//   * 攻击速度计算：imul [entry+0x10] (tEventDelay) ; idiv [entry+0x0C] (tTotalDelay)
//     ---- 新表项若 tTotalDelay==0 会除零崩，故 AfterInit 里强制兜底 > 0。
//   * ACTIONINFO 是按"每角色每动作"的帧数组缓存，按动作码索引的只有 6 处，
//     全部映射到备用槽（cave 内 push/pop 保护索引寄存器，不污染后续代码）。
//   * CUser::RegisterAfterimage 接收的是动作名字符串与武器 itemId，不按动作码索引
//     （已核实），因此新动作码不会让它越界。
//
// 安全策略：每处 patch 先做"特征码 + 字节形态 + 数量"三重校验；任一失败只记日志并跳过，
//           游戏继续按原生行为运行，不会崩。注册数为 0 时整条链路完全不生效。
// ============================================================================

#include "pch.h"
#include <intrin.h>
#include "hook.h"
#include "ztl/ztl.h"
#include "wvs/util.h"
#include "dualblade_common.h"   // DualBlade_IsDualBladeJob / DualBlade_HasKatara
#include "debug.h"

#include <cstring>
#include <cstdio>
#include <vector>

namespace {

// ============================ 可调参数 ============================

// * 上限对齐 GMS v95（2026-09-19 在 95 的 IDA 坐实）：
//   95 的 CAvatar::ACTIONINFO::ACTIONINFO() 里三个数组的容量是
//       aaAction          count = 273   (v83 = 162)
//       aaTamingMobAction count = 273   (v83 = 162)
//       aaMorphAction     count = 49    (v83 = 46)
//   即"官方把动作上限从 162 抬到了 273"。v83 的 ACTIONINFO 是内嵌在 CAvatar 里
//   的固定数组（0x10 + 162*4 + 162*4 + 46*4 = 1496 ~ 0x5DC），物理上塞不下 273 个槽，
//   所以本系统用"独立扩展数组 + cave 重定向"来等效获得 273 的容量。
//   ? 新表容量 / 扩展数组容量 都必须 >= 273，否则就是"上限没扩充"。
constexpr int       kNewTableCount = 273;    // 新表容量（对齐 95 的 273 槽）
constexpr int       kStockCount    = 162;    // 原生动作项数（v83 的数组容量，不可变）
constexpr size_t    kEntrySize     = 0x18;   // ACTIONDATA = 24 字节
constexpr uintptr_t kOldTableBase  = 0x00BEC620;  // s_aCharacterActionData
constexpr uintptr_t kOldTableEnd   = kOldTableBase + kStockCount * kEntrySize;  // 0xBED550

// 候选动作名（必须存在于 Character/00002000.img；不合格的跳过并停止注册，保证连续）。
// 动作码 = 162 + 下标；下标与 kSkillMap / kNormalAttackActions 对应。
const wchar_t* const kNewActionNames[] = {
    // 名单按实跑 dump 结果重排：Character/00002000.img 共 189 个子节点，
    // 下面 18 个双刀动作确认存在（原清单里的 swingD1 / stabD1 并不存在，D 系列只有 swingD2）。
    L"tripleStab",          //  0   三连刺        4301001
    L"fatalBlow",           //  1   致命一击      4311002
    L"slashStorm1",         //  2   剑刃风暴1     4311003
    L"slashStorm2",         //  3   剑刃风暴2
    L"bloodyStorm",         //  4   血腥风暴      4331000
    L"flashBang",           //  5   闪光弹        4321002
    L"upperStab",           //  6   上挑刺        4331004
    L"suddenRaid",          //  7   突袭          4341004
    L"chainPull",           //  8   链子拉
    L"chainAttack",         //  9   链式攻击      4341005
    L"owlDead",             // 10   猫头鹰        4331003
    L"monsterBombPrepare",  // 11   怪物炸弹准备
    L"monsterBombThrow",    // 12   怪物炸弹投掷  4341003
    L"finalCut",            // 13   最终切割      4341002
    L"finalCutPrepare",     // 14   最终切割准备
    L"flyingAssaulter",     // 15   飞翔突袭      4331005
    L"doubleJump",          // 16   二段跳
    L"swingD2",             // 17   双刀挥砍2（普攻用）
    // * 2026-09-20：swingD1 / stabD1 原先在客户端皮肤 00002000.img 里【缺失】
    //   （95 的 00002000.img 有这两个节点，v83 只搬了 swingD2）----已从 95 补回。
    //   这三个正是官方双刀普攻三式：残影数据 Afterimage/swordOL|swordOS/<类型10>/
    //   下就写着 swingD1 / swingD2 / stabD1（IDA+WZ 双向实证）。
    L"swingD1",             // 18   双刀挥砍1
    L"stabD1",              // 19   双刀突刺1
    // * 龙卷风族(4321000/4321001) 的动作节点名。引擎是【按名字查码】，
    //   缺名字会在合成帧时取不到 canvas 而硬崩(无异常记录的闪退)。
    //   放最后：注册规则是"遇到不合格就停"，放末尾才不会挡掉前面 20 个。
    //   本地播放和别人看我们放技能，都要用这份名字表。
    L"tornadoRush",         // 20   龙卷风冲刺
    L"tornadoDash",         // 21   龙卷风持续
    L"tornadoDashStop",     // 22   龙卷风收尾
};
constexpr int kNewActionCount = _countof(kNewActionNames);

// 技能 -> 新动作（skillId, kNewActionNames 下标）。逐条打开验证。
// 技能 ID 取自 dualblade_action.cpp 的原有注释。
struct SkillActionMap { int skillId; int actionIndex; };
const SkillActionMap kSkillMap[] = {
    { -1, -1 },          // 占位：MSVC 不允许零长度数组；skillId=-1 永不匹配
    // 下标对应上面 kNewActionNames 的顺序（已按 dump 结果重排）
    { 4301001,  0 },     // 三连刺    -> tripleStab (code 162)
    { 4311002,  1 },     // 致命一击  -> fatalBlow  (code 163)
    { 4311003,  2 },  // 剑刃风暴1 -> slashStorm1
    { 4331000,  4 },  // 血腥风暴  -> bloodyStorm
    { 4321002,  5 },  // 闪光弹    -> flashBang
    { 4331004,  6 },  // 上挑刺    -> upperStab
    { 4341004,  7 },  // 突袭      -> suddenRaid
    { 4341005,  9 },  // 链式攻击  -> chainAttack
    { 4331003, 10 },  // 猫头鹰    -> owlDead
    { 4341003, 12 },  // 怪物炸弹  -> monsterBombThrow
    { 4341002, 13 },  // 最终切割  -> finalCut
    { 4331005, 15 },  // 飞翔突袭  -> flyingAssaulter
};
constexpr int kSkillMapCount = _countof(kSkillMap);

// 普通攻击动作 ---- * 2026-09-20 机制升级：不再在这里塞动作码。
//   普攻动作集改由【武器攻击动作表】决定（见下方"武器攻击动作表扩容"一节）：
//       CUserLocal+0x4F8 = 攻击动作类型（武器驱动；双刀+katara 置 10）
//       → 引擎查表得到该类型的【普攻行】 → 行内 rand%n 选码
//   于是"主手一下、副手一下"就是行内多码的自然结果；配置见 kExtraWeaponAttacks。
//   （旧做法是在 get_random_melee_attack_action 里固定/轮换返回一个码 ---- 那既
//     改不了类型维度，也只能对单一分支生效，已删除。）

// 自定义动作(162-179)总开关：true = 技能/普攻走双刀专属动作码；
//   false = 整条链路不生效，完全等于原版行为（安全回退开关）。
constexpr bool kEnableCustomActions = true;

// ** 诊断总开关（2026-09-20 功能核对通过后关闭）：
//   true  = 逐帧探针(CAvatar+0x4F0/+0xACC 时间轴)、帧内容 dump(每帧 entry/画布)、
//           逐项覆盖值、refmap 逐项、REFTAB 逐项 全部打开（排障用）
//   false = 运行期零输出；启动时只留关键几行（delay 三元组汇总、项数、
//           覆盖值条数、安装结果）。
//   * 注意：探针里"动作播完立即释放 armed"是【功能】不是诊断，
//     关掉本开关后它照常运行（仍然每帧判断，只是不写日志）。
constexpr bool kDiagVerbose = false;

// 除零兜底：Init 建帧失败时给 tTotalDelay 的最小安全值（攻击速度除法用）
// ============================================================================
// [2026-09-24 用户口径：入口带条件 ---- 设计原则，写在这里，以后照这个来]
//   本文件里所有东西分三类，各自的门槛要求不同：
//   (1) 行为性入口（会改变游戏行为）：武器动作名重映射、普攻选码、
//       MCS 合并、动作码写入/放行 ---- 【必须】第一行走三条件判定：
//           job ∈ 430..434  &&  盾位 img 类别 = 134(katara)  &&  subJob == 1
//       非真双刀 => 原样交回引擎，一行都不插手。
//   (2) 结构性补丁（搬动作表 / 放行 162 门禁 / ACTIONINFO cave / Init 上限）：
//       只能一次性全局打，无法按职业分流；对应的保证是"对原生码逐字节等价"：
//       VerifyCopiedStock + 各 cave 的 `jl native` 分支。它不改任何职业的行为，
//       只增加容量。
//   (3) 只读诊断日志：不改行为，可以保留（但要保证读的东西是安全的指针）。
//   * 以后要动任何入口：先加条件，不要再出现"某个职业出问题就改全局路径"。
// ============================================================================
extern "C" int IsRealDualBladeArmed(void);
static inline bool IsDualBladePath() { return IsRealDualBladeArmed() != 0; }

constexpr int kMinSafeTotalDelay = 600;

// [2026-09-24 fail-closed] 近战选码钩子是否安装成功。
//   用途：RelocateWeaponAttackTables 把 `cmp edi,9` 抬到 kWeaponAttackTypeMax 之后，
//   必须保证"非双刀 type>9 -> return -1"的原生等价补偿也在位（补偿写在选码钩子的
//   非双刀分支里）。若钩子没挂上却仍抬上限 = fail-open，会偏离原生 ---- 所以补丁跟着它走。
static bool g_bMeleePickHookInstalled = false;

// ============================================================================
// [2026-09-24 诊断 3] 引擎的"动作码 -> 名字"表（Init 之后 = 引擎按 img 下标填出来的）
//   里，一批已知名字各占哪个码 ---- 判断 img 的动作顺序是否还和 v83 期望一致：
//     swingO1/O2/O3、stabO1/O2、stand1/walk1/jump 的码与 v83 一致 -> 顺序正常；
//     整体偏移 / swingD* 出现在 0..161 之内 -> img 被插了动作、码全部错位。
//   表里的名字指针来自 img（可能无效），比较全在 __try 内；
//   为避开 C2712/C2713（__try 不能与 C++ 对象展开同函数），
//   比较单独放在 noinline 的 POD 函数里，探针函数体内也不使用 C++ 对象。
// ============================================================================

// 下面这条 static_assert 绑定 kStockCount：inline asm 里的立即数以十进制字面量书写
// （MSVC 内联汇编为 MASM 语法，不能用 C 符号名/0x 前缀），改常量时必须同步改 asm 里的字面量。
static_assert(kStockCount == 162, "asm 里的 162 必须与 kStockCount 一致");

// ============================ 数据结构 ============================

#pragma pack(push, 1)
struct ACTIONDATA {
    void* pName;        // +0x00  Ztl_bstr_t::m_Data（引用计数在 Data_t+8）
    int   nZigZag;      // +0x04
    int   nPieced;      // +0x08
    int   tTotalDelay;  // +0x0C  ← 攻击速度计算的除数（必须 > 0）
    int   tEventDelay;  // +0x10
    void* pPiece;       // +0x14  aPiece
};
#pragma pack(pop)
static_assert(sizeof(ACTIONDATA) == 0x18, "ACTIONDATA 必须是 24 字节");
static_assert(sizeof(Ztl_bstr_t) == 4, "Ztl_bstr_t 必须是 4 字节（表项 +0x00 原地构造）");

alignas(16) ACTIONDATA g_newTable[kNewTableCount];

static bool   g_bPrepared = false;    // 是否已进入准备流程（幂等）
static bool   g_bRelocated = false;   // 是否真的完成搬迁（决定 AfterInit 是否要校验）
static int    g_nRegistered = 0;      // 实际注册成功的新动作数（连续）
static void*  g_pModuleBase = nullptr;
static size_t g_uModuleSize = 0;

// cave 跳回地址（运行时由特征码算出，不写死）
static void* g_pBackA = nullptr;
static void* g_pBackB = nullptr;
static void* g_pBackC = nullptr;
static void* g_pBackD = nullptr;

// ============================ 基础工具 ============================

void GetMainImage(void** ppBase, size_t* puSize) {
    void* pBase = GetModuleHandleA(nullptr);
    *ppBase = pBase;
    *puSize = 0;
    if (!pBase) {
        return;
    }
    auto pDos = static_cast<IMAGE_DOS_HEADER*>(pBase);
    if (pDos->e_magic != IMAGE_DOS_SIGNATURE) {
        return;
    }
    auto pNt = reinterpret_cast<IMAGE_NT_HEADERS*>(
            reinterpret_cast<unsigned char*>(pBase) + pDos->e_lfanew);
    if (pNt->Signature != IMAGE_NT_SIGNATURE) {
        return;
    }
    *puSize = pNt->OptionalHeader.SizeOfImage;
}

// 读取表项名字（不做引用计数操作，仅用于校验/日志）
const wchar_t* PeekEntryName(const ACTIONDATA* pEntry) {
    if (!pEntry || !pEntry->pName) {
        return nullptr;
    }
    // Ztl_bstr_t::Data_t 的第一个字段是 wchar_t*（m_wstr）
    return *reinterpret_cast<const wchar_t* const*>(pEntry->pName);
}

// 表自校验：entry0 必须是 "walk1"（IDA 与 cashshopwnd.cpp 都确认过的 sanity check）
bool ValidateOldTable() {
    auto* pTable = reinterpret_cast<const ACTIONDATA*>(kOldTableBase);
    const wchar_t* pName = PeekEntryName(&pTable[0]);
    if (!pName) {
        LOG_ERROR("[ActionTable] old table entry0 has no name, module disabled", 0);
        return false;
    }
    if (_wcsicmp(pName, L"walk1") != 0) {
        LOG_ERROR("[ActionTable] old table entry0 = \"%ls\" (expected walk1), module disabled", pName);
        return false;
    }
    // [TEMP diag] 打印原生 162 项真名（用于统计可借宿主槽）
    // [2026-09-24] 收进 kDiagVerbose：162 行/次启动太吵，需要时打开开关即可。
    if (kDiagVerbose) {
        for (int i = 0; i < kStockCount; ++i) {
            const wchar_t* pN = PeekEntryName(&pTable[i]);
            LOG_INFO("[ActionTable] STOCK %d = \"%ls\"", i, pN ? pN : L"(null)");
        }
    }
    // [TEMP diag] 目标动作名是否"原生 162 项里已经存在" ----
    // 若存在，直接路由到那个原生码(0..161)即可，无需扩表，也就不会触发任何按码索引的越界。
    for (int k = 0; k < kNewActionCount; ++k) {
        bool bFound = false;
        for (int i = 0; i < kStockCount; ++i) {
            const wchar_t* pN = PeekEntryName(&pTable[i]);
            if (pN && _wcsicmp(pN, kNewActionNames[k]) == 0) {
                LOG_INFO("[ActionTable] STOCK-HIT \"%ls\" already at stock index %d",
                         kNewActionNames[k], i);
                bFound = true;
                break;
            }
        }
        if (!bFound) {
        }
    }
    return true;
}

// 探测 Character/00002000.img/<name>：既要存在，也要带 "0" 帧节点。
// 只注册"看起来合法"的项，避免 Init 内部取不到帧数据而抛异常。

bool ActionNodeUsable(const wchar_t* pName) {
    if (!pName) {
        return false;
    }
    wchar_t sPath[128];
    _snwprintf_s(sPath, _countof(sPath), _TRUNCATE, L"Character/00002000.img/%ls", pName);
    bool bOk = false;
    try {
        IWzPropertyPtr pNode = get_rm()->GetObjectA(sPath).GetUnknown();
        if (pNode) {
            IWzPropertyPtr pFrame0 = pNode->item[L"0"].GetUnknown();
            bOk = (pFrame0 != nullptr);
        }
    } catch (...) {
        bOk = false;
    }
    return bOk;
}

// ============================ 表引用搬迁 ============================

// 判据：位置 i 处的 4 字节值是"表地址（含字段偏移）"，且处于合法寻址形态。
//   形态1：[reg*8 + disp32]  -> SIB=0xC5, ModRM 的 rm=SIB 且 mod=00
//   形态2：mov r32, imm32    -> 前 1 字节 0xB8..0xBF
//   形态3：push imm32        -> 前 1 字节 0x68
// 可执行节范围：只在代码节内扫描，避免数据段误判
struct CodeRange {
    unsigned char* pBase;
    size_t         nSize;
};

int CollectExecRanges(CodeRange* pOut, int nMax) {
    if (!g_pModuleBase) {
        return 0;
    }
    auto* pDos = reinterpret_cast<IMAGE_DOS_HEADER*>(g_pModuleBase);
    if (pDos->e_magic != IMAGE_DOS_SIGNATURE) {
        return 0;
    }
    auto* pNt = reinterpret_cast<IMAGE_NT_HEADERS*>(
        reinterpret_cast<unsigned char*>(g_pModuleBase) + pDos->e_lfanew);
    if (pNt->Signature != IMAGE_NT_SIGNATURE) {
        return 0;
    }
    auto* pSec = IMAGE_FIRST_SECTION(pNt);
    int n = 0;
    for (WORD i = 0; i < pNt->FileHeader.NumberOfSections && n < nMax; ++i) {
        if (!(pSec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) {
            continue;
        }
        const size_t sz = pSec[i].Misc.VirtualSize;
        if (sz == 0) {
            continue;
        }
        pOut[n].pBase = reinterpret_cast<unsigned char*>(g_pModuleBase) + pSec[i].VirtualAddress;
        pOut[n].nSize = sz;
        LOG_INFO("[ActionTable] exec section @0x%08X size=0x%X",
                 static_cast<unsigned>(reinterpret_cast<uintptr_t>(pOut[n].pBase)),
                 static_cast<unsigned>(sz));
        ++n;
    }
    return n;
}


bool IsTableImm32(const unsigned char* pCode, size_t i) {
    if (i < 1) {
        return false;
    }
    const unsigned char b1 = pCode[i - 1];
    if (b1 >= 0xB8 && b1 <= 0xBF) {   // mov r32, imm32
        return true;
    }
    if (b1 == 0x68) {                 // push imm32
        return true;
    }
    if (b1 == 0xC5 && i >= 3) {       // [reg*8 + disp32]
        const unsigned char b2 = pCode[i - 2];  // ModRM
        const unsigned char b3 = pCode[i - 3];  // opcode
        if ((b2 & 0xC0) == 0x00 && (b2 & 0x07) == 0x04) {
            switch (b3) {
            case 0x8D:  // lea
            case 0x8B:  // mov reg, [..]
            case 0x89:  // mov [..], reg
            case 0x39:  // cmp [..], reg
            case 0x3B:  // cmp reg, [..]
            case 0xC7:  // mov [..], imm32
                return true;
            default:
                break;
            }
        }
    }
    return false;
}

int RelocateTableRefs(uintptr_t uNewBase) {
    if (!g_pModuleBase || g_uModuleSize == 0) {
        LOG_ERROR("[ActionTable] module image not resolved, relocate aborted", 0);
        return 0;
    }
    std::vector<unsigned char*> sites;

    CodeRange ranges[8];
    const int nRanges = CollectExecRanges(ranges, 8);
    if (nRanges <= 0) {
        LOG_ERROR("[ActionTable] no executable section resolved, relocate aborted", 0);
        return 0;
    }
    for (int r = 0; r < nRanges; ++r) {
        unsigned char* pCode = ranges[r].pBase;
        for (size_t i = 0; i + 4 <= ranges[r].nSize; ++i) {
            unsigned int v = 0;
            std::memcpy(&v, pCode + i, 4);
            if (v < kOldTableBase || v >= kOldTableEnd) {
                continue;
            }
            if (!IsTableImm32(pCode, i)) {
                continue;
            }
            sites.push_back(pCode + i);
        }
    }

    // 数量合理性：实测 185 处 = 162(EXE 静态初始化器，每个表项一处 imm32，
    //   地址连续、值按 +0x18 递增，跨度 0x4A391D..0x4A78xx) + 23(运行时代码引用：
    //   名字互转 / CActionMan::Init / CAvatar::Update / 攻击速度等)。
    if (sites.size() < 18 || sites.size() > 400) {
        LOG_ERROR("[ActionTable] table ref count %d out of expected range [18,400], relocate aborted",
                  static_cast<int>(sites.size()));
        const size_t nShow = sites.size() < 40 ? sites.size() : 40;
        for (size_t k = 0; k < nShow; ++k) {
            unsigned int v = 0;
            std::memcpy(&v, sites[k], 4);
            LOG_ERROR("[ActionTable]   hit[%d] @0x%08X val=0x%08X",
                      static_cast<int>(k),
                      static_cast<unsigned>(reinterpret_cast<uintptr_t>(sites[k])), v);
        }
        return 0;
    }

    const size_t nShow = sites.size() < 24 ? sites.size() : 24;
    for (size_t k = 0; k < sites.size(); ++k) {
        unsigned char* pSite = sites[k];
        unsigned int v = 0;
        std::memcpy(&v, pSite, 4);
        unsigned int nv = static_cast<unsigned int>(uNewBase + (v - kOldTableBase));
        PatchMemory(pSite, &nv, 4);
        if (k < nShow) {
            LOG_INFO("[ActionTable] relocated ref @0x%08X : 0x%08X -> 0x%08X",
                     static_cast<unsigned>(reinterpret_cast<uintptr_t>(pSite)), v, nv);
        }
    }
    if (sites.size() > nShow) {
        LOG_INFO("[ActionTable] ...(%d more relocated refs suppressed, total=%d)",
                 static_cast<int>(sites.size() - nShow), static_cast<int>(sites.size()));
    }

    // ========================================================================
    // ** [2026-09-24 诊断 9] 反向核对：列出"值落在旧表区间、但【没被我们改写】"的位置。
    //   动机：我们只认 mov imm32 / push imm32 / lea-SIB(C5) 三种指令形态；引擎里若有
    //   别的读取点用【别的形态】引用这张表（例如 add/cmp 形态），它就会继续读【原表】，
    //   而 Init 之后原表已不再被维护（Init 走的是搬到 g_newTable 的引用）
    //   -> 动作数据/时长读到 0 或垃圾 -> 攻击动作中途被掐断（表现为"闪一下、错位、立正"）。
    //   本扫描是字节级的，会包含非指令边界的巧合，靠打印的上下文人工判别。
    //   改写后的站点值已变成 g_newTable 地址（不在旧区间内），所以这里剩下的都是"未处理"。
    // ========================================================================
    int nMiss = 0;
    int nMissShown = 0;
    for (int r = 0; r < nRanges; ++r) {
        unsigned char* pBase = ranges[r].pBase;
        const size_t nSize = ranges[r].nSize;
        for (size_t i = 0; i + 4 <= nSize; ++i) {
            unsigned int v = 0;
            std::memcpy(&v, pBase + i, 4);
            if (v < static_cast<unsigned int>(kOldTableBase)
                || v >= static_cast<unsigned int>(kOldTableEnd)) {
                continue;
            }
            // 只保留"看起来是真实 imm32 操作数、且【不在】我们处理范围"的形态。
            // 上一版是裸字节匹配，报了一堆跨界巧合（区间的 BE 00 高字节到处都是），
            // 这里按操作码白名单过滤：
            //   已处理（会出现在改写前、改写后就不再命中）：B8..BF / 68 / 8D .. C5
            //   未处理（真正的嫌疑）：05 0D 15 1D 25 2D 35 3D（ALU eax,imm32）
            //                        81 /0../7、C7 /0（r/m32,imm32，需 modrm 在 p[-1]）
            //                        69 /0、6B（imul r, r/m, imm32）
            //                        A1 A3（mov eax,[imm32] / mov [imm32],eax）
            bool bSuspect = false;
            if (i >= 4) {
                const unsigned char b1 = pBase[i - 1];
                const unsigned char b2 = pBase[i - 2];
                if ((b1 == 0x05 || b1 == 0x0D || b1 == 0x15 || b1 == 0x1D
                     || b1 == 0x25 || b1 == 0x2D || b1 == 0x35 || b1 == 0x3D)
                    || b1 == 0xA1 || b1 == 0xA3) {
                    bSuspect = true;
                } else if ((b2 == 0x81 || b2 == 0xC7 || b2 == 0x69 || b2 == 0x6B
                            || b2 == 0x8D || b2 == 0xFF)
                           && ((b1 & 0xC0) == 0x00 || (b1 & 0xC0) == 0x40
                               || (b1 & 0xC0) == 0x80)) {
                    bSuspect = true;
                }
            }
            if (!bSuspect) {
                continue;
            }
            ++nMiss;
            if (nMissShown < 40 && i >= 4) {
                ++nMissShown;
                unsigned char* p = pBase + i;
                LOG_WARN("[ActionTable] stale table ref? @0x%08X val=0x%08X ctx=%02X %02X %02X %02X %02X %02X %02X %02X",
                         static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)), v,
                         p[-4], p[-3], p[-2], p[-1], p[0], p[1], p[2], p[3]);
            }
        }
    }
    LOG_INFO("[ActionTable] stale-ref scan: relocated=%d unhandled=%d",
             static_cast<int>(sites.size()), nMiss);
    return static_cast<int>(sites.size());
}

// 表尾边界：get_action_code_from_name 里的 `cmp esi, offset dword_BED550`
bool RelocateTableEnd(uintptr_t uNewEnd) {
    static const char* kPattern = "81 FE 50 D5 BE 00 7C";   // cmp esi, 0xBED550 ; jl
    auto* p = static_cast<unsigned char*>(GetAddressByPatternQuiet(nullptr, kPattern));
    if (!p) {
        LOG_WARN("[ActionTable] table-end boundary pattern not found, skipped", 0);
        return false;
    }
    unsigned int v = 0;
    std::memcpy(&v, p + 2, 4);
    if (v != kOldTableEnd) {
        LOG_WARN("[ActionTable] table-end boundary imm=0x%08X unexpected, skipped", v);
        return false;
    }
    unsigned int nv = static_cast<unsigned int>(uNewEnd);
    PatchMemory(p + 2, &nv, 4);
    LOG_INFO("[ActionTable] table-end boundary @0x%08X patched to 0x%08X",
             static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)), nv);
    return true;
}

// CActionMan::Init 主循环上限（必须 = 162 + 注册数）
bool ExtendInitLoop(int nLimit) {
    static const char* kPattern = "81 FE A2 00 00 00 89 75 C8 0F 8C";
    auto* p = static_cast<unsigned char*>(GetAddressByPatternQuiet(nullptr, kPattern));
    if (!p) {
        LOG_WARN("[ActionTable] CActionMan::Init loop-limit pattern not found, skipped", 0);
        return false;
    }
    unsigned int nv = static_cast<unsigned int>(nLimit);
    PatchMemory(p + 2, &nv, 4);
    LOG_INFO("[ActionTable] CActionMan::Init loop limit @0x%08X : 162 -> %d",
             static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)), nLimit);
    return true;
}

// ============================ 162 门禁放行 ============================
// 上限一律取 162 + 注册数：未注册的动作码继续按原生规则拒绝，避免读到空表项。

bool ReleaseGate_AvatarUpdate(int nLimit) {
    // 81 7D EC A2 00 00 00 0F 8D 86 13 00 00   (CAvatar::Update)
    static const char* kPattern = "81 7D EC A2 00 00 00 0F 8D 86 13 00 00";
    auto* p = static_cast<unsigned char*>(GetAddressByPatternQuiet(nullptr, kPattern));
    if (!p) {
        LOG_WARN("[ActionTable] CAvatar::Update 162-gate not found, skipped", 0);
        return false;
    }
    unsigned int nv = static_cast<unsigned int>(nLimit);
    PatchMemory(p + 3, &nv, 4);
    LOG_INFO("[ActionTable] CAvatar::Update gate @0x%08X : 162 -> %d",
             static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)), nLimit);
    return true;
}

bool ReleaseGate_PrepareActionLayer(int nLimit) {
    // 81 FB A2 00 00 00 0F 8D 60 2B 00 00      (CAvatar::PrepareActionLayer)
    static const char* kPattern = "81 FB A2 00 00 00 0F 8D 60 2B 00 00";
    auto* p = static_cast<unsigned char*>(GetAddressByPatternQuiet(nullptr, kPattern));
    if (!p) {
        LOG_WARN("[ActionTable] CAvatar::PrepareActionLayer 162-gate not found, skipped", 0);
        return false;
    }
    unsigned int nv = static_cast<unsigned int>(nLimit);
    PatchMemory(p + 2, &nv, 4);
    LOG_INFO("[ActionTable] CAvatar::PrepareActionLayer gate @0x%08X : 162 -> %d",
             static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)), nLimit);
    return true;
}

// ============================ 武器攻击动作表扩容 ============================
// 引擎里"武器类型 → 普通攻击动作集"是【查表】决定的（不是写死的 if-else）：
//
//   get_random_melee_attack_action(type, nWT, pSkill, nSLV, rand):
//       if (type < 1 || type > 9) return -1;              ← * 上限卡在 9
//       row = pSkill ? 2*type - 1 : 2*type - 2;           ← 技能行 / 普攻行
//       n = table[row].nCount;
//       if (n > 0) return table[row].codes[rand % n];     ← 行内随机选码
//
// 三张表（近战/远程/魔法），每张只有 18 行 = 类型 1..9（紧邻的下一张表就是上界）：
//   近战 @0xBDAFD8   行 24B = { int nCount; int aCodes[5]; }
//   远程 @0xBDB188   行 16B = { int nCount; int aCodes[3]; }
//   魔法 @0xBDB2A8   行 12B = { int nCount; int aCodes[2]; }
// 所以"再加一个武器类型"必须【扩表】----往表尾硬塞会踩到下一张表。
//
// 本模块：
//   1) 三张表搬进我们自己的缓冲，容量扩到 kWeaponAttackTypeMax 类（行数 = 2*类数）
//   2) 抬高四处入口的类型上限（都是 `83 FF 09` = cmp edi,9）
//   3) 按 kExtraWeaponAttacks 填"新武器类型"的行（按【动作名】配，运行时解析成码）
// 之后新武器类型只要把动作名填进配置，就有独立的普攻/技能动作集；行内多个码时
// 引擎自己 rand%n 选 ---- 既不需要 hook 调用点，也不需要"交替插入"式的单点 hack。
//
// IDA 实证（v83 / Angel.exe）----表基址引用(各2处) + 上限字节(各1处)：
//   0x766091 / 0x7660A9  + 0x76603E   get_random_melee_attack_action
//   0x7663F0 / 0x7663FC  + 0x76638B   is_correct_melee_attack
//   0x7662D3 / 0x7662E8  + 0x76627F   get_random_shoot_attack_action
//   0x766355 / 0x76636C  + 0x766302   get_random_magic_attack_action
constexpr int       kWeaponAttackTypeMax = 20;   // 支持的武器攻击类型上限（原 9）
constexpr int       kStockAttackTypes    = 9;    // 原生类型 1..9
constexpr uintptr_t kMeleeTbl = 0x00BDAFD8;
constexpr uintptr_t kShootTbl = 0x00BDB188;
constexpr uintptr_t kMagicTbl = 0x00BDB2A8;

struct AttackRow5 { int nCount; int aCodes[5]; };
struct AttackRow3 { int nCount; int aCodes[3]; };
struct AttackRow2 { int nCount; int aCodes[2]; };

alignas(16) AttackRow5 g_wpnMelee[kWeaponAttackTypeMax * 2] = {};
alignas(16) AttackRow3 g_wpnShoot[kWeaponAttackTypeMax * 2] = {};
alignas(16) AttackRow2 g_wpnMagic[kWeaponAttackTypeMax * 2] = {};

// 新武器类型的动作集 ---- 全部按【动作名】配置（名字可以是原生动作，也可以是我们注册的
// 自定义动作），运行时解析成动作码；解析不到就跳过（绝不把非法码塞进引擎表）。
struct ExtraWeaponAttack {
    int            nType;      // 攻击动作类型（= 写进 CUserLocal+0x4F8 的值）
    const wchar_t* aNormal[5]; // 普攻行（2*type-2）
    const wchar_t* aSkill[5];  // 技能行（2*type-1）；技能多走自带 appointed 动作，通常留空
    const wchar_t* aShoot[3];
    const wchar_t* aMagic[2];
};
const ExtraWeaponAttack kExtraWeaponAttacks[] = {
    // * type 10 = 双刀（装备 katara 副手时类型置 10）
    //   普攻 = swingD1 / swingD2 / stabD1 ---- 官方双刀三式。
    //   证据链（全部来自数据/IDA，不是猜）：
    //     1) katara 01342000.img/info/attack = 10   → 官方就是装备 katara 时类型变 10
    //        （v83 不会读副手的 info/attack，所以我们每帧覆盖 CUserLocal+0x4F8）
    //     2) katara info/afterImage = "swordOL"，主手短剑 = "swordOS"
    //     3) Afterimage/swordOL.img|swordOS.img / **10** / 下面写着
    //        swingO1..O3 OF stabO* proneStab * swingD1 swingD2 stabD1
    //        ---- 类型槽 10 里带 D 系列三项，说明官方双刀普攻就是这三式
    //     4) 皮肤 00002000.img：95 有 swingD1/swingD2/stabD1，v83 原来只有 swingD2
    //        （缺的两个已从 95 补进客户端，见 kNewActionNames 的注释）
    //
    // ** 三条约束（客户端取节点的方式决定）：
    //   (1) 名字必须在【角色皮肤 00002000.img】里 → 否则整身动作缺帧（注册也会失败）
    //   (2) 名字在【主手武器 img】里有 → 主手出武器贴图
    //   (3) 名字在【副手 katara img】里有 → 副手出武器贴图；没有则靠残影（swordOL）出光
    //   残影则按【动作码】查 arr12[code]（容量已扩到 273），而表项是按名字去
    //   Afterimage/<残影名>/<攻击类型>/<动作名> 取的 → D 系列在 swordOL/10 下有数据 ?
    // ** 普攻 = swingO1 / swingO2 / swingO3 ---- v95 官方 type10 行的同义实现。
    //    选名的唯一判据：该名字必须【同时】存在于四个数据源，缺一个就缺一块：
    //      (1) 皮肤 00002000.img             ---- 整身姿势
    //      (2) 主手武器 img 01332007.img     ---- 主手实心刀
    //      (3) 副手 katara img 01342033.img  ---- 副手实心刀（缺 → 副手无动作）
    //      (4) 残影数据 Afterimage/swordOS.img/10（主手 info/afterImage = swordOS）
    //          与 Afterimage/swordOL.img/10（katara info/afterImage = swordOL）
    //          ---- 槽位 = 【攻击动作类型】；名字不在槽 10 里 → 残影直接取不到。
    //    * 槽 10 的全部合法名（WZ 实测，swordOS 与 swordOL 两份完全相同）：
    //        swingO1 swingO2 swingO3 swingOF stabO1 stabO2 stabOF proneStab
    //        swingD1 swingD2 stabD1
    //      · O 系列：四个源全都有 → 唯一"四位一体"的选择 ?
    //      · D 系列：皮肤 + 残影有，但【物品 img（短刀 / katara）没有】
    //        → 主手、副手都出不了实心刀（当初用 swingD2 时副手无动作即此因）
    //      · swingPF / stabT1（曾试过）：物品 img 有，但【槽 10 里没有】→ 残影丢失
    // ** 最终选型：D 系列（swingD1 / swingD2 / stabD1）= 官方双刀三式。
    //    证据：
    //      · 95 皮肤 00002000.img 里 swingD1/swingD2/stabD1 就排在 tripleStab /
    //      · 残影槽 10 的内容 = O 系列 8 个名 + D 系列 3 个名；v95 的 type10 行正好是
    //        【3 个码】{22,23,24} → 与 D 系列三项一一对应（O 系列是 8 个名的全集）
    //      · 实测历史：用 swingD2 时"残影是对的"（副手当时没动作是【没有重映射】导致）
    //    代价与兜底：物品 img（短刀 01332007 / katara 01342033）里原本没有 D 系列节点。
    //      2026-09-24 曾用"物品层 D*->O* 重命名"绕过（InstallItemActionNameRemap）---- 那是
    //      错的：换名只能给武器层 3 帧 / 顺序 0,1,2，与身体的 4 帧 / 顺序 0,2,1 对不上，
    //      主刀就会脱手。该换名已于 2026-09-25 删除。
    //      [现行做法] 数据侧：给武器 img 补 D 三式的【真帧】、帧序与身体 D 引用表 1:1
    //        （`imgpatch --makeact` 生成，0133*/0134* 全族已铺）。于是：
    //        皮肤 = 双刀三式 OK   主手/副手 = 实心刀且随手 OK   残影 = 槽 10 的 D 数据 OK
    { 10, { L"swingD1", L"swingD2", L"stabD1", nullptr, nullptr },
          // 技能行（2*type-1）：填成原生 type1 技能行同义的名字，避免类型从 1 改成 10
          // 后，nSkillType==3 且无 appointed 动作的技能取不到码（返回 -1 → 无动作）。
          { L"swingOF", L"stabOF", nullptr, nullptr, nullptr },
          { nullptr, nullptr, nullptr },
          { nullptr, nullptr } },
};

// 前向声明（定义在本文件靠后处）：原生动作名 -> 原生码 0..161
static int FindNativeActionCode(const wchar_t* pName);

// 动作名 -> 动作码：先查我们注册的自定义动作（162+），再查原生表（0..161）
// [2026-09-24] 可用性开关：ValidateAfterInit 之前 g_bEntryUsable 还没填，
//   那时不能按它过滤（否则 Prepare 阶段建动作行会把所有新码丢掉）。
//   AfterInit 里填好后再打开，并用 RebuildWeaponAttackRows() 重建动作行。
bool g_bUsableKnown = false;

// 定义在文件后段（ValidateAfterInit 里按项填），这里先声明
extern bool g_bEntryUsable[64];

int ActionCodeByName(const wchar_t* pName) {
    if (!pName || !*pName) {
        return -1;
    }
    for (int i = 0; i < kNewActionCount; ++i) {
        if (_wcsicmp(kNewActionNames[i], pName) == 0) {
            if (i >= g_nRegistered) {
                return -1;
            }
            // * 注册了但 Init 没建出帧（g_bEntryUsable=false）的项绝不能进动作行：
            //   播它会得到"没有帧的动作"（整身空/被 MCS 剔除 -> 闪断、动作变短）。
            if (g_bUsableKnown && !g_bEntryUsable[i]) {
                return -1;
            }
            return kStockCount + i;
        }
    }
    return FindNativeActionCode(pName);
}

template <typename RowT, int N>
void FillAttackRow(RowT& row, const wchar_t* const (&aNames)[N]) {
    row.nCount = 0;
    for (int i = 0; i < N; ++i) {
        const int c = ActionCodeByName(aNames[i]);
        if (c < 0) {
            continue;
        }
        row.aCodes[row.nCount++] = c;
    }
}

bool BuildWeaponAttackTables() {
    // 原生 18 行（类型 1..9）逐字节复制，保证与引擎行为一致
    std::memcpy(g_wpnMelee, reinterpret_cast<const void*>(kMeleeTbl),
                kStockAttackTypes * 2 * sizeof(AttackRow5));
    std::memcpy(g_wpnShoot, reinterpret_cast<const void*>(kShootTbl),
                kStockAttackTypes * 2 * sizeof(AttackRow3));
    std::memcpy(g_wpnMagic, reinterpret_cast<const void*>(kMagicTbl),
                kStockAttackTypes * 2 * sizeof(AttackRow2));

    int nFilled = 0;
    for (const auto& e : kExtraWeaponAttacks) {
        if (e.nType < 1 || e.nType > kWeaponAttackTypeMax) {
            continue;
        }
        const int nNormal = 2 * e.nType - 2;
        const int nSkill  = 2 * e.nType - 1;
        FillAttackRow(g_wpnMelee[nNormal], e.aNormal);
        FillAttackRow(g_wpnMelee[nSkill],  e.aSkill);
        FillAttackRow(g_wpnShoot[nNormal], e.aShoot);
        FillAttackRow(g_wpnShoot[nSkill],  e.aShoot);
        FillAttackRow(g_wpnMagic[nNormal], e.aMagic);
        FillAttackRow(g_wpnMagic[nSkill],  e.aMagic);
        ++nFilled;
    }
    return nFilled > 0;
}

// ============================================================================
// [2026-09-24] 用"已建出帧"的项重建武器攻击动作行。
//   必须在 ValidateAfterInit 之后调用（那一刻才知道哪些新动作真的建出了帧）。
//   打印每行的实际内容 ---- 这是"某式到底在不在随机池里"的第一手证据。
// ============================================================================
void RebuildWeaponAttackRows() {
    for (const auto& e : kExtraWeaponAttacks) {
        if (e.nType < 1 || e.nType > kWeaponAttackTypeMax) {
            continue;
        }
        const int nNormal = 2 * e.nType - 2;
        const int nSkill  = 2 * e.nType - 1;
        FillAttackRow(g_wpnMelee[nNormal], e.aNormal);
        FillAttackRow(g_wpnMelee[nSkill],  e.aSkill);
        FillAttackRow(g_wpnShoot[nNormal], e.aShoot);
        FillAttackRow(g_wpnShoot[nSkill],  e.aShoot);
        FillAttackRow(g_wpnMagic[nNormal], e.aMagic);
        FillAttackRow(g_wpnMagic[nSkill],  e.aMagic);
        const AttackRow5& r = g_wpnMelee[nNormal];
    }
}

bool PatchImm32(uintptr_t uAddr, unsigned uExpect, unsigned uNew, const char* pWhat) {
    unsigned v = 0;
    std::memcpy(&v, reinterpret_cast<const void*>(uAddr), 4);
    if (v != uExpect) {
        return false;
    }
    PatchMemory(reinterpret_cast<void*>(uAddr), &uNew, 4);
    return true;
}

bool RelocateWeaponAttackTables() {
    const unsigned uMelee = static_cast<unsigned>(reinterpret_cast<uintptr_t>(g_wpnMelee));
    const unsigned uShoot = static_cast<unsigned>(reinterpret_cast<uintptr_t>(g_wpnShoot));
    const unsigned uMagic = static_cast<unsigned>(reinterpret_cast<uintptr_t>(g_wpnMagic));

    struct RefPatch { uintptr_t uAddr; unsigned uExpect; unsigned uNew; const char* pWhat; };
    const RefPatch aRefs[] = {
        { 0x766091, static_cast<unsigned>(kMeleeTbl),     uMelee,     "melee/count" },
        { 0x7660A9, static_cast<unsigned>(kMeleeTbl + 4), uMelee + 4, "melee/codes" },
        { 0x7663F0, static_cast<unsigned>(kMeleeTbl),     uMelee,     "meleeChk/count" },
        { 0x7663FC, static_cast<unsigned>(kMeleeTbl + 4), uMelee + 4, "meleeChk/codes" },
        { 0x7662D3, static_cast<unsigned>(kShootTbl),     uShoot,     "shoot/count" },
        { 0x7662E8, static_cast<unsigned>(kShootTbl + 4), uShoot + 4, "shoot/codes" },
        { 0x766355, static_cast<unsigned>(kMagicTbl),     uMagic,     "magic/count" },
        { 0x76636C, static_cast<unsigned>(kMagicTbl + 4), uMagic + 4, "magic/codes" },
    };
    int nRef = 0;
    for (const auto& r : aRefs) {
        if (PatchImm32(r.uAddr, r.uExpect, r.uNew, r.pWhat)) {
            ++nRef;
        }
    }

    // 类型上限：`83 FF 09`（cmp edi,9）→ cmp edi,kWeaponAttackTypeMax
    // ** [2026-09-24 收口] 只抬【近战】的两处：
    //   0x76603E get_random_melee_attack_action / 0x76638B is_correct_melee_attack
    //   双刀只用近战。射击(0x76627F)/魔法(0x766302)保持原生 9 ----
    //   抬了它们等于把"type>9 时原生 return -1"变成"落进零行"，对非双刀不等价。
    //   （近战那两处的等价性由 GetRandomMeleeAction_hook 的 a1>9 -> -1 补齐。）
    const uintptr_t aLimits[] = { 0x76603E, 0x76638B };
    int nLim = 0;
    if (!g_bMeleePickHookInstalled) {
    }
    for (uintptr_t a : aLimits) {
        if (!g_bMeleePickHookInstalled) {
            break;
        }
        auto* p = reinterpret_cast<unsigned char*>(a);
        if (p[0] != 0x83 || p[1] != 0xFF || p[2] != 0x09) {
            continue;
        }
        unsigned char nMax = static_cast<unsigned char>(kWeaponAttackTypeMax);
        PatchMemory(p + 2, &nMax, 1);
        ++nLim;
    }
    // 射击/魔法两处必须仍是原生 9（不做修改，只校验并记录）
    int nLeft = 0;
    const uintptr_t aNativeLimits[] = { 0x76627F, 0x766302 };
    for (uintptr_t a : aNativeLimits) {
        auto* p = reinterpret_cast<unsigned char*>(a);
        if (p[0] == 0x83 && p[1] == 0xFF && p[2] == 0x09) {
            ++nLeft;
        } else {
        }
    }
    // nLim==2（补偿在位、已抬）或 nLim==0（钩子没挂上、按 fail-closed 没抬）都自洽；
    // nLim==1 是中间态，视为异常。
    return nRef == 8 && (nLim == 2 || nLim == 0) && nLeft == 2;
}

// 供其它模块查询：某攻击类型在某张表里的动作集（只读，调试用）
const int* PeekWeaponAttackRow(int nType, bool bSkill, int* pnCount);
const int* PeekWeaponAttackRow(int nType, bool bSkill, int* pnCount) {
    if (nType < 1 || nType > kWeaponAttackTypeMax || !pnCount) {
        return nullptr;
    }
    const int nRow = 2 * nType - (bSkill ? 1 : 2);
    *pnCount = g_wpnMelee[nRow].nCount;
    return g_wpnMelee[nRow].aCodes;
}

// ============================ ACTIONINFO 索引映射 ============================
// A/B/C/D 四处"按动作码索引 ACTIONINFO 数组"的 lea：code>=162 时改指向扩展数组。
// 覆盖字节数按实测指令长度精确对齐；索引寄存器在 cave 内 push/pop 保护，跳出时原样。

// ============ ACTIONINFO 扩展数组（等价于"把内嵌数组扩容"） ============
// 每个 CAvatar 内嵌 2 个 ACTIONINFO（+0x4F0 / +0xACC），各含 3 个按动作码索引的数组：
//   +0x10  数组1  162 项
//   +0x298 数组2  162 项
//   +0x520 数组3   46 项
// 容量固定且在结构体内，无法直接扩大。这里给每个 ACTIONINFO 实例懒分配一块扩展存储，
// cave 在 code >= 162 时改用扩展数组 ---- 于是 162+ 的动作码有了真实可用的位置，
// 而不是被硬塞回某个原生槽（那会让游戏取到那个槽的名字/帧）。
// * ext 数组必须是【ZArray 布局】：块首 4 字节 = count，data = 块 + 4。
//   原生清理动作层时会走 ZArray::RemoveAll：count = *(data-4) → 遍历 Release
//   → s_Free(data-4)。若用结构内静态数组，*(arr1-4) 读到的是 pInfo 指针，
//   被当成巨大 count → 遍历垃圾指针 + 虚调用跳飞（eip 落到全 0 页），
//   并且 s_Free 静态内存破坏堆 ---- 这就是 179(swingD2) 播放期崩溃的根因。
struct ActionInfoExt {
    void*         pInfo;
    unsigned int* arr1;       // 对应 +0x10
    unsigned int* arr2;       // 对应 +0x298
    unsigned int* arr3;       // 对应 +0x520
};
// * 容量对齐 95 的 273：cave 把 ANY code>=162 映射到 ext+(code-162)*4。
//   若此值小于"最大动作码-162"，就会发生堆越界写（曾观测到 ZArray data 变成垃圾）。
//   95 的动作上限是 273（见 kNewTableCount 上方注释），故此处必须 >= 273-162=111。
//   取 273 与"表容量"同口径，留出与官方一致的余量。
constexpr unsigned kExtCap = 273;

// [2026-09-24 编译期护栏] 这两张表是配套的：
//   ACTIONINFO 扩展数组按 (code - 162) 索引（本文件）；动作表按 code 索引、
//   残影表也被 patch 成 273 项（在 dualblade.cpp 里，二进制 patch）。
//   任一侧改容量必须同步 ---- 本断言让"改一侧忘改另一侧"在编译期暴露，
//   而不是等到行动作越界写。残影表那侧跨 TU 无法断言，改动时手动同步。
static_assert(kExtCap >= static_cast<unsigned>(kNewTableCount - kStockCount),
              "kExtCap must cover all extended action codes");

// * 运行时"放行上限" = 162 + 实际注册数（由 ActionTableExpand_Prepare 赋值）。
//   门禁 cave 用它判断"哪些码要走扩展路径"，避免把未注册的空表项放进来。
//   注意：cave 内以 `cmp reg, dword ptr [g_nActionLimit]` 形式读取，不改其他寄存器。
static int g_nActionLimit = kStockCount;
static unsigned int* AllocExtArray() {
    void* pBlk = ZAllocEx<ZAllocAnonSelector>::s_Alloc(kExtCap * 4u + 4u);
    if (!pBlk) {
        return nullptr;
    }
    *static_cast<unsigned*>(pBlk) = kExtCap;          // ZArray 的 count
    unsigned int* p = reinterpret_cast<unsigned int*>(
        static_cast<unsigned char*>(pBlk) + 4);
    std::memset(p, 0, kExtCap * 4u);
    return p;
}
static ActionInfoExt g_extSlots[96];
static int g_nExtSlots = 0;

// 预填是否已完成。扩展槽是懒分配的，分配那一刻新表 162+ 的 pPiece
// 可能还没被 CActionMan::Init 填好，这里留个标志让后续调用补填一次。
static bool g_bPrefillDone = false;

// ============================================================
// 162+ 扩展数组的预填
//
// 背景：这些"按动作码索引的内嵌数组"是 CAvatar 里每个动作的运行时状态，
// 游戏只对 0..161 做惰性填充，162+ 它根本不知道要填 ---- 实测扩展区恒为 0。
// 所以最后一环由我们来补：把 g_newTable[code].pPiece（我们从 00002000.img
// 取到的新职业真实帧数据）写进 162+ 的槽。播的是新动作自己的帧，不是复用谁。
// ============================================================

// ============================================================
//  扩展数组填充（2026-09-19 恢复）
//
//  cave A/B/C/D 把 code>=162 的"按动作码索引的数组"重定向到 arr1/arr2/arr3，
//  但 AllocExtArray() 分配后【全 0】，而游戏只惰性填 0..161。
//  → Update 里 `v166 = &v41[code+4]` 取到 0：
//       帧号被立即回绕(恒 0)、走 else 分支导致 acc 不累加 delay（只减 30）
//     → 表现："动作一闪而过 / 停在某一帧"（探针实证 frame 恒 0、acc 一路递减）。
//
//  这里把 g_newTable[code].pPiece（新职业的真实帧数据）写进对应槽。
//  时序：数组懒分配，分配时 pPiece 可能尚未就绪 → 分配后试填一次，
//        并在 BuildRefFrameTable 之后再统一补填一次（双保险）。
// ============================================================
static int PrefillExtArrays() {
    // ** 2026-09-19 22:50 停用填充（曾在此写入 g_newTable[code].pPiece）
    //
    //   崩溃实证：填入 pPiece(引用表，32B/项) 后立即 AV：
    //     Update: v10 = *(&arr1[code]);         // 期望 ZArray<ZRef<ENTRY>> data
    //             v11 = *(v10 + 8*帧号 + 4);    // 每项 8B，+4 = 对象指针
    //   我们填的 32B/项引用表被按 8B 步进索引 → 取到的"指针"其实是引用表里的
    //   帧号(小整数 1) → v11+16 解引用 → AV@0x452CDC (mov eax,[ecx+14h],ecx=1)
    //   旁证：取到非法值后走 else 分支 SetMorphed(0) → 角色"身体消失"。
    //
    //   结论：扩展槽必须由原生的 PAL/loader(MergeCharacterSprite) 填，
    //   数据形态是 ZArray<ZRef<CHARACTERACTIONFRAMEENTRY>>，不能拿引用表顶替。
    //   这里只做【只读诊断】：确认 PAL 是否已经自己写了这些槽。
    if (g_nExtSlots <= 0 || g_nRegistered <= 0) {
        return 0;
    }
    int nNonZero = 0;
    for (int i = 0; i < g_nExtSlots && i < 4; ++i) {
        ActionInfoExt& e = g_extSlots[i];
        if (!e.arr1) {
            continue;
        }
        int nz = 0;
        unsigned v0 = 0;
        unsigned v1 = 0;
        for (int k = 0; k < g_nRegistered && k < static_cast<int>(kExtCap); ++k) {
            if (e.arr1[k]) {
                ++nz;
                if (k == 0) v0 = e.arr1[k];
                if (k == 1) v1 = e.arr1[k];
            }
        }
        nNonZero += nz;
        LOG_INFO("[ActionTable] ext slot %d: arr1 nonzero=%d/%d v0=%08X v1=%08X",
                 i, nz, g_nRegistered, v0, v1);
    }
    return nNonZero;
}

extern "C" void* __cdecl ActionInfo_GetExt(void* pInfo, int nWhich) {
    if (!pInfo) {
        return static_cast<void*>(g_extSlots[0].arr1);
    }
    // * 两组 ACTIONINFO（+0x4F0 / +0xACC，间隔 0x5DC）共享同一套 ext 数组。
    //   Update 用 `call 0x451B6A; setg cl; imul ecx,0x5DC` 按 [avatar+0x4EC]
    //   选择读哪一组；而实跑日志显示填数据的那一组是组0（ai=0 e1 非空、ai=1 全 0）。
    //   若 PAL 与 Update 选了不同组，各算各的 ext 就会出现"填了却读不到"。
    //   共享后无论读哪一组，都命中同一份帧数据。
    for (int i = 0; i < g_nExtSlots; ++i) {
        const uintptr_t uA = reinterpret_cast<uintptr_t>(pInfo);
        const uintptr_t uB = reinterpret_cast<uintptr_t>(g_extSlots[i].pInfo);
        const uintptr_t uDiff = uA > uB ? (uA - uB) : (uB - uA);
        if (uDiff == 0 || uDiff == 0x5DC) {
            return nWhich == 1 ? static_cast<void*>(g_extSlots[i].arr1)
                 : nWhich == 2 ? static_cast<void*>(g_extSlots[i].arr2)
                               : static_cast<void*>(g_extSlots[i].arr3);
        }
    }
    if (g_nExtSlots >= 96) {
        LOG_WARN("[ActionTable] ACTIONINFO ext pool full, reuse slot 0", 0);
        return nWhich == 1 ? static_cast<void*>(g_extSlots[0].arr1)
             : nWhich == 2 ? static_cast<void*>(g_extSlots[0].arr2)
                           : static_cast<void*>(g_extSlots[0].arr3);
    }
    ActionInfoExt& e = g_extSlots[g_nExtSlots++];
    e.pInfo = pInfo;
    e.arr1 = AllocExtArray();
    e.arr2 = AllocExtArray();
    e.arr3 = AllocExtArray();
    // * 分配后立即试填一次（若 BuildRefFrameTable 已跑过即可填上；
    //   否则 AfterInit 的 PrefillExtArrays() 会补填，双保险）
    PrefillExtArrays();
    return nWhich == 1 ? static_cast<void*>(e.arr1)
         : nWhich == 2 ? static_cast<void*>(e.arr2)
                       : static_cast<void*>(e.arr3);
}

// cave 内通过该指针间接调用（inline asm 里 call 变量比 call 函数名更稳）
static void* (__cdecl* g_pfnActionInfoGetExt)(void*, int) = &ActionInfo_GetExt;

// A: lea eax,[esi+edi*4+10h] / mov [ebp-24h],eax / lea eax,[esi+edi*4+298h]
__declspec(naked) void ActionInfoCaveA() {
    __asm {
        // * pushfd：原生在 back(0x4527AA) 之后紧跟 je 0x4527C1，
        //   测的是洞前某条 cmp 的 flags（特殊动作 38=dead 分流）。
        //   洞内的 cmp/add esp,8 会破坏它，必须整段保存恢复。
        pushfd
        push    edi
        cmp     edi, 162                  // kStockCount
        jl      keepA
        push    1                         // nWhich = 1 (数组1)
        push    esi                       // pInfo
        call    dword ptr [g_pfnActionInfoGetExt]
        add     esp, 8
        lea     eax, [eax+edi*4-648]      // Ext1 + (code-162)*4
        mov     [ebp-24h], eax
        push    2                         // nWhich = 2 (数组2)
        push    esi
        call    dword ptr [g_pfnActionInfoGetExt]
        add     esp, 8
        lea     eax, [eax+edi*4-648]
        pop     edi
        popfd
        jmp     dword ptr [g_pBackA]
    keepA:
        lea     eax, [esi+edi*4+10h]
        mov     [ebp-24h], eax
        lea     eax, [esi+edi*4+298h]
        pop     edi
        popfd
        jmp     dword ptr [g_pBackA]
    }
}

// B: lea ecx,[esi+eax*4+520h]
__declspec(naked) void ActionInfoCaveB() {
    __asm {
        // * pushfd：原生在 back(0x4523AA) 之后紧跟 je 0x4523B7，
        //   测的是洞前 cmp eax,9(0x452399) 的 flags。洞内 cmp 会破坏它。
        pushfd
        push    eax                       // 保护原 eax（cave 出口要恢复）
        cmp     eax, 162                  // kStockCount
        jl      keepB
        push    eax                       // 保存动作码（call 会破坏 eax）
        push    3                         // nWhich = 3 (数组3)
        push    esi                       // pInfo
        call    dword ptr [g_pfnActionInfoGetExt]
        add     esp, 8
        pop     edx                       // edx = 动作码
        lea     ecx, [eax+edx*4-648]      // Ext3 + (code-162)*4
        pop     eax
        popfd
        jmp     dword ptr [g_pBackB]
    keepB:
        lea     ecx, [esi+eax*4+520h]
        pop     eax
        popfd
        jmp     dword ptr [g_pBackB]
    }
}

// C: lea eax,[eax+ebx*4+520h]
__declspec(naked) void ActionInfoCaveC() {
    __asm {
        push    ebx
        cmp     ebx, 162                  // kStockCount
        jl      keepC
        push    3                         // nWhich = 3 (数组3)
        push    eax                       // pInfo (= ACTIONINFO 基址)
        call    dword ptr [g_pfnActionInfoGetExt]
        add     esp, 8
        lea     eax, [eax+ebx*4-648]      // Ext3 + (code-162)*4
        pop     ebx
        jmp     dword ptr [g_pBackC]
    keepC:
        lea     eax, [eax+ebx*4+520h]
        pop     ebx
        jmp     dword ptr [g_pBackC]
    }
}

// D: lea ecx,[eax+ebx*4+10h] / lea eax,[eax+ebx*4+298h]
__declspec(naked) void ActionInfoCaveD() {
    __asm {
        // ** 崩溃教训(2026-09-18)：slot1 必须在【最后一次 cdecl call 之后】才算。
        //   旧代码先 lea ecx(slot1) 再调第二次 GetExt ---- cdecl 不保 ecx，
        //   返回时 ecx=垃圾(实跑观测=2，函数内 nWhich==2 三目的残留)：
        //   垃圾不可读→PAL 0x4545C6 立即 AV；垃圾可读→loader 把帧 merge 进
        //   随机内存→堆损坏→渲染层延迟崩(偶发闪退的全部来源)。
        //   修法：arr1 基址压栈保存，call 完 pop edx(scratch，原生 cdq 立即重写)
        //   再算 ecx。
        push    ebx
        cmp     ebx, 162                  // kStockCount
        jl      keepD
        push    eax                       // 保存 pInfo            [esp]=pInfo
        push    1                         // nWhich = 1
        push    eax                       // pInfo
        call    dword ptr [g_pfnActionInfoGetExt]   // eax = arr1
        add     esp, 8                    //                       [esp]=pInfo
        push    eax                       // 保存 arr1 基址        [esp]=arr1,[esp+4]=pInfo
        push    2                         // nWhich = 2            [esp]=2,[esp+4]=arr1,[esp+8]=pInfo
        mov     eax, [esp+8]              // eax = pInfo
        push    eax
        call    dword ptr [g_pfnActionInfoGetExt]   // eax = arr2
        add     esp, 8                    //                       [esp]=arr1,[esp+4]=pInfo
        pop     edx                       // edx = arr1（edx 是 scratch，back 后原生 cdq 立即重写）
        lea     ecx, [edx+ebx*4-648]      // * ecx = slot1 ---- 最后一次 call 之后才算
        lea     eax, [eax+ebx*4-648]      // eax = slot2
        add     esp, 4                    // 丢弃保存的 pInfo
        pop     ebx
        jmp     dword ptr [g_pBackD]
    keepD:
        lea     ecx, [eax+ebx*4+10h]
        lea     eax, [eax+ebx*4+298h]
        pop     ebx
        jmp     dword ptr [g_pBackD]
    }
}

// ==================== state1184 双模式门禁 cave ====================
// 背景：v83 动作系统双模式 ---- state1184([avatar+0x4A0])==0 走"扩展模式"
// (PAL 0x454549 路径: slot1/2 + 0x407757 -> load_character_action -> LIA，
//  162 门禁已由 ReleaseGate_PrepareActionLayer 放行到 180)；
// state1184!=0 走"基础模式"(PAL slot3 路径 + sub_40B9E7)，只放行 code<46。
// 本机攻击时原生动作码是 4/9/11(基础码) -> 处于基础模式 -> 注入的 163 在
// PAL 0x453B25 / Update 0x4522EE 被 46 门禁拦截，帧永不加载。
// 三 cave 对 code∈[162,180) 强制按扩展模式走；原生码语义逐字节复刻。

static void* g_pBackU_gate = nullptr;   // 0x4522F4 (Update 180 门禁)
static void* g_pBackU_adv  = nullptr;   // 0x452301 (Update 帧推进入口)
static void* g_pBackU_ret  = nullptr;   // 0x453687 (Update return)
static void* g_pBackP_180  = nullptr;   // 0x453B2B (PAL 180 门禁)
static void* g_pBackP_cont = nullptr;   // 0x453B37 (PAL 继续)
static void* g_pBackP_ret  = nullptr;   // 0x456697 (PAL return)
static void* g_pBackQ_load = nullptr;   // 0x454549 (PAL 加载路径)
static void* g_pBackQ_slot3 = nullptr;  // 0x453B62 (PAL slot3 路径)

// U: je 0x4522F4 / cmp [ebp-14h],0x2E / jl 0x452301 / cmp eax,edi / jne 0x453687
//    入口: ebx=avatar, [ebp-14h]=code, eax=state1184, edi=0
__declspec(naked) void ActionGateUpdate_cave() {
    __asm {
        cmp     dword ptr [ebp-14h], 162
        jb      u_native
        // * 上限改为运行时变量 g_nActionLimit（= 162 + 注册数），不再写死 180。
        //   x86 无 mem,mem 比较：借 edx/edi 中转；pop 不影响标志位，
        //   所以 cmp 的 CF/ZF 能安全活到 jae。
        push    edx
        push    edi
        mov     edx, dword ptr [g_nActionLimit]
        cmp     dword ptr [ebp-14h], edx
        pop     edi
        pop     edx
        jae     u_native
        jmp     dword ptr [g_pBackU_gate]      // 扩展码 -> 上限内放行
    u_native:
        cmp     dword ptr [ebx+4A0h], 0        // state1184（重读，不依赖 eax）
        je      u_gate
        cmp     dword ptr [ebp-14h], 0x2E
        jl      u_adv
        jmp     dword ptr [g_pBackU_ret]       // state1184!=0 && code>=46 -> return
    u_gate:
        jmp     dword ptr [g_pBackU_gate]
    u_adv:
        jmp     dword ptr [g_pBackU_adv]
    }
}

// P: je 0x453B2B / cmp ebx,0x2E / jl 0x453B37 / cmp eax,esi / jne 0x456697
//    入口: ebx=code, edi=avatar, eax=state1184, esi=0
__declspec(naked) void ActionGatePAL_cave() {
    __asm {
        cmp     ebx, 162
        jb      p_native
        cmp     ebx, dword ptr [g_nActionLimit]   // * 运行时上限（原写死 180）
        jae     p_native
        jmp     dword ptr [g_pBackP_cont]      // 扩展码 -> 继续过门禁
    p_native:
        cmp     dword ptr [edi+4A0h], 0
        je      p_180
        cmp     ebx, 0x2E
        jl      p_cont
        jmp     dword ptr [g_pBackP_ret]       // state1184!=0 && code>=46 -> return
    p_180:
        jmp     dword ptr [g_pBackP_180]
    p_cont:
        jmp     dword ptr [g_pBackP_cont]
    }
}

// Q: je 0x454549（state1184==0 时跳加载路径）
//    入口: ebx=code, edi=avatar
__declspec(naked) void ActionPathPAL_cave() {
    __asm {
        cmp     ebx, 162
        jb      q_native
        cmp     ebx, dword ptr [g_nActionLimit]   // * 运行时上限（原写死 180）
        jae     q_native
        jmp     dword ptr [g_pBackQ_load]      // 扩展码 -> 强制加载路径
    q_native:
        cmp     dword ptr [edi+4A0h], 0
        je      q_load
        jmp     dword ptr [g_pBackQ_slot3]     // state1184!=0 -> slot3 路径(原生)
    q_load:
        jmp     dword ptr [g_pBackQ_load]
    }
}

struct GateCaveSpec {
    const char* pPattern;
    void*       pCave;
    size_t      uSize;
    const char* sName;
};

static bool InstallActionGateCaves() {
    const GateCaveSpec specs[] = {
        { "74 0E 83 7D EC 2E 7C 15 3B C7 0F 85 93 13 00 00",
          &ActionGateUpdate_cave, 16, "U(Update dual-gate)" },
        { "74 0D 83 FB 2E 7C 14 3B C6 0F 85 6C 2B 00 00",
          &ActionGatePAL_cave,   15, "P(PAL dual-gate)" },
        { "0F 84 E7 09 00 00",
          &ActionPathPAL_cave,    6, "Q(PAL path-select)" },
    };
    // 回跳地址 = 命中地址 + 覆盖长度（各门禁的落点）
    struct BackSet { size_t uIdx; void** ppBack; size_t uOff; };
    const BackSet backs[] = {
        { 0, &g_pBackU_gate,  0x4522F4 - 0x4522E4 },
        { 0, &g_pBackU_adv,   0x452301 - 0x4522E4 },
        { 0, &g_pBackU_ret,   0x453687 - 0x4522E4 },
        { 1, &g_pBackP_180,   0x453B2B - 0x453B1C },
        { 1, &g_pBackP_cont,  0x453B37 - 0x453B1C },
        { 1, &g_pBackP_ret,   0x456697 - 0x453B1C },
        { 2, &g_pBackQ_load,  0x454549 - 0x453B5C },
        { 2, &g_pBackQ_slot3, 0x453B62 - 0x453B5C },
    };
    int nOk = 0;
    for (int i = 0; i < 3; ++i) {
        const GateCaveSpec& s = specs[i];
        auto* p = static_cast<unsigned char*>(GetAddressByPatternQuiet(nullptr, s.pPattern));
        if (!p) {
            LOG_WARN("[ActionTable] GATE cave %s pattern not found, skipped", s.sName);
            continue;
        }
        for (const auto& b : backs) {
            if (b.uIdx == static_cast<size_t>(i)) {
                *b.ppBack = p + b.uOff;
            }
        }
        CodeCave(reinterpret_cast<uintptr_t>(p), s.pCave, s.uSize);
        LOG_INFO("[ActionTable] GATE cave %s @0x%08X (cover %d bytes)",
                 s.sName, static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)),
                 static_cast<int>(s.uSize));
        ++nOk;
    }
    LOG_INFO("[ActionTable] GATE caves installed: %d/3", nOk);
    return nOk == 3;
}

struct CaveSpec {
    const char* pPattern;     // 特征码（含被覆盖指令的全部字节）
    void*       pCave;        // cave 函数
    size_t      uSize;        // 覆盖字节数（必须等于完整指令序列长度）
    size_t      uBackOffset;  // 跳回地址 = 命中地址 + uBackOffset
    void**      ppBack;       // 存放跳回地址的全局
    const char* sName;
};

bool InstallActionInfoCaves() {
    const CaveSpec specs[] = {
        { "8D 44 BE 10 89 45 DC 8D 84 BE 98 02 00 00", &ActionInfoCaveA, 14, 14, &g_pBackA, "A" },
        { "8D 8C 86 20 05 00 00 89 75 E4",             &ActionInfoCaveB, 7,  7,  &g_pBackB, "B" },
        { "8D 84 98 20 05 00 00 89 45 E0",             &ActionInfoCaveC, 7,  7,  &g_pBackC, "C" },
        { "8D 4C 98 10 8D 84 98 98 02 00 00",          &ActionInfoCaveD, 11, 11, &g_pBackD, "D" },
    };

    int nOk = 0;
    for (const auto& s : specs) {
        auto* p = static_cast<unsigned char*>(GetAddressByPatternQuiet(nullptr, s.pPattern));
        if (!p) {
            LOG_WARN("[ActionTable] ACTIONINFO cave %s pattern not found, skipped", s.sName);
            continue;
        }
        if (p[0] != 0x8D) {
            LOG_WARN("[ActionTable] ACTIONINFO cave %s head byte 0x%02X unexpected, skipped",
                     s.sName, p[0]);
            continue;
        }
        *s.ppBack = p + s.uBackOffset;
        CodeCave(reinterpret_cast<uintptr_t>(p), s.pCave, s.uSize);
        LOG_INFO("[ActionTable] ACTIONINFO cave %s @0x%08X (cover %d bytes, back=0x%08X)",
                 s.sName, static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)),
                 static_cast<int>(s.uSize),
                 static_cast<unsigned>(reinterpret_cast<uintptr_t>(*s.ppBack)));
        ++nOk;
    }
    LOG_INFO("[ActionTable] ACTIONINFO caves installed: %d/4", nOk);
    return nOk == 4;
}

// action 名 -> v83 原生动作码（在表的前 kStockCount 项里按名字精确比对）。
static int FindNativeActionCode(const wchar_t* pName) {
    if (!pName || !*pName) {
        return -1;
    }
    const ACTIONDATA* pTable = g_bRelocated ? g_newTable
        : reinterpret_cast<const ACTIONDATA*>(kOldTableBase);
    for (int c = 0; c < kStockCount; ++c) {
        const wchar_t* p = PeekEntryName(&pTable[c]);
        if (p && wcscmp(p, pName) == 0) {
            return c;
        }
    }
    return -1;
}

// 节点真实帧数：按 "0","1","2"... 逐帧试探到取不到为止。
static int CountNodeFrames(const IWzPropertyPtr& pNode) {
    int n = 0;
    try {
        for (int i = 0; i < 512; ++i) {
            wchar_t sFrame[16];
            _snwprintf_s(sFrame, _countof(sFrame), _TRUNCATE, L"%d", i);
            IWzPropertyPtr pF = pNode->item[sFrame].GetUnknown();
            if (!pF) {
                break;
            }
            ++n;
        }
    } catch (...) {
    }
    return n;
}

// ==================== loader / MergeCharacterSprite 诊断+防御 ====================
// [2026-09-18 11:16 crash] 崩溃链: NotifyAvatarModified→CUser::PAL→PAL→loader(0x407757)
// →MergeCharacterSprite(0x4123D2)→Merge(0x401DE9)→0x40223F, eax=[帧+0x30]=0。
// Merge 末尾(0x40223C)无条件解引用 canvas----空 canvas 帧进 Merge 必崩。
// 崩溃时刻 LIA 日志被配额吞掉（60 条 spawn 用尽, [mid]=0 → 崩溃码<46），
// 需要 loader 入口日志拿到崩溃时刻动作码；MCS 预扫负责拦截空 canvas 帧。

// MergeCharacterSprite: thiscall(this, sticker, pTmp, slot1), ret 0xC
typedef void(__fastcall* fnMergeCS)(void* pThis, void* edx, void* pSticker,
                                    void* pTmp, void* pSlot1);
static fnMergeCS Real_MergeCharacterSprite = nullptr;

// 前向声明（定义在后面，MCS 日志要用）
static void* GetLocalAvatarPtr();

static int g_nMcsBlocked = 0;      // MCS 拦截计数（配额20）
static int g_nMcsCompact = 0;      // MCS 紧凑剔除计数（配额20）

static void __fastcall MergeCharacterSprite_hook(void* pThis, void* edx,
                                                 void* pSticker, void* pTmp,
                                                 void* pSlot1) {
    // ** [2026-09-24 用户口径] 这一层（预扫 / 空画布沿用 / 整单拦截）是【为双刀的
    //    95 引用节点动作】加的，不是通用修复：
    //      · 原生码(0..161) 的每帧都有画布，引擎原生的"缺节点沿用上一式贴图"就够；
    //      · 之前这套逻辑不分职业全局生效，于是原生普攻/初始武器也被改到
    //        （4 帧被剔成 2 帧 -> 看起来播两下、非常快）。
    //    所以非真双刀一律原样交回引擎函数体，一行都不插手 ----
    //    要改某个职业，就在【这个位置】加条件，不要改全局路径。
    if (!IsDualBladePath()) {
        // [2026-09-27] 探针已撤（原 [MCS] 合成输入日志，read-only）。   }
        Real_MergeCharacterSprite(pThis, edx, pSticker, pTmp, pSlot1);
        return;
    }
    // [2026-09-27 修] 只保护我们注册的扩展动作（code >= kStockCount = 162）。
    // 原生动作（0..161，含选人界面站姿/待机）的帧表本来是完好的：对它们做
    // 空帧复用前一帧、全空则整块跳过，会把正常部件改坏 ---- 实测表现为
    // 选人界面看不到副手刀（katara 帧数天生与身体不一致，空帧判定必然命中）。
    {
        int nCode = -1;
        __try {
            nCode = *reinterpret_cast<const int*>(static_cast<const char*>(pSticker) + 0xD0);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            nCode = -1;
        }
        if (nCode >= 0 && nCode < kStockCount) {
            Real_MergeCharacterSprite(pThis, edx, pSticker, pTmp, pSlot1);
            return;
        }
    }
    int nCount = 0;
    int nFirstBad = -1;
    int nBadTotal = 0;
    unsigned uBadDelta = 0;
    __try {
        const unsigned p = *reinterpret_cast<unsigned*>(pTmp);
        if (p) {
            nCount = *reinterpret_cast<int*>(p - 4);
            if (nCount > 0 && nCount < 512) {
                for (int i = 0; i < nCount; ++i) {
                    const unsigned char* f =
                        reinterpret_cast<const unsigned char*>(p) + 100 * i;
                    if (*reinterpret_cast<const unsigned*>(f + 0x30) == 0) {
                        ++nBadTotal;
                        if (nFirstBad < 0) {
                            nFirstBad = i;
                            uBadDelta = *reinterpret_cast<const unsigned*>(f + 0x20)
                                - *reinterpret_cast<const unsigned*>(f + 0x18);
                        }
                    }
                }
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_WARN("[ActionTable] MCS pre-scan faulted (pTmp=%p), passthrough", pTmp);
        Real_MergeCharacterSprite(pThis, edx, pSticker, pTmp, pSlot1);
        return;
    }
    if (nFirstBad >= 0) {
        // * 空 canvas 帧进 Merge(0x401DE9) 末尾 0x40223C 无条件解引用必崩。
        //   分两种情况：
        //   (a) 全坏 -> 只能整单拦截（该次动作不显示），配额 20 防日志洪泛；
        //   (b) 部分坏 -> 紧凑剔除坏帧后放行：动画能播（少几帧）、身体不消失、不崩。
        //       绝不用"有效帧覆盖坏帧"：多帧共享同一 canvas 而只 AddRef 一次，
        //       pTmp 后续 RemoveAll 会 Release 多次 -> 引用计数下溢。
        if (nBadTotal >= nCount) {
            if (g_nMcsBlocked < 20) {
                LOG_WARN("[ActionTable] MCS blocked: count=%d badTotal=%d firstBad=%d "
                         "delta=%08X slot1=%p (all frames empty-canvas)",
                         nCount, nBadTotal, nFirstBad, uBadDelta, pSlot1);
                ++g_nMcsBlocked;
            }
            return;
        }
        __try {
            unsigned char* pBase = reinterpret_cast<unsigned char*>(
                *reinterpret_cast<unsigned*>(pTmp));
            // ============================================================
            // ** [2026-09-24 修复"身体错乱"回归] 不再【剔帧】。
            //   剔帧要把后面的帧往前挪(memcpy)，帧列表一前移，12 个身体部件的
            //   帧号就和身体错位 ---- 头/手臂按另一帧的坐标画，看起来跑到脚的位置；
            //   动作也从 4 帧变 2 帧（"像播两下 / 非常快"）。
            //   这块补丁是随双刀一起加的、且不按动作码分流，所以原生普攻/初始武器
            //   也会中招（用户口径：改双刀动作之前没有这个问题）。
            //   改为：把空画布帧【沿用上一个有效帧的画布】，帧数保持不变、不挪帧。
            //   原生在"该帧没有节点"时就是这么画的（沿用上一式贴图）。
            //   引用计数：该帧释放时会 Release 一次，所以每替换一帧 AddRef 一次抵消。
            // ============================================================
            void* pFirstGood = nullptr;
            for (int q = 0; q < nCount; ++q) {
                void* pC = *reinterpret_cast<void**>(pBase + 100 * q + 0x30);
                if (pC) {
                    pFirstGood = pC;
                    break;
                }
            }
            int nFixed = 0;
            void* pPrevGood = pFirstGood;      // 帧 0 就是空时，用它补（部件提前出现，但不丢帧）
            for (int q = 0; q < nCount; ++q) {
                unsigned char* s = pBase + 100 * q;
                void** ppCanvas = reinterpret_cast<void**>(s + 0x30);
                if (*ppCanvas == nullptr) {
                    if (pPrevGood) {
                        *ppCanvas = pPrevGood;
                        reinterpret_cast<IUnknown*>(pPrevGood)->AddRef();
                        ++nFixed;
                    }
                } else {
                    pPrevGood = *ppCanvas;
                }
            }
            if (nFixed > 0 && g_nMcsCompact < 20) {
                ++g_nMcsCompact;
                int nAct = -1;
                void* pAv = GetLocalAvatarPtr();
                if (pAv) {
                    __try {
                        nAct = *reinterpret_cast<const int*>(
                                   static_cast<const char*>(pAv) + 0x4BC) / 10000;
                    } __except (EXCEPTION_EXECUTE_HANDLER) {
                        nAct = -2;
                    }
                }
                LOG_WARN("[ActionTable] MCS fill: count=%d badTotal=%d firstBad=%d "
                         "fixed=%d act=%d (kept frame count, reused previous canvas)",
                         nCount, nBadTotal, nFirstBad, nFixed, nAct);
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return;
        }
    }
    Real_MergeCharacterSprite(pThis, edx, pSticker, pTmp, pSlot1);
}

bool g_bEntryUsable[64] = {};

// 把"配置里的动作下标"解析成实际的动作码；不可用返回 -1。
//   - 扩表模式（g_nRegistered > 0）：返回 kStockCount + 下标（该表项必须可用）
int ResolveActionCode(int nIdx) {
    if (nIdx < 0) {
        return -1;
    }
    if (g_nRegistered > 0 && nIdx < g_nRegistered &&
        (nIdx >= 64 || g_bEntryUsable[nIdx])) {
        return kStockCount + nIdx;
    }
    return -1;
}

// ============================ 当前动作码探针 ============================
// CAvatar 的动作码不是外部传入的，而是由 0x451E4C 按"当前真实姿态"反推出来的
// （见 itemeff.cpp 注释）。这里 hook 它，打印它实际算出的值：
//   - 若普攻/技能时它算出 179/162 -> cave 理应触发，问题在渲染侧
//   - 若它算出的仍是 9/11 或其它原生码 -> 说明"路由返回值没被写成 CAvatar 的动作码"
typedef int(__thiscall* fnGetCurActionCode)(void* pThis, int a2);
static fnGetCurActionCode Real_GetCurActionCode =
    reinterpret_cast<fnGetCurActionCode>(0x00451E4C);

// ---- 待注入的自定义动作码（路由设置 -> 这里落到 CAvatar+0x4E8）----
// 动作码的存放格式（由 sub_451E4C 反汇编确认）：CAvatar+0x4E8 = (动作码 << 1) | 标志位
static void* g_pPendingAvatar = nullptr;
static int   g_nPendingCode = -1;
static DWORD g_dwPendingUntil = 0;
// * 诊断时间轴：armed 起点 / 标称播放时长 / 本次窗口已记录的帧数
//   用途：把"从 arm 起过了多少毫秒、播到第几帧"逐帧打出来，
//   直接看出末帧被停多久、有没有在窗口尾部回跳重播。
static DWORD g_dwArmStart = 0;
static int   g_nArmDur = 0;
static int   g_nArmFrameLog = 0;
// * 本次 armed 期间是否见到过"游戏自己认可的一次性动作"(ota != -1)。
//   只有见过才允许用 ota==-1 判定"动作已结束"，避免 arm 后第一帧的竞态误判。
static bool  g_bSawOtaActive = false;
// * 本次 armed 期间【一次性动作层是否真的播到过最后一帧】。
//   必须和 g_bSawOtaActive 一起构成发布判据：实测 +0x4EC 会在动作真正开始前
//   出现过一次瞬时 -1，只判 g_bSawOtaActive 会导致 t=+78ms 就误释放、把技能截断。
static bool  g_bArmReachedLast = false;

// ** 每个新动作的【真实播放时长】= Σ|delay|（逐帧绝对值和）。
//   为什么不能直接用表项的 tTotalDelay：那是"带符号 Σdelay"，WZ 里 delay 有正有负
//   （{action,frame,delay:-120} 这种），负值会把总和抵消掉。实测：
//       bloodyStorm  Σdelay=150  但 Σ|delay|=870   （11 帧，实际要播 870ms）
//       slashStorm1  Σdelay=120  但 Σ|delay|=600
//       swingD2      Σdelay=570  但 Σ|delay|=930
//   若 armed 窗口按 150+200ms 计，动作播到 1/6 就被切回原生码 → 表现即"动作不完整"。
//   故这里单独记一份真实时长，仅供 armed 窗口使用（不动 tTotalDelay，避免影响攻速）。
static int g_nActionDuration[kNewTableCount] = { 0 };

// CUserLocal 单例在 0x00BEBF98，其 CAvatar 位于 +0x88
static void* ReadLocalUserPtr() {
    __try {
        return *reinterpret_cast<void**>(0x00BEBF98);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

static void* GetLocalAvatarPtr() {
    void* pUser = ReadLocalUserPtr();
    if (!pUser) {
        return nullptr;
    }
    return reinterpret_cast<char*>(pUser) + 0x88;   // CUserLocal + 0x88 = CAvatar
}

void MarkPendingAction(int nActionCode) {
    void* pAvatar = GetLocalAvatarPtr();
    if (!pAvatar || nActionCode < 0) {
        return;
    }
    g_pPendingAvatar = pAvatar;
    g_nPendingCode = nActionCode;

    // ** 有效期 = 该动作的【真实播放时长】+ 200ms。
    //   必须用 g_nActionDuration（Σ|delay|），不能用 tTotalDelay（带符号 Σdelay）：
    //   WZ 的 delay 有正有负，负值会把 tTotalDelay 压得远小于实际时长
    //   （实测 bloodyStorm: tTotalDelay=150ms 而真实 870ms），
    //   窗口过短会导致动作播到一半就切回原生码 ---- 即"动作不完整"。
    int nDelay = 600;
    if (nActionCode > 0 && nActionCode < kNewTableCount) {
        const int dReal = g_nActionDuration[nActionCode];
        const int dTot  = g_newTable[nActionCode].tTotalDelay;
        if (dReal > 0) {
            nDelay = dReal;
        } else if (dTot > 0) {
            nDelay = dTot;
        }
    }
    g_dwPendingUntil = GetTickCount() + static_cast<DWORD>(nDelay) + 200;
    // * 探针用：记录 armed 起点与标称时长，用于"从 arm 开始过了多少毫秒"的时间轴
    g_dwArmStart = GetTickCount();
    g_nArmDur = nDelay;
    g_nArmFrameLog = 0;
    g_bSawOtaActive = false;
    g_bArmReachedLast = false;
    LOG_INFO("[ActionTable] armed action code %d on local avatar %p (%d ms window=%d)",
             nActionCode, pAvatar, nDelay, nDelay + 200);
}

static void ArmTimelineProbe(void* pAvatar, int nCode);
static int  PeekOneTimeAction(void* pAvatar);   // read-only wrap of CAvatar::GetOneTimeAction

static int __fastcall GetCurActionCode_hook(void* pThis, void* /*edx*/, int a2) {
    // * 关键修复点：这是"读动作码"的唯一入口，把自定义码写进 CAvatar+0x4E8，
    //   游戏随后就会用它去表里取帧（表项 162..179 已由 Init 建好帧数据）。
    // ** [2026-09-24 收口] 它也是唯一会直接写 CAvatar 字段的入口，按"先判定再插手"
    //    的口径：非真双刀一律原样返回 ---- 不写 +0x4E8、不打 GCC-LOCAL 追踪日志。
    if (!IsDualBladePath()) {
        return Real_GetCurActionCode(pThis, a2);
    }
    int ret = Real_GetCurActionCode(pThis, a2);

    // ** 链路追踪【只针对本地 avatar】。
    //   上一版限了 40 条，结果在技能触发前就被"同屏其他玩家"的调用把配额吃光了，
    //   导致得出错误结论（误以为本地不走这条链）。现在只记录本地 avatar / 已武装对象，
    //   配额全部留给我们关心的那次技能。
    {
        static int s_nTrace = 0;
        if (pThis == GetLocalAvatarPtr() || pThis == g_pPendingAvatar) {
            if (s_nTrace < 80) {
                ++s_nTrace;
                int nField = -1;
                __try {
                    nField = *reinterpret_cast<const int*>(static_cast<const char*>(pThis) + 0x4E8);
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                    nField = -2;
                }
                LOG_INFO("[ActionTable] GCC-LOCAL this=%p f4E8=%d(code=%d) ret=%d pend=%d",
                         pThis, nField, nField >> 1, ret, g_nPendingCode);
            }
        }
    }

    // * 关键：armed 期间，本机 avatar 的动作码由我们直接指定。
    //   指针判据已实测成立（pThis == localNow == armed），不会影响同屏其它玩家。
    if (g_nPendingCode > 0 && (pThis == GetLocalAvatarPtr() || pThis == g_pPendingAvatar)) {
        // ** [2026-09-26] 一次性动作层(ota)一结束就【立刻撤手】，不再等窗口到点。
        //   实测(血雨腥风 code=166,无目标)：ota 层(layer 1) 11 帧在 +813ms 播完，
        //   而窗口是 870+200ms -> 尾巴那 ~250ms 里站立层(layer 0)仍被喂 166，
        //   从第 0 帧重播并在 0/1 帧间每 31ms 抖一次 ---- 第 1 帧正是 rotate=180 的
        //   "倒立" -> 这就是"有个倒立 / 停顿一帧 / 像没播完"的真身。
        //   判据（g_bSawOtaActive / g_bArmReachedLast 原本只赋值不读，收口时被删了使用）：
        //     见过 ota 生效 + ota 层确实播到过末帧 + 已过 100ms（躲开开始前的瞬时 -1）
        //   时间窗口保留为兜底：动作若被打断（被打断/换图）不会一直卡在原码。
        if (PeekOneTimeAction(pThis) != -1) {
            g_bSawOtaActive = true;
        } else if (g_bSawOtaActive && g_bArmReachedLast &&
                   (GetTickCount() - g_dwArmStart) > 100) {
            LOG_INFO("[ArmTL] release at +%dms (ota ended & last frame reached, code=%d, window left=%dms)",
                     static_cast<int>(GetTickCount() - g_dwArmStart), g_nPendingCode,
                     static_cast<int>(static_cast<long>(g_dwPendingUntil - GetTickCount())));
            g_nPendingCode = -1;
            g_pPendingAvatar = nullptr;
            return ret;
        }
        if (static_cast<long>(GetTickCount() - g_dwPendingUntil) < 0) {
            // ** 2026-09-19：必须【真正写进 CAvatar+0x4E8】，不能只改返回值。
            //   存放格式（sub_451E4C 反汇编实证）：[0x4E8] = (动作码 << 1) | 方向位。
            //   只覆盖返回值时，凡是不经由本函数、而是直接读该字段的路径
            //   （MoveAction2RawAction 的输入、PAL/Update 的姿态解析等）
            //   看到的仍是原生码 ---- 自定义动作在这些地方被判为"无效(0)"，
            //   表现就是"放行了但关键的地方不认"。
            __try {
                int* pField = reinterpret_cast<int*>(static_cast<char*>(pThis) + 0x4E8);
                const int nOld = *pField;
                *pField = (g_nPendingCode << 1) | (nOld & 1);   // 保留方向位
            } __except (EXCEPTION_EXECUTE_HANDLER) {
            }
            // * [2026-09-26] read-only: one line per displayed frame change while armed
            ArmTimelineProbe(pThis, g_nPendingCode);
            ret = g_nPendingCode;
        } else {
            g_nPendingCode = -1;
            g_pPendingAvatar = nullptr;
        }
    }

    return ret;
}

// ============================================================
//  PATCH M：抬高 CAvatar::MoveAction2RawAction 的动作码上限
//
//  v83 原生（IDA 反编译 @0x451EC8）：普通状态只映射 v4(=nMA>>1) 的 1..10，
//  返回值最大 39；其余一律 `default: return 0`。
//    case 3→35  4→4  5→33  6→34  7→36  8→37  9→38  10→39
//  → 也就是说引擎能"产出的动作码"天花板是 39（这就是 39 上限）。
//
//  95 实测（IDA 反编译 @0x45FA30，829 字节）：同一张表覆盖 v4 的 1..20，
//  返回值可达 272（case 17→270、18→271、19→80、20→210），
//  与它 ACTIONINFO 数组的 273 容量完全对应。
//  ? 官方"抬高上限"就是靠扩展这张映射表。
//
//  这里对"原生返回 0"的情况接管：若 v4 落在扩展动作码区间
//  [kStockCount, kNewTableCount)，直接把它当 RawAction 返回，
//  使 162..272 在"姿态解析 → 动作码"这条链路上同样被认可（不再被归零）。
// ============================================================
typedef int(__fastcall* fnMoveAction2RawAction)(void* pThis, void* edx, int nMA, int* pnDir);
static fnMoveAction2RawAction Real_MoveAction2RawAction =
    reinterpret_cast<fnMoveAction2RawAction>(0x00451EC8);

static int __fastcall MoveAction2RawAction_hook(void* pThis, void* edx, int nMA, int* pnDir) {
    // * [2026-09-24] 非真双刀：原样交回引擎。
    //   （扩展码 162..272 只有双刀会用到；这里把"本来就等价"写成显式条件，
    //     这样入口只有一条口径，不用再靠"它反正不会触发"来推理。）
    if (!IsDualBladePath()) {
        // * [2026-09-25] 整条链的终点：CUser::SetMoveAction → PrepareActionLayer →
        //   这里把 moveAction 解析成【引擎真正要用的动作码】。之前查的 SetActionCode
        //   (0x4571AB) 实测一次都不进、CAvatar::SetMoveAction(0x4520F1) 只有选角预览像在用，
        //   所以只有这里才是权威值。
        const int r = Real_MoveAction2RawAction
            ? Real_MoveAction2RawAction(pThis, edx, nMA, pnDir) : 0;
        // * 只在【值变化】时打：登录/选角界面那些预览像每秒调用几百次
        //   (nMA=4->code=2 / nMA=2->code=0)，固定条数上限会被它们瞬间耗光，
        //   真正攻击时的记录反而打不出来（实测 02:40:18 就把 60 条用完了）。
        // [2026-09-27] 探针已撤（原 [M2R] 值变化日志）。
        return r;
    }
    if (Real_MoveAction2RawAction) {
        const int ret = Real_MoveAction2RawAction(pThis, edx, nMA, pnDir);
        if (ret != 0) {
            return ret;                       // 原生已覆盖 → 原样返回，行为不变
        }
    }
    const int v4 = nMA >> 1;                  // v4 即动作码（[0x4E8] = 码<<1 | 方向位）
    if (v4 >= kStockCount && v4 < kNewTableCount) {
        if (pnDir) {
            *pnDir = nMA & 1;
        }
        static int s_nHit = 0;
        if (s_nHit < 8) {
            ++s_nHit;
            LOG_INFO("[ActionTable] MoveAction2RawAction extended: nMA=%d -> code=%d", nMA, v4);
        }
        return v4;
    }
    return 0;
}

// ============================================================
//  PATCH W：动作码白名单放行（"关键的地方"就在这里）
//
//  IDA 实证（v83）：
//    CUser::SetAttackAction @0x92EDB2 一进来就校验动作码：
//        if ( is_correct_normal_attack(state, weaponType, nAction, pSkill, x) == 0
//          && is_correct_magic_attack(...) == 0 )
//        {
//            if ( pSkill != 0 ) {                       // 技能分支
//                ...
//                if ( nAction < 122 || nAction > 124 )  // * 超过 124 一律拒绝
//                    return 0;                          //    → 动作根本不设置
//            }
//        }
//    is_correct_normal_attack @0x7665B1 → is_correct_melee_attack @0x766379：
//        查表 0xBDAFD8（按状态索引，每项 count + 最多 5 个动作码）线性匹配 nAction。
//        实测该表【允许的最大动作码是 27】：idx0=[5,6,7,16,17] idx1=[8,18]
//        idx2=[10,13,14,19,20] idx4=[9,11] idx6=[9,19] idx8=[9,10,11,16,17] ...
//    ? 我们注入的 162..179 既不在白名单里，又 >124，于是技能分支直接 return 0，
//      动作从未被设置 ---- 表现就是"角色完全没动作"，且与之前的改动无关。
//
//  修法：只对"本系统的扩展动作码"返回 1（放行），其余完全走原生判定。
// ============================================================
typedef int(__cdecl* fnIsCorrectNormalAttack)(int a1, int a2, int a3, void* a4, int a5);
static fnIsCorrectNormalAttack Real_IsCorrectNormalAttack =
    reinterpret_cast<fnIsCorrectNormalAttack>(0x007665B1);

static int __cdecl IsCorrectNormalAttack_hook(int a1, int a2, int nAction, void* a4, int a5) {
    // * [2026-09-24] 非真双刀：完全走原生判定。
    //   并把 `0x76638B is_correct_melee_attack` 被抬高的类型上限（9 -> 20）一并还原。
    //   ** 注意参数：原生那条 1..9 检查的是【第 1 参】(a1)，依据是反汇编
    //      `55 8B EC 56 57 8B 7D 08 83 FF 01 7C 71 83 FF 09 7F 6C`
    //      其中 `8B 7D 08` = mov edi,[ebp+8] = arg1，随后 cmp edi,1/jl、cmp edi,9/jg。
    //      a2 是【武器类型】，取值 30..49（剑30/斧31/钝器32/短刀33/katara34...），
    //      拿它去做 1..9 判断会把几乎所有普攻判非法（曾经真的写成 a2，导致普攻无动作）。
    if (!IsDualBladePath()) {
        int r = 0;
        if (a1 >= 1 && a1 <= 9) {
            r = Real_IsCorrectNormalAttack(a1, a2, nAction, a4, a5);
        }
        // * [2026-09-25] 这个闸门就是"抽到的攻击码到底有没有被采纳"的开关：
        //   返回 0 = 引擎拒绝这个动作码 = 【角色根本不会被设成该动作】。
        //   实测 MoveAction2RawAction 的返回值只有 0/2/4（移动动作），
        //   从来没出现过 [Pick] 抽到的 5/6/7/16/17 ? 攻击码很可能就是在这里被否掉的。
        static int s_lastAct2 = -99999, s_lastR = -99999, s_nCorr = 0;
        if ((nAction != s_lastAct2 || r != s_lastR) && s_nCorr < 300) {
            s_lastAct2 = nAction;
            s_lastR = r;
            ++s_nCorr;
            LOG_INFO("[IsCorrect] a1=%d a2=%d nAction=%d -> %d %s",
                     a1, a2, nAction, r,
                     (a1 < 1 || a1 > 9) ? "(类型越界,直接拒)" : (r ? "" : "*拒绝"));
        }
        return r;
    }
    if (nAction >= kStockCount && nAction < kNewTableCount) {
        static int s_nPass = 0;
        if (s_nPass < 12) {
            ++s_nPass;
            LOG_INFO("[ActionTable] normal-attack whitelist: allow extended code %d", nAction);
        }
        return 1;                       // * 扩展动作码：放行
    }
    return Real_IsCorrectNormalAttack(a1, a2, nAction, a4, a5);
}

// * [2026-09-25] CAvatar::SetActionCode @0x004571AB（cashshopwnd.cpp:208 实证：
//   __thiscall、1 个 int 参数、ret 4；把 arg 写进 CAvatar+0x4EC 并重建动作层）。
//   选它做探针的理由：【它的 this 就是 avatar 本身】，所以不需要知道
//   "avatar 在 CUserLocal 里的偏移" ---- pUser+0x88 在这个客户端读出来是垃圾
//   （实测 GetCurrentAction 返回 0x79202C68 这种堆指针），按偏移读字段这条路不可用。
//   每一次"给角色设动作"都必然经过这里 ? 这是"到底被设成哪个动作码"的唯一权威来源。
typedef void(__thiscall* fnSetActionCode)(void*, int);
static fnSetActionCode Real_SetActionCode =
    reinterpret_cast<fnSetActionCode>(0x004571AB);

static void __cdecl SetActionCode_log(void* pThis, int nCode) {
    static int s_nSetAct = 0;
    if (s_nSetAct < 80) {
        ++s_nSetAct;
        LOG_INFO("[SetAct] avatar=0x%08X code=%d",
                 static_cast<unsigned>(reinterpret_cast<uintptr_t>(pThis)), nCode);
    }
}

// * [2026-09-25] CAvatar::PrepareActionLayer @0x00453AD1
//   ?PrepareActionLayer@CAvatar@@MAEXJJH@Z ? void __thiscall(int, int, int)，callee 清栈(ret 0xC)。
//   攻击动作是【叠加在基础移动动作之上的一层】：MoveAction2RawAction 只解析基础移动动作
//   (实测只返回 0/2/4 = 站立/走/跳)，攻击码走的是这里 ---- 所以这才是权威层。
typedef void(__thiscall* fnPrepareActionLayer)(void*, int, int, int);
static fnPrepareActionLayer Real_PrepareActionLayer =
    reinterpret_cast<fnPrepareActionLayer>(0x00453AD1);

static void __cdecl PrepareActionLayer_log(void* pThis, int a1, int a2, int a3) {
    static int s_lastA1 = -99999, s_nPal = 0;
    if (a1 != s_lastA1 && s_nPal < 400) {
        s_lastA1 = a1;
        ++s_nPal;
        LOG_INFO("[PAL] avatar=0x%08X a1=%d a2=%d a3=%d",
                 static_cast<unsigned>(reinterpret_cast<uintptr_t>(pThis)), a1, a2, a3);
    }
}

static void __declspec(naked) PrepareActionLayer_hook() {
    __asm {
        pushad
        mov  eax, dword ptr [esp + 44]      // pushad 32 字节 ? +36=a1 +40=a2 +44=a3
        push eax
        mov  eax, dword ptr [esp + 44]      // 上面 push 后 +4 ? 取到 a2
        push eax
        mov  eax, dword ptr [esp + 44]      // 再 +4 ? 取到 a1
        push eax
        push ecx
        call PrepareActionLayer_log
        add  esp, 16
        popad
        jmp  dword ptr [Real_PrepareActionLayer]
    }
}

// * [2026-09-25] CAvatar::PrepareFaceLayer @0x00453696 -- 专门摆放【脸/头部图层】的函数。
//   IDA: 4536ad `cmp [edi+4E0h], ebx` / `jnz 跳过整段` ? 闸门 = CAvatar+0x4E0：
//     非 0 → 这一帧【完全不重新摆放脸/头】，脸停在上一次的位置（看起来就是"头掉到地上"），
//     而身体照常播挥击 ---- 与症状完全对应。
//   这里只读记录进门那一刻的：闸门值 / m_nMoveAction(+0x4E8) / 脸-发 id(+0x25)。
typedef void(__thiscall* fnPrepareFaceLayer)(void*, int);
static fnPrepareFaceLayer Real_PrepareFaceLayer =
    reinterpret_cast<fnPrepareFaceLayer>(0x00453696);

static void __cdecl PrepareFaceLayer_log(void* pThis, int a1) {
    int f4E0 = 0, f4E8 = 0, f25 = 0;
    __try {
        f4E0 = *reinterpret_cast<const int*>(static_cast<const char*>(pThis) + 0x4E0);
        f4E8 = *reinterpret_cast<const int*>(static_cast<const char*>(pThis) + 0x4E8);
        f25  = *reinterpret_cast<const int*>(static_cast<const char*>(pThis) + 0x25);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return;
    }
    static int s_lastGate = -99999, s_nPfl = 0;
    if (f4E0 != s_lastGate && s_nPfl < 60) {
        s_lastGate = f4E0;
        ++s_nPfl;
        LOG_INFO("[PFL] av=0x%08X gate4E0=%d %s move4E8=%d faceId=%d arg=%d",
                 static_cast<unsigned>(reinterpret_cast<uintptr_t>(pThis)),
                 f4E0, f4E0 ? "<== 脸/头图层不重建!" : "", f4E8, f25, a1);
    }
}

static void __declspec(naked) PrepareFaceLayer_hook() {
    __asm {
        pushad
        mov  eax, dword ptr [esp + 36]      // pushad 32 字节 ? +36 = 第 1 个参数
        push eax
        push ecx                            // this
        call PrepareFaceLayer_log
        add  esp, 8
        popad
        jmp  dword ptr [Real_PrepareFaceLayer]
    }
}

// * [2026-09-25] CUserLocal::SetMoveAction @0x0094A10A：入口 `push esi / mov esi, ecx`
//   ? ecx 就是【引擎自己手里的 CUserLocal】，不需要我们猜任何指针。
//   目的：读 TryDoingNormalAttack @0x95736C 判定趴地刺的那个字段 [this+0x570]：
//       cmp (570 & ~1), 0Ah  →  成立就把动作码强制成 32 = proneStab（趴地刺）
//       ---- 症状"头在地上、身子前挥"正是趴地刺的样子。
//   之前我用自己算的 pUser 去读(得到 4/6/8)，而同一个指针读出来的 avatar 是垃圾值，
//   说明那个指针本身不可靠 ? 那次"没走趴地刺"的结论不作数。
typedef void(__thiscall* fnUserLocalSetMoveAction)(void*, int, int);
static fnUserLocalSetMoveAction Real_UserLocalSetMoveAction =
    reinterpret_cast<fnUserLocalSetMoveAction>(0x0094A10A);

static void __cdecl LogUserLocalFields(void* /*p*/) {
    // [2026-09-27] 探针已撤（原 [ULSMA] 字段日志）。
}

static void __declspec(naked) UserLocalSetMoveAction_hook() {
    __asm {
        pushad
        mov  eax, ecx          // 引擎传入的 this (CUserLocal)
        push eax
        call LogUserLocalFields
        add  esp, 4
        popad
        jmp  dword ptr [Real_UserLocalSetMoveAction]
    }
}

// * [2026-09-25] CUser::PrepareActionLayer @0x0092EF56（?PrepareActionLayer@CUser@@UAEXJJH@Z
//   ? void __thiscall(int,int,int)，callee 清栈 ret 0xC）。
//   链条实测：CUser::SetMoveAction 只传【移动状态】(2/4/6/8)，攻击码不经过它；
//   CAvatar::PrepareActionLayer(0x453AD1) 的参数是 (图层,100,0)，也不是动作码。
//   所以攻击动作码只可能出现在这个 CUser 层的入口里 ---- 这是最后一段没挂的地方。
typedef void(__thiscall* fnUserPrepareActionLayer)(void*, int, int, int);
static fnUserPrepareActionLayer Real_UserPrepareActionLayer =
    reinterpret_cast<fnUserPrepareActionLayer>(0x0092EF56);

static void __cdecl UserPrepareActionLayer_log(void* /*pThis*/, int /*a1*/, int /*a2*/, int /*a3*/) {
    // [2026-09-27] 探针已撤（原 [UPAL] 日志）。
}

static void __declspec(naked) UserPrepareActionLayer_hook() {
    __asm {
        pushad
        mov  eax, dword ptr [esp + 44]      // pushad 32 字节 ? +36=a1 +40=a2 +44=a3
        push eax
        mov  eax, dword ptr [esp + 44]
        push eax
        mov  eax, dword ptr [esp + 44]
        push eax
        push ecx
        call UserPrepareActionLayer_log
        add  esp, 16
        popad
        jmp  dword ptr [Real_UserPrepareActionLayer]
    }
}

// CAvatar::SetMoveAction @0x004520F1: void __thiscall(void*, int, int) ---- ret 8
typedef void(__thiscall* fnSetMoveAction)(void*, int, int);
static fnSetMoveAction Real_SetMoveAction =
    reinterpret_cast<fnSetMoveAction>(0x004520F1);

static void __cdecl SetMoveAction_log(void* /*pThis*/, int /*a1*/, int /*a2*/) {
    // [2026-09-27] 探针已撤（原 [SetMove] 日志）。
}

static void __declspec(naked) SetMoveAction_hook() {
    __asm {
        pushad
        mov  eax, dword ptr [esp + 40]      // pushad 32 字节: [esp+36]=a1, [esp+40]=a2
        push eax
        mov  eax, dword ptr [esp + 40]      // push 之后 +4 ? 仍是 a1 的位置
        push eax
        push ecx
        call SetMoveAction_log
        add  esp, 12
        popad
        jmp  dword ptr [Real_SetMoveAction]
    }
}

// __thiscall 不能用于自由函数(C3865) ? 用 naked 跳板：
//   入口 ecx = this(CAvatar*)，[esp+4] = nCode，[esp] = 返回地址。
//   pushad/popad 保护全部寄存器（含要传给原函数的 ecx），记完日志直接 jmp 原函数，
//   栈保持原样（返回地址 + nCode 都在），等价于没被挂钩。
static void __declspec(naked) SetActionCode_hook() {
    __asm {
        pushad
        mov  eax, dword ptr [esp + 36]      // pushad 压了 32 字节: [esp+36] = nCode
        push eax
        push ecx                            // this
        call SetActionCode_log
        add  esp, 8
        popad
        jmp  dword ptr [Real_SetActionCode]
    }
}

void InstallActionCodeProbe() {
    if (!Real_GetCurActionCode) {
        return;
    }
    ATTACH_HOOK(Real_GetCurActionCode, GetCurActionCode_hook);
    LOG_INFO("[ActionTable] action-code hook @0x00451E4C", 0);

    {
        const bool bOk1 = !!ATTACH_HOOK(Real_SetActionCode, SetActionCode_hook);
        LOG_INFO("[ActionTable] SetActionCode probe @0x004571AB installed=%d real=%p",
                 bOk1 ? 1 : 0, Real_SetActionCode);
        const bool bOk2 = !!ATTACH_HOOK(Real_SetMoveAction, SetMoveAction_hook);
        LOG_INFO("[ActionTable] SetMoveAction probe @0x004520F1 installed=%d real=%p",
                 bOk2 ? 1 : 0, Real_SetMoveAction);
        const bool bOk3 = !!ATTACH_HOOK(Real_PrepareActionLayer, PrepareActionLayer_hook);
        LOG_INFO("[ActionTable] PrepareActionLayer probe @0x00453AD1 installed=%d real=%p",
                 bOk3 ? 1 : 0, Real_PrepareActionLayer);
        const bool bOk4 = !!ATTACH_HOOK(Real_UserPrepareActionLayer, UserPrepareActionLayer_hook);
        LOG_INFO("[ActionTable] CUser::PrepareActionLayer probe @0x0092EF56 installed=%d real=%p",
                 bOk4 ? 1 : 0, Real_UserPrepareActionLayer);
        const bool bOk5 = !!ATTACH_HOOK(Real_UserLocalSetMoveAction, UserLocalSetMoveAction_hook);
        LOG_INFO("[ActionTable] CUserLocal::SetMoveAction probe @0x0094A10A installed=%d real=%p",
                 bOk5 ? 1 : 0, Real_UserLocalSetMoveAction);
        const bool bOk6 = !!ATTACH_HOOK(Real_PrepareFaceLayer, PrepareFaceLayer_hook);
        LOG_INFO("[ActionTable] PrepareFaceLayer probe @0x00453696 installed=%d real=%p",
                 bOk6 ? 1 : 0, Real_PrepareFaceLayer);
    }
    // * 动作码白名单放行：否则 SetAttackAction 会对 162..179 直接 return 0
    if (Real_IsCorrectNormalAttack) {
        ATTACH_HOOK(Real_IsCorrectNormalAttack, IsCorrectNormalAttack_hook);
        LOG_INFO("[ActionTable] whitelist gate released @0x007665B1 (allow codes %d..%d)",
                 kStockCount, kNewTableCount - 1);
    }
    // * 抬高动作码上限：让 162..272 在 MoveAction2RawAction 里被认可
    if (Real_MoveAction2RawAction) {
        ATTACH_HOOK(Real_MoveAction2RawAction, MoveAction2RawAction_hook);
        LOG_INFO("[ActionTable] MoveAction2RawAction extended @0x00451EC8 (limit 39 -> %d)",
                 kNewTableCount - 1);
    }
    // MCS 防御：空 canvas 帧进 Merge(0x40223C) 无条件解引用必崩 -> 预扫拦截/紧凑剔除。
    {
        auto* pMcs = static_cast<unsigned char*>(GetAddressByPatternQuiet(nullptr,
            "B8 ?? ?? ?? ?? E8 ?? ?? ?? ?? 83 EC 0C 8B 45 08 8B 80 D0 00 00 00"));
        if (pMcs) {
            Real_MergeCharacterSprite = reinterpret_cast<fnMergeCS>(pMcs);
            ATTACH_HOOK(Real_MergeCharacterSprite, MergeCharacterSprite_hook);
            LOG_INFO("[ActionTable] MCS guard hooked @%p", pMcs);
        } else {
            LOG_WARN("[ActionTable] MCS guard: pattern not found", 0);
        }
    }
}

// ============================ 技能路由 ============================

// * 引用表渲染参数的【延迟补填】（实现见 BuildRefFrameTable 之后）：
//   BuildRefFrameTable 跑在 Init 阶段，那时被引用的基础动作(swingO1/stabO1/
//   swingOF/...) 还没被角色加载 ---- g_newTable[code].pPiece 为空，参数拷贝会
//   静默跳过，项内 +0x08..+0x1F(翻转/深度/偏移) 全 0 → "帧能加载但播出来是乱的"。
//   这里在游戏内每次近战路由时重试，全部补齐即止。
static bool RefFrameCopyParams();
static void TryRefreshRefFrameParams();

using tGetRandomMeleeAction = int(__cdecl*)(int, int, char**, int, unsigned int);
static int s_nMeleeAtkTrace = 0;   // [2026-09-23][AtkTrace] 普攻选码追踪计数

// [2026-09-23] 只给追踪日志用：把动作码翻译成名字（只认我们自己注册的码，不碰引擎查表）
static const wchar_t* MeleeActionNameForLog(int nCode) {
    if (nCode >= kStockCount && nCode < kStockCount + kNewActionCount) {
        return kNewActionNames[nCode - kStockCount];
    }
    return L"(stock)";
}
tGetRandomMeleeAction g_origGetRandomMeleeAction = nullptr;

// [2026-09-24] 引擎这条路径的"随机数"是 CRand32@CWvsContext+0x3534 的返回值，
//   实测在本客户端里退化成"整段只落在一两个余数上"：40 次普攻实测序列
//   181, 179x13, 181x26；上一次运行是 179x13, 180x27（缺 181）。
//   而选码公式就是 codes[a5 % count]（IDA 0x766099: mov eax,[ebp+arg_10] / div esi），
//   于是某几式会长时间完全不出现 ---- 看起来像"没进随机池"。
//   修法：把 a5 换成我们自己的均匀随机值再交给原生（只影响这一次选码）。
static unsigned int Kaentake_NextRand() {
    static unsigned int s_uState = 0;
    if (s_uState == 0) {
        s_uState = GetTickCount() | 1u;
    }
    s_uState ^= s_uState << 13;
    s_uState ^= s_uState >> 17;
    s_uState ^= s_uState << 5;
    return s_uState;
}

// [2026-09-24] 真双刀判定（定义在 dualblade.cpp）：
//   job ∈ 430..434 && 盾位 img 类别 = 134 && subJob == 1
extern "C" int IsRealDualBladeArmed(void);

// [Pick] 日志用缓存: [动作码][肤色序号] = 该码在该肤色身体文件里的帧数(-1 = 取不到)。
//   启动时一次算好(ActionTableExpand_AfterInit), 攻击时只读 ---- 避免在钩子里做 WZ 查找。
static short g_aCodeSkinFrames[kStockCount][9];
static short g_aCodeWeaponFrames[kStockCount];        // 本机主手武器 img 里该码有几帧
static int   g_nPickWeaponId = 0;                     // 本机主手武器 item id
static bool  g_bCodeSkinFrames = false;
static const int kPickSkinImgs[9] = { 2000, 2001, 2002, 2003, 2004, 2005, 2009, 2010, 2011 };
extern "C" int DualBlade_GetMainWeaponIdPublic(void);   // dualblade.cpp

extern "C" unsigned short GetLocalSubJobFlag(void);   // quest_subjob.cpp

// [2026-09-29] 命中后的"第二段动作"
//   实证（原版 v95 数据 + 客户端 exe 反查）：4311003 血雨腥风 命中时客户端会补一个翻滚动作，
//   能对上的只有一直没被使用的 body 动作 slashStorm2(165，7 帧，全是 swingOF/stabO1 旋转帧)；
//   4341005 地狱锁链 的 specialAction = chainPull(170)，同样是命中后才播。
//   这两个动作都是"条件触发"（原版在客户端代码里做，加壳了反不出来），所以由插件在
//   攻击包发出且 numAttacked>0 时补播：延迟 250ms 落到下一段，避免把当前动作切断。
static int   g_nDelayedExtraCode = 0;
static DWORD g_dwDelayedExtraAt  = 0;

void ActionTableExpand_TickDelayedExtra() {
    if (g_nDelayedExtraCode > 0
        && static_cast<int>(GetTickCount() - g_dwDelayedExtraAt) >= 0) {
        const int nCode = g_nDelayedExtraCode;
        g_nDelayedExtraCode = 0;
        if (nCode > 0 && nCode < kNewTableCount && g_bEntryUsable[nCode - kStockCount]) {
            LOG_INFO("[ActionTable] extra action after hit -> code %d (\"%ls\")",
                     nCode, PeekEntryName(&g_newTable[nCode]) ? PeekEntryName(&g_newTable[nCode]) : L"?");
            MarkPendingAction(nCode);
        }
    }
}

// [2026-09-29] 取"我自己"某个技能的等级。
//   为什么需要：v95 原版对 4311003 的第二段动作是按等级分档的
//     （TryDoingMeleeAttack 0x9244xx：level 1-10 用空名 ACTIONDATA = 不换动作；
//      11-20 才用 s_aCharacterActionData[192] = ACT_SLASH_STORM2 = 翻滚）。
//   插件不能用 damageskin.cpp 那个 GetSkillLevel hook（那是给套装 +x 用的），
//   也不能用 CUserLocal::GetSkillLevel（v83 没有这个函数），所以这里直连引擎：
//     0x00BE78DC  CSkillInfo 单例指针
//     0x00BE7918  CWvsContext 单例指针
//     0x7616F6    CSkillInfo::GetSkillLevel(this, const CharacterData*, skillId, SKILLENTRY const**)
//     0x425D0B    CWvsContext::GetCharacterData(ZRef<CharacterData>* pRet, this)  <- 返回值走隐藏指针
//     0x428639    ZRef<CharacterData>::~ZRef()
//   注意 GetCharacterData 每调一次会【加一次引用】，所以必须用它自己的析构函数还回去，
//   否则每次攻击泄漏一个引用计数。全程 SEH 包住，任何一步读坏了都退化成 0。
static int GetMySkillLevel(int nSkillId) {
    // [2026-10-06 修正] 原来走 CWvsContext::GetCharacterData(0x425D0B) 取 ZRef,
    //   该函数按值返回类对象, 隐藏返回指针 ABI 在本客户端每次调用都崩
    //   (VEH: addr=0x00425D1F mov [esi+4],eax, esi 野指针) -> 这里以前恒返回 0。
    //   改成直读 CWvsContext+0x20B8 的 CharacterData 指针(DualBlade_GetCurrentJob
    //   / cashshopwnd 用的是同一个偏移), 不调那个函数、不涉及引用计数。
    typedef int(__thiscall* fnGetSkillLevel)(void*, const void*, int, const void**);
    static fnGetSkillLevel pGetSkillLevel = reinterpret_cast<fnGetSkillLevel>(0x007616F6);

    int nLv = 0;
    __try {
        void* pCtx = *reinterpret_cast<void**>(0x00BE7918);
        void* pSkillInfo = *reinterpret_cast<void**>(0x00BE78DC);
        void* pCharData = 0;
        if (pCtx != 0) {
            pCharData = *reinterpret_cast<void**>(reinterpret_cast<char*>(pCtx) + 0x20B8);
        }
        if (pSkillInfo != 0) {
            if (pCharData != 0) {
                nLv = pGetSkillLevel(pSkillInfo, pCharData, nSkillId, nullptr);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        nLv = 0;
    }
    return nLv;
}

extern "C" void ActionTableExpand_OnAttackSent(unsigned char numAttacked, int skillId) {
    if (numAttacked == 0) {
        return;                       // 没命中 -> 第二段不播
    }
    int nExtra = 0;
    const wchar_t* pWhy = L"";
    if (g_nPendingCode == kStockCount + 2 || skillId == 4311003) {
        // ★ [2026-09-29] 等级门槛（按 v95 原版，见文件上方 GetMySkillLevel 注释）：
        //   等级 1-10 -> 不换动作（只有 Rush 位移，由 skillgate_rushmove.cpp 的表触发）
        //   等级 11-20 -> 换成 ACT_SLASH_STORM2 = slashStorm2(165)，这才是"翻滚"
        const int nStormLv = GetMySkillLevel(4311003);
        static int s_nStormLvLog = 0;
        if (s_nStormLvLog < 20) {
            ++s_nStormLvLog;
            LOG_INFO("[ActionTable] 4311003 hit -> skill level = %d (roll action needs >= 11)", nStormLv);
        }
        if (nStormLv >= 11) {
            nExtra = kStockCount + 3;     // slashStorm2 = 165（翻滚）
            pWhy = L"bloodyStorm hit (lv>=11) -> slashStorm2";
        } else {
            return;                       // 低等级：原版也不换动作，只保留位移
        }
    } else if (g_nPendingCode == kStockCount + 9 || skillId == 4341005) {
        nExtra = kStockCount + 8;     // chainPull = 170（拉链）
        pWhy = L"chainAttack hit -> chainPull";
    }
    if (nExtra <= 0) {
        return;
    }
    g_nDelayedExtraCode = nExtra;
    g_dwDelayedExtraAt = GetTickCount() + 250;
    static int s_nLog = 0;
    if (s_nLog < 20) {
        ++s_nLog;
        LOG_INFO("[ActionTable] hit=%d skill=%d -> schedule %ls (code %d, +250ms)",
                 numAttacked, skillId, pWhy, nExtra);
    }
}


int __cdecl GetRandomMeleeAction_hook(int a1, int a2, char** a3, int a4, unsigned int a5) {
    // * 总开关关闭时完全走原生：不注入自定义动作码、不 arm pending，
    //   于是 162-179 的加载链根本不会被触发（MCS guard 也不会拦）。
    if (!kEnableCustomActions) {
        return g_origGetRandomMeleeAction(a1, a2, a3, a4, a5);
    }
    // ** [2026-09-24 用户口径：把这三条锁死] 普攻相关的重映射只服务"真双刀"：
    //      job ∈ 430..434  &&  盾位 img 类别 = 134(katara)  &&  subJob == 1
    //    非真双刀（新手、其它职业、以及没装 katara 的 43x）在这里直接原样交回引擎：
    //      · 不改 a5（不重掷随机值）
    //      · 不做技能 -> 自定义动作码 的路由
    //    这样它们的普攻 100% 是引擎原生行为，插件一行都不插手。
    if (!IsRealDualBladeArmed()) {
        // * [2026-09-25] 每次攻击一行(上限 30 行): 引擎选的码 + 名字 + 该码在【各肤色身体文件】
        //   里各有多少帧。目的: 让"某个肤色的动作不对"在日志里一眼可见(帧数不同/取不到)。
        //   附角色身份(job/subJob/武器/盾), 便于分辨是哪个号。
        {
            const int nRet = g_origGetRandomMeleeAction(a1, a2, a3, a4, a5);
            static int s_nPickLog = 0;
            if (s_nPickLog < 30 && nRet >= 0 && nRet < kNewTableCount) {
                ++s_nPickLog;
                const wchar_t* pNm = PeekEntryName(&g_newTable[nRet]);
                int nSub = 0;
                __try {
                    nSub = static_cast<int>(GetLocalSubJobFlag());
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                    nSub = -1;
                }
                const bool bStock = (nRet >= 0 && nRet < kStockCount);
                LOG_INFO("[Pick] job=%d sub=%d type=%d code=%d name=%ls | weapon=%d weaponFrames=%d | "
                         "frames: 2000=%d 2001=%d 2002=%d "
                         "2003=%d 2004=%d 2005=%d 2009=%d 2010=%d 2011=%d",
                         DualBlade_GetCurrentJob(), nSub, a1, nRet, pNm ? pNm : L"?",
                         g_nPickWeaponId,
                         bStock ? (int)g_aCodeWeaponFrames[nRet] : -2,
                         bStock ? (int)g_aCodeSkinFrames[nRet][0] : -2,
                         bStock ? (int)g_aCodeSkinFrames[nRet][1] : -2,
                         bStock ? (int)g_aCodeSkinFrames[nRet][2] : -2,
                         bStock ? (int)g_aCodeSkinFrames[nRet][3] : -2,
                         bStock ? (int)g_aCodeSkinFrames[nRet][4] : -2,
                         bStock ? (int)g_aCodeSkinFrames[nRet][5] : -2,
                         bStock ? (int)g_aCodeSkinFrames[nRet][6] : -2,
                         bStock ? (int)g_aCodeSkinFrames[nRet][7] : -2,
                         bStock ? (int)g_aCodeSkinFrames[nRet][8] : -2);
            }
            return nRet;
        }
        static bool s_bLoggedOff = false;
        if (!s_bLoggedOff) {
            s_bLoggedOff = true;
        }
        // ** [2026-09-24 修复] 这里原来把 type>9 提前判死(-1)。
        //   后果：「双刀群创建的角色」（job=0/无 katara/subJob=1）的
        //   攻击动作类型就是 10 -> 被这行判死 -> 普攻拿不到任何动作
        //   -> 冲一下/错位/立正。而原表上限已被我们扩到 20，
        //   正确做法是把选码原样交回引擎：
        //     type 1..9  -> 原生码，与原版行为完全一致；
        //     type>20    -> 引擎自己的 cmp 判死（原生语义保留）。
        const int nRet = g_origGetRandomMeleeAction(a1, a2, a3, a4, a5);
        // [2026-09-24 诊断 10] 记录【引擎最终选中的动作码】。
        //   复现信息里 case3(木棒/si0/subJob0 正常) 与 case4(木棒/si0/subJob1 不正常)
        //   只差 subJob，而我们两边都是 off -> 唯一解释是"选到的码不同"。
        //   只读、只在码变化时打、上限 24 条；名字用 MeleeActionNameForLog（字面量，安全）。
        static int s_nLastType = -999;
        static int s_nLastRet = -999;
        static int s_nRetLog = 0;
        if ((nRet != s_nLastRet || a1 != s_nLastType) && s_nRetLog < 200) {
            s_nLastType = a1;
            s_nLastRet = nRet;
            ++s_nRetLog;
        }
        return nRet;
    }
    // [2026-09-19 停用] 曾在此尝试"补填引用表渲染参数"。经 IDA 核实播放时长
    //   来自 CAvatar 内部的 delay 数组（v9[1] += *(v9[3] + 4*帧号)），与这些参数无关；
    //   帧延迟/时长一律不做任何修改。保留函数但不调用。
    // TryRefreshRefFrameParams();
    // [2026-09-29] 命中后补播的第二段动作到点了没有（血雨腥风翻滚 / 地狱锁链拉链）
    ActionTableExpand_TickDelayedExtra();

    if (a3) {
        const int nSkillId = *reinterpret_cast<int*>(a3);
        for (int i = 0; i < kSkillMapCount; ++i) {
            if (kSkillMap[i].skillId == nSkillId) {
                const int nAction = ResolveActionCode(kSkillMap[i].actionIndex);
                if (nAction >= 0) {
                    LOG_INFO("[ActionTable] skill %d -> action code %d", nSkillId, nAction);
                    MarkPendingAction(nAction);
                    return nAction;
                }
            }
        }
    }
    // ** 普攻（pSkill == NULL）不再由这里返回动作码 ---- 改由【武器攻击动作表】决定：
    //   CUserLocal+0x4F8(攻击动作类型) 由 dualblade 侧按武器置值（双刀+katara → 10），
    //   引擎自己查表得到动作集（type 10 的行由 kExtraWeaponAttacks 填好）。
    //   这样"主手/副手交替"就是行内多码的 rand%n 自然行为，不需要任何单点插入。
    const unsigned int uRand = Kaentake_NextRand();
    static int s_nRandReroll = 0;
    if (s_nRandReroll < 6) {
        ++s_nRandReroll;
    }
    const int nNative = g_origGetRandomMeleeAction(a1, a2, a3, a4, uRand);
    // [2026-09-23][AtkTrace] 登录后前 40 次近战出手记录 type/武器类型/选中动作码+名字。
    //   用途：定位"偶发挥砍动作播两遍、非常快"命中的到底是哪一式
    //   （type 10 的普攻行是 swingD1 / swingD2 / stabD1 三选一的 rand%n）。
    if (s_nMeleeAtkTrace < 40) {
        ++s_nMeleeAtkTrace;
    }
    return nNative;
}

bool InstallSkillRouting() {
    LOG_INFO("[ActionTable] custom action codes %s (kEnableCustomActions)",
             kEnableCustomActions ? "ENABLED" : "DISABLED (native attack codes)");
    bool bHasSkill = false;
    for (int i = 0; i < kSkillMapCount; ++i) {
        if (kSkillMap[i].skillId > 0) {
            bHasSkill = true;
            break;
        }
    }
    // * 普攻不再经过本 hook（改由"武器攻击动作表 + 攻击类型覆盖"处理），
    //   所以这里只看技能配置是否需要在。
    if (!bHasSkill) {
        LOG_INFO("[ActionTable] skill routing not configured, skipped", 0);
        return true;
    }

    static const char* kPattern =
        "55 8B EC 56 57 8B 7D 08 83 FF 01 7C 71 83 FF 09 7F 6C 8B 75 10 85 F6 74";
    auto* p = static_cast<unsigned char*>(GetAddressByPatternQuiet(nullptr, kPattern));
    if (!p) {
        LOG_WARN("[ActionTable] get_random_melee_attack_action pattern not found, routing disabled", 0);
        return false;
    }
    g_origGetRandomMeleeAction = reinterpret_cast<tGetRandomMeleeAction>(p);
    ATTACH_HOOK(g_origGetRandomMeleeAction, GetRandomMeleeAction_hook);
    g_bMeleePickHookInstalled = true;   // * 近战上限补丁的 fail-closed 前提
    LOG_INFO("[ActionTable] skill routing hooked @0x%08X",
             static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)));
    return true;
}

// ============================ 新表准备 ============================

// 原表 162 项整块拷进新表（只拷指针，不增引用；新表由游戏的 atexit 析构释放），
// 再逐个探测候选名：只注册"节点存在且带 0 帧"的，遇到不合格立即停止（保证连续）。
int BuildNewTable() {
    auto* pOld = reinterpret_cast<const ACTIONDATA*>(kOldTableBase);
    std::memcpy(g_newTable, pOld, kStockCount * kEntrySize);
    for (int i = kStockCount; i < kNewTableCount; ++i) {
        std::memset(&g_newTable[i], 0, sizeof(ACTIONDATA));
    }

    // ====================================================================
    // ** [2026-09-24 根因修复] 名字所有权：上面的 memcpy 只拷了 Ztl_bstr_t 的
    //    4 字节 Data 指针、**没有增引用**（旧注释原文"只拷指针，不增引用"）。
    //    于是新表与原表共用同一个 Data：引擎 CActionMan::Init 会就地重写这些条目的
    //    pName（operator= 里 Release 旧 Data），任一端把 Data 释放，另一端手里就是
    //    【悬空 Data】----Deref 出来的字符串指针是野值，交给 %ls / wcscpy 就是
    //    固定地址的野读（crash_veh: kaentake.dll+0x63876 target=0xF3B4A1B0，
    //    跨会话一致、每帧重复）。
    //    修法：逐项把名字拷成【自己的副本】：只读原串，不持有、也绝不 Release
    //    别人的 Data（那不属于我们）。此后新表 100% 自持，外界怎么动都不影响它。
    // ====================================================================
    {
        int nReOwned = 0;
        int nUnreadable = 0;
        int nFirstUnreadable = -1;
        for (int i = 0; i < kStockCount; ++i) {
            ACTIONDATA& e = g_newTable[i];
            void* pBorrowed = e.pName;
            if (!pBorrowed) {
                continue;                       // 本来就没有名字
            }
            const wchar_t* pStr = nullptr;
            __try {
                pStr = *reinterpret_cast<const wchar_t* const*>(pBorrowed);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                pStr = nullptr;
            }
            wchar_t sName[64];
            bool bOk = false;
            if (pStr) {
                __try {
                    for (int q = 0; q + 1 < static_cast<int>(_countof(sName)); ++q) {
                        sName[q] = pStr[q];
                        if (sName[q] == 0) {
                            bOk = (q > 0);
                            break;
                        }
                    }
                    sName[_countof(sName) - 1] = 0;
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                    bOk = false;
                }
            }
            if (!bOk) {
                ++nUnreadable;
                if (nFirstUnreadable < 0) {
                    nFirstUnreadable = i;
                }
                continue;                       // 读不到就保持原样（不碰别人的 Data）
            }
            // placement-new 覆盖那个"借来的指针"：不 Release 它（不是我们拥有的），
            // 只是让本表项改而指向我们自己的 Data。
            new (&e.pName) Ztl_bstr_t(sName);
            ++nReOwned;
        }
        LOG_INFO("[ActionTable] name-own: stock=%d re-owned=%d unreadable=%d firstUnreadable=%d",
                 kStockCount, nReOwned, nUnreadable, nFirstUnreadable);
    }

    int nRegistered = 0;
    for (int k = 0; k < kNewActionCount; ++k) {
        const int idx = kStockCount + k;
        if (idx >= kNewTableCount) {
            LOG_WARN("[ActionTable] table capacity reached at name #%d", k);
            break;
        }
        if (!ActionNodeUsable(kNewActionNames[k])) {
            LOG_WARN("[ActionTable] \"%ls\" missing or has no frame 0 in 00002000.img; "
                     "registration stops here", kNewActionNames[k]);
            break;
        }
        ACTIONDATA& e = g_newTable[idx];
        new (&e.pName) Ztl_bstr_t(kNewActionNames[k]);   // 表项 +0 即 Ztl_bstr_t 的 4 字节 m_Data
        ++nRegistered;
        LOG_INFO("[ActionTable] registered entry %d = \"%ls\"", idx, kNewActionNames[k]);
    }
    return nRegistered;
}

// 拷贝正确性自检：新表前 162 项必须与原表逐字节一致
bool VerifyCopiedStock() {
    const auto* pOld = reinterpret_cast<const ACTIONDATA*>(kOldTableBase);
    for (int i = 0; i < kStockCount; ++i) {
        // * [2026-09-24] 名字不能按指针比：自本补丁起新表持有自己的副本，指针必然不同。
        //   按字符串比；其余字段（+4 之后）仍要求逐字节一致。
        const wchar_t* pA = pOld[i].pName
            ? *reinterpret_cast<const wchar_t* const*>(pOld[i].pName) : nullptr;
        const wchar_t* pB = g_newTable[i].pName
            ? *reinterpret_cast<const wchar_t* const*>(g_newTable[i].pName) : nullptr;
        const bool bNameSame = (pA == nullptr && pB == nullptr)
            || (pA != nullptr && pB != nullptr && wcscmp(pA, pB) == 0);
        if (!bNameSame) {
            LOG_ERROR("[ActionTable] copy verify failed (name differs) at entry %d", i);
            return false;
        }
        if (std::memcmp(reinterpret_cast<const char*>(&pOld[i]) + 4,
                        reinterpret_cast<const char*>(&g_newTable[i]) + 4,
                        kEntrySize - 4) != 0) {
            LOG_ERROR("[ActionTable] copy verify failed (body differs) at entry %d", i);
            return false;
        }
    }
    return true;
}

// ==================== 原生引用帧表（v83 自带机制） ====================
// IDA 反编译 load_item_action @0x412929 坐实：v83 **原生支持**"一个动作由若干
// 子动作的若干帧合成"----条件只是表项 nPieced(+8) != 0 且 pPiece(+0x14) 指向一个
// ZArray（count 在 data-4），每 32 字节一项：item[0]=子动作码、item[1]=帧号：
//     if (nPieced != 0) {
//         arr = pPiece;
//         for (i = 0; i < count; ++i) {
//             item = arr + 32 * i;                       // sub_41A4A3
//             name = get_action_name_from_code(item[0]);
//             node = GetItem(name);
//             frm  = GetItem(node, itow(item[1]));
//             put_item(合成节点, itow(i), frm);            // sub_409E8F（虚表+24）
//         }
//     }
//   → LIA 随后用这个"合成动作节点"走**完全原生的加载路径**：真 canvas、正确几何、
//     头部层/装备层照常参与。而 v83 **不支持** 95 的 WZ 引用节点（{action,frame,
//     delay} 三个 int 子节点）----GetItem("action") 拿不到 canvas，
//     CActionFrame::Merge(帧, ISlot, VSlot, null) 必崩（crash addr=0x0040223F）。
// 所以：把 WZ 引用表翻译成表项的 nPieced + pPiece，客户端自己展开三连击，
// 彻底不再需要"在 LIA 里重入 LIA 手工拼帧"（重入会抛 SEH、结果抖动、撞空崩）。
// 取被引用帧在客户端的节点（角色皮肤 2001 优先，再 2000 模板）
static IWzPropertyPtr GetRefFrameNode(int nCode, int nFrame) {
    const wchar_t* pName = PeekEntryName(&g_newTable[nCode]);
    if (!pName) {
        return nullptr;
    }
    const int kRefImgs[2] = { 2001, 2000 };
    for (int ri = 0; ri < 2; ++ri) {
        wchar_t sRef[192];
        _snwprintf_s(sRef, _countof(sRef), _TRUNCATE,
                     L"Character/%08d.img/%ls/%d", kRefImgs[ri], pName, nFrame);
        IWzPropertyPtr pRef = get_rm()->GetObjectA(sRef).GetUnknown();
        if (pRef) {
            return pRef;
        }
    }
    return nullptr;
}

// * 顺着 WZ 的引用链递归展开到真帧 ---- 这才是"按 WZ 定义还原"。
//   客户端 WZ 里被引用到的帧可能本身也是引用帧（只有 action/frame/delay，
//   没有 canvas），v83 不认这种节点；继续追它引用的动作，直到拿到带画面的真帧。
//   （不是拿别的动作凑数，是尊重数据本身的引用关系。）
static bool ResolveRefFrame(int& nCode, int& nFrame, int nDepth) {
    if (nDepth > 4) {
        return false;                       // 防循环引用
    }
    IWzPropertyPtr pF = GetRefFrameNode(nCode, nFrame);
    if (!pF) {
        return false;
    }
    Ztl_variant_t vA = pF->item[L"action"];
    if (vA.vt == VT_BSTR) {
        const wchar_t* pAct = V_BSTR(&vA);
        if (!pAct || !*pAct) {
            return false;
        }
        const int nNext = FindNativeActionCode(pAct);
        if (nNext < 0) {
            return false;
        }
        int nF = 0;
        Ztl_variant_t vFr = pF->item[L"frame"];
        if (vFr.vt != VT_EMPTY && vFr.vt != VT_NULL) {
            nF = vFr;
        }
        const int nFrom = nCode;
        nCode = nNext;
        nFrame = nF;
        static int s_nChainDiag = 0;
        if (s_nChainDiag < 12) {
            ++s_nChainDiag;
        }
        return ResolveRefFrame(nCode, nFrame, nDepth + 1);
    }
    IEnumVARIANTPtr pEnum = pF->_NewEnum;
    if (!pEnum) {
        return false;
    }
    Ztl_variant_t vNext;
    ULONG uFetched = 0;
    if (FAILED(pEnum->Next(1, &vNext, &uFetched)) || uFetched == 0) {
        return false;
    }
    return true;
}

static void BuildRefFrameTable_Impl() {
    for (int k = 0; k < g_nRegistered && k < kNewActionCount; ++k) {
        const int idx = kStockCount + k;
        wchar_t sPath[160];
        _snwprintf_s(sPath, _countof(sPath), _TRUNCATE,
                     L"Character/00002000.img/%ls", kNewActionNames[k]);
        IWzPropertyPtr pNode = get_rm()->GetObjectA(sPath).GetUnknown();
        if (!pNode) {
            continue;
        }
        // * 先看这个动作本身是不是【真帧】（95 的 load_item_action 就是直接加载真帧的：
        //   它的反编译里 PcCreateObject 仅 1 次、put 0 次，没有任何合成节点逻辑）。
        //   真帧 → 不填引用表，让 LIA 走原生路径直接加载，画面/时序/几何全对；
        //   引用节点 → 才需要我们用 nPieced + pPiece 合成。
        //   反过来做（明明有真帧却强行合成）会拿拼出来的帧覆盖真帧 = 动作不对。
        {
            bool bReal = false;
            const int kProbeImgs[2] = { 2001, 2000 };   // 先查实跑皮肤，再查模板
            for (int pi = 0; pi < 2 && !bReal; ++pi) {
                wchar_t sSelf[192];
                _snwprintf_s(sSelf, _countof(sSelf), _TRUNCATE,
                             L"Character/%08d.img/%ls/0", kProbeImgs[pi],
                             kNewActionNames[k]);
                IWzPropertyPtr pF0 = get_rm()->GetObjectA(sSelf).GetUnknown();
                if (!pF0) {
                    continue;
                }
                // 真帧判定不看具体 piece 名（客户端 WZ 未必叫 body/arm），
                // 只看：不是引用帧(action 非 BSTR) 且 至少有一个子项。
                Ztl_variant_t vA = pF0->item[L"action"];
                if (vA.vt != VT_BSTR) {
                    IEnumVARIANTPtr pEnum = pF0->_NewEnum;
                    if (pEnum) {
                        Ztl_variant_t vNext;
                        ULONG uFetched = 0;
                        if (SUCCEEDED(pEnum->Next(1, &vNext, &uFetched)) && uFetched != 0) {
                            bReal = true;
                        }
                    }
                }
            }
            if (bReal) {
                continue;      // nPieced 保持 0 → LIA 原生加载真帧
            }
        }
        int codes[64];
        int frames[64];
        int delays[64];        // * 每项 delay 的【绝对值】----官方会把负值取正后存回项内 +0x08
        // ** 引用项自己的逐项覆盖值（WZ 里可选），对应帧项 +0x10/+0x14/+0x18/+0x1C。
        //   官方引用型分支读的就是【项自己的】flip / rotate / move 这一组键。
        //   我们此前只从源动作的帧项 memcpy 参数 → 项上的覆盖值全都丢了：
        //     实证 bloodyStorm/10（末帧）move=(20,0)，而它引用的 swingOF/3 自身
        //     没有 move（只有 body/arm/face/delay）→ 我们写 0、官方写 20 → 末帧偏 20px。
        //     item4 同样 (20,0) ---- 这两项正是"源帧无 move 但引用项给了 move"的仅有项。
        //   只用【WZ 里确实写了的键】去覆盖，没写的保持源帧的值（不倒退已有行为）。
        int  nFlipArr[64];
        int  nRotArr[64];
        int  nMvxArr[64];
        int  nMvyArr[64];
        bool bHasFlip[64];
        bool bHasRot[64];
        bool bHasMove[64];
        int nOverrideItems = 0;    // 本动作里带逐项覆盖值(flip/rotate/move)的项数
        int n = 0;
        // * 这两个量对应 CActionMan::Init 的"引用型分支"(nPieced != 0，即我们的动作)：
        //     v18[2] = get_int32(delay, 默认150);
        //     if (v44 < 0) { v45 = -v44; v18[2] = v45; v12[4] += v45; }  // tEventDelay
        //     v12[3] += v18[2];                                          // tTotalDelay
        //   ? tTotalDelay = Σ|delay|
        //     tEventDelay = Σ|负 delay|      （负 delay = 带攻击判定的帧）
        int nDelaySum  = 0;    // Σ delay（带符号，仅用于日志对照）
        int nDelayAbs  = 0;    // Σ|delay|        → tTotalDelay
        int nEventAbs  = 0;    // Σ|负 delay|     → tEventDelay
        for (int f = 0; f < 64; ++f) {
            wchar_t sFrame[16];
            _snwprintf_s(sFrame, _countof(sFrame), _TRUNCATE, L"%d", f);
            IWzPropertyPtr pF = pNode->item[sFrame].GetUnknown();
            if (!pF) {
                break;
            }
            Ztl_variant_t vAct = pF->item[L"action"];
            if (vAct.vt != VT_BSTR) {
                break;                  // 真帧节点（自带 canvas）→ 无需引用表
            }
            const wchar_t* pAct = V_BSTR(&vAct);
            if (!pAct || !*pAct) {
                break;
            }
            int nRef = FindNativeActionCode(pAct);
            if (nRef < 0) {
                break;
            }
            int nFrame = 0;
            Ztl_variant_t vFr = pF->item[L"frame"];
            if (vFr.vt != VT_EMPTY && vFr.vt != VT_NULL) {
                nFrame = vFr;
            }
            // * 只保留"真帧"：被引用到的那一帧必须真的带 body/arm 画面。
            //   空帧、或本身还是引用帧(action 为 BSTR)的帧，塞进合成节点后
            //   LIA 加载出来 canvas=0 ---- 播放时该帧没画面（闪烁/缺件，即类别 4）。
            //   宁可动作少一帧，也不要一帧空画面。
            {
                // * 必须在【角色皮肤 img】里查，不能在 00002000.img 模板里查：
                //   模板只放引用型节点，原生动作(swingO1 等)的真帧在 2001.img，
                //   而 LIA 合成时 GetItem 用的正是当前皮肤 img 的节点。
                //   查错 img 会把好帧误判成空帧而丢弃（15:05 日志里 swingO1/* 被全杀）。
                // 被引用到的帧若本身还是引用帧（客户端 WZ 里没有 canvas），
                // 就顺着 WZ 的引用链递归追到真帧（ResolveRefFrame），不拿别的动作凑数。
                if (!ResolveRefFrame(nRef, nFrame, 0)) {
                    continue;
                }
                {
                    static int s_nPieceDiag = 0;
                    if (s_nPieceDiag < 6) {
                        ++s_nPieceDiag;
                    }
                }
            }
            // refmap: WZ action name vs the matched v83 runtime name (install-time, one shot).
            // v83max: the referenced action's actual frame count inside the v83 .img
            int nV83Max = -1;
            {
                const wchar_t* pRefNm = PeekEntryName(&g_newTable[nRef]);
                if (pRefNm) {
                    const int kImgs[2] = { 2001, 2000 };
                    for (int qi = 0; qi < 2 && nV83Max < 0; ++qi) {
                        wchar_t sP[192];
                        _snwprintf_s(sP, _countof(sP), _TRUNCATE,
                                     L"Character/%08d.img/%ls", kImgs[qi], pRefNm);
                        IWzPropertyPtr pN = get_rm()->GetObjectA(sP).GetUnknown();
                        if (pN) {
                            nV83Max = CountNodeFrames(pN);
                        }
                    }
                }
            }
            if (kDiagVerbose) {
                LOG_INFO("[ActionTable] refmap %ls[%d]: action=\"%ls\" -> code %d (v83: \"%ls\") frame %d (v83max=%d%s)",
                         kNewActionNames[k], f, pAct, nRef,
                         PeekEntryName(&g_newTable[nRef]) ? PeekEntryName(&g_newTable[nRef]) : L"?",
                         nFrame, nV83Max, (nV83Max >= 0 && nFrame >= nV83Max) ? " OVERFLOW" : "");
            }
            // * 只统计"被采纳"的帧（上面 ResolveRefFrame 失败会 continue 掉）。
            //   完全按官方"引用型分支"的算法：缺 delay 时默认 150；取绝对值累加总时长；
            //   负值（带攻击判定的帧）额外累加进 tEventDelay。
            {
                int d = 150;                 // ← 官方 get_int32(.., 150) 的默认值
                Ztl_variant_t vDl = pF->item[L"delay"];
                if (vDl.vt != VT_EMPTY && vDl.vt != VT_NULL) {
                    d = static_cast<int>(vDl);
                }
                nDelaySum += d;
                const int da = (d < 0) ? -d : d;
                nDelayAbs += da;
                if (d < 0) {
                    nEventAbs += da;         // * tEventDelay += |负 delay|
                }
                delays[n] = da;              // 项内 +0x08 存绝对值（官方写法）
            }
            // ** 读【本项自己】的 flip / rotate / move（WZ 里可能没有）。
            //   WZ 实证：bloodyStorm 的 item1/2 带 rotate+flip+move、3/5 带 flip+move、
            //   4/8/9/10 带 move、0/6/7 不带。官方帧项布局（CActionMan::Init 分支1 逐字）：
            //     +0x0C face | +0x10 flip | +0x14 rotate | +0x18 x | +0x1C y
            bHasFlip[n] = false;
            bHasRot[n] = false;
            bHasMove[n] = false;
            {
                Ztl_variant_t vFl = pF->item[L"flip"];
                if (vFl.vt != VT_EMPTY && vFl.vt != VT_NULL) {
                    nFlipArr[n] = static_cast<int>(vFl);
                    bHasFlip[n] = true;
                }
                Ztl_variant_t vRo = pF->item[L"rotate"];
                if (vRo.vt != VT_EMPTY && vRo.vt != VT_NULL) {
                    nRotArr[n] = static_cast<int>(vRo);
                    bHasRot[n] = true;
                }
                // move 是向量属性（x/y），走 IWzVector2D（与 avatar.cpp 的 bodyRelMove 同款读法）
                IUnknownPtr pUnk = pF->item[L"move"].GetUnknown();
                IWzVector2DPtr pVec;
                if (pUnk
                    && SUCCEEDED(pUnk.QueryInterface(__uuidof(IWzVector2D), &pVec))
                    && pVec) {
                    nMvxArr[n] = static_cast<int>(pVec->x);
                    nMvyArr[n] = static_cast<int>(pVec->y);
                    bHasMove[n] = true;
                }
            }
            codes[n] = nRef;
            frames[n] = nFrame;
            ++n;
        }
        if (n <= 0) {
            // 兜底：至少要有一项。n=0 会让 LIA 退回"读 WZ 引用节点"路径，
            // 那里 piece 名是 action/frame/delay（int，非 canvas）→ Merge 撞 null 崩溃。
            codes[0] = 4;      // alert
            frames[0] = 0;
            delays[0] = 150;   // 官方缺 delay 时的默认值
            nDelayAbs = 150;
            n = 1;
        }
        // ZArray 布局（与 zcoll.h ZArray::_Alloc 同款）：块首 size_t = count，data = 块 + 4。
        // 该数组与进程同生命周期（表项常驻），不释放。
        const size_t cb = 4u + 32u * static_cast<size_t>(n);
        auto* pBlk = static_cast<unsigned char*>(ZAllocEx<ZAllocAnonSelector>::s_Alloc(cb));
        if (!pBlk) {
            continue;
        }
        *reinterpret_cast<unsigned*>(pBlk) = static_cast<unsigned>(n);
        unsigned char* pData = pBlk + 4;
        std::memset(pData, 0, 32u * static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            int* item = reinterpret_cast<int*>(pData + 32 * i);
            item[0] = codes[i];
            item[1] = frames[i];
            // ** 播放参数（此前缺失 = 动作播放错乱的根因）
            //   CAvatar::Update(0x4522A6) 播放时按 32*帧号 + 表项.pPiece 取项，
            //   读项内 +0x10 / +0x14 / +0x1C 作为 IWzGr2DLayer 的翻转/深度/偏移参数：
            //     v89  = 32 * v83 + *(表项 + 20);
            //     v92  = (*(*v90 + 216))(v90, *(v89 + 16) ^ Flip);
            //     v131 = *(*(表项 + 20) + v170 + 20);
            //     v119 = *(*(表项 + 20) + v170 + 28);
            //   只填 +0/+4 会让这些渲染参数全为 0 ---- 帧能加载（LIA 合成用的是
            //   +0/+4），但播出来是乱的。原生每帧项的这些字段来自 WZ，
            //   直接从【被引用动作的对应帧项】拷贝 +0x08..+0x1F 即可，无需知道语义。
            const unsigned char* pSrcTab = static_cast<const unsigned char*>(
                g_newTable[codes[i]].pPiece);
            if (pSrcTab) {
                const unsigned uSrcCnt = *reinterpret_cast<const unsigned*>(pSrcTab - 4);
                const unsigned uF = static_cast<unsigned>(frames[i]);
                if (uF < uSrcCnt && uSrcCnt < 4096u) {
                    std::memcpy(pData + 32 * i + 8, pSrcTab + 32 * uF + 8, 24);
                }
            }
            // * 项内 +0x08 存【本项 delay 的绝对值】----官方在引用型分支里就是这么做的
            //   （v18[2] = v45：负值取正后写回项内）。放在 memcpy 之后覆盖，确保与
            //   我们这份 WZ 的 delay 一致，而不是沿用源动作的帧时长。
            item[2] = delays[i];
            // ** 应用【本项自己】的逐项覆盖值（官方引用型分支的核心动作）：
            //   flip → +0x10、rotate → +0x14、move → +0x18(x) / +0x1C(y)。
            //   没写这些键的项保持上面 memcpy 来的源帧值（保守：不倒退已有表现）。
            if (bHasFlip[i]) {
                item[4] = nFlipArr[i];
            }
            if (bHasRot[i]) {
                item[5] = nRotArr[i];
            }
            if (bHasMove[i]) {
                item[6] = nMvxArr[i];
                item[7] = nMvyArr[i];
            }
            // 可验证性：把"哪些项带了覆盖值、值是多少"打出来（每项最多一行）
            if (bHasFlip[i] || bHasRot[i] || bHasMove[i]) {
            }
        }
        // * 逐项 dump（只对前 2 个动作打）：把"末帧是哪一项、它停多少毫秒"直接摆出来。
        //   注意 bloodyStorm[10] 与 [4] 引用的是【同一个节点】swingOF/3，
        //   所以"末帧看起来不对"只可能是时间维度（停太久 / 播完回跳重播），
        //   先把每项 delay 列出来，便于和 Probe 的 +ms 时间轴对照验算。
        if (kDiagVerbose && k < 2 && n > 0 && n <= 24) {
            for (int i = 0; i < n; ++i) {
                const wchar_t* pNm = PeekEntryName(&g_newTable[codes[i]]);
                LOG_INFO("[ActionTable] item %ls[%d/%d] = %ls/%d delay=%d%s",
                         kNewActionNames[k], i, n, pNm ? pNm : L"?",
                         frames[i], delays[i], (i == n - 1) ? "   <-- LAST" : "");
            }
        }
        // * 写回播放总时长，让"动作速度"重新由 WZ 的 delay 决定。
        //   客户端原生 tTotalDelay = Σ delay（带符号，tripleStab 实测 630 吻合）。
        //   但 upperStab(-120,-120,+120,+120) / suddenRaid(末帧 +1350) 这类
        //   "正负相抵"的序列会被算成 0 -> ValidateAfterInit 写死兜底 600ms
        //   -> suddenRaid 真实约 2700ms 被压成 600ms（快放）、upperStab 480ms
        //   被拉成 600ms。这里自己累加：原生值 >0 就用它，否则退回 Σ|delay|。
        //   （ValidateAfterInit 在 BuildRefFrameTable 之前跑，故此处覆盖其兜底值）
        //
        // ** 2026-09-19 修正：WZ 本身是正确的，错的是这里的累加方式。
        //   WZ 里这些动作帧的 delay 为负，是"该帧带攻击判定"的标记，
        //   其【绝对值】仍然表示该帧显示多久。之前按 Σ delay（带符号）累加，
        //   负值把时长抵消掉了，于是动作被严重快放：
        //     bloodyStorm  11 帧：Σ=150  -> 13.6ms/帧（一闪而过、停在末帧）
        //                        Σ|delay|=870 -> 79ms/帧（正确）
        //     slashStorm1  5 帧：Σ=120  -> 24ms/帧 ；Σ|delay|=600 -> 120ms/帧
        //   因此总时长一律取 Σ|delay| ---- 这是按 WZ 原意计算，不是调参校准。
        {
            // ** 2026-09-20 修正（第二次）：tEventDelay 必须按【引用型分支】的算法。
            //
            //   CActionMan::Init 里有两个互斥分支，判据是表项 +0x08(nPieced)：
            //     if (dword_BEC628[6*v4] == 0)  { ...真帧分支... }
            //     else                          { ...引用型分支... }   ← 我们的动作走这里
            //
            //   只有【真帧分支】才有这句：
            //       v12[4] = (v12[1]!=0) ? 0 : (v12[3] - *(32*v119 + v12[5] - 24));
            //   引用型分支的算法是逐项累加：
            //       v18[2] = get_int32(delay, 默认150);
            //       if (v44 < 0) { v45 = -v44; v18[2] = v45; v12[4] += v45; }  // ← tEventDelay
            //       v12[3] += v18[2];                                          // ← tTotalDelay
            //   ? tTotalDelay = Σ|delay|
            //     tEventDelay = Σ|负 delay|   （负 delay 是"带攻击判定的帧"的标记）
            //
            //   我上一版错把真帧分支的公式套了过来（tTotalDelay - 末帧delay），已改回。
            //
            //   这两个值决定技能延时：
            //       SendSkillUseRequest: tDelay = 累计帧延时 x tEventDelay ÷ tTotalDelay
            //   之前 tTotalDelay 用带符号 Σdelay、tEventDelay 恒 0，技能延时为 0，
            //   动作与特效完全脱节 ---- 这正是要修的点。
            const int nTotal = nDelayAbs;
            if (nTotal > 0 && nTotal < 1000000) {
                g_newTable[idx].tTotalDelay = nTotal;
                // 官方不加这个 clamp；这里只防 tEventDelay 为 0（会让技能延时恒 0）
                g_newTable[idx].tEventDelay = (nEventAbs > 0) ? nEventAbs : nTotal;
            }
            // * 真实播放时长（Σ|delay|）：armed 窗口必须覆盖它，否则动作播一半被切走。
            if (nTotal > 0 && nTotal < 1000000) {
                g_nActionDuration[idx] = nTotal;
            }
        }
        g_newTable[idx].nPieced = n;
        g_newTable[idx].pPiece = pData;
    }



    // ============================================================================
    // ** [2026-09-24 诊断] 回应"img 里引入了双刀动作 -> 下标错位/读越界"的怀疑：
    //   引擎的动作表只有 162 项，是【按 img 里动作的顺序/下标】建立的；
    //   如果角色 img 里多了动作（或顺序变了），所有动作码就会错位，
    //   甚至越界 ---- 而且对所有职业生效。这里直接把清单数出来：
    //     children  该 img 的动作(子项)总数
    //     swingD1/D2/stabD1  是否存在（存在 = img 里被插入了双刀动作）
    // ============================================================================
    {
        const int kProbeImgs2[2] = { 2000, 2001 };
        for (int qi = 0; qi < 2; ++qi) {
            wchar_t szPath[64];
            _snwprintf_s(szPath, _countof(szPath), _TRUNCATE, L"Character/%08d.img",
                         kProbeImgs2[qi]);
            try {
                IWzPropertyPtr pImg = get_rm()->GetObjectA(szPath).GetUnknown();
                if (!pImg) {
                    continue;
                }
                int nChildren = 0;
                IEnumVARIANTPtr pEnum = pImg->_NewEnum;
                if (pEnum) {
                    ULONG uFetched = 0;
                    Ztl_variant_t vNext;
                    while (SUCCEEDED(pEnum->Next(1, &vNext, &uFetched)) && uFetched != 0) {
                        ++nChildren;
                        if (nChildren > 4096) {
                            break;
                        }
                    }
                }
                const wchar_t* aD[3] = { L"swingD1", L"swingD2", L"stabD1" };
                int nD = 0;
                for (int k = 0; k < 3; ++k) {
                    IWzPropertyPtr pD = pImg->item[aD[k]].GetUnknown();
                    if (pD) {
                        ++nD;
                    }
                }
            } catch (...) {
            }
        }
    }
    // [2026-09-24] 收尾汇总：把 20 项【最终】的 tTotalDelay/tEventDelay 打一行。
    //   为什么要这行：ValidateAfterInit 跑在本函数之前，那一刻 upperStab/suddenRaid
    //   拿到的还是引擎 Init 的值 0（它们 WZ 的 delay 正负相抵：-120*2+120*2 / 末帧+1350），
    //   于是先打一条 "totalDelay=0 with piece, fallback to 600" 的 WARN，随后被本函数
    //   覆盖成 Σ|delay|（upperStab 480 / suddenRaid 2700 = 真实播放时长）。
    //   只看那条 WARN 会误判成"时长被压成 600"，所以把最终值摆出来，一眼可验。
    {
        char sLine[640];
        int  nPos = 0;
        nPos += _snprintf_s(sLine + nPos, sizeof(sLine) - (size_t)nPos, _TRUNCATE,
                            "[ActionTable] final delays (code=total/event):");
        for (int k = 0; k < g_nRegistered && k < kNewActionCount; ++k) {
            const int idx = kStockCount + k;
            if (nPos >= (int)sizeof(sLine) - 32) {
                break;
            }
            nPos += _snprintf_s(sLine + nPos, sizeof(sLine) - (size_t)nPos, _TRUNCATE,
                                " %d=%d/%d", idx,
                                g_newTable[idx].tTotalDelay, g_newTable[idx].tEventDelay);
        }
        LOG_INFO("%s", sLine);
    }
}

void BuildRefFrameTable() {
    __try {
        BuildRefFrameTable_Impl();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// ============================================================
//  [2026-09-19] 只读探针：采样 CAvatar::Update 的播放状态
//
//  目的：双刀动作"太快 / 停在末帧"。IDA 已证实每帧停留时长来自
//      v9[1] += *(v9[3] + 4 * 帧号)        v9 = CAvatar + 0x4F0, v9[3] = +0x0C
//  但整条加载链（load_item_action / MergeCharacterSprite / CActionFrame::Merge
//  / entry 构造）都不填这个数组。这里【只读】把它打出来，用"正常职业的技能"
//  作对照：一次运行即可判定它是 null / 垃圾 / 正常值 ---- 不做任何修改。
//
//  采样点：CAvatar::Update @0x4522A6 开头（原 5 字节 `mov eax, 0A76310h`
//          改成 jmp cave；cave 里保存全部寄存器与标志，采样后原样执行被覆盖
//          指令再跳回 0x4522AB）。只采样、不改行为、不影响 SEH。
// ============================================================
static void* g_pBackUpdateProbe = nullptr;
static unsigned g_nUpdateEntryImm = 0;   // 原 `mov eax, imm32` 的立即数（安装时读出，不硬编码）

// ---- ACTIONINFO 快照（探针用）----
// 布局（v83，0x450290 处 `??_M(ebx+4F0h, 2, 5DCh)` 实证）：
//   CAvatar 内嵌【两个】ACTIONINFO ---- +0x4F0 与 +0xACC ---- 每个 0x5DCh。
//   每个 ACTIONINFO： +0x00 当前帧号 / +0x04 累加时间 / +0x08 当前动作码(?)
//                    +0x0C 逐帧 delay 数组（ZArray<int>，count 在 data-4）
//   * 之前探针只读 +0x4F0，那里是【站立状态】(cnt=4)，我们的 11 帧动作在另一个里，
//     所以"探针数据"和眼睛看到的永远对不上。
struct ActionInfoSnap {
    int   nFrame;
    int   nAcc;
    int   nKind;      // +0x08（疑似当前动作码）
    int   nCnt;       // 逐帧 delay 数组的项数（= 该动作的帧数）
    int   v[12];
};

// CAvatar::GetOneTimeAction @0x451B6A ---- 决定 PAL/Update 用哪个 ACTIONINFO：
//     k = (GetOneTimeAction() != -1);  info = this + 0x4F0 + k*0x5DC
// 只读调用：把它的返回值打出来，就能知道"游戏认为当前是不是一次性动作"，
// 从而知道我们的技能被放进哪一层、以及它在什么时候结束。
typedef int(__thiscall* fnGetOneTimeAction)(void* pThis);
static fnGetOneTimeAction Real_GetOneTimeAction =
    reinterpret_cast<fnGetOneTimeAction>(0x00451B6A);

static void SnapActionInfo(const char* pInfo, ActionInfoSnap& s) {
    s.nFrame = *reinterpret_cast<const int*>(pInfo + 0x00);
    s.nAcc   = *reinterpret_cast<const int*>(pInfo + 0x04);
    s.nKind  = *reinterpret_cast<const int*>(pInfo + 0x08);
    s.nCnt   = -1;
    for (int i = 0; i < 12; ++i) {
        s.v[i] = -999;
    }
    const void* pArr = *reinterpret_cast<const void* const*>(pInfo + 0x0C);
    if (pArr && !IsBadReadPtr(pArr, 4)) {
        const int n = *reinterpret_cast<const int*>(
            static_cast<const char*>(pArr) - 4);
        if (n > 0 && n <= 4096) {
            s.nCnt = n;
            for (int i = 0; i < 12 && i < n; ++i) {
                s.v[i] = reinterpret_cast<const int*>(pArr)[i];
            }
        }
    }
}

// ============================================================
//  [2026-09-26] Arm timeline probe (read-only, log only)
//
//  Question it answers: "the skill animation shows one frame, pauses, and looks
//  unfinished -- which frame does it actually stop on, and why?"
//
//  It samples the engine's own ACTIONINFO while our code is armed:
//      layer k = (GetOneTimeAction() != -1)      -> two embedded ACTIONINFOs
//      base    = CAvatar + 0x4F0 + k * 0x5DC
//      +0x00 = current frame, +0x04 = accumulated ms, +0x0C = per-frame delay
//              array (ZArray<int>, count lives at data-4)
//
//  What one run already proved (bloodyStorm 166, no target):
//      layer 1 plays frames 0..10 in 813ms (window 1070ms), then -- because the
//      code stayed armed -- layer 0 replayed 0/1/0/1 every 31ms. Frame 1 is the
//      rotate=180 "handstand" => the visible "handstand + one-frame pause".
// ============================================================
static int PeekOneTimeAction(void* pAvatar) {
    if (!pAvatar) {
        return -1;
    }
    __try {
        return Real_GetOneTimeAction ? Real_GetOneTimeAction(pAvatar) : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

static void ArmTimelineProbe(void* pAvatar, int nCode) {
    if (!pAvatar || pAvatar != g_pPendingAvatar) {
        return;
    }
    const int k = (PeekOneTimeAction(pAvatar) != -1) ? 1 : 0;
    __try {
        const char* pInfo = static_cast<const char*>(pAvatar) + 0x4F0 + k * 0x5DC;
        ActionInfoSnap s;
        SnapActionInfo(pInfo, s);
        // * Release criterion: the one-time-action layer reached its last frame.
        //   Must run BEFORE the "frame unchanged -> skip" early return.
        if (k == 1 && s.nCnt > 0 && s.nFrame >= s.nCnt - 1) {
            g_bArmReachedLast = true;
        }
        if (g_nArmFrameLog >= 60) {
            return;                   // keep the log small: 60 lines per arm
        }
        static int s_nLastFrame = -99999;
        static int s_nLastCode = -1;
        if (s.nFrame == s_nLastFrame && nCode == s_nLastCode) {
            return;                   // only log when the displayed frame changes
        }
        s_nLastFrame = s.nFrame;
        s_nLastCode = nCode;
        ++g_nArmFrameLog;
        LOG_INFO("[ArmTL] +%dms code=%d dur=%d layer=%d frame=%d cnt=%d acc=%d dly0..4=%d,%d,%d,%d,%d",
                 static_cast<int>(GetTickCount() - g_dwArmStart), nCode, g_nArmDur, k,
                 s.nFrame, s.nCnt, s.nAcc, s.v[0], s.v[1], s.v[2], s.v[3], s.v[4]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

// ============================================================
//  诊断探针：CActionMan::LoadCharacterAction @0x407757
//
//  目的：确认扩展码(162..179)到底有没有走到 PAL 的"加载路径"。
//  PAL(0x4545D5 段)在"槽为空"时会构造参数并调用本函数，
//  第 5/6 个参数就是 slot1/slot2（已被 cave D 重定向到 ext 数组元素地址）。
//  → 若扩展码出现在这里：说明加载链是通的，问题在于"写入没落进 ext"；
//  → 若从不出现：说明 PAL 根本没走到加载分支。
//  只读诊断：不改参数、不改返回值，原样透传。
// ============================================================
typedef void(__fastcall* fnLoadCharacterAction)(void* pThis, void* /*edx*/,
                                                int a1, int a2, int a3, int a4,
                                                void* a5, void* a6,
                                                int a7, int a8, int a9, int a10);
static fnLoadCharacterAction g_origLoadCharacterAction = nullptr;

// ============================================================
//  引用表渲染参数补填（延迟执行）
//
//  BuildRefFrameTable_Impl 里每帧项只填了 item[0]=code / item[1]=frame，
//  真正的播放参数（+0x08..+0x1F：翻转 / 深度 / 偏移）要从【被引用动作】
//  的内存帧表拷贝 ---- 而 pPiece 是客户端惰性填充的，Init 阶段那些基础动作
//  根本没加载过，那时的 memcpy 会静默跳过，留下全 0 参数。
//
//  CAvatar::Update 播放时按 32*帧号 + pPiece 取项并读 +0x10/+0x14/+0x1C，
//  全 0 等于每帧无翻转/无深度/无位移 → 动作看着就是"乱的/不对"。
//
//  这里在游戏内重跑拷贝：直接在既有引用表项里读出 (code, frame)，
//  再把 source 帧的 +0x08..+0x1F 拷进来，无需重新读 WZ。
// ============================================================
bool RefFrameCopyParams() {
    int nNeed = 0;
    int nCopied = 0;
    __try {
        for (int k = 0; k < g_nRegistered && k < kNewActionCount; ++k) {
            const int idx = kStockCount + k;
            ACTIONDATA& e = g_newTable[idx];
            if (!e.pPiece || e.nPieced <= 0) {
                continue;
            }
            unsigned char* pData = static_cast<unsigned char*>(e.pPiece);
            for (int i = 0; i < e.nPieced && i < 64; ++i) {
                int* item = reinterpret_cast<int*>(pData + 32 * i);
                const int nCode  = item[0];
                const int nFrame = item[1];
                ++nNeed;
                if (nCode < 0 || nCode >= kStockCount) {
                    continue;   // 不是原生码（如已解析过一次的项），跳过
                }
                unsigned char* pSrc = static_cast<unsigned char*>(g_newTable[nCode].pPiece);
                if (!pSrc || IsBadReadPtr(pSrc - 4, 4)) {
                    continue;   // 源动作还没被加载过 → 这次补不了，下次再试
                }
                const unsigned uCnt = *reinterpret_cast<unsigned*>(pSrc - 4);
                if (nFrame < 0 || static_cast<unsigned>(nFrame) >= uCnt || uCnt >= 4096u) {
                    continue;
                }
                std::memcpy(pData + 32 * i + 8,
                            pSrc + 32 * static_cast<unsigned>(nFrame) + 8, 24);
                ++nCopied;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        LOG_WARN("[ActionTable] refparam refresh threw", 0);
        return false;
    }
    if (nNeed <= 0) {
        return false;           // 尚无引用表项（非双刀场景）：静默
    }
    LOG_INFO("[ActionTable] refparam refresh: copied %d/%d%s",
             nCopied, nNeed,
             (nCopied == nNeed) ? " (complete)"
                                : " (some source actions not loaded yet)");
    return (nCopied == nNeed);
}

void TryRefreshRefFrameParams() {
    static bool s_bDone = false;
    static int  s_nTry = 0;
    if (s_bDone || s_nTry >= 32) {
        return;
    }
    if (!g_bRelocated || g_nRegistered <= 0) {
        return;
    }
    ++s_nTry;
    if (RefFrameCopyParams()) {
        LOG_INFO("[ActionTable] refparam refresh completed at try #%d", s_nTry);
        s_bDone = true;
    }
}

void ValidateAfterInit() {
    int nUsable = 0;
    for (int k = 0; k < g_nRegistered; ++k) {
        const int idx = kStockCount + k;
        ACTIONDATA& e = g_newTable[idx];
        const bool bHasPiece = (e.pPiece != nullptr);
        if (bHasPiece && e.tTotalDelay <= 0) {
            // 有帧但总时长为 0：给兜底值，避免攻击速度计算里的 idiv tTotalDelay 除零
            // 注意：这只是"引擎 Init 的值 == 0"时的临时兜底；BuildRefFrameTable 之后
            // 会用 Σ|delay| 覆盖它（见末尾 final delays 汇总行）。别把这条当最终值。
            LOG_WARN("[ActionTable] entry %d (\"%ls\") totalDelay=0 with piece, fallback to %d "
                     "(transient; reflist build recomputes)",
                     idx, kNewActionNames[k], kMinSafeTotalDelay);
            e.tTotalDelay = kMinSafeTotalDelay;
        }
        if (!bHasPiece) {
            LOG_WARN("[ActionTable] entry %d (\"%ls\") has NO piece, marked unusable",
                     idx, kNewActionNames[k]);
        }
        g_bEntryUsable[k] = bHasPiece;
        if (bHasPiece) {
            ++nUsable;
        }
    }
    // 不截断 g_nRegistered：动作码必须连续，可用性逐项记录，由路由跳过不可用项
    LOG_INFO("[ActionTable] usable new actions: %d/%d (codes %d..%d)",
             nUsable, g_nRegistered, kStockCount, kStockCount + g_nRegistered - 1);
}

} // namespace

// ============================ 对外接口 ============================

// 步骤 1：DllMain 阶段调用，仅解析模块基址
void AttachActionTableExpand() {
    GetMainImage(&g_pModuleBase, &g_uModuleSize);
    LOG_INFO("[ActionTable] module base=%p size=0x%X", g_pModuleBase,
             static_cast<unsigned>(g_uModuleSize));
}

// 步骤 2：必须在 CActionMan::Init 运行之前调用（见 bypass.cpp）
// [2026-09-27] 二分开关：KAENTAKE_NO_ACTIONTABLE=1 时整个表扩展不安装（不建新表、
// 不重定位引用、不装任何 gate/cave），完全回到原生行为。用于定位"选完角色进
// 游戏闪退"是否由整表替换/重定位引起。
static bool ActionTableExpand_DisabledByEnv() {
    char sBuf[8] = {};
    return GetEnvironmentVariableA("KAENTAKE_NO_ACTIONTABLE", sBuf, sizeof(sBuf)) > 0
        && sBuf[0] == '1';
}

void ActionTableExpand_Prepare() {
    if (ActionTableExpand_DisabledByEnv()) {
        LOG_WARN("[ActionTable] DISABLED by KAENTAKE_NO_ACTIONTABLE (binary search)", 0);
        return;
    }
    if (g_bPrepared) {
        return;
    }
    g_bPrepared = true;


    if (!ValidateOldTable()) {
        return;   // 自校验失败：保持原样，游戏按原生行为运行
    }

    g_nRegistered = BuildNewTable();
    if (g_nRegistered <= 0) {
        LOG_ERROR("[ActionTable] no action registered, whole feature disabled", 0);
        return;   // 不搬表、不放行门禁、不装 cave ---- 完全等于原版行为
    }
    if (!VerifyCopiedStock()) {
        return;   // 拷贝自检失败：新表已建但无引用指向它，安全
    }

    const uintptr_t uNewBase = reinterpret_cast<uintptr_t>(g_newTable);
    const uintptr_t uNewEnd  = uNewBase + kNewTableCount * kEntrySize;
    const int nRefs = RelocateTableRefs(uNewBase);
    if (nRefs == 0) {
        LOG_ERROR("[ActionTable] relocate failed, keep original table", 0);
        return;
    }
    g_bRelocated = true;

    const int nLimit = kStockCount + g_nRegistered;
    g_nActionLimit = nLimit;         // * 供门禁 cave 读取（原写死 180 的立即数处）
    RelocateTableEnd(uNewEnd);
    ExtendInitLoop(nLimit);          // Init 只遍历到"已注册"的项，避免取不到节点抛异常
    ReleaseGate_AvatarUpdate(nLimit);
    ReleaseGate_PrepareActionLayer(nLimit);
    InstallActionInfoCaves();
    InstallActionGateCaves();
    InstallSkillRouting();
    InstallActionCodeProbe();

    // ** 武器攻击动作表扩容：把"武器类型 → 普攻动作集"从 9 类扩到 kWeaponAttackTypeMax 类，
    //    并按配置给新类型（type 10 = 双刀/katara）填上自己的动作集。
    //    普攻从此走引擎自己的表（选码由 rand%n 完成），不再需要 hook 返回动作码。
    if (BuildWeaponAttackTables()) {
        RelocateWeaponAttackTables();
    }

    // ** 入口修正（装备 img 名字重映射）在 ActionTableExpand_AfterInit 里安装
    //    ---- 那边在函数定义之后，避免前向声明问题。

    LOG_INFO("[ActionTable] prepared: newTable=%p capacity=%d registered=%d limit=%d refs=%d newEnd=%p",
             reinterpret_cast<void*>(uNewBase), kNewTableCount, g_nRegistered, nLimit, nRefs,
             reinterpret_cast<void*>(uNewEnd));
}

// ==================== 装备 img 动作名重映射（入口修正） ====================
// CActionMan::load_item_action @0x412929（__cdecl）是【唯一】"按动作名去每个 img 取节点"
// 的地方（IDA 实证）：
//     arg_0 = 动作码 → var_38 = &s_aCharacterActionData[arg_0]（表项，名字即取节点的 key）
//     arg_8 = img id（2000/2001 = 角色皮肤；其余 = 装备 img）
//     → GetCharacterImgEntry(imgId) → 在该 img 里用表项名字找节点
//
// 问题：官方双刀普攻三式 swingD1/swingD2/stabD1 在【角色皮肤】里有（身体姿势 ?），
//   但【武器 img（主手短剑 01332007 / 副手 katara 01342000）里没有】----
//   而 D 系列本来就是 O 系列的引用别名（WZ 实证：swingD1/0→swingO2/0、stabD1/0→stabO1/0）。
//   于是"两把刀都取不到贴图" → 主刀/副刀动作不对。
//
// 修法：在这个入口上做一次名字替换 ----
//   皮肤 img(2000/2001) 不动（身体照官方 D 姿势走）
//   装备 img 用 O 系列名字取贴图（武器 img 里都有）
// 用预建的 bstr 直接换表项指针，热路径零分配。
typedef void(__cdecl* fnLoadItemAction)(int nCode, int a1, int nImgId, void* pArr,
                                        int a4, int a5, int a6);
static fnLoadItemAction g_origLoadItemAction = nullptr;

// 取一个"引擎可以安全接管"的名字引用（先加一次引用计数）
// * 所有权约定（2026-09-20 定，退出崩溃根因 crash_veh 实证）：
//   load_item_action 会把表项名字的引用【拿走/替我们释放】。所以替身 bstr 必须
//   new 常驻（退出期不析构、无静态析构二次释放），且每次交给引擎前先 AddRef 一次
//   （_bstr_t::Data_t 引用计数在 +8，IDA 实证引擎写法就是 InterlockedIncrement）。

// 常驻替身名字池：按名字查/建（new 出来永不释放）

// [2026-09-24 修] 角色 img 的 WZ 路径拼接：
//   武器(13xxxxx)在 Character/Weapon/ 子目录下，皮肤(2000/2001)直接在 Character/ 下。
//   上一版把武器也拼成 "Character/%08d.img" → ResMan 查不到 → 探测全部返回 -1 →
//   重映射被静默关掉（09-24 15:14 日志实证：每个候选都 -1）。
static void BuildCharImgPath(int nImgId, const wchar_t* pName, wchar_t* pOut, size_t nOut) {
    if (nImgId >= 1300000 && nImgId < 1400000) {
        _snwprintf_s(pOut, nOut, _TRUNCATE,
                     L"Character/Weapon/%08d.img/%ls", nImgId, pName);
    } else {
        _snwprintf_s(pOut, nOut, _TRUNCATE,
                     L"Character/%08d.img/%ls", nImgId, pName);
    }
}

// 探测"某 img 里某动作节点"是否可用：存在且是真帧（帧 0 非 action 引用）→ 返回帧数；否则 -1。
// * 只查"节点存在"不够：引用型节点（帧项带 action=BSTR）在武器 img 里加载出来全是
//   空 canvas ---- MergeCharacterSprite 的 MCS guard 会【整单拦截】（case a）→
//   该动作这件武器整个不显示（这就是"某个动作武器消失"的机制）。
static int ProbeImgActionFrames(int nImgId, const wchar_t* pName) {
    wchar_t sPath[192];
    BuildCharImgPath(nImgId, pName, sPath, _countof(sPath));
    try {
        IWzPropertyPtr pNode = get_rm()->GetObjectA(sPath).GetUnknown();
        if (!pNode) {
            return -1;
        }
        IWzPropertyPtr pF0 = pNode->item[L"0"].GetUnknown();
        if (!pF0) {
            return -1;
        }
        // * 引用帧(action=别的动作名 + frame=第几帧, 例如 stabO2 -> stabO1)：
        //   这套客户端**播不了**它 ---- 引擎走到 Merge 时会拿空 canvas 解引用，
        //   实测 2026-09-24 22:36 崩在 0x40223F(target=0x20)。
        //   所以这里必须继续判"没有真帧"，让 RowScan 把这类码从攻击行里挡掉。
        Ztl_variant_t vA = pF0->item[L"action"];
        if (vA.vt == VT_BSTR) {
            return -1;
        }
        return CountNodeFrames(pNode);
    } catch (...) {
        return -1;
    }
}

// [Pick] 日志的缓存: 162 个原生码 x 9 个肤色身体文件里的帧数 + 本机主手武器的帧数。
static void BuildCodeSkinFrameCache() {
    if (g_bCodeSkinFrames) {
        return;
    }
    g_bCodeSkinFrames = true;
    __try {
        g_nPickWeaponId = DualBlade_GetMainWeaponIdPublic();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_nPickWeaponId = 0;
    }
    for (int c = 0; c < kStockCount; ++c) {
        const wchar_t* pNm = PeekEntryName(&g_newTable[c]);
        for (int s = 0; s < 9; ++s) {
            int n = -1;
            if (pNm) {
                n = ProbeImgActionFrames(kPickSkinImgs[s], pNm);
            }
            if (n < -32000) {
                n = -32000;
            }
            if (n > 32000) {
                n = 32000;
            }
            g_aCodeSkinFrames[c][s] = static_cast<short>(n);
        }
        int nW = -1;
        if (pNm && g_nPickWeaponId > 0) {
            nW = ProbeImgActionFrames(g_nPickWeaponId, pNm);
        }
        if (nW < -32000) {
            nW = -32000;
        }
        if (nW > 32000) {
            nW = 32000;
        }
        g_aCodeWeaponFrames[c] = static_cast<short>(nW);
    }
    LOG_INFO("[Pick] code x skin frame cache built (%d codes x 9 skins); weapon=%d",
             kStockCount, g_nPickWeaponId);
}

// D 系列 -> 兜底候选 O 名（顺序即优先级；皮肤数据里的别名优先级更高）

// 皮肤 D 节点的"别名"= 各帧 action= 引用的众数（数据自己说明官方把这一式对到了哪个
// O 动作；只看帧 0 会被个别帧带偏）。

// ============================================================================
// [2026-09-24 v2] 替身名决定（按 imgId+动作码 缓存，决定过程只做一次）
// ----------------------------------------------------------------------------
// * 只处理 D 系列三式（swingD1/swingD2/stabD1）----其它动作名字一律不碰：
//   皮肤里很多动作的帧项也带 action= 引用（如 bloodyStorm/0 -> alert），但那不是
//   "武器该用哪个动作名"的语义，替换了会把武器画错。
// * 严格替换规则：只有候选【存在 + 是真帧 + 帧数 >= 身体帧数】才替换；
//   否则保持原名。理由：
//     - 引用型节点 → 加载出空 canvas → MCS 整单拦截 → 该动作武器整个消失；
//     - 帧数不足 → 多出的身体帧没有武器画面 → MCS 剔除该帧 → 动作变短/闪断。
//   保持原名时武器层沿用上一式贴图，实测观感正常（09-24 用户确认）。
// ============================================================================
struct DRemapDecision {
    int nKey;
    Ztl_bstr_t* pPick;   // nullptr = 保持原名
};


extern "C" int IsRealDualBladeArmed(void);

// ============================================================================
// [2026-09-24 修复] 剔除"身体 img 里不存在"的攻击动作码。
//   实证：type1 normal 行 = [5,6,7,16,17]，而 17 = stabO2 在这份客户端数据的
//   Character/00002000.img / 00002001.img 里【没有节点】-> 引擎随机抽到它时
//   身体层无动作（只剩武器/残影闪一下，随即回站立）= "前刺那一下动作错位"。
//   只剔除探测不到身体层的码；数据完整时一个都不动（对原生零影响）。
//   注释一律不入日志格式串（避免 %ls 野读），只打动作码，名字可离线查表。
// ============================================================================
// 客户端实际存在的"肤色身体"(skin0=浅色 ... skin5, skin9)。用 stand1 探测一次并缓存。
static const int* ExistingBodyImgs(int* pOutCount) {
    static int s_aImgs[16];
    static int s_nCount = -1;
    if (s_nCount < 0) {
        int n = 0;
        for (int id = 2000; id <= 2010 && n < 16; ++id) {
            if (ProbeImgActionFrames(id, L"stand1") > 0) {
                s_aImgs[n++] = id;
            }
        }
        s_nCount = n;
    }
    *pOutCount = s_nCount;
    return s_aImgs;
}

// * [2026-09-24] 原实现只查 2000/2001 且"有一个就算有"(||) ---- 这是错的：
//   body img 是按【肤色】分文件的(skin0=00002000.img 浅色, skin1=00002001.img ...)，
//   于是"存在于 2001、缺失于 2000"的码会被放行 -> 浅色肌肤角色播到它就
//   "闪一下残影 / 动作错位 / 立刻立正"(身体层取不到节点, 动作立刻结束)。
//   改成"必须在**每个存在的肤色身体**里都有"，任何肤色都不会踩到缺失码。
static bool BodyActionUsableOnAllSkins(const wchar_t* pName, int* pOutFirstMissingImg) {
    int n = 0;
    const int* pImgs = ExistingBodyImgs(&n);
    if (n <= 0) {
        return true;    // 数据未就绪(探测不到任何身体) -> 不动手, 保持原样
    }
    for (int i = 0; i < n; ++i) {
        if (ProbeImgActionFrames(pImgs[i], pName) <= 0) {
            if (pOutFirstMissingImg) {
                *pOutFirstMissingImg = pImgs[i];
            }
            return false;
        }
    }
    return true;
}

template <typename RowT>
static int DropBodyMissingCodes(RowT& row, const char* pTbl, int nRow, int nType,
                                const char* pKind) {
    const int nCap = static_cast<int>(sizeof(row.aCodes) / sizeof(row.aCodes[0]));
    int nOut = 0;
    int nDrop = 0;
    for (int i = 0; i < row.nCount && i < nCap; ++i) {
        const int c = row.aCodes[i];
        const wchar_t* pNm = (c >= 0 && c < kNewTableCount)
            ? PeekEntryName(&g_newTable[c]) : nullptr;
        int nMissImg = -1;
        if (pNm && BodyActionUsableOnAllSkins(pNm, &nMissImg)) {
            row.aCodes[nOut++] = c;
        } else {
            ++nDrop;
        }
    }
    row.nCount = nOut;
    for (int i = nOut; i < nCap; ++i) {
        row.aCodes[i] = 0;
    }
    return nDrop;
}

static void ScanAndDropBodyMissingCodes() {
    int nDrop = 0;
    int nRows = 0;
    for (int r = 0; r < kStockAttackTypes * 2; ++r) {
        const int nType = r / 2 + 1;
        const char* pKind = (r % 2) ? "skill" : "normal";
        nDrop += DropBodyMissingCodes(g_wpnMelee[r], "melee", r, nType, pKind);
        nDrop += DropBodyMissingCodes(g_wpnShoot[r], "shoot", r, nType, pKind);
        nDrop += DropBodyMissingCodes(g_wpnMagic[r], "magic", r, nType, pKind);
        ++nRows;
    }
}

// ============================================================================
// [2026-09-24 诊断 7] 表项名字 vs 引擎原表名字（逐项，按字符串）。
//   若第 17 项（应为 stabO2）名字与引擎原表不同 -> 引擎按错名字加载 -> 身体层
//   必然取不到 -> "攻击闪一下/动作错位/立刻立正"。这是"搬运/重建表"那条线的嫌疑。
//   只读；所有字符串先过 IsBadStringPtrW 再上 %ls。
// ============================================================================


// [2026-09-24 修复] D 系列动作名判定（用于武器层 D->O 重映射的精确条件）。
//   这三个名字只可能由我们装进引擎的 type10 行产生，所以按码判定
//   既精确又不会影响任何原生动作码。

static void __cdecl LoadItemAction_Remap(int nCode, int a1, int nImgId, void* pArr,
                                         int a4, int a5, int a6) {
    // [2026-09-25] 本钩子现在【只做只读探测】。
    //   历史：2026-09-24 这里曾把武器层的动作名"整式换成 O 动作"（D->O 重映射）来绕开
    //   "武器 img 里没有 D 节点"。那是错的 -- 换名只能给武器层 3 帧 / 顺序 0,1,2 的画面，
    //   而身体是 4 帧 / 顺序 0,2,1 + swingOF/3，帧序对不上，主刀就会被贴到不对应的手位
    //   （脱手）。换名代码已于 2026-09-25 删除；下面只保留探测。
    //   正确做法（数据侧）：武器 img 带 D 三式的【真帧】、帧序与身体 D 引用表 1:1
    //   （`imgpatch --makeact` 生成，0133*/0134* 全族已铺）；契约校验见 dualblade.cpp 的 [WpnContract]。
    const bool bWeaponImg = (nImgId >= 1300000 && nImgId < 1400000);
    // * [2026-09-24 加日志] 物品层"这个动作节点到底有没有、几帧"。
    //   为什么要它：新手号挥砍时 MCS 守卫报 "count 4 -> 2 (dropped 2 empty-canvas frames)"
    //   ---- 物品层有 2 帧是空画布（loader 因缺节点给不出帧）。要定位就必须知道
    //   是哪件装备(img)、哪个动作名缺节点。这里按 (img,动作码) 只记一次，最多 64 行。
    //   frames=-1 = 该 img 上没有这个节点(或不是真帧) -> loader 会给出空画布帧。
    // * [2026-09-25] 这是【只读】探测（只做 WZ 查询 + 打日志，不写引擎）。
    //   开关已全部删除：对所有职业无条件跑（按 img+码 只打一次，最多 64 行）。
    if (bWeaponImg && g_bRelocated && nCode >= 0 && nCode < kNewTableCount) {
        static int s_aSeen[64] = {};
        static int s_nSeen = 0;
        const int nKey = (nImgId << 8) ^ (nCode & 0xFF);
        bool bDup = false;
        for (int i = 0; i < s_nSeen; ++i) {
            if (s_aSeen[i] == nKey) {
                bDup = true;
                break;
            }
        }
        if (!bDup && s_nSeen < 64) {
            s_aSeen[s_nSeen++] = nKey;
            // * 名字只用一次去探测帧数，绝不放进日志格式串：
            //   万一该指针无效，%ls 会在格式化时读野地址（本轮就是因此崩过一次）。
            const wchar_t* pNm = PeekEntryName(&g_newTable[nCode]);
            const int nF = pNm ? ProbeImgActionFrames(nImgId, pNm) : -2;
            // ** [2026-09-24 普攻定位] 同时报【身体层】同一动作的帧数。
            //   普攻"播两遍、非常快"的机制：武器层帧数 < 身体层帧数时，合并阶段
            //   缺武器画布的那几帧被剔（MCS 守卫早先自己打的
            //   "count 4 -> 2 (dropped 2 empty-canvas frames)"）→ 动作长度砍半 →
            //   看起来就是飞快地打了两下。要判定必须两个数都有：
            //   weaponFrames < bodyFrames 就是这条机制成立。
            int nBody = -2;
            if (pNm) {
                const int aBodyImgs[2] = { 2001, 2000 };   // 角色皮肤优先，再模板
                for (int qi = 0; qi < 2 && nBody < 0; ++qi) {
                    nBody = ProbeImgActionFrames(aBodyImgs[qi], pNm);
                }
            }
            const char* pNote = (nF < 0)
                ? "   <-- MISSING on this img (loader -> empty canvas)"
                : ((nBody > 0 && nF < nBody)
                       ? "   <-- weapon layer SHORT than body (frames get dropped)"
                       : "");
            // * [2026-09-25] 上一版这里把 nF/nBody/pNote 算完就扔了 ---- 等于没有日志，
            //   双刀挥刀"武器消失"时完全看不到物品层有没有帧。补回（按 img+码 只打一次）。
            LOG_INFO("[WpnLayer] img=%d code=%d weaponFrames=%d bodyFrames=%d%s",
                     nImgId, nCode, nF, nBody, pNote);
        }
    }
    g_origLoadItemAction(nCode, a1, nImgId, pArr, a4, a5, a6);
}

bool InstallItemActionNameRemap() {
    // load_item_action: mov eax, offset loc_A776BA / call __EH_prolog / sub esp,0E0h / push ebx...
    static const char* kPattern = "B8 BA 76 A7 00 E8 ?? ?? ?? ?? 81 EC E0 00 00 00 53 56 33 DB 57";
    auto* p = static_cast<unsigned char*>(GetAddressByPatternQuiet(nullptr, kPattern));
    if (!p) {
        LOG_WARN("[ActionTable] load_item_action pattern not found, item-layer probe skipped", 0);
        return false;
    }
    g_origLoadItemAction = reinterpret_cast<fnLoadItemAction>(p);
    ATTACH_HOOK(g_origLoadItemAction, LoadItemAction_Remap);
    LOG_INFO("[ActionTable] load_item_action PROBE hook @0x%08X (read-only; reports item-layer frame counts)",
             static_cast<unsigned>(reinterpret_cast<uintptr_t>(p)));
    return true;
}

// [2026-09-24] 供其它模块查询：扩展动作码 nCode 的"第一段引用"指向的原生动作码。
//   用途：攻击范围 rect 表（MELEEATTACKAFTERIMAGE+16，48 字节/动作，只有 162 项）
//   对 162+ 是表外/未初始化，引擎原本只能回退默认 ±40；用原生兄弟码去取才拿得到真范围。
//   返回 <0 表示该码没有可用引用。
// 攻击动作名前缀白名单（来自原生 162 项真名 dump）。
//   为什么需要它：扩展动作第一段引用的常常是 alert/stand 这类【非攻击】动作，
//   它们在武器 afterimage 的 rect 表里是全 0（没有攻击范围），走它们照样回退 ±40
//   （日志里 163 -> native 4(alert) / 177 -> native 15(swingPF) 后面紧跟的那 4 条
//    "bad TSecType triple" 就是这种）。优先挑攻击动作，范围才是真的。
bool ActionTable_IsAttackActionName(const wchar_t* pName) {
    static const wchar_t* const kPrefix[] = {
        L"swing", L"stab", L"brandish", L"rush", L"burster", L"shoot",
        L"assaulter", L"savage", L"avenger", L"assassination", L"proneStab",
    };
    if (!pName) {
        return false;
    }
    for (const wchar_t* p : kPrefix) {
        if (_wcsnicmp(pName, p, wcslen(p)) == 0) {
            return true;
        }
    }
    return false;
}

// 原生动作码 -> 名字（仅用于日志/判名前缀；<0 或越界返回 nullptr）
const wchar_t* ActionTable_StockName(int nCode) {
    if (nCode < 0 || nCode >= kStockCount) {
        return nullptr;
    }
    return PeekEntryName(&g_newTable[nCode]);
}

int ActionTable_FindNativeSource(int nCode) {
    if (g_nRegistered <= 0 || nCode < kStockCount ||
        nCode >= kStockCount + g_nRegistered) {
        return -1;
    }
    const ACTIONDATA& e = g_newTable[nCode];
    if (!e.pPiece || e.nPieced <= 0) {
        return -1;
    }
    // 引用项布局 {nCode, nFrame, ...}，每项 32 字节（见 RefFrameCopyParams）
    const int* pItems = reinterpret_cast<const int*>(e.pPiece);
    int nFirst = -1;
    for (int i = 0; i < e.nPieced && i < 64; ++i) {
        const int nRef = pItems[8 * i];
        if (nRef < 0 || nRef >= kStockCount) {
            continue;
        }
        if (nFirst < 0) {
            nFirst = nRef;
        }
        if (ActionTable_IsAttackActionName(PeekEntryName(&g_newTable[nRef]))) {
            return nRef;          // 优先攻击动作（非攻击动作的 rect 表项是 0）
        }
    }
    return nFirst;
}

// 供其它模块（dualblade.cpp 的残影名替换）查询：注册过的自定义动作码。
// 必须先跑过 ActionTableExpand_Prepare（注册完成）才有正确结果，未注册返回 -1。
// * [2026-09-28] 对外入口：其它模块（bombthrow.cpp 的双刀投掷技能）需要触发一次
//   "自定义动作码注入"（跟 melee 路由里 MarkPendingAction 的效果一致）。
void ActionTableExpand_MarkPendingAction(int nActionCode) {
    MarkPendingAction(nActionCode);
}

// [2026-09-29] 给"蓄力释放"路径用：按 skillId 查 kSkillMap -> 动作码 -> 开播。
//   为什么需要：PrepReleaseCave 把原生"施法->映射动作"整段替换掉了（直接从 cave 跳
//   TryDoingMeleeAttack），于是终极斩 4341002 / 怪物炸弹 4341003 蓄满松手后
//   **只有伤害、没有出招动画**（日志里从来没有 "skill 4341002 -> action code 175"）。
//   在这里复用同一套映射逻辑，补回那一步。
// [2026-10-09] 只读取值：返回该技能对应的扩展动作码（解析不到返回 -1）。
//   给 prep-release 的 cave 用：调 CAvatar::vtbl[5](avatar, code, 100, 0) 把动作挂上身，
//   否则 TryDoingMeleeAttack 发包时读到的"当前动作"是 0（正常技能是 164/166/177）。
extern "C" int ActionTableExpand_ResolveSkillActionCode(int nSkillId) {
    if (nSkillId <= 0) {
        return -1;
    }
    for (int i = 0; i < kSkillMapCount; ++i) {
        if (kSkillMap[i].skillId == nSkillId) {
            return ResolveActionCode(kSkillMap[i].actionIndex);
        }
    }
    return -1;
}

extern "C" void ActionTableExpand_ArmSkillAction(int nSkillId) {
    if (nSkillId <= 0) {
        return;
    }
    for (int i = 0; i < kSkillMapCount; ++i) {
        if (kSkillMap[i].skillId == nSkillId) {
            const int nAction = ResolveActionCode(kSkillMap[i].actionIndex);
            if (nAction >= 0) {
                LOG_INFO("[ActionTable] skill %d -> action code %d (prep-release)", nSkillId, nAction);
                MarkPendingAction(nAction);
            }
            return;
        }
    }
}


int ActionTableExpand_FindNewActionCode(const wchar_t* pName) {
    if (!pName || !*pName) {
        return -1;
    }
    for (int i = 0; i < kNewActionCount; ++i) {
        if (_wcsicmp(kNewActionNames[i], pName) == 0) {
            return (i < g_nRegistered) ? (kStockCount + i) : -1;
        }
    }
    return -1;
}

// 步骤 3：Init 之后调用 ---- 校验新项可用性并收缩注册数（此后技能路由才会返回码）
void ActionTableExpand_AfterInit() {
    // * 已删除 load_item_action 的"D->O 名字映射"：
    //   它是"按动作名去各 img 取节点"的入口，但会连 00012000.img/披风/上衣/鞋 一起换，
    //   这些 img 只有 D 没有 O → 取不到节点 → 身体/装备缺帧消失。
    //   而且普攻本来就不该用 D 系列（见 kExtraWeaponAttacks 的说明：普攻=O 系列，
    //   D 系列是技能姿势，只在皮肤和残影数据里）。
    // ** [2026-09-24 收口] 已撤掉 InstallUpdateProbe()。
    //   它把 CAvatar::Update 的入口指令(0x004522A6, mov eax,imm32)直接改写为
    //   JMP 到自己的采样 cave ---- 机制上【不是只读】：CAvatar::Update 是所有角色
    //   共用的每帧热路径，每帧每 avatar 都会跳进 cave 跑一遍采样，且没有任何
    //   条件判定（avatar.cpp 自己在同一函数里另有 2 处 PatchJmp）。
    //   采样数据早已拿到，留着只有风险没有收益；函数体保留但不安装。
    //   InstallUpdateProbe();
    // [2026-09-19 23:0x] 只读探针：确认扩展码是否走到 PAL 的加载路径
    if (!g_bRelocated || g_nRegistered <= 0) {
        return;
    }
    LOG_INFO("[ActionTable] after Init: registered=%d (expect totalDelay>0 && piece!=0)",
             g_nRegistered);
    ValidateAfterInit();
    // * [2026-09-24] 可用性已填好 -> 之后建/重建动作行时按"真的能播"过滤，
    //   并重建一次武器攻击动作行（普攻/技能行），把没建出帧的码踢出去。
    g_bUsableKnown = true;
    RebuildWeaponAttackRows();
    ScanAndDropBodyMissingCodes();
    BuildCodeSkinFrameCache();
    // ** [2026-09-23 修复] 补回丢失的安装点：装备 img 的 D 系列 -> O 系列 名字重映射。
    //   病因：普攻行(type 10) = { swingD1, swingD2, stabD1 }（见 kExtraWeaponAttacks）。
    //   皮肤 00002000.img 有这些 D 姿势，但【武器 img 里没有 D 系列节点】----而
    //   load_item_action 是"按动作名去各 img 取节点"，取不到就没有武器帧
    //   => 挥砍动画退化（实测：动作播两遍、非常快、鬼畜）。
    //   LoadItemAction_Remap 现在只做只读探测（换名已于 2026-09-25 全部删除，不再改引擎数据）。
    //   （函数定义在本文件靠后位置，此处调用正好；本文件 2678-2679 的注释原本就是这么写的。）
    InstallItemActionNameRemap();
    BuildRefFrameTable();
    // * 帧数据就绪后：统一补填扩展数组（cave A/B/C/D 的 162+ 槽）
    PrefillExtArrays();
    LOG_INFO("[ActionTable] final usable action codes: %d..%d",
             kStockCount, kStockCount + g_nRegistered - 1);
}
