#pragma once

// ============================================================
// skillgate —— 技能白名单统一模块                    [2026-09-20]
//
// 【这个模块干什么】
//   v83 客户端里"技能能不能放出来 / 放出来是什么形态"不是一处决定的,
//   而是散落在十几处【各自独立的硬编码技能 ID 比较】上。每新增一个技能
//   或一种攻击形态, 都要逐张表过一遍; 漏一张的表现就是"按了没反应"或
//   "动作 / 位移 / 特效不对"。
//
//   本模块把这类"按技能 ID 走分支"的代码统一成一个形状:
//       一张静态表 + 一个查表函数 + 一个 cave/detour
//   以后: 新增技能 = 往表里加一行; 新增形态 = 复制一个 .cpp, 改表名与
//         特征码, 在 AttachSkillGateMod() 里加一行调用。
//
// 【统一约定 (每张表都必须遵守)】
//   1) 地址一律特征码定位 (SkillGate_Find), 禁止写死 RVA —— IDA 里的
//      IDB build 与玩家实跑的 exe 常常不是同一个, 写死必翻车;
//   2) 命中后必须做字节校验 (SkillGateByteCheck), 防止特征码撞到别处;
//   3) 装不上只 LOG_WARN 跳过, 绝不弹框、绝不让游戏崩;
//   4) 每张表的 .cpp 头部必须写清"这张表是哪一处的白名单", 并列出它
//      【不是】哪几张表 —— 这些表彼此独立, 改一张不等于改全部。
//
// 【已知白名单地图】(新增表时同步这里)
//   L1 输入层  : Jump 双击                    -> skillgate_doublejump.cpp
//                宏/按键面板 (禁止表)         -> is_able_to_map_macrosys_skill @0x4FB292
//   L2 施放门禁: GetSkillLevel / CheckConsumeForActiveSkill /
//                DoActiveSkill 主分发 jumptable / IsCorrectWeaponType +
//                get_weapon_type              -> dualblade.cpp PATCH A/B
//   L3 处理器  : BoundJump                    -> skillgate_boundjump.cpp
//                Summon 落点距离/门禁            -> skillgate_summon.cpp
//                傀儡/召唤三处名单 (槽位->技能id /
//                   追怪 / 形态动作层)           -> skillgate_puppet.cpp
//                Prepare 入口(蓄力放行)          -> skillgate_preparegate.cpp
//                MeleeAttack / ShootAttack / StatChange

//                                             -> 待补, ID 常量数见盘点表
//   L4 攻击路径: TryDoingMeleeAttack 前冲位移   -> skillgate_rushmove.cpp
//                多目标 gate                  -> sub_766722
//   L5 表现层  : 动作表 / 残影 / AfterImage    -> actiontable_expand.cpp, PATCH S
//
// 【IDA 盘点 (DoActiveSkill 段硬编码技能 ID 常量数)】
//   主分发 211 / MeleeAttack 15 / ShootAttack 10 / StatChange 38 /
//   Prepare 13 / BoundJump 3 / Summon 3 / is_antirepeat_buff_skill 23 /
//   SendSkillCancelRequest 7 / SendSkillUseRequest 3 / IsTeleport 3 /
//   TryDoingPreparedSkill 2
//   ★扫描会漏掉"寄存器比较"形式 (如 4111006 是 mov ebx,4111006; cmp eax,ebx),
//     所以扫描只能当索引, 判定"是不是门禁"必须逐条看跳转目标是不是 return 0。
//
// 【新职业接入: 现状盘点 (2026-09-22)】
//   已经框架化(加技能/加形态 = 改表或加一行):
//     * 本模块 skillgate/   : SkillGateEntry / JobSkillEntry 表 + 查表 + 安装 API
//     * SkillDispatchFix.cpp: RegisterSkillDispatch(skillId, mode) 施放路由(职业无关)
//     * actiontable_expand  : 武器攻击动作表扩容(type 上限 9->20), 加一行即可
//     * dualblade_common.h  : 职业/装备判定入口 —— 名字带 DualBlade, 实质通用,
//                             想接新职业先看这里(尤其是 DualBlade_GetCurrentJob)
//
//   仍然写死在双刀上(接第二个职业时这些要逐个处理):
//     * dualblade.cpp 内: 43x 职业判断 93 处、katara/134 装备判断 73 处、
//       具体技能 ID(4331002 等) 75 处
//     * 影子那套 cave 全是双刀写死:
//         0x951C08 段数翻倍 / 0x7901DD PDamage 影子分支开关 /
//         0x952B1D 逐段累加 + 0x952BCD 发包前上报(0x3713 sub=6)
//     * stringpool.cpp 职业名、dualblade_tab.cpp 技能窗 tab: 都按 43x 写死
//
//   建议: 只有一个职业时**不要**抽象"职业框架" —— 需求不明确, 抽象出来一定是错的。
//   等第二个职业真的来了, 按这个顺序做:
//     1) dualblade_common.h 去 DualBlade 化(改名 Job_*), 并把 kDualBladeAttackType=10
//        换成"职业 -> 攻击类型"的查表
//     2) 上面"已知白名单地图"里标了"待补"的三张表(MeleeAttack / ShootAttack /
//        StatChange)按 SkillGateEntry 形状补出来 —— ID 常量数已在上面的盘点表里
//     3) 再决定影子/动作码那套要不要抽公共
// ============================================================

