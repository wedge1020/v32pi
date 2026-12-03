// v32pi host harness: ConsoleLogic + software rasterizer, headless.
//
//   v32pi [--bios FILE|embedded] [--cart IMAGE] [--card IMAGE] [--frames N]
//         [--out DIR] [--bands N] [--dump 60,300,...] [--press start@200+4]... [--hash]
//         [--fixed-clock] [-v] [--version]
//
// The BIOS is the one compiled into the program unless --bios names another.
// IMAGE is a file or a raw device; the image starts at byte 0 and the device may be larger.
#include "ConsoleLogic/V32Console.hpp"
#include "storage_file.hpp"
#include "v32pi.h"
#include "v32frame.hpp"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <string>
#include <vector>
#include <stdexcept>
#include <thread>

using namespace V32;

// BIOS baked into the program image, exactly as it will be on the Pi
#ifdef EMBED_BIOS
__asm__( ".section .rodata\n.balign 4\n.global bios_start\nbios_start:\n"
         ".incbin \"" EMBED_BIOS "\"\n.global bios_end\nbios_end:\n.previous\n" );
extern "C" const uint8_t bios_start[], bios_end[];
#endif

static SW::Rasterizer* R;
static int Bands = 1;                       // --bands N: draw each frame in N screen bands on N threads
static SW::Rasterizer* BandR[ 8 ];          // BandR[ 0 ] is R
static SW::FrameList* Frame;

static void Flush()                         // replay what was recorded, one band per thread
{
    if( Bands <= 1 || Frame->Size() == 0 ) return;
    std::vector< std::thread > T;
    for( int i = 1; i < Bands; i++ ) T.emplace_back( [ i ]() { Frame->Replay( *BandR[ i ] ); } );
    Frame->Replay( *BandR[ 0 ] );
    for( auto& t : T ) t.join();
    Frame->Empty();
}
static std::vector< uint32_t* > Textures( 256, nullptr );   // cartridge textures
static uint32_t* BiosTexture = nullptr;
static int Selected = -1;
static int Verbose = 0;

static uint32_t* TexSlot( int id ) { return id < 0 ? BiosTexture : Textures[ id ]; }

static void CB_Clear( GPUColor c )            { if( Bands > 1 ) Frame->Clear( c ); else R->Clear( c ); }
static void CB_Draw( GPUQuad& q )             { if( Bands > 1 ) Frame->Draw( q ); else R->Draw( q ); }
static void CB_Mul( GPUColor c )              { if( Bands > 1 ) Frame->Multiply( c ); else R->SetMultiply( c ); }
static void CB_Blend( int m )                 { if( Bands > 1 ) Frame->Blend( m - 0x20 ); else R->SetBlend( m - 0x20 ); }
static void CB_Select( int id )               { Selected = id; if( Bands > 1 ) Frame->Texture( TexSlot( id ) ); else R->SetTexture( TexSlot( id ) ); }
static void CB_Load( int id, void* p )
{
    Flush();                                // textures must not change under recorded commands
    uint32_t*& s = id < 0 ? BiosTexture : Textures[ id ];
    if( !s ) s = (uint32_t*)malloc( 1024 * 1024 * 4 );
    memcpy( s, p, 1024 * 1024 * 4 );
}
static void CB_UnloadCart()  { Flush(); for( auto& t : Textures ) { free( t ); t = nullptr; } }
static void CB_UnloadBios()  { Flush(); free( BiosTexture ); BiosTexture = nullptr; }
static void CB_Log( const std::string& s )   { if( Verbose ) fprintf( stderr, "[v32] %s\n", s.c_str() ); }
static void CB_Throw( const std::string& s ) { throw std::runtime_error( s ); }

static void WritePPM( const char* path, const uint32_t* fb )
{
    FILE* f = fopen( path, "wb" );
    if( !f ) return;
    fprintf( f, "P6\n640 360\n255\n" );
    for( int i = 0; i < 640 * 360; i++ )
    {
        uint8_t px[ 3 ] = { (uint8_t)fb[ i ], (uint8_t)( fb[ i ] >> 8 ), (uint8_t)( fb[ i ] >> 16 ) };
        fwrite( px, 1, 3, f );
    }
    fclose( f );
}

