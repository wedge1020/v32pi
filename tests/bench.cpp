// Rasterizer benchmark: the plain float rasterizer against the fast one, on scenes up to the console's
// worst case (9 x 640 x 360 pixels per frame). Host numbers only: a Pi 4 is several times slower.
#include "ConsoleLogic/ExternalInterfaces.hpp"
#include "v32frame.hpp"
#include "ref_raster.hpp"
#include <stdio.h>
#include <time.h>
#include <math.h>
#include <vector>
#include <functional>
#include <thread>
#include <string.h>

using namespace V32;

static double Now() { timespec t; clock_gettime( CLOCK_MONOTONIC, &t ); return t.tv_sec + t.tv_nsec * 1e-9; }
static GPUColor Col( int r, int g, int b, int a ) { GPUColor c; c.R = r; c.G = g; c.B = b; c.A = a; return c; }

static GPUQuad Rect( float x, float y, float w, float h, float tx, float ty, float tw, float th )
{
    GPUQuad q;
    q.Vertices[ 0 ] = { x, y, tx / 1024, ty / 1024 };         q.Vertices[ 1 ] = { x + w, y, ( tx + tw ) / 1024, ty / 1024 };
    q.Vertices[ 2 ] = { x, y + h, tx / 1024, ( ty + th ) / 1024 }; q.Vertices[ 3 ] = { x + w, y + h, ( tx + tw ) / 1024, ( ty + th ) / 1024 };
    return q;
}

static GPUQuad Rotated( float cx, float cy, float w, float h, float ang )
{
    GPUQuad q; float c = cosf( ang ), s = sinf( ang );
    float hx[ 4 ] = { 0, 1, 0, 1 }, hy[ 4 ] = { 0, 0, 1, 1 };
    for( int i = 0; i < 4; i++ )
    {
        float lx = ( hx[ i ] - 0.5f ) * w, ly = ( hy[ i ] - 0.5f ) * h;
        q.Vertices[ i ] = { cx + lx * c - ly * s, cy + lx * s + ly * c, hx[ i ] * 640 / 1024, hy[ i ] * 360 / 1024 };
    }
    return q;
}

struct Scene { const char* name; int mode; GPUColor mc; std::vector< GPUQuad > quads; };

template< class R > static double Run( const Scene& s, const uint32_t* tex, int frames, uint64_t* px )
{
    static R r;
    r.Reset(); r.SetTexture( tex ); r.SetBlend( s.mode ); r.SetMultiply( s.mc );
    double t0 = Now();
    for( int f = 0; f < frames; f++ ) for( auto& q : s.quads ) r.Draw( q );
    double dt = Now() - t0;
    *px = r.PixelsWritten / frames;
    return dt / frames * 1000.0;
}

// the same scene drawn in N screen bands on N threads (the host has few cores; the Pi 4 has four)
static double RunBands( const Scene& s, const uint32_t* tex, int frames, int N )
{
    static SW::Rasterizer Rs[ 4 ];
    static uint32_t Shared[ 640 * 360 ];
    SW::FrameList L;
    L.Texture( tex ); L.Blend( s.mode ); L.Multiply( s.mc );
    for( auto& q : s.quads ) L.Draw( q );
    for( int i = 0; i < N; i++ ) { Rs[ i ].SetTarget( Shared ); Rs[ i ].ResetState(); Rs[ i ].SetBand( SW::BandEdge( i, N ), SW::BandEdge( i + 1, N ) ); }
    double t0 = Now();
    for( int f = 0; f < frames; f++ )
    {
        std::vector< std::thread > T;
        for( int i = 1; i < N; i++ ) T.emplace_back( [ & ]( int k ) { L.Replay( Rs[ k ] ); }, i );
        L.Replay( Rs[ 0 ] );
        for( auto& t : T ) t.join();
    }
    return ( Now() - t0 ) / frames * 1000.0;
}

