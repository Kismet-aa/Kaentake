/*
 *  传送门修复:让客户端不再走"opcode 0x64 脚本请求"这条死路。
 *
 *  背景(IDA 实证):
 *    CUserLocal::HandleUpKeyDown @ 0x0094DF9B
 *      0x0094E045   cmp dword ptr [edi+1Ch], 3B9AC9FFh   ; portal->tm == 999999999 ?
 *      0x0094E04C   jz  loc_94E124                       ; 是 → 发 opcode 0x64(脚本请求)
 *
 *    本服务端(北斗 v83 系)的收包表里没有 0x64 的处理器,请求发出去石沉大海,
 *    客户端把"换图请求中"标志位置 1 后等不到任何回应来复位 —— 于是此后**所有**光圈
 *    都点不动,必须重开客户端。全服共有 1913 个这样的门(分布在 1245 张地图),
 *    玩家随便按到其中一个,换图功能就废了。
 *
 *  修法:把这条比较的立即数改成 0x7FFFFFFF,让分支永不命中,
 *        所有门统一走"普通换图请求(opcode 0x26)"。服务端 ChangeMapHandler 会按门名
 *        找回同一个 portal 并执行它的脚本 —— 所以这批门反而**开始正常工作**。
 *
 *  影响:4 字节,只改一个立即数,不动指令结构,随时可还原。
 */
#include "hook.h"

namespace {

// cmp dword ptr [edi+1Ch], imm32 里的 imm32 起始地址
constexpr uintptr_t kUpKeyTmCmpImm = 0x0094E048;

// 原值 999999999 的小端字节序 = FF C9 9A 3B,用它做写前校验
constexpr uint8_t kExpected[4] = { 0xFF, 0xC9, 0x9A, 0x3B };

// 改成一个不可能相等的值
constexpr uint32_t kNeverMatch = 0x7FFFFFFF;

void ApplyPortalScriptFix() {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(kUpKeyTmCmpImm);
    if (p[0] != kExpected[0] || p[1] != kExpected[1] || p[2] != kExpected[2] || p[3] != kExpected[3]) {
        LOG_ERROR("[PortalFix] 0x%08X 处字节为 %02X %02X %02X %02X,与预期 %02X %02X %02X %02X 不符,本次不补丁(客户端版本可能不同)",
            static_cast<unsigned>(kUpKeyTmCmpImm), p[0], p[1], p[2], p[3],
            kExpected[0], kExpected[1], kExpected[2], kExpected[3]);
        return;
    }

    PatchMemory(reinterpret_cast<void*>(kUpKeyTmCmpImm), const_cast<uint32_t*>(&kNeverMatch), sizeof(kNeverMatch));

    LOG_INFO("[PortalFix] HandleUpKeyDown 的 tm==999999999 判断已改为永不命中(0x%08X):所有传送门改走普通换图请求",
        static_cast<unsigned>(kUpKeyTmCmpImm));
}

}  // namespace

void AttachPortalFixMod() {
    ApplyPortalScriptFix();
}
