#pragma once
#pragma warning(disable: 4819)
#include "debug.h"
#include "skillgate/skillgate.h"
#include <type_traits>
#include <map>

class CInPacket;   // 前置声明；DamageSkin_HandleInbound 以指针方式使用，无需包含 wvs/packet.h

#define ATTACH_HOOK(TARGET, DETOUR) \
    AttachHook(reinterpret_cast<void**>(&TARGET), CastHook(&DETOUR)) ? (LOG_INFO("ATTACH_HOOK - Successfully attached %s at 0x%08X", #DETOUR, TARGET), true) : (LOG_ERROR("ATTACH_HOOK - Failed to attach detour function \"%s\" at target address : 0x%08X.", #DETOUR, TARGET), false)

#define MEMBER_AT(T, OFFSET, NAME) \
    __declspec(property(get = get_##NAME, put = set_##NAME)) T NAME; \
    __forceinline const T& get_##NAME() const { \
        return *reinterpret_cast<const T*>(reinterpret_cast<uintptr_t>(this) + OFFSET); \
    } \
    __forceinline T& get_##NAME() { \
        return *reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(this) + OFFSET); \
    } \
    __forceinline void set_##NAME(const T& value) { \
        *reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(this) + OFFSET) = const_cast<T&>(value); \
    } \
    __forceinline void set_##NAME(T& value) { \
        *reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(this) + OFFSET) = value; \
    }

