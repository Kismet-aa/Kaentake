#pragma once
#include "hook.h"
#include "wvs/packet.h"
#include "ztl/ztl.h"
#include <windows.h>

// ---- ZSocketBase（从 bypass.cpp 第 18-38 行移出）----
class ZSocketBase {
private:
    SOCKET _m_hSocket;

public:
    operator SOCKET() {
        return _m_hSocket;
    }
    void CloseSocket() {
        if (_m_hSocket != INVALID_SOCKET) {
            closesocket(_m_hSocket);
            _m_hSocket = INVALID_SOCKET;
        }
    }
    void Socket(int type, int af, int protocol) {
        _m_hSocket = socket(af, type, protocol);
        if (_m_hSocket == INVALID_SOCKET) {
            throw ZException(WSAGetLastError());
        }
    }
};

// ---- ZInetAddr（从 bypass.cpp 第 40-48 行移出）----
class ZInetAddr : public sockaddr_in {
public:
    operator const struct sockaddr *() const {
        return (const struct sockaddr*)this;
    }
    operator const struct sockaddr_in *() const {
        return (const struct sockaddr_in*)this;
    }
};

ZRECYCLABLE(ZInetAddr, 0x00BF6A18)

// ---- CClientSocket（从 bypass.cpp 匿名命名空间移出，新增 SendPacket）----
class CClientSocket : public TSingleton<CClientSocket, 0x00BE7914> {
public:
    struct CONNECTCONTEXT {
        ZList<ZInetAddr> lAddr;
        ZInetAddr* posList;
        int bLogin;
    };
    static_assert(sizeof(CONNECTCONTEXT) == 0x1C);

    MEMBER_AT(HWND, 0x4, m_hWnd)
    MEMBER_AT(ZSocketBase, 0x8, m_sock)
    MEMBER_AT(CONNECTCONTEXT, 0xC, m_ctxConnect)
    MEMBER_HOOK(void, 0x00494CA3, Connect, const CONNECTCONTEXT& ctx)

    // 新增：供 uiDamageRank.cpp 调用
    void SendPacket(const COutPacket& packet) {
        reinterpret_cast<void(__thiscall*)(CClientSocket*, const COutPacket&)>(
                0x0049637B)(this, packet);
    }
};