static void WriteWav( const char* path, const std::vector< SPUSample >& s )
{
    FILE* f = fopen( path, "wb" );
    if( !f ) return;
    uint32_t bytes = (uint32_t)( s.size() * 4 ), v;
    uint16_t h;
    fwrite( "RIFF", 1, 4, f ); v = 36 + bytes; fwrite( &v, 4, 1, f );
    fwrite( "WAVEfmt ", 1, 8, f ); v = 16; fwrite( &v, 4, 1, f );
    h = 1; fwrite( &h, 2, 1, f ); h = 2; fwrite( &h, 2, 1, f );
    v = 44100; fwrite( &v, 4, 1, f ); v = 44100 * 4; fwrite( &v, 4, 1, f );
    h = 4; fwrite( &h, 2, 1, f ); h = 16; fwrite( &h, 2, 1, f );
    fwrite( "data", 1, 4, f ); fwrite( &bytes, 4, 1, f );
    fwrite( s.data(), 4, s.size(), f );
    fclose( f );
}

static uint64_t Hash( const uint32_t* p, size_t n )
{
    uint64_t h = 1469598103934665603ull;
    for( size_t i = 0; i < n; i++ ) { h ^= p[ i ]; h *= 1099511628211ull; }
    return h;
}

struct Press { int frame; int hold; GamepadControls ctl; };

static bool ParseControl( const std::string& n, GamepadControls& c )
{
    static const char* names[] = { "left", "right", "up", "down", "start", "a", "b", "x", "y", "l", "r" };
    for( int i = 0; i < 11; i++ ) if( n == names[ i ] ) { c = (GamepadControls)i; return true; }
    return false;
}

static double Now()
{
    timespec t; clock_gettime( CLOCK_MONOTONIC, &t );
    return t.tv_sec + t.tv_nsec * 1e-9;
}

