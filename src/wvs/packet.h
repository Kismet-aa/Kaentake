#pragma once
#include "ztl/ztl.h"


class CInPacket {
protected:
    int m_bLoopback;
    int m_nState;
    ZArray<unsigned char> m_aRecvBuff;
    unsigned short m_uLength;
    unsigned short m_uRawSeq;
    unsigned short m_uDataLen;
    size_t m_uOffset;

public:
    size_t GetOffset() const { return m_uOffset; }
    void SetOffset(size_t offset) { m_uOffset = offset; }

    // Bounded decode: returns a zero-initialised T (instead of reading past the
    // buffer) on a short packet. The weather handler (LP_0x373D) relies on this to
    // treat trailing fields as optional — see weather.cpp Weather_HandleWorldState.
    template<typename T>
    T Decode() {
        static_assert(sizeof(T) <= 8, "Decode<T> only supports up to 8 bytes");
        if (!CanRead(sizeof(T))) return T{};
        T value;
        memcpy(&value, &m_aRecvBuff[m_uOffset], sizeof(T));
        m_uOffset += sizeof(T);
        return value;
    }

    bool CanRead(size_t bytes) const {
        return m_uOffset + bytes <= static_cast<size_t>(m_uDataLen);
    }

    // Bounded 2-byte peek at the current offset without advancing. Returns 0 on a
    // short read so a dispatcher can fall through to the stock handler.
    uint16_t Peek2() const {
        if (m_aRecvBuff.GetCount() == 0 || m_uOffset + 2 > static_cast<size_t>(m_uDataLen)) {
            return 0;
        }
        return *reinterpret_cast<const uint16_t*>(&m_aRecvBuff[m_uOffset]);
    }

    unsigned short GetDataLen() const {
        return m_uDataLen;
    }

    const unsigned char* CurrentPublic() const {
        return &m_aRecvBuff[m_uOffset];
    }

    const unsigned char* GetBuffBase() const {
        return (const unsigned char*)m_aRecvBuff;
    }

    unsigned short Peek2Public() const {
        unsigned short value;
        memcpy(&value, &m_aRecvBuff[m_uOffset], sizeof(unsigned short));
        return value;
    }
};

static_assert(sizeof(CInPacket) == 0x18);


class COutPacket {
protected:
    int m_bLoopback;
    ZArray<unsigned char> m_aSendBuff;
    unsigned int m_uOffset;
    int m_bIsEncryptedByShanda;

public:
    unsigned short GetOpcode() const {
        if (m_aSendBuff.GetCount() < 2) {
            return 0;
        }
        return *reinterpret_cast<const unsigned short*>(&m_aSendBuff[0]);
    }

    // [2026-09-29] 只读访问器：用来在发包钩子里看攻击包里"命中了几只怪 / 技能 id"。
    //   只读、不动布局（sizeof 仍是 0x10）。
    size_t GetLength() const {
        return m_uOffset;
    }
    unsigned char GetByteAt(size_t i) const {
        return (i < m_uOffset) ? m_aSendBuff[i] : 0;
    }
    int GetIntAt(size_t i) const {
        if (i + 4 > m_uOffset) {
            return 0;
        }
        return *reinterpret_cast<const int*>(&m_aSendBuff[i]);
    }

    explicit COutPacket(int nType) : m_aSendBuff(0x100) {
        Init(nType, 0, 0);
    }
    void Encode1(unsigned char n) {
        EncodeBuffer(&n, 1);
    }
    void Encode2(unsigned short n) {
        EncodeBuffer(&n, 2);
    }
    void Encode4(unsigned int n) {
        EncodeBuffer(&n, 4);
    }
    void EncodeStr(ZXString<char> s) {
        int n = s.GetLength();
        Encode2(n);
        EncodeBuffer(s, n);
    }
    void EncodeBuffer(const void* p, size_t uSize) {
        EnlargeBuffer(uSize);
        memcpy(&m_aSendBuff[m_uOffset], p, uSize);
        m_uOffset += uSize;
    }
    void Init(int nType, int bLoopback, int bTypeHeader1Byte) {
        m_bLoopback = bLoopback;
        m_uOffset = 0;
        if (nType != 0x7FFFFFFF) {
            if (bTypeHeader1Byte) {
                Encode1(nType);
            } else {
                Encode2(nType);
            }
        }
        m_bIsEncryptedByShanda = 0;
    }

protected:
    void EnlargeBuffer(size_t uSize) {
        size_t uCur = m_aSendBuff.GetCount();
        size_t uReq = m_uOffset + uSize;
        if (uCur < uReq) {
            do {
                uCur *= 2;
            } while (uCur < uReq);
            m_aSendBuff.Realloc(uCur, 0);
        }
    }
};

static_assert(sizeof(COutPacket) == 0x10);