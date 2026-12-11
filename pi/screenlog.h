// Log device that writes to the serial port AND to the screen (top-left, white 8x16 text), so that problems can be read
// on a display when no serial adapter is connected. Used as the CLogger target.
//
// Before the picture starts, everything is shown. Once the picture runs (SetQuiet), only lines that look like
// trouble (error, panic, exception, assert) are drawn, over the picture's top-left corner.
// Frame buffer writes are plain 32-bit volatile stores, see FbStore in kernel.cpp for why.
#ifndef V32PI_SCREENLOG_H
#define V32PI_SCREENLOG_H

#include <circle/device.h>
#include <circle/types.h>
#include <string.h>
#include "font8x16.h"

class CScreenLog : public CDevice
{
public:
    explicit CScreenLog( CDevice* pAlso ) : m_pAlso( pAlso ), m_Base( nullptr ), m_Len( 0 ), m_Row( 0 ), m_Quiet( false ), m_InEscape( false ) {}

    // from now on lines appear on screen; Pages: number of stacked frame buffer pages (every page gets the text)
    void Attach( uint8_t* Base, unsigned Pitch, unsigned Width, unsigned Height, unsigned Pages )
    {
        m_Base = Base;  m_Pitch = Pitch;  m_Cols = ( Width - 8 ) / 8;  m_Height = Height;  m_Pages = Pages;
        m_Rows = ( Height - 8 ) / 16;
        if( m_Rows > 40 ) m_Rows = 40;
        if( m_Cols > Max - 1 ) m_Cols = Max - 1;
        m_Row = 0;
    }
    void SetQuiet( bool Quiet ) { m_Quiet = Quiet; }
    void ClearScreen() { if( m_Base ) Clear(); m_Row = 0; }      // wipe all text, e.g. when the picture starts

    int Write( const void* pBuffer, size_t nCount ) override
    {
        if( m_pAlso ) m_pAlso->Write( pBuffer, nCount );
        const char* p = (const char*)pBuffer;
        for( size_t i = 0; i < nCount; i++ )
        {
            char c = p[ i ];
            if( m_InEscape ) { if( ( c >= 'A' && c <= 'Z' ) || ( c >= 'a' && c <= 'z' ) ) m_InEscape = false; continue; }
            if( c == 27 ) { m_InEscape = true; continue; }
            if( c == '\n' ) { EndLine(); continue; }
            if( c >= 32 && c < 127 && m_Len < Max - 1 ) m_Line[ m_Len++ ] = c;
        }
        return (int)nCount;
    }

private:
    static const unsigned Max = 200;

    static bool Has( const char* Text, const char* Word )
    {
        for( ; *Text; Text++ ) { const char *a = Text, *b = Word; while( *a && *a == *b ) { a++; b++; } if( !*b ) return true; }
        return false;
    }

    void EndLine()
    {
        m_Line[ m_Len ] = 0;
        bool Show = m_Base && m_Len > 0;
        if( Show && m_Quiet && !( Has( m_Line, "rror" ) || Has( m_Line, "anic" ) || Has( m_Line, "xception" ) || Has( m_Line, "ssert" ) ) )
            Show = false;
        if( Show )
        {
            for( unsigned off = 0; off < m_Len; off += m_Cols )            // wrap long lines
            {
                if( m_Row >= m_Rows ) { Clear(); m_Row = 0; }
                unsigned n = m_Len - off < m_Cols ? m_Len - off : m_Cols;
                for( unsigned i = 0; i < m_Cols; i++ ) Glyph( i, m_Row, i < n ? m_Line[ off + i ] : ' ' );
                m_Row++;
            }
        }
        m_Len = 0;
    }

    void Clear()
    {
        for( unsigned pg = 0; pg < m_Pages; pg++ )
            for( unsigned y = 0; y < m_Rows * 16 + 8; y++ )
            {
                volatile uint32_t* d = (volatile uint32_t*)( m_Base + ( (size_t)pg * m_Height + y ) * m_Pitch );
                for( unsigned x = 0; x < m_Cols * 8 + 8; x++ ) d[ x ] = 0;
            }
    }

    void Glyph( unsigned Col, unsigned Row, char Ch )
    {
        const unsigned char* g = V32Font8x16[ Ch - 32 ];
        for( unsigned pg = 0; pg < m_Pages; pg++ )
            for( unsigned y = 0; y < 16; y++ )
            {
                volatile uint32_t* d = (volatile uint32_t*)( m_Base + ( (size_t)pg * m_Height + 4 + Row * 16 + y ) * m_Pitch ) + 4 + Col * 8;
                for( unsigned x = 0; x < 8; x++ ) d[ x ] = g[ y ] >> ( 7 - x ) & 1 ? 0x00FFFFFFu : 0x00000000u;
            }
    }

    CDevice* m_pAlso;
    uint8_t* m_Base;
    unsigned m_Pitch = 0, m_Cols = 0, m_Rows = 0, m_Height = 0, m_Pages = 1;
    char m_Line[ Max ];
    unsigned m_Len, m_Row;
    bool m_Quiet, m_InEscape;
};

#endif
