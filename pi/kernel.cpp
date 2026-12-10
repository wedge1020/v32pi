// Milestone 1: boot, start the console core with the embedded BIOS (and, if built with EMBED_CART, an embedded
// cartridge), draw every frame with the software rasterizer into a 640x360 frame buffer on HDMI, paced by the
// vertical sync. No input, no sound, no USB storage yet. Progress and timing go to the serial console (115200).
#include "kernel.h"
#include "ConsoleLogic/V32Console.hpp"
#include "v32frame.hpp"
#include <circle/timer.h>
#include <string.h>
#include <string>

using namespace V32;

#define FROM "v32pi"

// ---- media baked into the image
__asm__( ".section .rodata\n.balign 16\n.global bios_start\nbios_start:\n"
         ".incbin \"bios.v32\"\n.global bios_end\nbios_end:\n.previous\n" );
extern "C" const uint8_t bios_start[], bios_end[];

#ifdef EMBED_CART
__asm__( ".section .rodata\n.balign 16\n.global cart_start\ncart_start:\n"
         ".incbin \"cart.v32\"\n.global cart_end\ncart_end:\n.previous\n" );
extern "C" const uint8_t cart_start[], cart_end[];
#endif

// ---- the console's drawing callbacks (same as the host harness, single rasterizer)
static SW::Rasterizer* R;
static uint32_t* BiosTexture = nullptr;
static std::vector< uint32_t* > Textures( 256, nullptr );
static CLogger* Log;

static uint32_t* TexSlot( int id ) { return id < 0 ? BiosTexture : Textures[ id ]; }
static void CB_Clear( GPUColor c )   { R->Clear( c ); }
static void CB_Draw( GPUQuad& q )    { R->Draw( q ); }
static void CB_Mul( GPUColor c )     { R->SetMultiply( c ); }
static void CB_Blend( int m )        { R->SetBlend( m - 0x20 ); }
static void CB_Select( int id )      { R->SetTexture( TexSlot( id ) ); }
static void CB_Load( int id, void* p )
{
    uint32_t*& s = id < 0 ? BiosTexture : Textures[ id ];
    if( !s ) s = (uint32_t*)malloc( 1024 * 1024 * 4 );
    if( !s ) { Log->Write( FROM, LogPanic, "out of memory for a texture" ); return; }
    memcpy( s, p, 1024 * 1024 * 4 );
}
static void CB_UnloadCart() { for( auto& t : Textures ) { free( t ); t = nullptr; } }
static void CB_UnloadBios() { free( BiosTexture ); BiosTexture = nullptr; }
static void CB_Log( const std::string& s ) { Log->Write( FROM, LogDebug, "%s", s.c_str() ); }
static void CB_Throw( const std::string& s )
{
    Log->Write( FROM, LogPanic, "console error: %s", s.c_str() );   // LogPanic halts
}

// Plain aligned stores into the frame buffer. memset/memcpy are avoided on purpose: the AArch64 library versions use
// DC ZVA and wide unaligned accesses, which fault on the non-cacheable frame buffer memory (the first display-size
// kernel crashed in a memset).
static inline void FbStore( uint8_t* Dst, const uint32_t* Src, unsigned Pixels )
{
    if( ( (uintptr_t)Dst & 7 ) == 0 && ( Pixels & 1 ) == 0 )
    {
        volatile uint64_t* D = (volatile uint64_t*)Dst;
        const uint64_t* S = (const uint64_t*)Src;
        for( unsigned i = 0; i < Pixels / 2; i++ ) D[ i ] = S[ i ];
    }
    else
    {
        volatile uint32_t* D = (volatile uint32_t*)Dst;
        for( unsigned i = 0; i < Pixels; i++ ) D[ i ] = Src[ i ];
    }
}

static void FbClear( uint8_t* Base, size_t Bytes )
{
    volatile uint32_t* D = (volatile uint32_t*)Base;
    for( size_t i = 0; i < Bytes / 4; i++ ) D[ i ] = 0;
}

CKernel::CKernel( void )
:   CStdlibApp( FROM ),
    m_Timer( &mInterrupt ),
    m_Logger( mOptions.GetLogLevel(), &m_Timer ),
    m_pFrameBuffer( nullptr )
{
}

bool CKernel::Initialize( void )
{
    if( !CStdlibApp::Initialize() ) return false;
    mActLED.Blink( 3 );                    // the LED blinks 3 times: the kernel started
    if( !m_Serial.Initialize( 115200 ) ) return false;
    if( !m_Logger.Initialize( &m_Serial ) ) return false;
    if( !m_Timer.Initialize() ) return false;

    // The display's own size (the firmware does not give a 640x360 surface: it showed 480 rows and stretched them),
    // 32 bits, twice as tall for double buffering. The 640x360 picture is scaled by a whole number and centred.
    m_pFrameBuffer = new CBcmFrameBuffer( 0, 0, 32, 0, 0, 0, true );
    if( !m_pFrameBuffer->Initialize() )
    {
        m_Logger.Write( FROM, LogError, "cannot create the frame buffer" );
        return false;
    }
    return true;
}

