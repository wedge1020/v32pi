// Milestone 1: boot, start the console core with the embedded BIOS (and, if built with EMBED_CART, an embedded
// cartridge), draw every frame with the software rasterizer into a 640x360 frame buffer on HDMI, paced by the
// vertical sync. No input, no sound, no USB storage yet. Progress and timing go to the serial console (115200).
#include "kernel.h"
#include "ConsoleLogic/V32Console.hpp"
#include "v32frame.hpp"
#include "v32input.hpp"
#include "usbstorage.h"
#include "screenlog.h"
#include <circle/usb/usbgamepad.h>
#include <circle/usb/usbkeyboard.h>
#include <circle/timer.h>
#include <circle/multicore.h>
#include <circle/memory.h>
#include <atomic>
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

// ---- the console's drawing callbacks: record the frame's commands (core 0); the render workers replay them
static const unsigned Workers = 3;                 // cores 1..3 draw the picture, one band of rows each
static SW::FrameList Lists[ 2 ];
static SW::FrameList* Rec = &Lists[ 0 ];           // the list being recorded
static void Flush();                               // render what has been recorded so far and wait for it

static uint32_t* BiosTexture = nullptr;
static std::vector< uint32_t* > Textures( 256, nullptr );
static CLogger* Log;

static uint32_t* TexSlot( int id ) { return id < 0 ? BiosTexture : Textures[ id ]; }
static void CB_Clear( GPUColor c )   { Rec->Clear( c ); }
static void CB_Draw( GPUQuad& q )    { Rec->Draw( q ); }
static void CB_Mul( GPUColor c )     { Rec->Multiply( c ); }
static void CB_Blend( int m )        { Rec->Blend( m - 0x20 ); }
static void CB_Select( int id )      { Rec->Texture( TexSlot( id ) ); }
static void CB_Load( int id, void* p )
{
    Flush();                                       // recorded commands point at the old pixels
    uint32_t*& s = id < 0 ? BiosTexture : Textures[ id ];
    if( !s ) s = (uint32_t*)malloc( 1024 * 1024 * 4 );
    if( !s ) { Log->Write( FROM, LogPanic, "out of memory for a texture" ); return; }
    memcpy( s, p, 1024 * 1024 * 4 );
}
static void CB_UnloadCart() { Flush(); for( auto& t : Textures ) { free( t ); t = nullptr; } }
static void CB_UnloadBios() { Flush(); free( BiosTexture ); BiosTexture = nullptr; }
static void CB_Log( const std::string& s ) { Log->Write( FROM, LogDebug, "%s", s.c_str() ); }
static bool Tolerate = false;                      // set while the memory card is written: a failure is reported, not fatal
static void CB_Throw( const std::string& s )
{
    if( Tolerate ) { Log->Write( FROM, LogError, "memory card: %s", s.c_str() ); return; }
    Log->Write( FROM, LogPanic, "console error: %s", s.c_str() );   // LogPanic halts
}

// ---- USB input. The handlers run when a report arrives (interrupt or task level); they only copy the state, under a
// sequence counter so the frame loop never reads a half-written copy.
static const unsigned SoundPerFrame = V32::Constants::SPUSamplesPerFrame;
static const unsigned MaxDrawPixels = 1280 * 720;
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
#ifndef V32PI_NO_STP
    if( ( (uintptr_t)Dst & 15 ) == 0 && ( Pixels & 3 ) == 0 )
    {
        // two 64-bit registers per instruction: half as many bus writes as one 64-bit store each. Plain general
        // register STP, 8-byte aligned at least, which Device memory accepts (unlike DC ZVA or unaligned access).
        const uint64_t* S = (const uint64_t*)Src;
        for( unsigned i = 0; i < Pixels / 4; i++ )
            asm volatile( "stp %1, %2, [%0]" : : "r"( Dst + i * 16 ), "r"( S[ 2 * i ] ), "r"( S[ 2 * i + 1 ] ) : "memory" );
    }
    else
#endif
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

