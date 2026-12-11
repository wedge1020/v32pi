// A raw USB mass-storage stick as a V32::Storage: the image starts at byte 0 of the device, no filesystem.
// Reads go through a 256 KiB window (the console reads a cartridge in many small pieces); the device is read and
// written in whole 512-byte sectors, at most 32 KiB per SCSI command. Writes of partial sectors read the sector first.
#ifndef V32PI_USBSTORAGE_H
#define V32PI_USBSTORAGE_H

#include "ConsoleLogic/Storage.hpp"
#include <circle/device.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <circle/logger.h>

class CUsbStorage : public V32::Storage
{
public:
    CUsbStorage() : m_pDevice( nullptr ), m_WinStart( 0 ), m_WinLen( 0 ), m_Window( nullptr ), m_Total( 0 ) {}
    // The DMA buffer has to come from the heap (Circle's xHCI driver refuses buffers inside the kernel image).
    // Heap blocks are only cache-line aligned, so the window is placed on a 64 KiB boundary inside a bigger block.
    bool Attach( CDevice* pDevice )
    {
        if( !m_Window )
        {
            uint8_t* Raw = (uint8_t*)malloc( WindowBytes + 65536 );
            if( !Raw ) return false;
            m_Window = (uint8_t*)( ( (uintptr_t)Raw + 65535 ) & ~(uintptr_t)65535 );
        }
        m_pDevice = pDevice;  m_WinLen = 0;
        return true;
    }
    bool Attached() const { return m_pDevice != nullptr; }
    uint64_t BytesRead() const { return m_Total; }             // bytes fetched from the device so far (window fills)

    virtual uint64_t Size() { return m_pDevice ? m_pDevice->GetSize() : 0; }

    virtual bool Read( uint64_t Offset, void* Buffer, size_t Bytes )
    {
        if( !m_pDevice || Offset + Bytes > Size() ) return false;
        uint8_t* Out = (uint8_t*)Buffer;
        while( Bytes > 0 )
        {
            if( Offset < m_WinStart || Offset >= m_WinStart + m_WinLen )
                if( !Fill( Offset & ~(uint64_t)511 ) ) return false;
            size_t Take = (size_t)( m_WinStart + m_WinLen - Offset );
            if( Take > Bytes ) Take = Bytes;
            memcpy( Out, m_Window + ( Offset - m_WinStart ), Take );
            Out += Take;  Offset += Take;  Bytes -= Take;
        }
        return true;
    }

    bool Failed() const { return m_Dead; }                   // a transfer has failed: the stick is not used any more

    virtual bool Write( uint64_t Offset, const void* Buffer, size_t Bytes )
    {
        if( !m_pDevice || Offset + Bytes > Size() ) return false;
        m_WinLen = 0;                                          // the cached window may be stale now
        const uint8_t* In = (const uint8_t*)Buffer;
        const uint64_t End = Offset + Bytes, Stop = ( End + 511 ) & ~(uint64_t)511;
        for( uint64_t Pos = Offset & ~(uint64_t)511; Pos < Stop; Pos += Chunk )
        {
            size_t Len = Stop - Pos < Chunk ? (size_t)( Stop - Pos ) : Chunk;
            if( Pos < Offset || Pos + Len > End )              // partial sector at either end: keep the rest of it
                if( !Transfer( Pos, Len, false ) ) return false;
            for( size_t i = 0; i < Len; i++ )
            {
                uint64_t At = Pos + i;
                if( At >= Offset && At < End ) m_Window[ i ] = In[ At - Offset ];
            }
            if( !Transfer( Pos, Len, true ) ) return false;
        }
        return true;
    }

private:
    // 32 KiB per command, inside a 64 KiB-aligned window: a transfer never crosses a 64 KiB boundary, which some xHCI
    // controllers do not allow in one TRB
    static const size_t Chunk = 32 * 1024, WindowBytes = 256 * 1024;

    // one SCSI command's worth, through the window
    bool Transfer( uint64_t Pos, size_t Len, bool Write )
    {
        m_pDevice->Seek( Pos );
        if( m_Dead ) return false;                             // a device that failed once is not asked again (each try costs seconds)
        int Done = Write ? m_pDevice->Write( m_Window, Len ) : m_pDevice->Read( m_Window, Len );
        if( Done != (int)Len ) m_Dead = true;
        if( Done != (int)Len ) CLogger::Get()->Write( "usbstor", LogError, "%s of %u bytes at offset %llu returned %d", Write ? "write" : "read", (unsigned)Len, (unsigned long long)Pos, Done );
        return Done == (int)Len;
    }

    bool Fill( uint64_t Start )
    {
        uint64_t Total = Size();
        size_t Len = Total - Start < WindowBytes ? (size_t)( Total - Start ) : WindowBytes;
        m_WinLen = 0;
        for( size_t Done = 0; Done < Len; Done += Chunk )
        {
            size_t Part = Len - Done < Chunk ? Len - Done : Chunk;
            if( m_Dead ) return false;
            m_pDevice->Seek( Start + Done );
            int Got = m_pDevice->Read( m_Window + Done, Part );
            if( Got != (int)Part )
            {
                m_Dead = true;
                CLogger::Get()->Write( "usbstor", LogError, "read of %u bytes at offset %llu returned %d", (unsigned)Part, (unsigned long long)( Start + Done ), Got );
                return false;
            }
        }
        m_WinStart = Start;  m_WinLen = Len;  m_Total += Len;
        return true;
    }

    bool m_Dead = false;
    CDevice* m_pDevice;
    uint64_t m_WinStart;
    size_t m_WinLen;
    uint8_t* m_Window;                                         // 64 KiB aligned, in the heap; also the DMA buffer
    uint64_t m_Total;
};

#endif
