extern "C" void ActionTableExpand_OnAttackSent(unsigned char numAttacked, int skillId);

#include "pch.h"
#include <intrin.h>
#include "hook.h"
#include "wvs/packet.h"
#include "wvs/clientsocket.h"   // CClientSocket::GetInstance()->SendPacket （自定义拉怪包）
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
// [2026-10-09] 松手时刻(ms)，由 bombthrow.cpp 定义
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

    // [2026-10-01 v19] 入站 opcode 全量探针（只读，上限 120 条）。
    //   目的：断线前最后几条 opcode = 服务端在我们放技能后到底发了什么。
    //   位置就在这里 —— 该钩子已经在链上，不需要再加一层 detour。
    {
        static int s_nRecv = 0;
        if (s_nRecv < 120) {
            ++s_nRecv;
            unsigned int nLen = 0;
            __try {
                unsigned char* base = reinterpret_cast<unsigned char*>(iPacket);
                nLen = *reinterpret_cast<unsigned short*>(base + 0xC);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                nLen = 0xFFFFFFFFu;
            }
            LOG_INFO("[Recv] #%d op=0x%04X atZero=0x%04X off=%u len=%u",
                     s_nRecv, nType, nTypeAtZero, (unsigned)entryOff, nLen);
        }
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

    if (nType == 0x371C) {   // FINAL_CUT_STATE: 终极斩(4341002) 的限时伤害增益 => 消费掉
        FinalCut_HandleState(iPacket);
        return;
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
// ============================================================================
static auto oriCClientSocketSendPacket =
    reinterpret_cast<void(__thiscall*)(void*, const COutPacket&)>(0x0049637B);

// ============================================================================
//  [2026-09-29] 地狱锁链 4341005 的"拉怪包"（自定义 CP 0x3715）。
//
//  为什么自己发包（而不是让服务端从攻击包里猜）—— 依 v95 原版逻辑：
//    v95 `CUserLocal::TryDoingMonsterMagnet` (0x940570，由
//    `CUserLocal::DoActiveSkill_HookAndHit` 0x9412A9 调用)：
//        nRange = 等级数据->nRange;
//        FindHitMobInTrapezoid_Plural(... nMaxCount:15, bSortByDistance:1);
//        for each mob: anMobMove[i] = (is4341005) + 3;      // 4341005 => 4 => 可被拉
//                      CMob::AddDamageInfo(...);
//        ... GetBallUOL + RegisterHookingChainAnimation（链子钩怪）+ TryRegisterSerialAttack
//        COutPacket oPacket(103);                            // ★ 客户端自己发的 magnet 包
//          Encode4(time); Encode4(skillID); Encode1(SLV); Encode4(count);
//          for each mob: Encode4(mobID); Encode1(anMobMove==3||4);   // 拉不拉由客户端定
//          Encode1(moveAction & 1);
//  即："哪几只怪要被拉"是【客户端算、客户端发】的，服务端只按标志执行。
//  v83 没有 103 号包也没有 MonsterMagnet，所以这里自定义一个 C->S 包，
//  包体字段顺序与 v95 完全一致，只把 opcode 换成双向都空闲的 0x3715：
//      RecvOpcode 已占: 0x3713/0x3716/0x3717/0x3730/0x3732
//      SendOpcode 已占: 0x3714/0x3716/0x3718/0x3719/0x371A/0x371B/0x3731/0x3733
//  伤害不在这里走 —— 近战攻击包(0x29/0x2C)已经把伤害算完了，本包只表达"拉谁"。
// ============================================================================
static constexpr unsigned short kMonsterMagnetOpcode = 0x3715;   // CP: 地狱锁链拉怪
static constexpr size_t kMagnetMobListOffset        = 25;        // 首只怪 oid 在攻击包里的偏移
                                                                 // 19 只到 stance 为止；非远程武器分支
                                                                 // 还要多读 1+1+4 字节才有怪列表
                                                                 // （服务端 readByte/speed/skip(4)）
static constexpr int    kMagnetMaxMobs              = 15;        // v95 上限也是 15

static auto MagnetGetUpdateTime = reinterpret_cast<int(__cdecl*)()>(0x00987257);

static void MonsterMagnet_SendIfNeeded(const COutPacket& pkt, int nSkillId,
                                       unsigned char nNumAttacked, unsigned char nNumDamage) {
    if (nSkillId != 4341005 || nNumAttacked == 0) {
        return;                        // 只处理地狱锁链，且必须命中了怪
    }
    // v83 近战攻击包逐怪布局（与服务端 AbstractDealDamageHandler.parseDamage 对齐）：
    //   [op u16][? u8][numAttackedAndDamage u8][skillId i32][skip8][display/dir/stance u8*3]
    //   然后每只怪 = oid(4) + skip(14) + 伤害(4 * numDamage) + skip(4)
    const size_t stride = 4 + 14 + 4u * static_cast<size_t>(nNumDamage) + 4;
    int nCount = (nNumAttacked > kMagnetMaxMobs) ? kMagnetMaxMobs : nNumAttacked;
    unsigned int aMob[16] = { 0 };
    int nGot = 0;
    for (int i = 0; i < nCount; ++i) {
        const size_t off = kMagnetMobListOffset + stride * static_cast<size_t>(i);
        if (off + 4 > pkt.GetLength()) {
            break;                     // 包比预期短：只发已经读到的
        }
        aMob[nGot++] = static_cast<unsigned int>(pkt.GetIntAt(off));
    }
    if (nGot <= 0) {
        return;
    }

    COutPacket out(kMonsterMagnetOpcode);
    out.Encode4(static_cast<unsigned int>(MagnetGetUpdateTime ? MagnetGetUpdateTime() : 0));
    out.Encode4(static_cast<unsigned int>(nSkillId));
    // 技能等级：v83 没有 CUserLocal::GetSkillLevel，等级由服务端自己查（它本来就要校验），
    // 字段保留是为了与 v95 包体逐字节同形。
    out.Encode1(0);
    out.Encode4(static_cast<unsigned int>(nGot));
    for (int i = 0; i < nGot; ++i) {
        out.Encode4(aMob[i]);          // 怪 oid
        out.Encode1(1);                // 1 = 可拖拽（v95 里 anMobMove==3||4 才发 1）
    }
    out.Encode1(0);                    // v95 末尾的 moveAction & 1
    CClientSocket::GetInstance()->SendPacket(out);

    static int s_nLog = 0;
    if (s_nLog < 20) {
        ++s_nLog;
        LOG_INFO("[Magnet] CP 0x%04X skill=%d mobs=%d first=%u",
                 kMonsterMagnetOpcode, nSkillId, nGot, aMob[0]);
    }
}

static void __fastcall CClientSocketSendPacket_hook(
    void* pThis, void* /*edx*/, const COutPacket& oPacket)
{
    unsigned short op = 0xFFFF;
    __try { op = oPacket.GetOpcode(); }
    __except (EXCEPTION_EXECUTE_HANDLER) { op = 0xFFFE; }


    static DWORD          s_dwWinStart = 0;
    static unsigned short s_opLast     = 0xFFFF;
    static int            s_nInWin     = 0;

    // [2026-09-29] 攻击包：把「命中数 / 技能id」转给动作表，用来补播第二段动作
    //   （血雨腥风命中 -> 翻滚 slashStorm2；chainAttack 命中 -> chainPull），
    //   并给地狱锁链 4341005 发"拉怪包"（见文件上方 kMonsterMagnetOpcode 的长注释）。
    //
    //  ★ 字节偏移修正 [2026-09-29]：v83 近战攻击包(0x29/0x2C) 真实布局（以服务端
    //    AbstractDealDamageHandler.parseDamage 为准，服务端解析的就是客户端发的）：
    //        [op u16][? u8][numAttackedAndDamage u8][skillId i32]...
    //        numAttackedAndDamage = (numAttacked << 4) | numDamage
    //    旧代码读 GetByteAt(2) 当命中数 —— 那是"被服务端跳过的那个字节"，
    //    恒为 0，于是 numAttacked==0，第二段动作【从来没被排过】。
    //    这正是"血雨腥风/地狱锁链命中后没有第二段"的直接原因。
    // ★ 只认 0x2C = CLOSE_RANGE_ATTACK。0x29 是 MOVE_PLAYER（移动玩家），
    //   当成攻击解析会让每次移动都拿垃圾数据走一遍"命中补播动作"，必须排除。
    if (op == 0x002C) {
        const unsigned char nPacked      = oPacket.GetByteAt(3);
        const unsigned char nNumAttacked = static_cast<unsigned char>((nPacked >> 4) & 0x0F);
        const unsigned char nNumDamage   = static_cast<unsigned char>(nPacked & 0x0F);
        const int           nSkillId     = oPacket.GetIntAt(4);
        ActionTableExpand_OnAttackSent(nNumAttacked, nSkillId);
        MonsterMagnet_SendIfNeeded(oPacket, nSkillId, nNumAttacked, nNumDamage);
    }


    oriCClientSocketSendPacket(pThis, oPacket);
}

void AttachClientSocketProcessMod()
{
    ATTACH_HOOK(oriCClientSocketProcessPacket, CClientSocketProcessPacket_hook);
    ATTACH_HOOK(oriCClientSocketSendPacket, CClientSocketSendPacket_hook);   // 0x2C 攻击包 -> 第二段动作 / 拉怪
}