// ---- render pipeline: each worker core replays every recorded command into its own band of rows of one shared
// 640x360 picture, then converts and scales those rows into the frame buffer. Core 0 only runs the console.
struct Job { const SW::FrameList* List; bool Present; uint8_t* Page; };
static SW::Rasterizer* Rast[ Workers ];
static unsigned Bands = 1, Pitch_, OffX_, OffY_, Scale_, OutW_;      // Bands: 1 = render inline on core 0
static Job CurJob;
static std::atomic< unsigned > JobSeq( 0 );
static std::atomic< unsigned > DoneSeq[ Workers ];
static std::atomic< u64 > Busy[ Workers ];                           // microseconds spent rendering
alignas( 64 ) static uint32_t LineBuf[ Workers ][ 4096 ];

static void RenderBand( unsigned w, const Job& j )
{
    j.List->Replay( *Rast[ w ] );
    if( !j.Present ) return;
    // RGBA bytes -> the frame buffer's B,G,R,A order, every pixel Scale times wide and tall
    uint32_t* Line = LineBuf[ w ];
    for( int y = SW::BandEdge( w, Bands ); y < SW::BandEdge( w + 1, Bands ); y++ )
    {
        const uint32_t* Src = Rast[ 0 ]->Framebuffer + y * 640;
        uint32_t* Out = Line;
        for( int x = 0; x < 640; x++ )
        {
            uint32_t p = Src[ x ];
            p = ( p & 0xFF00FF00u ) | ( ( p & 0xFF ) << 16 ) | ( ( p >> 16 ) & 0xFF );
            for( unsigned k = 0; k < Scale_; k++ ) *Out++ = p;
        }
        uint8_t* Row = j.Page + (size_t)( OffY_ + y * Scale_ ) * Pitch_ + OffX_ * 4;
        for( unsigned k = 0; k < Scale_; k++ ) FbStore( Row + (size_t)k * Pitch_, Line, OutW_ );
    }
}

static void WaitIdle( void )
{
    if( Bands <= 1 ) return;
    const unsigned Want = JobSeq.load( std::memory_order_acquire );
    for( unsigned w = 0; w < Workers; w++ )
        while( DoneSeq[ w ].load( std::memory_order_acquire ) != Want ) asm volatile( "yield" );
}

static void Submit( const SW::FrameList* L, bool Present, uint8_t* Page )
{
    WaitIdle();                                    // never overwrite a job a worker is still reading
    CurJob = Job{ L, Present, Page };
    if( Bands > 1 ) JobSeq.fetch_add( 1, std::memory_order_release );
    else
    {
        u64 t = CTimer::GetClockTicks64();
        RenderBand( 0, CurJob );
        Busy[ 0 ] += CTimer::GetClockTicks64() - t;
    }
}

static void Flush( void )
{
    if( Rec->Size() ) Submit( Rec, false, nullptr );
    WaitIdle();
    Rec->Empty();
}

static void WorkerLoop( unsigned w )
{
    unsigned Seen = 0;
    for( ;; )
    {
        while( JobSeq.load( std::memory_order_acquire ) == Seen ) asm volatile( "yield" );
        Seen++;
        const Job j = CurJob;
        u64 t = CTimer::GetClockTicks64();
        RenderBand( w, j );
        Busy[ w ] += CTimer::GetClockTicks64() - t;
        DoneSeq[ w ].store( Seen, std::memory_order_release );
    }
}

#ifdef ARM_ALLOW_MULTI_CORE
class CCores : public CMultiCoreSupport
{
public:
    CCores( CMemorySystem* pMemory ) : CMultiCoreSupport( pMemory ) {}
    void Run( unsigned nCore ) override
    {
        if( nCore >= 1 && nCore <= Workers ) WorkerLoop( nCore - 1 );
        for( ;; ) asm volatile( "wfe" );
    }
};
static CCores* Cores;
#endif