#define MEMBER_ARRAY_AT(T, OFFSET, NAME, N) \
    __declspec(property(get = get_##NAME)) T(&NAME)[N]; \
    __forceinline T(&get_##NAME())[N] { \
        return *reinterpret_cast<T(*)[N]>(reinterpret_cast<uintptr_t>(this) + OFFSET); \
    }

#define MEMBER_HOOK(T, ADDRESS, NAME, ...) \
    inline static auto NAME = reinterpret_cast<T(__thiscall*)(void*, __VA_ARGS__)>(ADDRESS); \
    T NAME##_hook(__VA_ARGS__);

#define TO_UINTPTR(VALUE) ((uintptr_t)(VALUE))

#define TO_PVOID(VALUE) ((void*)(VALUE))


// called in injector.cpp -> DllMain
void AttachSystemHooks();

// called in system.cpp -> SetUnhandledExceptionFilter_hook
void AttachClientBypass();
void AttachClientInlink();
void AttachStringPoolMod();
void AttachResManMod();
void AttachAvatarDataMod();
void AttachItemEffectMod();
void RebuildLocalAvatar();   // 触发本机玩家 Avatar 全量重建（动漫皮肤加载期 img 替换）
void AttachResolutionMod();
void PatchBossHPBar(int nScreenWidth);
void AttachMobHpTagMod();          // Boss 血条数值显示
void AttachToolTipMod();
void AttachIconIconMod();
void AttachTempStatMod();
void AttachQuestSubJobMod();
void DbgBuff_HandleThornsCrit(CInPacket* pPacket); // 荆棘(4341007) 暴击真值(0x371A)，我们自己消费
void DbgBuff_HandleOwlSpiritDeath(CInPacket* pPacket); // 猫头鹰之灵(4331003) 伤害奖励(0x371B)，我们自己消费
void FinalCut_HandleState(CInPacket* pPacket); // 终极斩(4341002) 限时伤害增益(0x371C)，我们自己消费
int  GetFinalCutValue();                        // 当前生效的终极斩加成%(0 = 无)，供显示侧使用
void FinalCut_NoteAttackSkill(int nSkillId);    // 记录本次攻击的技能(发包 0x2C 时)
void AttachMapInfoToolTip();
void AttachClientSocketProcessMod();
void AttachQuickLoginMod();
void AttachDailyCheckinMod();
void RecenterDailyCheckinWindow();   // call after resolution change to keep the window centred
void AttachCheckinBtnMod();          // status-bar check-in button
void AttachCashShopBtnMod();         // left-side cash-shop button
void AttachF12test();
void AttachDamageSkinMod();          // damage skin (render + picker + net)
void DamageSkin_HandleInbound(CInPacket* p);  // inbound 0x170..0x173 dispatcher
void AttachSixRingsMod();          // 六戒(戒5/戒6)
void AttachSkillDispatchFix();     // 新技能施放路由公共补丁（双刀/五转等新 ID 段技能绕过硬编码分类）
void AttachActionTableExpand();     // 动作表扩容：搬表 + 扩容到 N 项 + ACTIONINFO 映射 + 技能路由
void ActionTableExpand_Prepare();   // 必须在 CActionMan::Init 之前调用（bypass.cpp）
void ActionTableExpand_AfterInit(); // 必须在 CActionMan::Init 之后调用（bypass.cpp）
void AttachLoadItemActionTrace();  // [debug] load_item_action@0x412929 调用追踪(动作码+imgID)
void AttachDualBladeMod();         // 暗影双刀 创建入口解锁
void AttachUIUserInfoDetail();      // 其他玩家装备属性面板
void AttachChatEmoticonMod();       // 聊天表情包（聊天框表情按钮 + 选择面板 + 头顶动画）
void ChatEmoticon_HandleInbound(CInPacket* p);  // 聊天表情包 inbound(0x3733)
void ChatEmoticon_Update();         // 每帧 tick（bypass.cpp 调用）
void SetItem_HandleInbound(CInPacket* p);    // 套装加成 inbound(0x175/0x176/0x179)
void UserInfoEx_HandleInbound(CInPacket* p); // 其他玩家装备真实属性 inbound
void SetAllowViewEquip(bool b);   // 服务端下发"是否允许他人查看装备属性"状态(0x3718)
bool IsAllowViewEquip();          // 当前本地开关状态，供 UI 初始化勾选框

// 套装加成状态：供 tooltip 与套装框 hook 读取（内容来自 0x175/0x176）
int  GetSetItemFinalDamage();                   // 套装最终伤害%；0 表示无
int  GetSetBonusDamageSkin();                   // 套装赋予的伤害皮肤 id；0 表示未覆盖
const std::string& GetSetItemSkillBonusText(int setId); // setId -> 套装技能加成文字

// set item bonus on-demand pull (0x177) and enable gating
void RequestSetItemBonus(int setId);   // ask server for one set's bonus (deduped)
bool IsSetItemEnabled(int setId);      // true if set is enabled (server WZ roster); disabled sets are not drawn
bool IsSetItemKnownDisabled(int setId);// true only if server state received AND set is disabled (hide whole panel)
void SetItem_RedrawActivePanel();      // redraw the active set panel in place after a 0x176 response

// Exposed helpers for the check-in button (implemented in dailycheckin.cpp)
bool IsDailyCheckinReady();
int  GetDailyCheckinClaimableDay();  // returns 1..28 if there's a claimable day, 0 if cooldown, -1 if state not ready
int  GetDailyCheckinCurrentDay();
void OpenDailyCheckinWindow();      // sends REQ_OPEN, server replies with snapshot -> window opens
bool IsDailyCheckinWindowOpen();   // true if the window currently visible
void CloseDailyCheckinWindow();    // destroy the window instance
void ToggleDailyCheckinWindow();

// [2026-09-23] v95 avatar-type summoned objects (src/summoned/summoned_avatar.cpp).
// A summon that carries an AvatarLook is rendered as a clone of its caster instead of
// Skill.wz frames; the Dark Blade puppet 4341006 is exactly such a summon.
void AttachSummonedAvatarMod();    // open if closed, close if open (for button toggle)

// [2026-09-28] 双刀投掷类技能：闪光弹 4321002 / 怪物炸弹 4341003（src/bombthrow.cpp）。
// v83 客户端自带完整"弹体技能"通道（枪手投掷雷/夜行者毒雷），本模块把这两个 id 接进去：
// 蓄力(keydown) -> 松手走原生扔弹体(0x95EFC5) -> 发 opcode 109(0x6D) + 本地创建 CGrenade。
void AttachBombThrowMod();
inline void AttachClientHooks() {
    AttachClientBypass();
    AttachClientInlink();
    AttachStringPoolMod();
    AttachResManMod();
    AttachAvatarDataMod();
    AttachItemEffectMod();
    AttachResolutionMod();
    AttachToolTipMod();
    AttachIconIconMod();
    AttachTempStatMod();
    AttachMapInfoToolTip();
    AttachClientSocketProcessMod();
    AttachQuickLoginMod();
    AttachDailyCheckinMod();
    AttachCheckinBtnMod();
    AttachCashShopBtnMod();
    AttachF12test();//F12 测试功能
    AttachDamageSkinMod();
    AttachSixRingsMod();
    AttachDualBladeMod();       // 暗影双刀 创建入口解锁
    AttachSummonedAvatarMod();  // v95 avatar-type summons (puppet = clone of caster)
    AttachBombThrowMod();       // 双刀投掷技能（闪光弹/怪物炸弹）接入原生弹体通道
    AttachSkillGateMod();    // 技能白名单统公共模块（src/skillgate/，不绑定职业）（动作表注入延迟到 CWvsApp::SetUp 之后，见 bypass.cpp）
    AttachSkillDispatchFix();   // 新技能施放路由公共补丁（在职业模块注册之后安装，日志可见注册数量）
    AttachActionTableExpand();  // 动作表扩容（代码空间补丁；表搬迁在 bypass.cpp 的 Init 之前）
    AttachLoadItemActionTrace();   // [debug] 动作加载追踪
    AttachUIUserInfoDetail();
    AttachMobHpTagMod();//Boss 血条数值显示
    AttachChatEmoticonMod();   // 聊天表情包（只做一次性地址自检，无 hook）
    //伤害皮肤
}


template <typename T>
constexpr auto CastHook(T fn) -> void* {
    union {
        T fn;
        void* p;
    } u;
    u.fn = fn;
    return u.p;
}

bool AttachHook(void** ppTarget, void* pDetour);

void* VMTHook(void* pInstance, void* pDetour, size_t uIndex);

void* GetAddress(const char* sModuleName, const char* sProcName);

void* GetAddressByPattern(const char* sModuleName, const char* sPattern);

// 与 GetAddressByPattern 相同，但特征码找不到时返回 NULL 且不弹模态错误框（用于可优雅跳过的可选补丁）
void* GetAddressByPatternQuiet(const char* sModuleName, const char* sPattern);

void PatchMemory(void* pAddress, void* pValue, size_t uSize);

void PatchAllByPattern(void* pStart, void* pEnd, const char* sPattern, void* pValue, size_t uSize);


template <typename T>
void Patch1(T pAddress, unsigned char uValue) {
    PatchMemory(TO_PVOID(pAddress), &uValue, sizeof(uValue));
}

template <typename T>
void Patch4(T pAddress, unsigned int uValue) {
    PatchMemory(TO_PVOID(pAddress), &uValue, sizeof(uValue));
}

template <typename T>
void PatchStr(T pAddress, const char* sValue) {
    PatchMemory(TO_PVOID(pAddress), TO_PVOID(sValue), strlen(sValue));
}

template <typename T, typename U>
void PatchNop(T pAddress, U pDestination) {
    size_t uSize = TO_UINTPTR(pDestination) - TO_UINTPTR(pAddress);
    void* pValue = malloc(uSize);
    memset(pValue, 0x90, uSize);
    PatchMemory(TO_PVOID(pAddress), pValue, uSize);
    free(pValue);
}

template <typename T, typename U>
void PatchJmp(T pAddress, U pDestination) {
    Patch1(pAddress, 0xE9);
    Patch4(pAddress + 1, TO_UINTPTR(pDestination) - TO_UINTPTR(pAddress) - 5);
}

template <typename T, typename U>
void PatchCall(T pAddress, U pDestination, size_t uSize = 5) {
    if (uSize < 5) {
        ErrorMessage("Cannot PatchCall at 0x%08X with uSize = %d", TO_UINTPTR(pAddress), uSize);
        return;
    }
    Patch1(pAddress, 0xE8);
    Patch4(pAddress + 1, TO_UINTPTR(pDestination) - TO_UINTPTR(pAddress) - 5);
    if (uSize > 5) {
        PatchNop(pAddress + 5, pAddress + uSize);
    }
}

template <typename T>
void PatchRetZero(T pAddress) {
    PatchStr(pAddress, "\x33\xC0\xC3");
}

template <typename T, typename U>
void CodeCave(T pAddress, U pDestination, size_t uSize) {
    if (uSize < 5) {
        ErrorMessage("CodeCave: uSize must be at least 5 bytes");
        return;
    }
    PatchNop(pAddress, pAddress + uSize);
    PatchJmp(pAddress, pDestination);
}

template <typename T>
void FillBytes(T pAddress, unsigned char uValue, size_t uSize) {
    if (uSize == 0) {
        return;
    }
    void* pValue = malloc(uSize);
    if (pValue != NULL) {
        memset(pValue, uValue, uSize);
        PatchMemory(TO_PVOID(pAddress), pValue, uSize);
        free(pValue);
    }
}
