#pragma once
#include "hook.h"
#include "wvs/stage.h"
#include "wvs/wnd.h"
#include "ztl/ztl.h"


class CMapLoadable : public CStage {
public:
    MEMBER_AT(IWzPropertyPtr, 0x2C, m_pPropFieldInfo)
    MEMBER_AT(RECT, 0xF0, m_rcViewRange)
    MEMBER_HOOK(void, 0x00641EF1, RestoreViewRange) // resolution.cpp
    // ---- weather module hooks (verified against Angel.exe, base 0x400000) ----
    MEMBER_HOOK(void, 0x00639B3D, LoadMap)
    MEMBER_HOOK(void, 0x006399EF, Update)
    MEMBER_HOOK(void, 0x0063A100, RestoreTile)
    MEMBER_HOOK(void, 0x0063AA7E, RestoreObj)
    MEMBER_HOOK(void, 0x0063CBBA, RestoreBack)
    MEMBER_HOOK(void*, 0x0063CD4E, MakeBack, int, void*)
    MEMBER_HOOK(void*, 0x0063AD16, MakeObj, int, IWzProperty*)
};


class CField : public CMapLoadable {
public:
    MEMBER_AT(ZRef<CWnd>, 0x1C8, m_pClock) // ZRef<CClock>
    // ---- weather module members (verified offsets) ----
    MEMBER_AT(int, 0xE8, m_nFieldSpecular)
    MEMBER_AT(int, 0x1E0, m_nSkeleton)
    // The field's OWN property node: back / obj / tile / foothold / life / reactor live
    // under this one, as opposed to m_pPropFieldInfo, which is only the "info" sub-node.
    //
    // Offset VERIFIED IN IDA, not taken from MapleMoon's snippet and not a guess:
    // CMapLoadable::LoadMap (0x00639B3D) does
    //     mov esi, ecx
    //     lea ebx, [esi+30h]
    //     ...
    //     call IWzProperty::GetItem        ; "foothold", then "ladderRope"/"life"/"reactor"
    // so the property every map node is read from sits at this + 0x30.
    //
    // It used to be declared at 0x200 here. That address belongs to some other member,
    // so the read returned a non-null garbage pointer, every IWzProperty call through it
    // dereferenced a dead vtable, and the client died with an access violation inside
    // FieldHasSky on the first map load. 0x200 was never exercised by any working code:
    // the only readers were the three weather files, which had never run without crashing.
    MEMBER_AT(IWzPropertyPtr, 0x30, m_pPropField)
    MEMBER_HOOK(void, 0x005B3A82, MakeWeather)   // IDB has no symbol here; per MapleMoon snippet
    MEMBER_HOOK(void, 0x005B3BD2, OnWeatherEffect)
    MEMBER_HOOK(void, 0x005B3C42, MakeLamp)
    MEMBER_HOOK(IWzProperty*, 0x005B3F2A, MakeBackProp)

    inline static auto OnKey =
            reinterpret_cast<void(__thiscall*)(CField*, unsigned int, int)>(0x00529968);
};


inline CField* get_field() {
    return reinterpret_cast<CField*(__cdecl*)()>(0x00437A0C)();
}