int main( int argc, char** argv )
{
    std::string bios, cart, out = ".", card;
    int frames = 600;
    bool FixedClock = false, PrintHash = false;
    std::vector< int > dumps;
    std::vector< Press > presses;

    for( int i = 1; i < argc; i++ )
    {
        std::string a = argv[ i ];
        auto next = [&]() -> std::string { return i + 1 < argc ? argv[ ++i ] : ""; };
        if( a == "--bios" ) bios = next();
        else if( a == "--cart" ) cart = next();
        else if( a == "--out" ) out = next();
        else if( a == "--bands" ) { Bands = atoi( next().c_str() ); if( Bands < 1 || Bands > 8 ) { fprintf( stderr, "--bands: 1 to 8\n" ); return 2; } }
        else if( a == "--card" ) card = next();
        else if( a == "--frames" ) frames = atoi( next().c_str() );
        else if( a == "-v" ) Verbose = 1;
        else if( a == "--fixed-clock" ) FixedClock = true;
        else if( a == "--hash" ) PrintHash = true;
        else if( a == "--version" ) { printf( "v32pi %s\n", V32PI_VERSION ); return 0; }
        else if( a == "--dump" )
        {
            std::string s = next(); size_t p = 0;
            while( p < s.size() ) { dumps.push_back( atoi( s.c_str() + p ) ); p = s.find( ',', p ); if( p == std::string::npos ) break; p++; }
        }
        else if( a == "--press" )   // name@frame+hold
        {
            std::string s = next();
            size_t at = s.find( '@' ), plus = s.find( '+' );
            Press pr; pr.hold = 3;
            if( at == std::string::npos || !ParseControl( s.substr( 0, at ), pr.ctl ) ) { fprintf( stderr, "bad --press %s\n", s.c_str() ); return 2; }
            pr.frame = atoi( s.c_str() + at + 1 );
            if( plus != std::string::npos ) pr.hold = atoi( s.c_str() + plus + 1 );
            presses.push_back( pr );
        }
    }

    R = new SW::Rasterizer();
    Frame = new SW::FrameList();
    BandR[ 0 ] = R;
    for( int i = 1; i < 8; i++ ) { BandR[ i ] = new SW::Rasterizer(); BandR[ i ]->SetTarget( R->Framebuffer ); }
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
    std::vector< SPUSample > audio;
    double rasterTime = 0, worstFrame = 0;
    uint64_t lastHash = 0;
    int sameRun = 0;

    try
    {
#ifdef EMBED_BIOS
        MemoryStorage biosMem( bios_start, bios_end - bios_start );
        if( bios.empty() || bios == "embedded" ) C->LoadBios( biosMem, "embedded" );
        else
#endif
        { FileStorage bf( bios ); C->LoadBios( bf, bios ); }

        FileStorage cartFile( cart );
        if( !cart.empty() && !cartFile.Ok() ) { fprintf( stderr, "v32pi: cannot open cartridge '%s'\n", cart.c_str() ); return 2; }
        if( !cart.empty() ) C->LoadCartridge( cartFile, cart );   // fully loaded into RAM here

        FileStorage cardFile( card, true );
        if( !card.empty() )
        {
            uint64_t sz = cardFile.Size();
            if( sz == 0 )
            {   // new image file: make and format it
                cardFile.Resize( 8 + Constants::MemoryCardSize * 4 );
                C->CreateMemoryCard( cardFile );
            }
            C->LoadMemoryCard( cardFile, card );
        }
        C->SetGamepadConnection( 0, true );

        if( FixedClock )
        {   // 2026-01-01 00:00:00, so that runs (and their hashes) never depend on the real date
            C->SetCurrentDate( 2026, 1 );
            C->SetCurrentTime( 0, 0, 0 );
        }
        else
        {
            time_t now = time( nullptr ); tm lt; localtime_r( &now, &lt );
            C->SetCurrentDate( lt.tm_year + 1900, lt.tm_yday + 1 );
            C->SetCurrentTime( lt.tm_hour, lt.tm_min, lt.tm_sec );
        }

        for( int i = 0; i < Bands; i++ ) BandR[ i ]->SetBand( SW::BandEdge( i, Bands ), SW::BandEdge( i + 1, Bands ) );
        C->SetPower( true );

        for( int f = 0; f < frames; f++ )
        {
            for( auto& p : presses )
            {
                if( f == p.frame ) C->SetGamepadControl( 0, p.ctl, true );
                if( f == p.frame + p.hold ) C->SetGamepadControl( 0, p.ctl, false );
            }

            R->PixelsWritten = 0; R->QuadsDrawn = 0;
            double t0 = Now();
            C->RunNextFrame();
            Flush();
            double dt = Now() - t0;     // includes CPU emulation; rasterizer is inline in it
            rasterTime += dt; if( dt > worstFrame ) worstFrame = dt;

            SPUOutputBuffer ab;
            C->GetFrameSoundOutput( ab );
            audio.insert( audio.end(), ab.Samples, ab.Samples + Constants::SPUSamplesPerFrame );

            uint64_t h = Hash( R->Framebuffer, 640 * 360 );
            sameRun = ( h == lastHash ) ? sameRun + 1 : 0;
            lastHash = h;

            if( Verbose && f % 60 == 0 )
                fprintf( stderr, "frame %4d  cpu %5.1f%%  gpu %5.1f%%  quads %4u  px %7llu  hash %016llx%s\n",
                         f, C->GetCPULoad(), C->GetGPULoad(), R->QuadsDrawn,
                         (unsigned long long)R->PixelsWritten, (unsigned long long)h,
                         C->IsCPUHalted() ? "  HALTED" : "" );

            for( int d : dumps )
                if( d == f )
                {
                    if( PrintHash ) printf( "frame %d %016llx\n", f, (unsigned long long)h );
                    char p[ 512 ]; snprintf( p, sizeof p, "%s/frame_%05d.ppm", out.c_str(), f );
                    WritePPM( p, R->Framebuffer );
                }
        }

        if( !card.empty() && C->WasMemoryCardModified() ) C->SaveMemoryCard();

        if( PrintHash )
        {   // FNV-1a over the 16-bit samples, left then right
            uint64_t ah = 1469598103934665603ull;
            for( auto& s : audio ) { ah ^= (uint16_t)s.LeftSample; ah *= 1099511628211ull; ah ^= (uint16_t)s.RightSample; ah *= 1099511628211ull; }
            printf( "audio %llu %016llx\n", (unsigned long long)audio.size(), (unsigned long long)ah );
        }
        else
        {
            char p[ 512 ]; snprintf( p, sizeof p, "%s/audio.wav", out.c_str() );
            WriteWav( p, audio );
        }

        fprintf( stderr, "done: %d frames, avg %.2f ms/frame (CPU emu + raster), worst %.2f ms, title \"%s\"\n",
                 frames, 1000.0 * rasterTime / frames, 1000.0 * worstFrame, C->GetCartridgeTitle().c_str() );
    }
    catch( std::exception& e )
    {
        fprintf( stderr, "ERROR: %s\n", e.what() );
        return 1;
    }
    return 0;
}