int main()
{
    unsigned Cores = std::thread::hardware_concurrency();
    std::vector< uint32_t > Tex( 1024 * 1024 );
    uint32_t n = 99;
    for( int i = 0; i < 1024 * 1024; i++ ) { n = n * 1664525u + 1013904223u; uint32_t a = ( n >> 28 ) < 6 ? 0 : ( n >> 28 ) < 13 ? 255 : ( n >> 20 ) & 255; Tex[ i ] = ( a << 24 ) | ( ( n >> 4 ) & 0xFFFFFF ); }

    std::vector< Scene > scenes;
    { Scene s{ "text: 150 glyphs 16x24, 1:1, alpha", 0, Col( 255, 255, 255, 255 ), {} };
      for( int i = 0; i < 150; i++ ) s.quads.push_back( Rect( 8 + ( i % 30 ) * 20, 10 + ( i / 30 ) * 30, 16, 24, 32 + ( i % 16 ) * 16, 40, 16, 24 ) );
      scenes.push_back( s ); }
    { Scene s{ "tiles: one full screen of 16x16, opaque", 0, Col( 255, 255, 255, 255 ), {} };
      for( int y = 0; y < 23; y++ ) for( int x = 0; x < 40; x++ ) s.quads.push_back( Rect( x * 16, y * 16, 16, 16, 64 + ( x % 8 ) * 16, 64 + ( y % 8 ) * 16, 16, 16 ) );
      scenes.push_back( s ); }
    { Scene s{ "9 layers 640x360, 1:1, alpha", 0, Col( 255, 255, 255, 255 ), {} };
      for( int i = 0; i < 9; i++ ) s.quads.push_back( Rect( 0, 0, 640, 360, 0, 0, 640, 360 ) );
      scenes.push_back( s ); }
    { Scene s{ "9 layers 640x360, 1:1, tinted + 50% alpha", 0, Col( 200, 150, 100, 128 ), {} };
      for( int i = 0; i < 9; i++ ) s.quads.push_back( Rect( 0, 0, 640, 360, 0, 0, 640, 360 ) );
      scenes.push_back( s ); }
    { Scene s{ "9 layers zoomed 1.5x, alpha", 0, Col( 255, 255, 255, 255 ), {} };
      for( int i = 0; i < 9; i++ ) s.quads.push_back( Rect( 0, 0, 640, 360, 0, 0, 427, 240 ) );
      scenes.push_back( s ); }
    { Scene s{ "9 layers 640x360, additive", 1, Col( 255, 255, 255, 255 ), {} };
      for( int i = 0; i < 9; i++ ) s.quads.push_back( Rect( 0, 0, 640, 360, 0, 0, 640, 360 ) );
      scenes.push_back( s ); }
    { Scene s{ "rotated: 4 quads of about 640x360", 0, Col( 255, 255, 255, 255 ), {} };
      for( int i = 0; i < 4; i++ ) s.quads.push_back( Rotated( 320, 180, 640, 360, 0.3f + i * 0.4f ) );
      scenes.push_back( s ); }

    const int N = Cores >= 4 ? 4 : Cores >= 2 ? 2 : 1;
    printf( "%-46s %9s %9s %9s %8s %7s%d\n", "scene (per frame)", "px", "float ms", "fast ms", "speedup", "bands ", N );
    for( auto& s : scenes )
    {
        uint64_t p1, p2;
        double a = Run< SWRef::Rasterizer >( s, Tex.data(), 20, &p1 );
        double b = Run< SW::Rasterizer >( s, Tex.data(), 20, &p2 );
        double c = RunBands( s, Tex.data(), 20, N );
        printf( "%-46s %9llu %9.2f %9.2f %7.1fx %8.2f\n", s.name, (unsigned long long)p2, a, b, a / b, c );
    }
    printf( "(frame budget at 60 Hz: 16.67 ms for everything, including the CPU emulation)\n" );
    return 0;
}
