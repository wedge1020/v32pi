// Milestone 1: boot, start the console core with the embedded BIOS (and, if built with EMBED_CART, an embedded
// cartridge), draw every frame with the software rasterizer into a 640x360 frame buffer on HDMI, paced by the
// vertical sync. No input, no sound, no USB storage yet. Progress and timing go to the serial console (115200).
#include "kernel.h"
#include "ConsoleLogic/V32Console.hpp"
#include "v32frame.hpp"
#include "v32input.hpp"
#include <circle/usb/usbgamepad.h>
#include <circle/usb/usbkeyboard.h>
#include <circle/timer.h>
#include <string.h>
#include <string>

using namespace V32;

#define FROM "v32pi"

// Input::FromPad assumes Circle's standard button bits; fail the build if Circle ever changes them
static_assert( Input::K_A == GamePadButtonA && Input::K_B == GamePadButtonB && Input::K_X == GamePadButtonX &&
               Input::K_Y == GamePadButtonY && Input::K_LB == GamePadButtonLB && Input::K_RB == GamePadButtonRB &&
               Input::K_Start == GamePadButtonStart && Input::K_Up == GamePadButtonUp &&
               Input::K_Down == GamePadButtonDown && Input::K_Left == GamePadButtonLeft &&
               Input::K_Right == GamePadButtonRight, "Circle's gamepad button bits changed" );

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

// ---- USB input. The handlers run when a report arrives (interrupt or task level); they only copy the state, under a
// sequence counter so the frame loop never reads a half-written copy.
static const unsigned SoundRate = 44100, SoundQueueMs = 200;     // the console's audio format
static CLogger* PadLog;
static Input::Pad PadCopy;
static uint8_t KeyCopy[ 6 ];
static volatile unsigned PadSeq, KeySeq;
static CUSBGamePadDevice* GamePad;
static CUSBKeyboardDevice* Keyboard;
static bool PadKnown;

static void PadStatus( unsigned, const TGamePadState* S )
{
    Input::Pad P;
    P.Known = PadKnown;
    P.Buttons = S->buttons;
    P.NAxes = S->naxes < Input::Pad::MaxAxes ? S->naxes : Input::Pad::MaxAxes;
    for( int i = 0; i < P.NAxes; i++ )
    {
        P.Axis[ i ] = S->axes[ i ].value;
        P.AxisMin[ i ] = S->axes[ i ].minimum;
        P.AxisMax[ i ] = S->axes[ i ].maximum;
    }
    P.NHats = S->nhats;
    P.Hat = S->nhats > 0 ? S->hats[ 0 ] : 15;
    PadSeq++;  __sync_synchronize();
    PadCopy = P;
    __sync_synchronize();  PadSeq++;
}

static void KeyStatus( unsigned char, const unsigned char Raw[ 6 ] )
{
    KeySeq++;  __sync_synchronize();
    for( int i = 0; i < 6; i++ ) KeyCopy[ i ] = Raw[ i ];
    __sync_synchronize();  KeySeq++;
}

static void PadRemoved( CDevice*, void* )
{
    GamePad = nullptr;
    PadSeq++;  __sync_synchronize();
    PadCopy = Input::Pad();                  // nothing pressed
    __sync_synchronize();  PadSeq++;
}

static void KeyboardRemoved( CDevice*, void* )
{
    Keyboard = nullptr;
    KeySeq++;  __sync_synchronize();
    for( int i = 0; i < 6; i++ ) KeyCopy[ i ] = 0;
    __sync_synchronize();  KeySeq++;
}

static void ReadPad( Input::Pad& P )
{
    unsigned a, b;
    do { a = PadSeq; __sync_synchronize(); P = PadCopy; __sync_synchronize(); b = PadSeq; } while( a != b || ( a & 1 ) );
}

static void ReadKeys( uint8_t K[ 6 ] )
{
    unsigned a, b;
    do { a = KeySeq; __sync_synchronize(); for( int i = 0; i < 6; i++ ) K[ i ] = KeyCopy[ i ]; __sync_synchronize(); b = KeySeq; }
    while( a != b || ( a & 1 ) );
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
    m_pFrameBuffer( nullptr ),
    m_USBHCI( &mInterrupt, &m_Timer, TRUE ),     // TRUE: plug and play
    m_bUSB( false ),
    m_pSound( nullptr )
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

    // USB (gamepad, keyboard). Not fatal: without it the console still runs, just without input.
    m_bUSB = m_USBHCI.Initialize();
    if( !m_bUSB ) m_Logger.Write( FROM, LogError, "USB host controller did not start; no input" );

    // HDMI audio: 44.1 kHz stereo, 16 bit, exactly the console's output. Fed from a queue the DMA drains by itself.
    // (Needs a monitor that accepts HDMI audio; a DVI monitor or HDMI-DVI adapter has nothing to play it on.)
    m_pSound = new CHDMISoundBaseDevice( &mInterrupt, SoundRate, 384 * 4 );
    if( !m_pSound->AllocateQueue( SoundQueueMs ) )
    {
        m_Logger.Write( FROM, LogError, "cannot allocate the sound queue; no sound" );
        delete m_pSound;  m_pSound = nullptr;
    }
    else m_pSound->SetWriteFormat( SoundFormatSigned16, 2 );
    return true;
}