// 通用表项: ID + 两个自定义参数 (语义由各表在自己的 .cpp 里定义)
struct SkillGateEntry {
    int nSkillId;
    int nParam0;
    int nParam1;
};

// 职业 -> 技能 映射表项 (输入层用, 如"双击跳跃放哪个技能")
struct JobSkillEntry {
    int nJob;
    int nSkillId;
};

// 字节校验项: 命中地址 + nOffset 处的字节必须等于 uValue
struct SkillGateByteCheck {
    int          nOffset;
    unsigned char uValue;
};

// ---- 查表 ------------------------------------------------------------
// 命中返回条目指针, 未命中返回 0
const SkillGateEntry* SkillGate_FindEntry(const SkillGateEntry* pTable, int nCount, int nSkillId);

// 命中返回技能 ID, 未命中返回 0
int SkillGate_FindJobSkill(const JobSkillEntry* pTable, int nCount, int nJob);

// ---- 安装 ------------------------------------------------------------
// 特征码定位 + 可选字节校验; 失败只 LOG_WARN 并返回 0
void* SkillGate_Find(const char* sTag, const char* sPattern,
                     const SkillGateByteCheck* pChecks = 0, int nChecks = 0);

// 在已定位地址装 cave: 原始字节全量比对通过才 CodeCave
bool SkillGate_CaveAt(const char* sTag, void* pAddr,
                      const unsigned char* pOrig, size_t nOrig, void* pCave);

// 跳转目标合法性校验 —— 装 cave 之前算完目标后必须过这一关。
//   CodeCave() = PatchNop(整段刷 0x90) + PatchJmp, 所以被接管区域里的
//   立即数在装完之后读出来全是 0x90909090。曾因此算出野地址跳转目标
//   (rushmove skip=0x9125BEBC / preparegate pass=0x910EA383) 让游戏崩。
//   目标必须落在主模块映像内; 不合法 -> LOG_WARN + 返回 false, 调用方放弃安装。
bool SkillGate_CheckTarget(const char* sTag, DWORD dwTgt);

// 在已定位地址装 detour (Detours AttachHook)
bool SkillGate_HookAt(const char* sTag, void* pAddr, void** ppTarget, void* pDetour);

// ---- 公共小工具 ------------------------------------------------------
// 当前角色职业码。实现转调 DualBlade_GetCurrentJob() —— 那个函数名字带
// DualBlade, 实质是通用的"读 CWvsContext 单例解密出职业", 各表共用。
int SkillGate_GetCurrentJob(void);

// L4 攻击路径: TryDoingMeleeAttack 命中后前冲位移白名单 -> skillgate_rushmove.cpp
void AttachSkillGateRushMove();

// L3 处理器: DoActiveSkill_Prepare 蓄力入口放行白名单 -> skillgate_preparegate.cpp
void AttachSkillGatePrepareGate();

// L3 处理器: 傀儡/召唤三处硬编码名单 -> skillgate_puppet.cpp
//   A 召唤槽位->技能id (sub_765D49, detour)   B "让怪追傀儡"名单 (sub_95ADEC)
//   C 形态/动作层名单 (sub_7A64EB)            ← 均补入 4341006
void AttachSkillGatePuppet();

// L3 处理器: -> 映射(两张表) -> skillgate_dashmap.cpp
//   A 职业 -> 冲刺技能号（钩 CUser::GetDashingSkill）
//   B 引擎问原生冲刺号没学时, 按 A 再查一次（由 GetSkillLevel 钩子调用）
void AttachSkillGateDashMap();
int  SkillGate_DashMap_Level(void* pInfo, void* pCharData, int nSkillId,
                               void** ppEntry, int nRealLevel);

// ---- 统一安装入口 (hook.h 的 AttachClientHooks 里调用) ----------------
void AttachSkillGateMod();
