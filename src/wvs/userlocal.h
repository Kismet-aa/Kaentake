#pragma once
#include "hook.h"
#include "ztl/ztl.h"

class CUserLocal : public TSingleton<CUserLocal, 0x00C68754> {
public:
    MEMBER_AT(uint32_t, 0x19E8, m_dwCharacterId)
    MEMBER_AT(ZXString<char>, 0x19EC, m_sCharacterName)
    inline static auto OnKey = reinterpret_cast<void(__thiscall*)(CUserLocal*, unsigned int, unsigned int)>(0x0094C856);

    int32_t GetJobCode() {
        return reinterpret_cast<int32_t(__thiscall*)(CUserLocal*)>(0x00908EB0)(this);
    }

    // 弹"可自动接取/可交"任务列表（原头顶 QuestAlert 灯泡点击后调用）。无参。
    void ShowAutoStartQuestList() {
        reinterpret_cast<void(__thiscall*)(CUserLocal*)>(0x0095D260)(this);
    }

    // 单例：本客户端 CUserLocal 实例指针存于 0xBEBF98（解引用），
    // TSingleton 模板地址 0xC68754 在此 build 未初始化(恒为 0)，GetInstance 会返回 null。
    static CUserLocal* GetInstance() {
        return *reinterpret_cast<CUserLocal**>(0x00BEBF98);
    }
};
