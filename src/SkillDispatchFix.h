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
//   buff   -> statChange 处理段            (0x969284)
//   summon -> 召唤物处理                    (0x9689DF)
//   jump   -> DoActiveSkill_BoundJump      (0x96897A)
// 未注册技能完全保留原行为（原 jg/jz 分支语义被精确恢复，不影响任何既有技能）。
//
// 后续添加新职业/五转技能，只需调用 RegisterSkillDispatch 注册即可，无需再碰
// DoActiveSkill 内部逻辑。定位全部特征码化，无硬编码 RVA。
// ============================================================

enum SkillDispatchType {
    kDispMelee   = 0,  //  近战攻击（刀/剑/枪等物理攻击）
    kDispMagic   = 1,  // ? 魔法攻击
    kDispShoot   = 2,  // ? 远程射击（弓箭/子弹）
    kDispBuff    = 3,  //  增益/变身（持续 buff，statChange）
    kDispSummon  = 4,  //  召唤物
    kDispJump    = 5,  // λ 位移/跳跃
    kDispTypeMax = 6,
};

// 注册技能：把客户端不认识的新技能 ID 接入原生施放路径。
// 可在 AttachSkillDispatchFix() 之前或之后调用；同一技能重复注册会更新分类。
// 返回 false 表示参数非法或注册表已满。
bool RegisterSkillDispatch(int skillId, SkillDispatchType type);

// ============================================================
// 影子动作层框架（Shadow Layer Framework）— 通用，技能无关
//
// 客户端动作层数组（CAvatar+0x4F0）编译期固定 162 层，动作码 162-194
// 越界。本框架把"扩展动作码"的层数据放到独立影子堆，写端/读端重定向
// 到影子堆，不碰 CAvatar 原 162 层、不抬对象上限。
//
// 技能模块（双刀/五转等）只需：
//   1. RegisterShadowRange(first, last, imgName) 注册自己的扩展动作码区间
//   2. 在自己的 PrepareActionLayer 拦截点里对影子码调用
//      ShadowPrepareActionLayer(pAvatar, code) 替代原函数
// 框架不感知任何具体技能，纯按码段工作。
// ============================================================
void RegisterShadowRange(int nFirst, int nLast, const wchar_t* imgName); // ? 注册扩展动作码区间（可多次，自动合并/扩容）
bool IsShadowActionCode(int nCode);                      //  码是否落在已注册区间
unsigned char* ShadowLayerBase(int nCode);               // ? 影子层基址（含 OTA 偏移由调用方处理）
// 写端：为扩展动作码准备动作层（从 imgName 加载帧到影子层 ZArray）。
// pAvatar 为 CAvatar*。调用时机 = PrepareActionLayer 拦截点。
bool ShadowPrepareActionLayer(void* pAvatar, int nCode);
// [2026-08-28] 写入动作码 nCode 第 nFrame 引用的 WZ 真实 delay（Update 0x452CCF 读），
// 由 FillDualBladeFrameArray 在加载双刀动作帧时调用，动画节奏对齐 WZ 帧延迟。
// [2026-09-01] 扩展了双刀**原码范围**码（g_dualActionBase+0..32 实际地址 129 ->
// 146 stabD1 / 147 swingD1 / 148 swingD2）。这些码不在影子动作 162-194 内，而实际
// 走一行就 return，WZ delay 一直没写进去 -> 4 帧内几十次重复刷新（"打到一下/武器全"）
void ShadowSetFrameDelay(int nCode, int nFrame, int nDelay);
// 取双刀原码范围的 nCode 的 delay 指针（被 CAvatar::PrepareActionLayer 回写时读）
// 原码的 +0xC。若为双刀码返回 nullptr。
void* DualDelayTableForCode(int nCode);
// 读端：安装 Update 帧层/主帧推进段重定向（物理 cave，代码在本模块）。
void AttachShadowLayerUpdate();

// [2026-08-30] 当前活跃的影子动作码：GetOneTimeAction 返回 162-194 时，
// itemeff.cpp 记录，用于擦除影子层。
//
// 防止在Update 0x452800 处的"frame >= size 动画结束"被触发时，
//   0x45281e push 1 / 0x452822 call ClearActionLayer
// 而硬编码层码 code=1 的层，表示清除当前播放的层。原码 0-161 的层不受影响
// （在本地 CAvatar 内、可被统一清理），而影子层 162-194 位于独立影子堆，
// 常规路径永远清不掉 -> 渲染卡停在影子层最后一帧 -> 角色透明、不再站定。
// ClearActionLayer_hook 收到「影子码」时，用该值擦除对应影子层。
// -1 = 当前无活跃影子动作
extern int g_activeShadowCode;

// 安装公共补丁（进程启动时调用一次，见 AttachClientHooks）。
void AttachSkillDispatchFix();
