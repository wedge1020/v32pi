// Self-contained tests for v32raster.hpp: no BIOS, no cartridge, no files.
//   1. quads that share edges cover every pixel exactly once (the GL fill rule: no gaps, no overlaps)
//   2. an unscaled quad copies texels exactly
//   3. blend modes and the multiply colour
//   4. clearing blends like any other draw
#include "ConsoleLogic/ExternalInterfaces.hpp"
#include "v32raster.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <vector>

using namespace V32;

static int Fails = 0, Checks = 0;
#define CHECK( cond, ... ) do { Checks++; if( !( cond ) ) { Fails++; printf( "FAIL %s:%d: ", __FILE__, __LINE__ ); printf( __VA_ARGS__ ); printf( "\n" ); } } while( 0 )

static uint32_t Rng = 12345;
static uint32_t Next() { Rng = Rng * 1664525u + 1013904223u; return Rng >> 8; }

static GPUColor Col( int r, int g, int b, int a ) { GPUColor c; c.R = r; c.G = g; c.B = b; c.A = a; return c; }

static GPUQuad MakeQuad( float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1 )
{
    GPUQuad q;
    q.Vertices[ 0 ] = { x0, y0, u0, v0 };
    q.Vertices[ 1 ] = { x1, y0, u1, v0 };
    q.Vertices[ 2 ] = { x0, y1, u0, v1 };
    q.Vertices[ 3 ] = { x1, y1, u1, v1 };
    return q;
}

static uint32_t Px( SW::Rasterizer& r, int x, int y ) { return r.Framebuffer[ y * SW::Rasterizer::W + x ]; }