CStdlibApp::TShutdownMode CKernel::Run( void )
{
    Log = &m_Logger;
    const unsigned FbW = m_pFrameBuffer->GetWidth(), FbH = m_pFrameBuffer->GetHeight();
    unsigned Scale = FbW / 640 < FbH / 360 ? FbW / 640 : FbH / 360;
    if( Scale < 1 ) Scale = 1;
    const unsigned OutW = 640 * Scale, OutH = 360 * Scale;
    const unsigned OffX = FbW > OutW ? ( ( FbW - OutW ) / 2 ) & ~1u : 0;      // even: 8-byte aligned stores
    const unsigned OffY = FbH > OutH ? ( FbH - OutH ) / 2 : 0;
    m_Logger.Write( FROM, LogNotice, "v32pi milestone 1, frame buffer %ux%u depth %u pitch %u, picture x%u at %u,%u, " __DATE__ " " __TIME__,
                    FbW, FbH, m_pFrameBuffer->GetDepth(), m_pFrameBuffer->GetPitch(), Scale, OffX, OffY );

    R = new SW::Rasterizer();
    Callbacks::ClearScreen = CB_Clear;
    Callbacks::DrawQuad = CB_Draw;
    Callbacks::SetMultiplyColor = CB_Mul;
    Callbacks::SetBlendingMode = CB_Blend;
    Callbacks::SelectTexture = CB_Select;
    Callbacks::LoadTexture = CB_Load;
    Callbacks::UnloadCartridgeTextures = CB_UnloadCart;
    Callbacks::UnloadBiosTexture = CB_UnloadBios;
    Callbacks::LogLine = CB_Log;
    Callbacks::ThrowException = CB_Throw;

    V32Console* C = new V32Console();
    MemoryStorage Bios( bios_start, bios_end - bios_start );
    C->LoadBios( Bios, "embedded" );
#ifdef EMBED_CART
    MemoryStorage Cart( cart_start, cart_end - cart_start );
    C->LoadCartridge( Cart, "embedded" );      // copied into the console's RAM here
#endif
    C->SetGamepadConnection( 0, true );
    C->SetCurrentDate( 2026, 1 );              // no real-time clock yet
    C->SetCurrentTime( 0, 0, 0 );
    C->SetPower( true );
    m_Logger.Write( FROM, LogNotice, "console powered on" );

    const unsigned Pitch = m_pFrameBuffer->GetPitch();
    uint8_t* Base = (uint8_t*)(uintptr_t)m_pFrameBuffer->GetBuffer();
    // two pages if the firmware gave a buffer that big, otherwise draw into the single page we have
    const unsigned Pages = m_pFrameBuffer->GetSize() >= (u32)( (size_t)Pitch * FbH * 2 ) ? 2 : 1;
    m_Logger.Write( FROM, LogNotice, "buffer %u bytes at %p, %u page(s)", m_pFrameBuffer->GetSize(), Base, Pages );
    FbClear( Base, (size_t)Pitch * FbH * Pages );        // black, so the bars stay black
    m_Logger.Write( FROM, LogNotice, "frame buffer cleared" );
    alignas( 8 ) static uint32_t Line[ 4096 ];                        // one scaled picture row
    unsigned Back = Pages - 1;                 // which half of the frame buffer is drawn next
    u64 T0 = CTimer::GetClockTicks64(), Worst = 0, Sum = 0;
    unsigned N = 0;

    for( unsigned Frame = 0;; Frame++ )
    {
        u64 A = CTimer::GetClockTicks64();
        C->RunNextFrame();
        SPUOutputBuffer Audio;
        C->GetFrameSoundOutput( Audio );       // discarded for now

        // RGBA bytes -> the frame buffer's B,G,R,A order, every pixel Scale times wide and tall
        const uint32_t* Src = R->Framebuffer;
        for( unsigned y = 0; y < 360; y++ )
        {
            uint32_t* Out = Line;
            for( int x = 0; x < 640; x++ )
            {
                uint32_t p = *Src++;
                p = ( p & 0xFF00FF00u ) | ( ( p & 0xFF ) << 16 ) | ( ( p >> 16 ) & 0xFF );
                for( unsigned k = 0; k < Scale; k++ ) *Out++ = p;
            }
            uint8_t* Row = Base + ( (size_t)Back * FbH + OffY + y * Scale ) * Pitch + OffX * 4;
            for( unsigned k = 0; k < Scale; k++ )
                FbStore( Row + (size_t)k * Pitch, Line, OutW );
        }
        u64 B = CTimer::GetClockTicks64();

        m_pFrameBuffer->SetVirtualOffset( 0, Back * FbH );
        m_pFrameBuffer->WaitForVerticalSync();
        if( Pages == 2 ) Back ^= 1;

        u64 Used = B - A;
        Sum += Used; N++;
        if( Used > Worst ) Worst = Used;
        if( N == 300 )
        {
            u64 T1 = CTimer::GetClockTicks64();
            m_Logger.Write( FROM, LogNotice, "frame %u: %u us avg, %u us worst per frame (emulation + drawing + copy); %u fps",
                            Frame + 1, (unsigned)( Sum / N ), (unsigned)Worst, (unsigned)( 300ull * 1000000 / ( T1 - T0 ) ) );
            T0 = T1; Sum = 0; Worst = 0; N = 0;
        }
    }
    return ShutdownHalt;
}
