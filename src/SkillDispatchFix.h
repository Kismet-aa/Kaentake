#pragma once

// ============================================================
// SkillDispatchFix - 公共「新技能施放路由」模块
//
// v83 客户端 CUserLocal::DoActiveSkill 内部用一长串硬编码 if/else 对技能 ID
// 分类施放路径。本版本不存在的技能（暗影双刀 43xxxx、五转 1xxxxxx 等新 ID 段）
// 不在任何 case 中 -> 落 default 分支 -> 直接 return，技能根本放不出来。
//
// 本模块在 DoActiveSkill 的分支判定点 (0x96792A, `jg loc_9682A1`) 插入一次
// CodeCave：注册过的技能按类型重定向到客户端原生施放路径
//   melee  -> DoActiveSkill_MeleeAttack    (0x9690AE)
//   magic  -> DoActiveSkill_MagicAttack    (0x96928B)
//   shoot  -> DoActiveSkill_ShootAttack    (0x9690E9)
//   buffSelf -> statChange flag=1 (push 1) (0x967B6F)
//   buffParty-> statChange flag=2 (push 2) (0x969284)
//   prepare -> DoActiveSkill_Prepare       (0x969229)
//   summon -> 召唤物处理                    (0x9689DF)
//   jump   -> DoActiveSkill_BoundJump      (0x96897A)
// 未注册技能完全保留原行为（原 jg/jz 分支语义被精确恢复，不影响任何既有技能）。
//
// 后续添加新职业/五转技能，只需调用 RegisterSkillDispatch 注册即可，无需再碰
// DoActiveSkill 内部逻辑。定位全部特征码化，无硬编码 RVA。
// ============================================================

enum SkillDispatchType {
    kDispMelee     = 0,  //  近战攻击（刀/剑/枪等物理攻击）
    kDispMagic     = 1,  // ? 魔法攻击
    kDispShoot     = 2,  // ? 远程射击（弓箭/子弹）
    kDispBuffSelf  = 3,  //  自身增益（statChange flag=1，push 1 @0x967B6F）
    kDispSummon    = 4,  //  召唤物
    kDispJump      = 5,  // λ 位移/跳跃
    kDispBuffParty = 6,  //  组队增益（statChange flag=2，push 2 @0x969284）
    kDispPrepare   = 7,  //  蓄力技能（DoActiveSkill_Prepare @0x969229，finalCut/monsterBomb）
    kDispTypeMax   = 8,
};

// 注册技能：把客户端不认识的新技能 ID 接入原生施放路径。
// 可在 AttachSkillDispatchFix() 之前或之后调用；同一技能重复注册会更新分类。
// 返回 false 表示参数非法或注册表已满。
bool RegisterSkillDispatch(int skillId, SkillDispatchType type);




// 安装公共补丁（进程启动时调用一次，见 AttachClientHooks）。
void AttachSkillDispatchFix();


// ---- 蓄力技能（Prepare）蓄满后的释放动作分派 ----
// v83 CUserLocal::TryDoingPreparedSkill 内部只认两个原生技能 ID：
//   2111002 -> TryDoingMagicAttack
//   4211001 -> DoActiveSkill_StatChange
// 其余蓄力技能（双刀 4341002 终极斩 / 4341003 怪物炸弹）蓄满后整条分支被丢弃，
// 表现 = 有蓄力动作、无伤害、无发包。
// 本模块接管该 ID 比较链改为表驱动；未注册 ID 完全保持原行为（无动作）。
enum SkillPrepareRelease {
    kPrepNone       = 0,  // 无动作（v83 对未注册 ID 的原生行为）
    kPrepMagic      = 1,  // TryDoingMagicAttack
    kPrepStatChange = 2,  // DoActiveSkill_StatChange
    kPrepMelee      = 3,  // TryDoingMeleeAttack（近战/投掷结算，发包 + 伤害均生效）
};

// 注册蓄力技能蓄满后的释放动作。返回 false 表示参数非法或表已满。
bool RegisterPrepareRelease(int skillId, SkillPrepareRelease mode);

// 安装「蓄力释放分派」补丁（由 AttachSkillDispatchFix 内部调用）。
void AttachPrepareReleaseFix();
