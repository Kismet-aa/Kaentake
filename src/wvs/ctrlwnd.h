#pragma once
#include "hook.h"
#include "wvs/gobj.h"
#include "wvs/msghandler.h"
#include "ztl/ztl.h"
#include <windows.h>


class CWnd;
struct DRAGCTX;

class CCtrlWnd : public IGObj, public IUIMsgHandler, public ZRefCounted {
public:
    unsigned char pad0[0x34 - sizeof(IGObj) - sizeof(IUIMsgHandler) - sizeof(ZRefCounted)];

    virtual void Update() override {}
    virtual int OnDragDrop(int nState, DRAGCTX& ctx, int rx, int ry) { return 0; }
    virtual void CreateCtrl(CWnd* pParent, unsigned int nId, int l, int t, int w, int h, void* pData) {}
    virtual void Destroy() {}
    virtual void OnCreate(void* pData) {}
    virtual void OnDestroy(void* pData) {}
    virtual int HitTest(unsigned int rx, unsigned int ry) { return 0; }
    virtual void Draw(int rx, int ry, const RECT* pRect) {}
};
static_assert(sizeof(CCtrlWnd) == 0x34);


class CCtrlButton : public CCtrlWnd {
public:
    struct CREATEPARAM {
        int bAcceptFocus;
        int bDrawBack;
        int bAnimateOnce;
        ZXString<wchar_t> sUOL;

        CREATEPARAM() : bAcceptFocus(0), bDrawBack(0), bAnimateOnce(0) {
        }
        ~CREATEPARAM() {
        }
    };
    static_assert(sizeof(CREATEPARAM) == 0x10);

    unsigned char pad0[0x5A4 - sizeof(CCtrlWnd)];

    virtual void CreateCtrl(CWnd* pParent, unsigned int nId, int l, int t, int decClickArea, void* pData) {}
    virtual ~CCtrlButton() {
        reinterpret_cast<void(__thiscall*)(CCtrlButton*)>(0x00425A3B)(reinterpret_cast<CCtrlButton*>(reinterpret_cast<uintptr_t>(this) + 0x8));
    }
    CCtrlButton() {
        reinterpret_cast<void(__thiscall*)(CCtrlButton*)>(0x004258E4)(this);
    }
};
static_assert(sizeof(CCtrlButton) == 0x5A4);


class CCtrlCheckBox : public CCtrlWnd {
public:
    struct CREATEPARAM {
        // 注意：游戏原生 CREATEPARAM 远不止 2 个字段。IDA 反编译 ctor(0x46A2CF) 显示它写到了
        // *(this+10)（偏移 0x28），且含字体大小/颜色/多组状态字段。这里用大 pad 预留足够空间，
        // 仅把最前面两个已知语义字段暴露出来；其余由游戏 ctor 完整初始化。
        // 若 pad 太小，ctor 越界写穿结构体 → 栈损坏崩溃。
        int bDisableCaret;       // +0  已知语义
        char sDefaultRaw[4];     // +4  已知语义（游戏 ZXString<char> 的 _m_pStr 原始字节，不用 C++ ZXString 避免双重释放 -1 导致闪退）
                // [2026-09-27] 0x30 -> 0x80：崩溃现场（Kaentake.dll+0x5F505）是 rep movsd 源地址跨页，
        // 指向"栈被写穿"：原版 ctor 0x46A2CF 的真实写入长度未经实测，若超过 0x30 会破坏调用者
        // （EquipView_AddCheckBox）的栈帧，之后指针被踩 -> 复制操作读出垃圾地址 -> 崩。
        // 扩大后即使 ctor 写到 0x80 也不再越界；CreateCtrl 只读 <=0x30 的字段，多出部分无害。
        unsigned char padUnknown[0x80 - 0x8]; // 补足到 0x80

        CREATEPARAM() {
            reinterpret_cast<void(__thiscall*)(CREATEPARAM*)>(0x46A2CF)(this);
        }
        ~CREATEPARAM() {
            reinterpret_cast<void(__thiscall*)(CREATEPARAM*)>(0x46BA38)(this);
        }
    };
    static_assert(sizeof(CREATEPARAM) == 0x80);

    unsigned char pad0[0x6C - sizeof(CCtrlWnd)];
    MEMBER_AT(bool, 0x48, m_bChecked)  // *(ctrl+72) is checked state

    virtual void CreateCtrl(CWnd* pParent, unsigned int nId, int l, int t, void* pData) {}
    CCtrlCheckBox() {
        reinterpret_cast<void(__thiscall*)(CCtrlCheckBox*)>(0x46A367)(this);
    }
    void SetChecked(int bChecked) {
        reinterpret_cast<void(__thiscall*)(CCtrlCheckBox*, int)>(0x4C1DD9)(this, bChecked);
    }
};
static_assert(sizeof(CCtrlCheckBox) == 0x6C);


class CCtrlComboBox : public CCtrlWnd {
public:
    unsigned char pad0[0x10C - sizeof(CCtrlWnd)];
    MEMBER_AT(int, 0x68, m_nSelect)

    struct CREATEPARAM {
        unsigned char pad0[0x50];
        MEMBER_AT(int, 0x0, nBackColor)
        MEMBER_AT(int, 0x4, nBackFocusedColor)
        MEMBER_AT(int, 0x8, nBorderColor)

        CREATEPARAM() {
            reinterpret_cast<void(__thiscall*)(CREATEPARAM*)>(0x004B620C)(this);
        }
        ~CREATEPARAM() {
            reinterpret_cast<void(__thiscall*)(CREATEPARAM*)>(0x004B63AE)(this);
        }
    };

    virtual void CreateCtrl(void* pParent, unsigned int nId, int nType, int l, int t, int w, int h, void* pData) {}
    virtual ~CCtrlComboBox() override {
        reinterpret_cast<void(__thiscall*)(CCtrlComboBox*)>(0x004C4372)(reinterpret_cast<CCtrlComboBox*>(reinterpret_cast<uintptr_t>(this) + 0x8));
    }
    CCtrlComboBox() {
        reinterpret_cast<void(__thiscall*)(CCtrlComboBox*)>(0x004C4259)(this);
    }

    void AddItem(const char* sItemName, unsigned int dwParam) {
        reinterpret_cast<void(__thiscall*)(CCtrlComboBox*, const char*, unsigned int)>(0x004C6DD6)(this, sItemName, dwParam);
    }
    void SetSelect(int nSelect) {
        reinterpret_cast<void(__thiscall*)(CCtrlComboBox*, int)>(0x004C738B)(this, nSelect);
    }
};
static_assert(sizeof(CCtrlComboBox) == 0x10C);