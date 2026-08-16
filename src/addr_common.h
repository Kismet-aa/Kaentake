// ============================================================
// addr_common.h — 跨功能共享的客户端硬编码地址 / 函数指针
//
// 由 cashshop 融合计划引入：多个功能窗口（cashshop / dailycheckin / damageskin /
// sixrings 等）都依赖同一批 v83 客户端地址。本文件用 C++17 inline 变量集中定义，
// 保证跨翻译单元 (TU) 唯一定义，消除多重定义 (LNK2005) 链接错误。
//
// 注意：美容院独立窗口（beautyshop.cpp）已于 2026-08-16 废弃，功能融合进商城
// （cashshopwnd.cpp）；其动漫皮肤核心逻辑（g_nCurrentAnimeCapOverlay /
// ApplyAnimeToPlayerAvatar / 0x174 登录下发）迁入 itemeff.cpp。
//
// 必须在使用方 pch.h / wvs/packet.h 之后 include（t_SendPacket 依赖 COutPacket 完整类型）。
// ============================================================
#pragma once

// 注意：本文件用到 COutPacket (t_SendPacket)，因此必须在使用方的
// "wvs/packet.h" 之后 include。beautyshop.cpp / cashshopwnd.cpp 均已在
// include 本文件之前包含了 wvs/packet.h，故此处不再自行 include pch.h。

// ---- 共享地址常量（与 beautyshop.cpp 同地址，已 IDA 验证）-------------------
inline constexpr uintptr_t kAddr_ClientSocket_Instance   = 0x00BE7914;
inline constexpr uintptr_t kAddr_ClientSocket_SendPacket = 0x0049637B;
inline constexpr uintptr_t kAddr_play_ui_sound           = 0x00989588;
inline constexpr uintptr_t kAddr_ProcessBasicUIKey       = 0x00A07431;
inline constexpr uintptr_t kAddr_CWvsContext_Instance    = 0x00BE7918;
inline constexpr uintptr_t kAddr_CurrentStage            = 0x00BEDED4;
inline constexpr int       kOff_CharacterDataInCtx       = 2094 * 4;
inline constexpr uintptr_t kAddr_ZRefCAvatar_Alloc       = 0x00428967;
inline constexpr uintptr_t kAddr_ZRef_Release            = 0x00428C15;
inline constexpr uintptr_t kAddr_AvatarLook_ctor         = 0x004283FE;
inline constexpr uintptr_t kAddr_CAvatar_Init            = 0x0045149F;
inline constexpr int       kAvatarScale                  = 100;

// cashshop 特有、但与本 DLL 其它功能同源的地址
inline constexpr uintptr_t kAddr_InputSystem      = 0x00BEC33C;
inline constexpr uintptr_t kAddr_GetCursorPos     = 0x0059A388;
inline constexpr uintptr_t kAddr_FuncKeyMappedMan = 0x00BED5A0;

// ---- 共享类型别名 ---------------------------------------------------------
using t_play_ui_sound   = void(__cdecl*)(const wchar_t*);
using t_SendPacket      = void(__thiscall*)(void*, const COutPacket&);
using t_ZRefCAvatar_Alloc = void*(__thiscall*)(void*);
using t_ZRef_Release    = long(__thiscall*)(void*, int);
using t_AvatarLook_ctor = void*(__thiscall*)(void*, void*);
using t_CAvatar_Init    = void(__thiscall*)(void*, void*, int, void*, void*,
                                            int, int, int, int, int);

// ---- 共享函数指针（inline，跨 TU 唯一）-------------------------------------
inline auto play_ui_sound =
    reinterpret_cast<t_play_ui_sound>(kAddr_play_ui_sound);
inline auto ClientSocket_SendPacket =
    reinterpret_cast<t_SendPacket>(kAddr_ClientSocket_SendPacket);
inline auto ZRefCAvatar_Alloc =
    reinterpret_cast<t_ZRefCAvatar_Alloc>(kAddr_ZRefCAvatar_Alloc);
inline auto ZRef_Release =
    reinterpret_cast<t_ZRef_Release>(kAddr_ZRef_Release);
inline auto AvatarLook_ctor =
    reinterpret_cast<t_AvatarLook_ctor>(kAddr_AvatarLook_ctor);
inline auto CAvatar_Init =
    reinterpret_cast<t_CAvatar_Init>(kAddr_CAvatar_Init);
