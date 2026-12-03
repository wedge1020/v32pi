// Differential test: the fast rasterizer (inc/v32raster.hpp) against the plain float one (tests/ref_raster.hpp).
// Random quads: copies, scaled and mirrored rectangles, rotated quads, partly off screen.
//   pass 1  coverage: every covered pixel is touched the same number of times (additive blend of one level)
//   pass 2  texels:   an opaque texture whose texels encode their own position, so the sampled texel must be identical
//   pass 3  blending: random textures with alpha, random tint and blend mode: within one level per channel
#include "ConsoleLogic/ExternalInterfaces.hpp"
#include "v32raster.hpp"
#include "ref_raster.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <vector>

using namespace V32;

static uint32_t Rng = 777;
static uint32_t Rand() { Rng = Rng * 1664525u + 1013904223u; return Rng >> 8; }
static float Frand( float a, float b ) { return a + ( Rand() % 100000 ) / 100000.0f * ( b - a ); }

static GPUColor Col( int r, int g, int b, int a ) { GPUColor c; c.R = r; c.G = g; c.B = b; c.A = a; return c; }

// kinds: 0 unscaled copy, 1 scaled/mirrored rectangle, 2 rotated and scaled
static GPUQuad RandomQuad( int kind )
{
    GPUQuad q;
    float tw, th, tx, ty;
    if( kind == 0 )
    {
        tw = 1 + Rand() % 120; th = 1 + Rand() % 120;
        tx = Rand() % ( 1024 - (int)tw ); ty = Rand() % ( 1024 - (int)th );
        float dx = (int)( Rand() % 700 ) - 30, dy = (int)( Rand() % 400 ) - 20;
        q.Vertices[ 0 ] = { dx, dy, tx / 1024, ty / 1024 };
        q.Vertices[ 1 ] = { dx + tw, dy, ( tx + tw ) / 1024, ty / 1024 };
        q.Vertices[ 2 ] = { dx, dy + th, tx / 1024, ( ty + th ) / 1024 };
        q.Vertices[ 3 ] = { dx + tw, dy + th, ( tx + tw ) / 1024, ( ty + th ) / 1024 };
        return q;
    }
    tw = 4 + Rand() % 200; th = 4 + Rand() % 200;
    tx = Rand() % ( 1024 - (int)tw ); ty = Rand() % ( 1024 - (int)th );
    float sx = Frand( 0.31f, 4.3f ), sy = Frand( 0.31f, 4.3f );
    if( Rand() % 4 == 0 ) sx = -sx;                  // mirrored
    if( Rand() % 4 == 0 ) sy = -sy;
    float cx = Frand( -40, 680 ), cy = Frand( -30, 390 );
    float ang = kind == 2 ? Frand( 0, 6.2832f ) : 0;
    float c = cosf( ang ), s = sinf( ang );
    float hx[ 4 ] = { 0, 1, 0, 1 }, hy[ 4 ] = { 0, 0, 1, 1 };
    for( int i = 0; i < 4; i++ )
    {
        float lx = ( hx[ i ] - 0.5f ) * tw * sx, ly = ( hy[ i ] - 0.5f ) * th * sy;
        q.Vertices[ i ] = { cx + lx * c - ly * s, cy + lx * s + ly * c,
                            ( tx + hx[ i ] * tw ) / 1024, ( ty + hy[ i ] * th ) / 1024 };
    }
    return q;
}

// A sample that falls within 2e-3 texel of a texel boundary is a coin toss for float arithmetic (the float
// reference loses about 5e-5 texel there); the fast path computes it exactly from the snapped positions.
// MarkTies sets Mask for every pixel that an axis-aligned quad covers at such a place; MarkTiesRot does the same
// for any quad, interpolating each triangle in double.
static void MarkTies( const GPUQuad& q, std::vector< char >& Mask )
{
    auto sn = []( float v ) { return (double)lrintf( v * 256.0f ) / 256.0; };
    auto sy = []( float v ) { return ( 360.0 * 256 - lrintf( ( 360.0f - v ) * 256.0f ) ) / 256.0; };
    double X0 = sn( q.Vertices[ 0 ].x ), X1 = sn( q.Vertices[ 1 ].x ), Y0 = sy( q.Vertices[ 0 ].y ), Y1 = sy( q.Vertices[ 2 ].y );
    if( X0 == X1 || Y0 == Y1 ) return;
    double xl = X0 < X1 ? X0 : X1, xr = X0 < X1 ? X1 : X0, yt = Y0 < Y1 ? Y0 : Y1, yb = Y0 < Y1 ? Y1 : Y0;
    int x0 = (int)floor( xl ) - 1, x1 = (int)ceil( xr ) + 1, y0 = (int)floor( yt ) - 1, y1 = (int)ceil( yb ) + 1;
    if( x0 < 0 ) x0 = 0; if( y0 < 0 ) y0 = 0; if( x1 > 639 ) x1 = 639; if( y1 > 359 ) y1 = 359;
    for( int y = y0; y <= y1; y++ )
        for( int x = x0; x <= x1; x++ )
        {
            double cx = x + 0.5, cy = y + 0.5;
            if( cx < xl || cx >= xr || cy < yt || cy >= yb ) continue;       // not covered
            double u = ( q.Vertices[ 0 ].texture_x + ( cx - X0 ) * ( (double)q.Vertices[ 1 ].texture_x - q.Vertices[ 0 ].texture_x ) / ( X1 - X0 ) ) * 1024;
            double v = ( q.Vertices[ 0 ].texture_y + ( cy - Y0 ) * ( (double)q.Vertices[ 2 ].texture_y - q.Vertices[ 0 ].texture_y ) / ( Y1 - Y0 ) ) * 1024;
            if( fabs( u - round( u ) ) < 2e-3 || fabs( v - round( v ) ) < 2e-3 ) Mask[ y * 640 + x ] = 1;
        }
}

