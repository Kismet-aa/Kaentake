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


// [Diag 2026-09-27] Raw-byte scan of login-stage packets (op<=0x30, len<=4096):
//   does the incoming packet carry a katara (1342xxx) id AT ALL, and what byte
//   precedes it (0x0A = shield slot)?  Pure read, no parse, no server needed.
//   weapon 133xxxx hits act as a calibration (must always be present).
static void ScanLoginPacketForKatara(CInPacket* p, unsigned short nType) {
    if (!p || nType > 0x30) return;
    unsigned char* base = reinterpret_cast<unsigned char*>(p);
    unsigned char* data = *reinterpret_cast<unsigned char**>(base + 0x8);
    unsigned int   off  = *reinterpret_cast<unsigned int*>(base + 0x14);
    unsigned short len  = *reinterpret_cast<unsigned short*>(base + 0xC);
    if (!data || len == 0 || len > 4096) return;
    static int s_n = 0;
    if (s_n >= 40) return;
    for (unsigned int i = off; i + 4 <= len; ++i) {
        unsigned int v = *reinterpret_cast<unsigned int*>(data + i);
        const unsigned int hi = v / 10000;
        if (hi == 133 || hi == 134) {
            ++s_n;
            LOG_INFO("[PktScan] op=%02X len=%u hit@%u val=%u slotByte=%02X",
                     nType, len, i, v, (i > off) ? data[i - 1] : 0);
            if (s_n >= 40) return;
        }
    }
}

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
    // to be 0 at this detour's entry -> confirmed by worldmapinfo.cpp's HandleResponse (called
    // from this hook with the offset untouched, it had to switch from SetOffset(2) to
    // SetOffset(entryOff + 2) after decoding garbage) and by every sibling hook on 0x004965F1
    // reading the opcode relative to the saved offset. Peek2Public/Decode all work off m_uOffset,
    // so skipping the opcode means entryOff + 2, never absolute 2. Capture it once for the body-
    // parsing branches below.
    const size_t entryOff = iPacket->GetOffset();
    const unsigned short nType = iPacket->Peek2Public();

    // [2026-09-27 诊断] "服务端状态下发"(0x3718) / "查看装备响应"(0x3716) 到达探针：
    //   1) 该 opcode 在"当前 offset"（可能被链上其它 detour 推进过）；
    //   2) 同时对比"包开头 offset=0 处"的 opcode —— 若当前 offset 被推进，
    //      路由会读到垃圾而漏掉本包（登录阶段状态下发丢失的疑因）。
    unsigned short nTypeAtZero = nType;
    if (entryOff != 0) {
        iPacket->SetOffset(0);
        nTypeAtZero = iPacket->Peek2Public();
        iPacket->SetOffset(entryOff);
    }
    if (nType == 0x3716 || nType == 0x3718 || nTypeAtZero == 0x3716 || nTypeAtZero == 0x3718) {
        LOG_INFO("[EquipView] pkt-in op=0x%04X atZero=0x%04X entryOff=%u", nType, nTypeAtZero, (unsigned)entryOff);
    }

    if (nType == kWorldMapPlayersReply)
    {
        players::HandleResponse(iPacket);   // worldmapinfo.cpp resets offset + decodes
        return;                              // ours -> consume
    }
    if (nType == kDptTrackerOpcode) {
        CUIDamageRank::GetInstance().HandleTrackerPacket(iPacket);
        return; // ours -> consume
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
    if (nType == 0x3718) {   // [2026-09-27] 0x3716 由上方 UserInfoEx_HandleInbound 消费，此分支只处理状态下发
        iPacket->SetOffset(entryOff + 2);    // skip 2-byte opcode
        // [2026-09-27 诊断] 打印原始 payload 字节 + 解析结果（一次看穿"解析为0"疑云）
        const unsigned char uRaw = iPacket->Decode<unsigned char>();
        LOG_INFO("[EquipView] 0x3718 raw=%02X entryOff=%u -> state=%d",
                 (unsigned)uRaw, (unsigned)entryOff, (int)(uRaw != 0));
        SetAllowViewEquip(uRaw != 0); // 服务端下发"是否允许他人查看装备属性"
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

        ScanLoginPacketForKatara(iPacket, nType);
    oriCClientSocketProcessPacket(pThis, iPacket); // ours -> consume
}

// 天气/昼夜 + 风 + 灯 模块注册（AttachWeatherMod 内部已调 Lamps_Attach）。
extern void AttachWeatherMod();
extern void AttachWeatherWindMod();
void AttachWeatherSystemsMod() {
    AttachWeatherMod();
    AttachWeatherWindMod();
}

// ============================================================================
// [2026-09-27 直抓] 发包探针 —— 与任何游戏钩子路线无关，直接盯死"所有发包"。
//   目的：回答"点了装备查看后到底是谁在无限发"。
//   原理：hook CClientSocket::SendPacket(0x0049637B)，记录 opcode + 调用者返回地址。
//   节流：同一 opcode 2 秒窗口内最多 4 条日志（既不淹没日志，又能看出"刷屏"节律）。
//   用法：用户点击复选框 → 日志出现 [SendProbe] 行 → ret 地址即"发包源头函数"。
// ============================================================================
static auto oriCClientSocketSendPacket =
    reinterpret_cast<void(__thiscall*)(void*, const COutPacket&)>(0x0049637B);

static void __fastcall CClientSocketSendPacket_hook(
    void* pThis, void* /*edx*/, const COutPacket& oPacket)
{
    unsigned short op = 0xFFFF;
    __try { op = oPacket.GetOpcode(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { op = 0xFFFE; }

    static DWORD          s_dwWinStart = 0;
    static unsigned short s_opLast     = 0xFFFF;
    static int            s_nInWin     = 0;

    const DWORD dwNow = GetTickCount();
    if (dwNow - s_dwWinStart > 2000 || op != s_opLast) {
        s_dwWinStart = dwNow;
        s_opLast     = op;
        s_nInWin     = 1;
        LOG_INFO("[SendProbe] op=%04X win=start ret=%p", op, _ReturnAddress());
    } else if (s_nInWin < 4) {
        ++s_nInWin;
        LOG_INFO("[SendProbe] op=%04X win=#%d ret=%p", op, s_nInWin, _ReturnAddress());
    }

    oriCClientSocketSendPacket(pThis, oPacket);
}

void AttachClientSocketProcessMod()
{
    ATTACH_HOOK(oriCClientSocketProcessPacket, CClientSocketProcessPacket_hook);
    ATTACH_HOOK(oriCClientSocketSendPacket, CClientSocketSendPacket_hook);   // [2026-09-27] 发包探针
}