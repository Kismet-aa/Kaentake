#pragma once

// ============================================================================
// summoned_avatar -- port of the v95 "Avatar-type summoned" mechanism (plan B1)
//
// WHAT THIS IS
//   In v95, a summoned object may carry an embedded CAvatar.  When it does, the
//   summon is rendered as a CLONE OF A PLAYER (the caster), not from Skill.wz
//   frames.  That is exactly the Dark Blade puppet 4341006 ("mirrored target"):
//   the skill text says the mirror-image clone is detached and turned into the
//   puppet, and 434.img has no `summoned`/`stand` action frames at all -- only
//   summon/effect*, which are just the summoning VFX.
//
//   Evidence for that claim (all verified against a real v95 client):
//     - Skill.wz of an untouched v95 client: 434.img/skill/4341006/summon has
//       the same four children as the v83 file (effect0/effect/repeat/repeat0),
//       i.e. no action frames -- so the puppet CANNOT be drawn from them.
//     - v95 PDB: every Mirror* symbol belongs to CUser, none to CSummoned.
//     - v95 CSummoned::PrepareActionLayer starts with `if (m_pAvatar.p == 0)`:
//       with an avatar present the whole Skill.wz frame path (and its
//       _CxxThrowException(CTerminateException) fallback) is skipped.
//     - v95 CSummoned::Init(..., AvatarLook*): when the look is non-null it does
//       ZRef<CAvatar>::_Alloc(&m_pAvatar) + CAvatar::Init(m_pAvatar, look, ...).
//     - v95 CSummoned::ProcessAction: avatar summons use CAvatar::SetLayerColor
//       for the hit flash instead of recolouring m_pLayerAction.
//     - v95 server SummonedPacket: "encodeByte(enterType); encodeByte(avatarLook
//       != null); if (has) avatarLook.encode(packet);"
//
// WHY v83 CRASHES WITHOUT THIS
//   v83 has no avatar path on CSummoned at all.  Once 4341006 is routed into the
//   native summon pipeline (skillgate_puppet.cpp A/B/C), PrepareActionLayer is
//   reached, LoadSummonedAction(4341006) finds none of the 15 legal action names
//   under summon/, falls back to action 0/2, fails again and throws
//   CTerminateException -- the summon dies on the spot; the half-built object
//   then also produces the downstream ZAlloc / foothold faults.
//
// WHAT v83 DOES HAVE (verified in IDA, this build) -- so this is a port, not a rewrite
//   ZRef<CAvatar>::_Alloc    @0x428967   (also reachable via call @ sub_754779+0x1D)
//   ZRef<CAvatar>::Clear     @0x5FD9E2   (also reachable via call @ sub_60A020+0x29)
//   CAvatar::Init            @0x45149F   (same signature as v95)
//   AvatarLook::Decode       @0x4E749A   (field order matches the server encoder)
//   sub_754779               -- the client's own "build a standalone CAvatar"
//                               routine (Alloc -> AvatarLook -> CAvatar::Init),
//                               proving the same two-step works here.
//
// DESIGN NOTES
//   * v83 CSummoned has no m_pAvatar member (its constructor initialises no such
//     slot), so the embedded CAvatar is held in this module's own table, keyed by
//     the CSummoned pointer.  Semantics are identical to v95: the summon owns the
//     avatar, and it is released when the summon is destroyed.
//   * No allocation is involved on the hot path and nothing is constructed at
//     load time (the table lives in .bss), which is the lesson learned from the
//     LOG_ONCE_PER_ID incident.
//   * The native Init(CInPacket&) body is NOT modified: it reads exactly 10 bytes
//     (nX,nY,nMoveAction,nFoothold,nMoveAbility,nAssistType,nEnterType) and the
//     packet cursor is saved/restored around our extra read, so the trailing
//     bAvatarLook + AvatarLook that the server now appends never disturbs it.
//
// ASCII comments only (this tree contains GBK files and non-ASCII text has
// corrupted them before).
// ============================================================================

void AttachSummonedAvatarMod();