static void MarkTiesRot( const GPUQuad& q, std::vector< char >& Mask )
{
    const int T[ 2 ][ 3 ] = { { 0, 1, 2 }, { 1, 2, 3 } };
    for( int t = 0; t < 2; t++ )
    {
        double X[ 3 ], Y[ 3 ], U[ 3 ], V[ 3 ];
        for( int i = 0; i < 3; i++ )
        {
            const GPUPoint& p = q.Vertices[ T[ t ][ i ] ];
            X[ i ] = (double)lrintf( p.x * 256.0f ); Y[ i ] = (double)lrintf( ( 360.0f - p.y ) * 256.0f ); U[ i ] = p.texture_x; V[ i ] = p.texture_y;
        }
        double A = ( X[ 1 ] - X[ 0 ] ) * ( Y[ 2 ] - Y[ 0 ] ) - ( Y[ 1 ] - Y[ 0 ] ) * ( X[ 2 ] - X[ 0 ] );
        if( A == 0 ) continue;
        double minx = fmin( X[ 0 ], fmin( X[ 1 ], X[ 2 ] ) ), maxx = fmax( X[ 0 ], fmax( X[ 1 ], X[ 2 ] ) );
        double miny = fmin( Y[ 0 ], fmin( Y[ 1 ], Y[ 2 ] ) ), maxy = fmax( Y[ 0 ], fmax( Y[ 1 ], Y[ 2 ] ) );
        int x0 = (int)floor( minx / 256 ), x1 = (int)floor( maxx / 256 ), y0 = (int)floor( miny / 256 ), y1 = (int)floor( maxy / 256 );
        if( x0 < 0 ) x0 = 0; if( y0 < 0 ) y0 = 0; if( x1 > 639 ) x1 = 639; if( y1 > 359 ) y1 = 359;
        for( int y = y0; y <= y1; y++ )
            for( int x = x0; x <= x1; x++ )
            {
                double px = x * 256.0 + 128, py = y * 256.0 + 128;
                double w0 = ( ( X[ 2 ] - X[ 1 ] ) * ( py - Y[ 1 ] ) - ( Y[ 2 ] - Y[ 1 ] ) * ( px - X[ 1 ] ) ) / A;
                double w1 = ( ( X[ 0 ] - X[ 2 ] ) * ( py - Y[ 2 ] ) - ( Y[ 0 ] - Y[ 2 ] ) * ( px - X[ 2 ] ) ) / A;
                double w2 = 1.0 - w0 - w1;
                if( w0 < -1e-9 || w1 < -1e-9 || w2 < -1e-9 ) continue;
                double u = ( w0 * U[ 0 ] + w1 * U[ 1 ] + w2 * U[ 2 ] ) * 1024, v = ( w0 * V[ 0 ] + w1 * V[ 1 ] + w2 * V[ 2 ] ) * 1024;
                if( fabs( u - round( u ) ) < 2e-3 || fabs( v - round( v ) ) < 2e-3 ) Mask[ ( 359 - y ) * 640 + x ] = 1;
            }
    }
}

template< class R > static void SetUp( R& r, const uint32_t* tex, int mode, GPUColor mc )
{
    r.SetTexture( tex ); r.SetBlend( mode ); r.SetMultiply( mc );
}

