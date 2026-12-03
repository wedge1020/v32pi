// Band test: a frame replayed in N bands (as on N cores) gives exactly the pixels of one rasterizer drawing it
// all, for random quads of every kind (copies, scaled, mirrored, rotated), blend modes, tints and clears.
#include "ConsoleLogic/ExternalInterfaces.hpp"
#include "v32frame.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <vector>
#include <thread>

using namespace V32;

static uint32_t Rng = 4242;
static uint32_t Rand() { Rng = Rng * 1664525u + 1013904223u; return Rng >> 8; }
static float Frand( float a, float b ) { return a + ( Rand() % 100000 ) / 100000.0f * ( b - a ); }
static GPUColor Col( int r, int g, int b, int a ) { GPUColor c; c.R = r; c.G = g; c.B = b; c.A = a; return c; }

static GPUQuad RandomQuad()
{
    GPUQuad q;
    float tw = 2 + Rand() % 300, th = 2 + Rand() % 300, tx = Rand() % ( 1024 - (int)tw ), ty = Rand() % ( 1024 - (int)th );
    float sx = Frand( 0.3f, 3.0f ), sy = Frand( 0.3f, 3.0f );
    if( Rand() % 4 == 0 ) sx = -sx;
    float cx = Frand( -40, 680 ), cy = Frand( -30, 390 );
    float ang = Rand() % 2 ? 0 : Frand( 0, 6.2832f );        // half rotated, half axis aligned
    float c = cosf( ang ), s = sinf( ang );
    float hx[ 4 ] = { 0, 1, 0, 1 }, hy[ 4 ] = { 0, 0, 1, 1 };
    for( int i = 0; i < 4; i++ )
    {
        float lx = ( hx[ i ] - 0.5f ) * tw * sx, ly = ( hy[ i ] - 0.5f ) * th * sy;
        q.Vertices[ i ] = { cx + lx * c - ly * s, cy + lx * s + ly * c, ( tx + hx[ i ] * tw ) / 1024, ( ty + hy[ i ] * th ) / 1024 };
    }
    return q;
}

int main()
{
    static SW::Rasterizer Whole;
    static SW::Rasterizer Band[ 8 ];
    static uint32_t Shared[ 640 * 360 ];
    std::vector< uint32_t > Noise( 1024 * 1024 );
    for( auto& p : Noise ) { uint32_t r = Rand(); uint32_t a = ( r % 3 == 0 ) ? 0 : ( r % 3 == 1 ) ? 255 : ( ( r >> 4 ) & 255 ); p = ( a << 24 ) | ( ( r >> 8 ) & 0xFFFFFF ); }

    int Fails = 0, Checks = 0;
    for( int round = 0; round < 40; round++ )
    {
        SW::FrameList L;
        L.Texture( Noise.data() );
        for( int i = 0; i < 12; i++ )
        {
            if( Rand() % 6 == 0 ) L.Clear( Col( Rand() % 256, Rand() % 256, Rand() % 256, Rand() % 4 ? 255 : Rand() % 256 ) );
            L.Blend( Rand() % 3 );
            int t = Rand() % 3;
            L.Multiply( t == 0 ? Col( 255, 255, 255, 255 ) : t == 1 ? Col( 255, 255, 255, Rand() % 256 ) : Col( Rand() % 256, Rand() % 256, Rand() % 256, Rand() % 256 ) );
            L.Draw( RandomQuad() );
        }

        Whole.Reset();
        L.Replay( Whole );

        for( int Workers = 1; Workers <= 8; Workers++ )
        {
            for( int i = 0; i < 640 * 360; i++ ) Shared[ i ] = 0xFF000000u;
            std::vector< std::thread > T;
            for( int w = 0; w < Workers; w++ )
            {
                Band[ w ].SetTarget( Shared );
                Band[ w ].ResetState();
                Band[ w ].SetBand( SW::BandEdge( w, Workers ), SW::BandEdge( w + 1, Workers ) );
                if( w & 1 ) T.emplace_back( [ & ]( int k ) { L.Replay( Band[ k ] ); }, w );   // half of them in real threads
                else L.Replay( Band[ w ] );
            }
            for( auto& t : T ) t.join();
            Checks++;
            if( memcmp( Shared, Whole.Framebuffer, sizeof Shared ) ) { Fails++; if( Fails < 4 ) printf( "  round %d, %d bands: pixels differ\n", round, Workers ); }
        }
    }
    printf( "band_test: %d checks, %d failed\n", Checks, Fails );
    return Fails ? 1 : 0;
}
