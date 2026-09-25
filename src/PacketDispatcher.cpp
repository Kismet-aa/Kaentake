#include "pch.h"
#include "hook.h"
#include "wvs/packet.h"
#include "uiDamageRank.h"
#include "cashshopwnd.h"
#include "weather/weather.h"   // Weather_HandleWorldState (LP 0x373D)
#include "weather/lamps.h"     // Lamp_HandlePreviewPacket (LP 0x373F)

namespace beauty { void HandleResponse(CInPacket* p); }
static constexpr unsigned short kBeautyShopOpcode = 0x174;    // BEAUTY_ACTION / BEAUTY_RESULT

// World-map "Players" tooltip reply (LP 0x178), decoded in worldmapinfo.cpp. We route it through
// THIS central inbound dispatcher rather than a separate Detours hook on the heavily-chained
// 0x004965F1 (7+ detours deep), where worldmap's own hook was not reliably firing - the request
// (CP 0x115) reached the server and it replied, but the client never decoded the response.
namespace players { void HandleResponse(CInPacket* p); }
static constexpr unsigned short kWorldMapPlayersReply = 0x178; // LP_WORLD_MAP_PLAYERS
static constexpr unsigned short kDptTrackerOpcode = 0x3714;    // DAMAGE_RANK_TRACKER
static constexpr unsigned short kChatEmoticonOpcode = 0x3733;  // CHAT_EMOTICON (S -> C)
static constexpr unsigned short kBattlestatsOpcode = 0x3719;   // BATTLE_STATS (S -> C)
void BattleStats_HandleInbound(CInPacket* p);
// void __thiscall CClientSocket::ProcessPacket(CClientSocket* this, CInPacket* iPacket)
static auto oriCClientSocketProcessPacket =
    reinterpret_cast<void(__thiscall*)(void*, CInPacket*)>(0x004965F1);

static void __fastcall CClientSocketProcessPacket_hook(
    void* pThis,
    void* /*edx*/,
    CInPacket* iPacket)
{
    if (!iPacket)
    {
        oriCClientSocketProcessPacket(pThis, iPacket);
        return;
    }

    // The opcode sits at the packet's CURRENT offset (m_uOffset), which is NOT guaranteed
    // to be 0 at this detour's entry ?? confirmed by worldmapinfo.cpp's HandleResponse (called
    // from this hook with the offset untouched, it had to switch from SetOffset(2) to
    // SetOffset(entryOff + 2) after decoding garbage) and by every sibling hook on 0x004965F1
    // reading the opcode relative to the saved offset. Peek2Public/Decode all work off m_uOffset,
    // so skipping the opcode means entryOff + 2, never absolute 2. Capture it once for the body-
    // parsing branches below.
    const size_t entryOff = iPacket->GetOffset();
    const unsigned short nType = iPacket->Peek2Public();

    if (nType == kWorldMapPlayersReply)
    {
        players::HandleResponse(iPacket);   // worldmapinfo.cpp resets offset + decodes
        return;                              // ours ?? consume
    }
    if (nType == kDptTrackerOpcode) {
        CUIDamageRank::GetInstance().HandleTrackerPacket(iPacket);
        return; // ours ?? consume
    }
    if (nType == kBeautyShopOpcode) {
        beauty::HandleResponse(iPacket);
        return; // ours - consume
    }
    if (nType >= 0x170 && nType <= 0x173) {
        DamageSkin_HandleInbound(iPacket);   // damage skin (Damage Skin)
        return; // ours - consume
    }
    if (nType == 0x175 || nType == 0x176 || nType == 0x179) {
        SetItem_HandleInbound(iPacket);      // set item bonus (final damage skin + skill bonus)
        return; // ours - consume
    }
    if (nType == 0x3716) {
        UserInfoEx_HandleInbound(iPacket);   // 其他玩家装备真实属性 (USERINFOEX_RESULT)
        return; // ours - consume
    }
    if (nType == 0x3718) {
        iPacket->SetOffset(entryOff + 2);    // skip 2-byte opcode
        SetAllowViewEquip(iPacket->Decode<unsigned char>() != 0); // 服务端下发"是否允许他人查看装备属性"
        LOG_INFO("[EquipView] inbound state = %d", (int)IsAllowViewEquip());
        return; // ours - consume
    }
    if (nType == kCashShopSyncOpcode) {
        iPacket->SetOffset(entryOff + 2);    // skip 2-byte opcode
        CashShopWnd_HandleSync(iPacket);     // 窗口化商城 (CASHSHOP_WINDOW_SYNC)
        return; // ours - consume
    }
    if (nType == 0x373D) {
        Weather_HandleWorldState(iPacket);   // 天气/昼夜世界状态 (handler 内部跳 opcode)
        return; // ours - consume
    }
    if (nType == 0x373F) {
        Lamp_HandlePreviewPacket(iPacket);    // !lamp 预览/落点
        return; // ours - consume
    }
    if (nType == kChatEmoticonOpcode) {
        ChatEmoticon_HandleInbound(iPacket);  // 聊天表情包 (CHAT_EMOTICON)
        return; // ours - consume
    }
    if (nType == kBattlestatsOpcode) {
        BattleStats_HandleInbound(iPacket);   // 战斗统计 mini 面板快照 (handler 内部跳 opcode)
        return; // ours - consume
    }

    if (nType == 0x371A) {   // THORNS_CRIT: 荆棘(4341007) 的暴击真值, 是我们自己的包 => 消费掉
        DbgBuff_HandleThornsCrit(iPacket);
        return;
    }

    if (nType == 0x371B) {   // OWL_SPIRIT_DEATH: 猫头鹰之灵(4331003) 的伤害奖励状态 => 消费掉
        DbgBuff_HandleOwlSpiritDeath(iPacket);
        return;
    }

    if (nType == 0x20) {   // ★ GIVE_BUFF = 0x20 (SendOpcode.java:59; 0x1F 是 STAT_CHANGED)
        // [DbgBuff] GIVE_BUFF: 只读解析并打印(位号/技能/值/时长), **不消费**、不改游标,
        // 之后继续交给客户端原生处理 —— 用来回答"服务端到底发了什么"。
        // (2026-09-22 修正: 原判 0x1F => 分支永不命中, 所以一直没有任何日志。)
        DbgBuff_DumpGiveBuff(iPacket);
    }

    oriCClientSocketProcessPacket(pThis, iPacket); // ours ?? consume
}

// 天气/昼夜 + 风 + 灯 模块注册（AttachWeatherMod 内部已调 Lamps_Attach）。
extern void AttachWeatherMod();
extern void AttachWeatherWindMod();
void AttachWeatherSystemsMod() {
    AttachWeatherMod();
    AttachWeatherWindMod();
}

void AttachClientSocketProcessMod()
{
    ATTACH_HOOK(oriCClientSocketProcessPacket, CClientSocketProcessPacket_hook);}