int main()
{
    static SW::Rasterizer Fast;
    static SWRef::Rasterizer Ref;
    std::vector< uint32_t > White( 1024 * 1024, 0xFFFFFFFFu ), Coord( 1024 * 1024 ), Noise( 1024 * 1024 );
    for( int y = 0; y < 1024; y++ )
        for( int x = 0; x < 1024; x++ )
        {
            Coord[ y * 1024 + x ] = 0xFF000000u | ( ( y >> 2 ) & 255 ) << 16 | ( ( x >> 2 ) & 255 ) << 8 | ( ( x & 3 ) | ( ( y & 3 ) << 2 ) | ( ( x >> 10 ) << 4 ) ) << 0;
            uint32_t r = Rand(), a = ( r % 3 == 0 ) ? 0 : ( r % 3 == 1 ) ? 255 : ( ( r >> 4 ) & 255 );
            Noise[ y * 1024 + x ] = ( a << 24 ) | ( ( r >> 8 ) & 0xFFFFFF );
        }
    // Coord: (x>>2) and (y>>2) in 8 bits each are unique for x,y < 1024; low 2 bits of both ride in blue

    int Fails = 0, Quads = 0, Excused = 0;
    const char* names[] = { "copy", "scaled", "rotated" };
    int pass1[ 3 ] = { 0 }, pass2[ 3 ] = { 0 }, pass3[ 3 ] = { 0 }, maxdiff = 0, diffpix = 0;

    for( int round = 0; round < 240; round++ )
    {
        int kind = round % 3;
        Fast.Reset(); Ref.Reset();

        // pass 1: coverage
        SetUp( Fast, White.data(), 1, Col( 1, 1, 1, 255 ) ); SetUp( Ref, White.data(), 1, Col( 1, 1, 1, 255 ) );
        std::vector< GPUQuad > qs;
        for( int i = 0; i < 8; i++ ) { qs.push_back( RandomQuad( kind ) ); Fast.Draw( qs.back() ); Ref.Draw( qs.back() ); Quads++; }
        if( memcmp( Fast.Framebuffer, Ref.Framebuffer, sizeof Fast.Framebuffer ) ) { pass1[ kind ]++; Fails++; }

        // pass 2: sampled texels (opaque copy of an encoding texture)
        Fast.Reset(); Ref.Reset();
        SetUp( Fast, Coord.data(), 0, Col( 255, 255, 255, 255 ) ); SetUp( Ref, Coord.data(), 0, Col( 255, 255, 255, 255 ) );
        for( auto& q : qs ) { Fast.Draw( q ); Ref.Draw( q ); }
        std::vector< char > Skip( 640 * 360, 0 );       // pixels where some quad samples at a texel boundary
        for( auto& q : qs ) { if( kind != 2 ) MarkTies( q, Skip ); else MarkTiesRot( q, Skip ); }
        {
            int bad = 0;
            for( int i = 0; i < 640 * 360; i++ )
                if( Fast.Framebuffer[ i ] != Ref.Framebuffer[ i ] )
                {
                    if( Skip[ i ] ) Excused++; else bad++;
                }
            if( bad > 0 ) { pass2[ kind ]++; Fails++; if( pass2[ kind ] <= 2 ) printf( "  texel pass, %s: round %d, %d pixels differ\n", names[ kind ], round, bad ); }
        }

        // pass 3: blending. Each quad is drawn over the SAME background in both (errors of one level would
        // otherwise add up over overlapping quads), and the two results may differ by one level at most.
        Fast.Reset(); Ref.Reset();
        for( int i = 0; i < 640 * 360; i++ ) { uint32_t v = 0xFF000000u | ( Rand() & 0xFFFFFF ); Fast.Framebuffer[ i ] = v; Ref.Framebuffer[ i ] = v; }
        for( auto& q : qs )
        {
            int mode = Rand() % 3, tint = Rand() % 3;
            GPUColor mc = tint == 0 ? Col( 255, 255, 255, 255 ) : tint == 1 ? Col( 255, 255, 255, Rand() % 256 ) : Col( Rand() % 256, Rand() % 256, Rand() % 256, Rand() % 256 );
            SetUp( Fast, Noise.data(), mode, mc ); SetUp( Ref, Noise.data(), mode, mc );
            memcpy( Fast.Framebuffer, Ref.Framebuffer, sizeof Fast.Framebuffer );
            Fast.Draw( q ); Ref.Draw( q );

            std::vector< char > Tie( 640 * 360, 0 );
            if( kind != 2 ) MarkTies( q, Tie ); else MarkTiesRot( q, Tie );
            for( int i = 0; i < 640 * 360; i++ )
            {
                uint32_t a = Fast.Framebuffer[ i ], b = Ref.Framebuffer[ i ];
                if( a == b || Tie[ i ] ) continue;
                diffpix++;
                for( int c = 0; c < 3; c++ )
                {
                    int d = abs( (int)( ( a >> ( 8 * c ) ) & 255 ) - (int)( ( b >> ( 8 * c ) ) & 255 ) );
                    if( d > maxdiff ) maxdiff = d;
                }
            }
            memcpy( Fast.Framebuffer, Ref.Framebuffer, sizeof Fast.Framebuffer );   // continue from the reference
        }
    }

    for( int k = 0; k < 3; k++ )
        printf( "  %-8s: coverage mismatches %d, texel mismatches %d\n", names[ k ], pass1[ k ], pass2[ k ] );
    printf( "  %d pixels at a texel boundary (within 2e-3) were excused: the float reference is not exact there\n", Excused );
    printf( "  blending: largest difference %d level(s), %d pixels differ at all\n", maxdiff, diffpix );
    if( maxdiff > 1 ) Fails++;
    printf( "raster_diff_test: %d quads, %s\n", Quads * 3, Fails ? "FAILED" : "all agree" );
    return Fails ? 1 : 0;
}