// Called every few frames, from the main (task level) loop: update the USB device tree, then pick up a gamepad and a
// keyboard that were plugged in, and let go of ones that were unplugged.
void CKernel::PollUSB( void )
{
    if( !m_bUSB ) return;
    bool Changed = m_USBHCI.UpdatePlugAndPlay();
    if( !Changed ) return;

    if( !GamePad )
    {
        GamePad = (CUSBGamePadDevice*)mDeviceNameService.GetDevice( "upad", 1, FALSE );
        if( GamePad )
        {
            const TGamePadState* S = GamePad->GetInitialState();
            PadKnown = ( GamePad->GetProperties() & GamePadPropertyIsKnown ) != 0;
            m_Logger.Write( FROM, LogNotice, "gamepad: %d buttons, %d axes, %d hats, %s layout",
                            S ? S->nbuttons : -1, S ? S->naxes : -1, S ? S->nhats : -1, PadKnown ? "standard" : "raw" );
            for( int i = 0; S && i < S->naxes && i < Input::Pad::MaxAxes; i++ )
                m_Logger.Write( FROM, LogNotice, "gamepad: axis %d range %d..%d", i, S->axes[ i ].minimum, S->axes[ i ].maximum );
            GamePad->RegisterRemovedHandler( PadRemoved, this );
            GamePad->RegisterStatusHandler( PadStatus );
        }
    }
    if( !Keyboard )
    {
        Keyboard = (CUSBKeyboardDevice*)mDeviceNameService.GetDevice( "ukbd", 1, FALSE );
        if( Keyboard )
        {
            m_Logger.Write( FROM, LogNotice, "keyboard found" );
            Keyboard->RegisterRemovedHandler( KeyboardRemoved, this );
            Keyboard->RegisterKeyStatusHandlerRaw( KeyStatus );
        }
    }
}

// ---- Input -> console, and the diagnostic overlay
static const V32::GamepadControls ControlMap[ Input::NumControls ] = {
    V32::GamepadControls::Left, V32::GamepadControls::Right, V32::GamepadControls::Up, V32::GamepadControls::Down,
    V32::GamepadControls::ButtonStart, V32::GamepadControls::ButtonA, V32::GamepadControls::ButtonB,
    V32::GamepadControls::ButtonX, V32::GamepadControls::ButtonY, V32::GamepadControls::ButtonL,
    V32::GamepadControls::ButtonR };

// A little grid of squares in the top-left corner of the display (the black bar above the picture on a 640x480 screen,
// otherwise over the picture): which raw button bits, axis directions and hat directions the pad reports, and which
// console controls they became. Plain 32-bit stores, like everything else that touches the frame buffer.
static void FbRect( uint8_t* Base, unsigned Pitch, unsigned X, unsigned Y, unsigned Size, uint32_t Colour )
{
    for( unsigned y = 0; y < Size; y++ )
    {
        volatile uint32_t* P = (volatile uint32_t*)( Base + (size_t)( Y + y ) * Pitch ) + X;
        for( unsigned x = 0; x < Size; x++ ) P[ x ] = Colour;
    }
}