CKernel::CKernel( void )
:   CStdlibApp( FROM ),
    m_ScreenLog( &m_Serial ),
    m_Timer( &mInterrupt ),
    m_Logger( mOptions.GetLogLevel(), &m_Timer ),
    m_pFrameBuffer( nullptr ),
    m_USBHCI( &mInterrupt, &m_Timer, TRUE ),     // TRUE: plug and play
    m_bUSB( false ),
    m_pSound( nullptr ),
    m_pThrottle( nullptr )
{
}

bool CKernel::Initialize( void )
{
    if( !CStdlibApp::Initialize() ) return false;
    mActLED.Blink( 3 );                    // the LED blinks 3 times: the kernel started
    if( !m_Serial.Initialize( 115200 ) ) return false;
    if( !m_Logger.Initialize( &m_ScreenLog ) ) return false;      // serial and screen
    if( !m_Timer.Initialize() ) return false;

    // The display's own size (the firmware does not give a 640x360 surface: it showed 480 rows and stretched them),
    // 32 bits, twice as tall for double buffering. The 640x360 picture is scaled by a whole number and centred.
    m_pFrameBuffer = new CBcmFrameBuffer( 0, 0, 32, 0, 0, 0, true );
    if( !m_pFrameBuffer->Initialize() )
    {
        m_Logger.Write( FROM, LogError, "cannot create the frame buffer" );
        return false;
    }

    // from here on log lines are also drawn on the screen (until the picture starts)
    m_ScreenLog.Attach( (uint8_t*)(uintptr_t)m_pFrameBuffer->GetBuffer(), m_pFrameBuffer->GetPitch(), m_pFrameBuffer->GetWidth(),
                        m_pFrameBuffer->GetHeight(),
                        m_pFrameBuffer->GetSize() >= (u32)( (size_t)m_pFrameBuffer->GetPitch() * m_pFrameBuffer->GetHeight() * 2 ) ? 2 : 1 );

    // CPU at its top clock (the firmware may leave it lower). Needs the timer, so not in the constructor.
    m_pThrottle = new CCPUThrottle( CPUSpeedMaximum );
    m_Logger.Write( FROM, LogNotice, "CPU clock %u MHz (max %u)", m_pThrottle->GetClockRate() / 1000000, m_pThrottle->GetMaxClockRate() / 1000000 );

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

// 3x5 digits for the statistics under the input grid (no font needed anywhere else)
static const uint16_t Digit[ 10 ] = { 0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF };
static void DrawNumber( uint8_t* PageBase, unsigned Pitch, unsigned X, unsigned Y, unsigned Value, unsigned Digits )
{
    for( unsigned d = 0; d < Digits; d++ )
    {
        unsigned Div = 1;
        for( unsigned i = 1; i < Digits - d; i++ ) Div *= 10;
        const uint16_t G = Digit[ Value / Div % 10 ];
        for( unsigned r = 0; r < 5; r++ )
            for( unsigned c = 0; c < 3; c++ )
                FbRect( PageBase, Pitch, X + d * 10 + c * 2, Y + r * 2, 2, G >> ( 14 - ( r * 3 + c ) ) & 1 ? 0x00FFFFFFu : 0x00202020u );
    }
}

struct Stats { unsigned Fps, EmuUs, WaitUs, WorkerUs, WorstUs, Dropped, QueueLow, Mhz, LoadMs, LoadKBs; };
static Stats Shown;

// ---- cartridge and memory card from USB sticks (raw images at byte 0, see docs/MEDIA.md)
static CUsbStorage UsbSlot[ 4 ];                   // one per possible "umsd" device
static bool CardLoaded = false;
static CUsbStorage* CardStorage = nullptr;         // the stick the card lives on (to see whether it has failed); null for a RAM card

// A window onto part of another storage: the memory card kept at the end of the cartridge stick.
class CSlice : public V32::Storage
{
public:
    void Set( V32::Storage* P, uint64_t Off, uint64_t Len ) { m_P = P; m_Off = Off; m_Len = Len; }
    virtual uint64_t Size() { return m_Len; }
    virtual bool Read( uint64_t O, void* B, size_t N ) { return O + N <= m_Len && m_P->Read( m_Off + O, B, N ); }
    virtual bool Write( uint64_t O, const void* B, size_t N ) { return O + N <= m_Len && m_P->Write( m_Off + O, B, N ); }
private:
    V32::Storage* m_P = nullptr;
    uint64_t m_Off = 0, m_Len = 0;
};

// A memory card that lives in RAM only (nothing to save to): games that read the card at start-up must still find one.
class CRamCard : public V32::Storage
{
public:
    bool Init() { m_D = (uint8_t*)calloc( 1, Bytes ); if( m_D ) memcpy( m_D, "V32-MEMC", 8 ); return m_D != nullptr; }
    virtual uint64_t Size() { return Bytes; }
    virtual bool Read( uint64_t O, void* B, size_t N ) { if( !m_D || O + N > Bytes ) return false; memcpy( B, m_D + O, N ); return true; }
    virtual bool Write( uint64_t O, const void* B, size_t N ) { if( !m_D || O + N > Bytes ) return false; memcpy( m_D + O, B, N ); return true; }
    static const size_t Bytes = 8 + V32::Constants::MemoryCardSize * 4;
private:
    uint8_t* m_D = nullptr;
};
static CSlice TailCard;
static CRamCard RamCard;

enum MediaKind { MediaUnreadable, MediaCart, MediaCard, MediaOther };
static MediaKind Classify( CUsbStorage& S )
{
    char Sig[ 8 ];
    if( S.Size() < 512 || !S.Read( 0, Sig, 8 ) ) return MediaUnreadable;
    if( memcmp( Sig, "V32-CART", 8 ) == 0 ) return MediaCart;
    if( memcmp( Sig, "V32-MEMC", 8 ) == 0 ) return MediaCard;
    return MediaOther;
}

// a stick is blank when its first 1 MiB + 8 bytes (the size of a card image) are all zero
static bool IsBlank( V32::Storage& S )
{
    const size_t Need = 8 + Constants::MemoryCardSize * 4;
    if( S.Size() < Need ) return false;
    alignas( 64 ) static uint8_t Buf[ 64 * 1024 ];
    for( size_t Pos = 0; Pos < Need; Pos += sizeof Buf )
    {
        size_t Len = Need - Pos < sizeof Buf ? Need - Pos : sizeof Buf;
        if( !S.Read( Pos, Buf, Len ) ) return false;
        for( size_t i = 0; i < Len; i++ ) if( Buf[ i ] ) return false;
    }
    return true;
}

bool CKernel::LoadMedia( V32Console* C, uint8_t* Base, unsigned Pitch )
{
    const u64 T0 = CTimer::GetClockTicks64();
    u64 CartAt = 0;
    CUsbStorage *Cart = nullptr, *Card = nullptr, *Other = nullptr;
    V32::Storage* CardS = nullptr;                          // what the card is read from and saved to
    unsigned Probed = 0;
    bool FormatHeld = false;

    // Wait for the sticks to enumerate: until both are there, or 2 s after the cartridge appears, or 8 s.
    // Top-left of the screen: green = cartridge found, blue = memory card found, and a white bar for the time used.
    for( ;; )
    {
        PollUSB();
        for( unsigned n = 1; n <= 4; n++ )
        {
            if( Probed >> n & 1 ) continue;
            CDevice* D = mDeviceNameService.GetDevice( "umsd", n, TRUE );
            if( !D ) continue;
            CUsbStorage* S = &UsbSlot[ n - 1 ];
            if( !S->Attach( D ) ) { m_Logger.Write( FROM, LogError, "out of memory for the USB read buffer" ); continue; }
            MediaKind Kind = Classify( *S );
            if( Kind == MediaUnreadable ) continue;                // not ready yet: try again
            Probed |= 1u << n;
            m_Logger.Write( FROM, LogNotice, "USB stick %u: %llu bytes, %s", n, (unsigned long long)S->Size(),
                            Kind == MediaCart ? "cartridge" : Kind == MediaCard ? "memory card" : "not a Vircon32 image" );
            if( Kind == MediaCart && !Cart ) { Cart = S; CartAt = CTimer::GetClockTicks64(); }
            else if( Kind == MediaCard && !Card ) Card = S;
            else if( Kind == MediaOther && !Other ) Other = S;
        }

        Input::Pad P;  uint8_t K[ 6 ];
        ReadPad( P );  ReadKeys( K );
        const uint16_t Chord = Input::L | Input::R | Input::Start;
        if( ( ( Input::FromPad( P ) | Input::FromKeys( K ) ) & Chord ) == Chord ) FormatHeld = true;

        const u64 Now = CTimer::GetClockTicks64();
        const unsigned Used = (unsigned)( ( Now - T0 ) / 1000 );   // ms
        const unsigned X0 = m_pFrameBuffer->GetWidth() - 230;          // top-right, clear of the log text
        FbRect( Base, Pitch, X0, 4, 10, Cart ? 0x0000FF00u : 0x00404040u );
        FbRect( Base, Pitch, X0 + 14, 4, 10, Card ? 0x00FF0000u : 0x00404040u );
        FbRect( Base, Pitch, X0, 18, 4 + Used / 40, 0x00FFFFFFu );   // 8 s = 204 px
        if( ( Cart && Card ) || Used > 8000 || ( Cart && ( Now - CartAt ) > 2000000 ) ) break;
        m_Timer.MsDelay( 50 );
    }

    // an unknown stick becomes the memory card if there is no card yet, and it is blank or the format buttons
    // (L + R + Start, or Q + W + Enter) were held while we waited
    if( !Card && Other )
    {
        if( IsBlank( *Other ) || FormatHeld )
        {
            m_Logger.Write( FROM, LogNotice, "formatting a new memory card (%s)", FormatHeld ? "buttons held" : "blank stick" );
            // write the empty card image ourselves: a stick that cannot be written is skipped, the game still starts
            const size_t N = 8 + V32::Constants::MemoryCardSize * 4;
            uint8_t* Img = (uint8_t*)calloc( 1, N );
            bool Ok = false;
            if( Img ) { memcpy( Img, "V32-MEMC", 8 ); Ok = Other->Write( 0, Img, N ); free( Img ); }
            if( Ok ) Card = Other;
            else m_Logger.Write( FROM, LogError, "cannot write to this stick: running without a memory card" );
        }
        else m_Logger.Write( FROM, LogWarning, "a stick is not a memory card; hold L+R+Start while powering on to format it" );
    }

    FbRect( Base, Pitch, m_pFrameBuffer->GetWidth() - 230, 4, 10, 0x0000FFFFu );    // yellow: loading (a big cartridge takes a while)
    bool Loaded = false;
    if( Cart )
    {
        m_Logger.Write( FROM, LogNotice, "heap free: low %u MB, high %u MB; loading the cartridge from USB...",
                        (unsigned)( CMemorySystem::Get()->GetHeapFreeSpace( HEAP_LOW ) >> 20 ), (unsigned)( CMemorySystem::Get()->GetHeapFreeSpace( HEAP_HIGH ) >> 20 ) );
        const u64 L0 = CTimer::GetClockTicks64();
        C->LoadCartridge( *Cart, "usb" );
        const unsigned Ms = (unsigned)( ( CTimer::GetClockTicks64() - L0 ) / 1000 );
        const unsigned long long Bytes = Cart->BytesRead();
        Shown.LoadMs = Ms;  Shown.LoadKBs = Ms ? (unsigned)( Bytes / Ms ) : 0;          // bytes per ms = KB/s
        m_Logger.Write( FROM, LogNotice, "heap free after load: low %u MB, high %u MB",
                        (unsigned)( CMemorySystem::Get()->GetHeapFreeSpace( HEAP_LOW ) >> 20 ), (unsigned)( CMemorySystem::Get()->GetHeapFreeSpace( HEAP_HIGH ) >> 20 ) );
        m_Logger.Write( FROM, LogNotice, "cartridge loaded: %llu KB read in %u ms, %u KB/s", Bytes / 1024, Ms, Shown.LoadKBs );
        Loaded = true;
    }
    if( Card ) CardS = Card;
    else if( Cart && Cart->Size() > 4u << 20 )
    {
        // no card stick: keep the card in the last 2 MiB of the cartridge stick (the cartridge is at the start, so they never meet)
        const uint64_t Off = ( Cart->Size() - ( 2u << 20 ) ) & ~(uint64_t)511;
        if( Cart->BytesRead() + 65536 <= Off )
        {
            TailCard.Set( Cart, Off, CRamCard::Bytes );
            char Sig[ 8 ];
            const bool Has = TailCard.Read( 0, Sig, 8 ) && memcmp( Sig, "V32-MEMC", 8 ) == 0;
            if( Has ) { CardS = &TailCard;  Card = Cart;  m_Logger.Write( FROM, LogNotice, "memory card found at the end of the cartridge stick" ); }
            else if( FormatHeld || IsBlank( TailCard ) )
            {
                uint8_t* Img = (uint8_t*)calloc( 1, CRamCard::Bytes );
                bool Ok = false;
                if( Img ) { memcpy( Img, "V32-MEMC", 8 ); Ok = TailCard.Write( 0, Img, CRamCard::Bytes ); free( Img ); }
                if( Ok ) { CardS = &TailCard;  Card = Cart;  m_Logger.Write( FROM, LogNotice, "new memory card made at the end of the cartridge stick (%s)", FormatHeld ? "buttons held" : "blank area" ); }
                else m_Logger.Write( FROM, LogError, "cannot write to the cartridge stick" );
            }
            else m_Logger.Write( FROM, LogWarning, "no memory card on the cartridge stick; hold L+R+Start while powering on to make one at its end" );
        }
    }
    if( !CardS && RamCard.Init() )
    {
        CardS = &RamCard;
        m_Logger.Write( FROM, LogWarning, "no memory card: using one in RAM, nothing is kept after power off" );
    }
    if( CardS )
    {
        Tolerate = true;
        C->LoadMemoryCard( *CardS, "usb" );
        Tolerate = false;
        if( C->HasMemoryCard() ) { CardStorage = Card;  CardLoaded = true;  m_Logger.Write( FROM, LogNotice, "memory card loaded" ); }
        else m_Logger.Write( FROM, LogError, "memory card could not be read: running without one" );
    }
    return Loaded;
}

CStdlibApp::TShutdownMode CKernel::Run( void )
{
    Log = &m_Logger;
    const unsigned FbW = m_pFrameBuffer->GetWidth(), FbH = m_pFrameBuffer->GetHeight();
    unsigned Scale = FbW / 640 < FbH / 360 ? FbW / 640 : FbH / 360;
    if( Scale < 1 ) Scale = 1;
    // Frame buffer stores are slow (about 0.4 GB/s measured: a 1920x1080 frame took 20 ms). Keep the drawn area to
    // what fits in the frame time, 1280x720 at most; a bigger display just gets black borders around it.
    while( Scale > 1 && 640u * Scale * 360u * Scale > MaxDrawPixels ) Scale--;
    const unsigned OutW = 640 * Scale, OutH = 360 * Scale;
    const unsigned OffX = FbW > OutW ? ( ( FbW - OutW ) / 2 ) & ~3u : 0;      // multiple of 4 pixels: 16-byte aligned stores
    const unsigned OffY = FbH > OutH ? ( FbH - OutH ) / 2 : 0;
    m_Logger.Write( FROM, LogNotice, "v32pi milestone 1, frame buffer %ux%u depth %u pitch %u, picture x%u at %u,%u, " __DATE__ " " __TIME__,
                    FbW, FbH, m_pFrameBuffer->GetDepth(), m_pFrameBuffer->GetPitch(), Scale, OffX, OffY );

    for( unsigned w = 0; w < Workers; w++ ) { Rast[ w ] = new SW::Rasterizer(); if( w ) Rast[ w ]->SetTarget( Rast[ 0 ]->Framebuffer ); }
    Pitch_ = m_pFrameBuffer->GetPitch();  OffX_ = OffX;  OffY_ = OffY;  Scale_ = Scale;  OutW_ = OutW;
    Bands = 1;
    Rast[ 0 ]->SetBand( 0, SW::Rasterizer::H );
#ifdef ARM_ALLOW_MULTI_CORE
    for( unsigned w = 0; w < Workers; w++ ) Rast[ w ]->SetBand( SW::BandEdge( w, Workers ), SW::BandEdge( w + 1, Workers ) );
    Bands = Workers;                               // set before the cores start: they read it
    Cores = new CCores( CMemorySystem::Get() );
    if( Cores->Initialize() ) m_Logger.Write( FROM, LogNotice, "render workers started on cores 1-%u", Workers );
    else
    {
        m_Logger.Write( FROM, LogError, "cannot start the other cores; rendering on core 0" );
        Bands = 1;  Rast[ 0 ]->SetBand( 0, SW::Rasterizer::H );
    }
#else
    m_Logger.Write( FROM, LogWarning, "built without ARM_ALLOW_MULTI_CORE; rendering on core 0" );
#endif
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
    // The framebuffer exists but nothing is drawn yet; LoadMedia uses its top-left corner for status squares.
    const unsigned Pitch0 = m_pFrameBuffer->GetPitch();
    uint8_t* Base0 = (uint8_t*)(uintptr_t)m_pFrameBuffer->GetBuffer();
    bool HaveCart = LoadMedia( C, Base0, Pitch0 );
#ifdef EMBED_CART
    MemoryStorage Cart( cart_start, cart_end - cart_start );
    if( !HaveCart )
    {
        C->LoadCartridge( Cart, "embedded" );      // copied into the console's RAM here
        m_Logger.Write( FROM, LogNotice, "no cartridge on USB: using the one built into the image" );
    }
#else
    if( !HaveCart ) m_Logger.Write( FROM, LogWarning, "no cartridge found; the BIOS will say so" );
#endif
    if( HaveCart )                             // leave the boot messages up for a moment so they can be read
    {
        m_Logger.Write( FROM, LogNotice, "starting in 4 seconds" );
        m_Timer.MsDelay( 4000 );
    }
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
    FbClear( Base, (size_t)Pitch * FbH * Pages );        // black, so the bars stay black (also wipes LoadMedia's squares)
    m_Logger.Write( FROM, LogNotice, "frame buffer cleared" );
    int Pending = -1;                          // page rendered by the workers, to be shown next
    unsigned Back = Pages - 1;                 // which half of the frame buffer is drawn next
    u64 T0 = CTimer::GetClockTicks64(), Worst = 0, Sum = 0;
    unsigned N = 0;

    // sound: a little silence in the queue first, so the first frames do not run it dry, then start the DMA
    u64 SaveDue = 0;
    u64 WaitSum = 0, EmuSum = 0, NextFrame = CTimer::GetClockTicks64();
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

    m_ScreenLog.ClearScreen();                 // the picture takes over the screen (after the last start-up lines)
    m_ScreenLog.SetQuiet( true );              // the picture starts: from now on only trouble is drawn over it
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
        const u64 AfterEmu = CTimer::GetClockTicks64();
        EmuSum += AfterEmu - A;
        SPUOutputBuffer Audio;
        C->GetFrameSoundOutput( Audio );
        if( m_pSound )
        {
            // a full queue means the picture is running faster than the sound: drop the frame's samples
            const size_t Bytes = sizeof Audio.Samples;
            if( m_pSound->Write( Audio.Samples, Bytes ) != (int)Bytes ) SoundDropped++;
            unsigned Fill = m_pSound->GetQueueFramesAvail();                 // frames waiting to be played
            if( Fill < SoundLow ) SoundLow = Fill;
            SoundFrames++;
        }

        // The workers have been drawing the previous frame while the console ran this one. Show it, then hand them
        // this frame's commands, to be drawn into the other page while it is on screen.
        const u64 W0 = CTimer::GetClockTicks64();
        WaitIdle();
        WaitSum += CTimer::GetClockTicks64() - W0;
        if( Pending >= 0 )
        {
            if( ShowOverlay )
            {
                uint8_t* Pg = Base + (size_t)Pending * FbH * Pitch;
                DrawOverlay( Pg, Pitch, Input::MakeOverlay( P, Now ), K );
                const unsigned V[ 10 ] = { Shown.Fps, Shown.EmuUs, Shown.WaitUs, Shown.WorkerUs, Shown.WorstUs, Shown.Dropped, Shown.QueueLow, Shown.Mhz, Shown.LoadMs, Shown.LoadKBs };
                for( unsigned i = 0; i < 10; i++ ) DrawNumber( Pg, Pitch, 4, 4 + 5 * 14 + i * 14, V[ i ], 6 );
            }
            m_pFrameBuffer->SetVirtualOffset( 0, Pending * FbH );
            m_pFrameBuffer->WaitForVerticalSync();
        }
        Submit( Rec, true, Base + (size_t)Back * FbH * Pitch );
        Pending = Back;
        if( Pages == 2 ) Back ^= 1;
        Rec = Rec == &Lists[ 0 ] ? &Lists[ 1 ] : &Lists[ 0 ];
        Rec->Empty();                                  // that list's job finished before this Submit
        if( CardLoaded && C->WasMemoryCardModified() )   // write the card two seconds after the console first changed it
        {
            if( SaveDue == 0 ) SaveDue = CTimer::GetClockTicks64() + 2000000;
            else if( CTimer::GetClockTicks64() >= SaveDue )
            {
                Tolerate = true;
                C->SaveMemoryCard();
                Tolerate = false;
                SaveDue = 0;
                if( CardStorage && CardStorage->Failed() ) { CardLoaded = false;  m_Logger.Write( FROM, LogError, "memory card write failed: saving is off until the next boot" ); }
                else if( CardStorage ) m_Logger.Write( FROM, LogNotice, "memory card saved" );
            }
        }
        u64 B = CTimer::GetClockTicks64();

        // Pace the console to exactly 60 frames a second. The firmware's vsync wait does not block on the Pi 5, so
        // the frame loop would run as fast as it can. With sound, hold until the audio queue has drained to a few
        // frames (the audio clock is the exact 44.1 kHz the console expects); otherwise follow the system timer.
        if( m_pSound )
        {
            const u64 Limit = CTimer::GetClockTicks64() + 40000;
            while( m_pSound->GetQueueFramesAvail() > 3 * SoundPerFrame && CTimer::GetClockTicks64() < Limit ) { }
        }
        else
        {
            NextFrame += 16667;
            u64 Now64 = CTimer::GetClockTicks64();
            if( Now64 > NextFrame + 100000 ) NextFrame = Now64;           // fell far behind: do not try to catch up
            while( CTimer::GetClockTicks64() < NextFrame ) { }
        }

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
                                m_pSound->GetQueueFramesAvail(), SoundLow, SoundDropped );
            Shown.Fps = (unsigned)( 300ull * 1000000 / ( T1 - T0 ) );
            Shown.EmuUs = (unsigned)( EmuSum / N );
            Shown.WaitUs = (unsigned)( WaitSum / N );
            WaitSum = 0;
            u64 Peak = 0;                                     // busiest worker, per frame
            for( unsigned w = 0; w < Workers; w++ ) { u64 b = Busy[ w ].exchange( 0 ); if( b > Peak ) Peak = b; }
            Shown.WorkerUs = (unsigned)( Peak / N );
            Shown.Mhz = m_pThrottle->GetClockRate() / 1000000;
            m_pThrottle->Update();
            Shown.WorstUs = (unsigned)Worst;
            Shown.Dropped = SoundDropped;
            Shown.QueueLow = SoundLow == ~0u ? 0 : SoundLow;
            EmuSum = 0;
            SoundLow = ~0u;
            T0 = T1; Sum = 0; Worst = 0; N = 0;
        }
    }
    return ShutdownHalt;
}