int main()
{
    static SW::Rasterizer R;
    std::vector< uint32_t > White( 1024 * 1024, 0xFFFFFFFFu ), Pattern( 1024 * 1024 );
    for( int y = 0; y < 1024; y++ )
        for( int x = 0; x < 1024; x++ )
            Pattern[ y * 1024 + x ] = 0xFF000000u | ( (y * 7 + x) & 255 ) << 16 | ( (y * 3 + x * 5) & 255 ) << 8 | ( (x * 11 + y) & 255 );

    // ---- 1. a jittered grid of quads sharing corners: every pixel exactly once
    for( int round = 0; round < 20; round++ )
    {
        R.Reset();
        R.SetTexture( White.data() );
        R.SetBlend( SW::BlendAdd );
        R.SetMultiply( Col( 1, 1, 1, 255 ) );        // each coverage adds exactly 1/255

        const int NX = 9, NY = 7;
        float gx[ NX + 1 ][ NY + 1 ], gy[ NX + 1 ][ NY + 1 ];
        for( int i = 0; i <= NX; i++ )
            for( int j = 0; j <= NY; j++ )
            {
                bool edgeX = ( i == 0 || i == NX ), edgeY = ( j == 0 || j == NY );
                float fx = edgeX ? 0 : ( Next() % 1000 ) / 1000.0f * 16 - 8;
                float fy = edgeY ? 0 : ( Next() % 1000 ) / 1000.0f * 16 - 8;
                if( round % 2 ) { fx = edgeX ? 0 : (int)fx; fy = edgeY ? 0 : (int)fy; }   // also integer corners
                gx[ i ][ j ] = i * ( 640.0f / NX ) + fx;
                gy[ i ][ j ] = j * ( 360.0f / NY ) + fy;
            }
        gx[ NX ][ 0 ] = 640; for( int j = 0; j <= NY; j++ ) { gx[ NX ][ j ] = 640; gx[ 0 ][ j ] = 0; }
        for( int i = 0; i <= NX; i++ ) { gy[ i ][ NY ] = 360; gy[ i ][ 0 ] = 0; }

        for( int i = 0; i < NX; i++ )
            for( int j = 0; j < NY; j++ )
            {   // a general (non-rectangular) quad: its four corners are the shared grid points
                GPUQuad q;
                q.Vertices[ 0 ] = { gx[ i ][ j ],         gy[ i ][ j ],         0.5f, 0.5f };
                q.Vertices[ 1 ] = { gx[ i + 1 ][ j ],     gy[ i + 1 ][ j ],     0.5f, 0.5f };
                q.Vertices[ 2 ] = { gx[ i ][ j + 1 ],     gy[ i ][ j + 1 ],     0.5f, 0.5f };
                q.Vertices[ 3 ] = { gx[ i + 1 ][ j + 1 ], gy[ i + 1 ][ j + 1 ], 0.5f, 0.5f };
                R.Draw( q );
            }

        int bad = 0;
        for( int y = 0; y < 360; y++ )
            for( int x = 0; x < 640; x++ )
                if( ( Px( R, x, y ) & 0xFFFFFF ) != 0x010101 ) bad++;
        CHECK( bad == 0, "round %d: %d pixels not covered exactly once", round, bad );
    }

    // ---- 2. unscaled copy is exact (also at an offset)
    R.Reset();
    R.SetTexture( Pattern.data() );
    R.SetBlend( SW::BlendAlpha );
    R.SetMultiply( Col( 255, 255, 255, 255 ) );
    R.Draw( MakeQuad( 100, 50, 164, 82, 20 / 1024.0f, 30 / 1024.0f, 84 / 1024.0f, 62 / 1024.0f ) );
    {
        int bad = 0;
        for( int y = 0; y < 32; y++ )
            for( int x = 0; x < 64; x++ )
                if( Px( R, 100 + x, 50 + y ) != Pattern[ ( 30 + y ) * 1024 + 20 + x ] ) bad++;
        CHECK( bad == 0, "unscaled copy differs in %d pixels", bad );
        CHECK( Px( R, 99, 50 ) == 0xFF000000u && Px( R, 164, 50 ) == 0xFF000000u && Px( R, 100, 49 ) == 0xFF000000u && Px( R, 100, 82 ) == 0xFF000000u,
               "copy leaks outside its rectangle" );
        CHECK( R.PixelsWritten == 64 * 32, "wrote %llu pixels, expected 2048", (unsigned long long)R.PixelsWritten );
    }

    // ---- 3. blend modes, multiply colour
    R.Reset();
    R.SetTexture( White.data() );
    R.SetBlend( SW::BlendAlpha );
    R.SetMultiply( Col( 200, 100, 50, 255 ) );
    R.Draw( MakeQuad( 0, 0, 8, 8, 0, 0, 1, 1 ) );
    CHECK( Px( R, 1, 1 ) == 0xFF3264C8u, "multiply colour: %08x", Px( R, 1, 1 ) );

    R.SetMultiply( Col( 255, 255, 255, 128 ) );   // 50% white over (200,100,50)
    R.Draw( MakeQuad( 0, 0, 8, 8, 0, 0, 1, 1 ) );
    uint32_t p = Px( R, 1, 1 );
    CHECK( ( p & 255 ) == 228 && ( ( p >> 8 ) & 255 ) == 178 && ( ( p >> 16 ) & 255 ) == 153, "alpha blend: %08x", p );

    R.SetBlend( SW::BlendAdd );  R.SetMultiply( Col( 100, 100, 100, 255 ) );
    R.Draw( MakeQuad( 0, 0, 8, 8, 0, 0, 1, 1 ) );
    p = Px( R, 1, 1 );
    CHECK( ( p & 255 ) == 255 && ( ( p >> 8 ) & 255 ) == 255 && ( ( p >> 16 ) & 255 ) == 253, "add clamps at 255: %08x", p );

    R.SetBlend( SW::BlendSubtract ); R.SetMultiply( Col( 255, 255, 255, 255 ) );
    R.Draw( MakeQuad( 0, 0, 8, 8, 0, 0, 1, 1 ) );
    CHECK( ( Px( R, 1, 1 ) & 0xFFFFFF ) == 0, "subtract clamps at 0: %08x", Px( R, 1, 1 ) );

    // ---- 4. clear is a blended full-screen draw
    R.Reset();
    R.SetBlend( SW::BlendAlpha );
    R.Clear( Col( 255, 0, 0, 255 ) );
    CHECK( Px( R, 0, 0 ) == 0xFF0000FFu && Px( R, 639, 359 ) == 0xFF0000FFu, "opaque clear: %08x", Px( R, 639, 359 ) );
    R.Clear( Col( 0, 0, 255, 128 ) );
    p = Px( R, 320, 180 );
    CHECK( ( p & 255 ) == 127 && ( ( p >> 16 ) & 255 ) == 128, "translucent clear blends: %08x", p );

    printf( "raster_test: %d checks, %d failed\n", Checks, Fails );
    return Fails ? 1 : 0;
}