static void DrawOverlay( uint8_t* PageBase, unsigned Pitch, const Input::Overlay& O, const uint8_t K[ 6 ] )
{
    const unsigned Cell = 10, Step = 14, X0 = 4, Y0 = 4;
    auto Row = [&]( unsigned R, const uint8_t* V, unsigned N ) {
        for( unsigned i = 0; i < N; i++ )
            FbRect( PageBase, Pitch, X0 + i * Step, Y0 + R * Step, Cell, V[ i ] ? 0x0000FF00u : 0x00404040u );
    };
    Row( 0, O.Raw, 16 );                              // raw button bits 0..15
    Row( 1, O.Axis, 2 * Input::Pad::MaxAxes );        // per axis: low, high
    Row( 2, O.Hat, 8 );                               // hat directions
    Row( 3, O.Out, Input::NumControls );              // what the console sees
    uint8_t Bits[ 16 ];                               // the first two keys held on a keyboard, as bits (high bit first)
    for( int j = 0; j < 2; j++ )
        for( int i = 0; i < 8; i++ ) Bits[ j * 8 + i ] = K[ j ] >> ( 7 - i ) & 1;
    Row( 4, Bits, 16 );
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

    // sound: a little silence in the queue first, so the first frames do not run it dry, then start the DMA
    unsigned SoundDropped = 0, SoundFrames = 0, SoundLow = ~0u;
    if( m_pSound )
    {
        static int16_t Silence[ 2 * V32::Constants::SPUSamplesPerFrame ];      // zero
        for( int i = 0; i < 3; i++ ) m_pSound->Write( Silence, sizeof Silence );
        if( !m_pSound->Start() )
        {
            m_Logger.Write( FROM, LogError, "cannot start the sound device; no sound" );
            delete m_pSound;  m_pSound = nullptr;
        }
        else m_Logger.Write( FROM, LogNotice, "sound running: %u Hz stereo, %u frame queue", SoundRate, m_pSound->GetQueueSizeFrames() );
    }

    uint16_t Held = 0;                         // controls currently pressed on the console
    bool ShowOverlay = true;
    bool F1Was = false, WasShown = true;
    u64 LastActive = CTimer::GetClockTicks64();     // the overlay hides itself after a minute with no input
    unsigned LastRaw = 0;
    bool SelWas = false;

    for( unsigned Frame = 0;; Frame++ )
    {
        if( ( Frame & 15 ) == 0 ) PollUSB();

        Input::Pad P;
        uint8_t K[ 6 ];
        ReadPad( P );
        ReadKeys( K );
        const uint16_t Now = Input::FromPad( P ) | Input::FromKeys( K );
        for( int i = 0; i < Input::NumControls; i++ )
        {
            const uint16_t Bit = 1u << i;
            if( ( Now ^ Held ) & Bit ) C->SetGamepadControl( 0, ControlMap[ i ], ( Now & Bit ) != 0 );
        }
        const bool Moved = Now != Held;
        Held = Now;
        const bool F1 = Input::HasKey( K, 0x3A );          // F1, or the pad's Select button, toggles the overlay
        const bool Sel = ( P.Buttons >> 8 & 1 ) != 0;
        if( ( F1 && !F1Was ) || ( Sel && !SelWas ) ) { ShowOverlay = !ShowOverlay; LastActive = CTimer::GetClockTicks64(); }
        F1Was = F1;  SelWas = Sel;
        if( Moved || P.Buttons != LastRaw ) LastActive = CTimer::GetClockTicks64();
        LastRaw = P.Buttons;
        if( ShowOverlay && CTimer::GetClockTicks64() - LastActive > 60ull * 1000000 ) ShowOverlay = false;
        if( WasShown && !ShowOverlay )         // wipe what the overlay left in the bars above the picture
            for( unsigned Pg = 0; Pg < Pages; Pg++ )
                FbClear( Base + (size_t)Pg * FbH * Pitch, (size_t)Pitch * ( OffY < 64 ? OffY : 64 ) );
        WasShown = ShowOverlay;

        u64 A = CTimer::GetClockTicks64();
        C->RunNextFrame();
        SPUOutputBuffer Audio;
        C->GetFrameSoundOutput( Audio );
        if( m_pSound )
        {
            // a full queue means the picture is running faster than the sound: drop the frame's samples
            const size_t Bytes = sizeof Audio.Samples;
            if( m_pSound->Write( Audio.Samples, Bytes ) != (int)Bytes ) SoundDropped++;
            unsigned Fill = m_pSound->GetQueueSizeFrames() - m_pSound->GetQueueFramesAvail();
            if( Fill < SoundLow ) SoundLow = Fill;
            SoundFrames++;
        }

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
        if( ShowOverlay ) DrawOverlay( Base + (size_t)Back * FbH * Pitch, Pitch, Input::MakeOverlay( P, Now ), K );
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
            if( m_pSound )
                m_Logger.Write( FROM, LogNotice, "sound: queue %u frames now, lowest %u, %u frames dropped (queue full)",
                                m_pSound->GetQueueSizeFrames() - m_pSound->GetQueueFramesAvail(), SoundLow, SoundDropped );
            SoundLow = ~0u;
            T0 = T1; Sum = 0; Worst = 0; N = 0;
        }
    }
    return ShutdownHalt;
}
