// v32raster: software rasterizer for the Vircon32 GPU quad interface (portable core of v32pi).
//
// No STL, no I/O, no allocation: it can run on bare metal. It follows the OpenGL rules of the desktop
// emulator, as read from its source:
//   - a quad is two triangles (0,1,2) and (1,2,3); vertices are snapped to 1/256 pixel, samples are taken at
//     pixel centres, the fill rule is top-left (evaluated in OpenGL window space, y up)
//   - nearest-neighbour texture sampling, clamped to the edge
//   - fragment = MultiplyColor * texel, blended (alpha, add, subtract) with the framebuffer
//
// Two paths draw it:
//   - RECTANGLES (the common case: sprites, font glyphs, clears, zooms, mirrors) are axis-aligned in both
//     position and texture space. The pixels they cover and the texel of every column and row are computed
//     once per quad, with integer arithmetic and no per-pixel division, then each row is a table lookup.
//   - everything else (rotation) goes through the triangle rasterizer.
// Both blend with integers. The result matches the plain float rasterizer (tests/ref_raster.hpp) to within
// one level per channel; tests/raster_diff_test.cpp checks that, and checks that the covered pixels and the
// sampled texels are identical.
#ifndef V32RASTER_HPP
#define V32RASTER_HPP

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
#include "ConsoleLogic/ExternalInterfaces.hpp"

namespace SW
{
    enum BlendMode { BlendAlpha = 0, BlendAdd = 1, BlendSubtract = 2 };

    class Rasterizer
    {
        public:
            static const int W = 640;
            static const int H = 360;
            static const int TextureSize = 1024;

            // RGBA bytes packed little-endian (R is the lowest byte); row 0 is the top
            uint32_t Framebuffer[ W * H ];

            // statistics
            uint64_t PixelsWritten;     // covered pixels (including those a transparent texel left alone)
            uint32_t QuadsDrawn;
            uint32_t RectangleQuads;    // how many of them took the rectangle path

            Rasterizer() : Target( Framebuffer ), BandY0( 0 ), BandY1( H ) { Reset(); }

            // Several rasterizers may draw into one buffer, each only in its own rows [Y0,Y1) (counted from the top):
            // every one replays the whole frame's commands and the rows do not overlap, so they can run on
            // different cores without locks and the result is the same as drawing the whole screen.
            void SetTarget( uint32_t* Pixels ) { Target = Pixels; }
            void SetBand( int Y0, int Y1 ) { BandY0 = Y0 < 0 ? 0 : Y0; BandY1 = Y1 > H ? H : Y1; }

            void Reset()
            {
                for( int i = 0; i < W * H; i++ ) Target[ i ] = 0xFF000000u;
                ResetState();
            }

            // everything but the pixels
            void ResetState()
            {
                Texture = 0;
                Mode = BlendAlpha;
                SetMulBytes( 255, 255, 255, 255 );
                PixelsWritten = 0;
                QuadsDrawn = 0;
                RectangleQuads = 0;
            }

            void SetTexture( const uint32_t* Pixels ) { Texture = Pixels; }
            void SetBlend( int Value ) { Mode = (BlendMode)Value; }
            void SetMultiply( V32::GPUColor C ) { SetMulBytes( C.R, C.G, C.B, C.A ); }

            // The desktop emulator clears by drawing a full-screen quad of one white texel, tinted by the
            // clear colour, with the CURRENT blend mode: clearing with alpha < 255 blends, it does not replace.
            void Clear( V32::GPUColor ClearColor )
            {
                uint32_t sr = MulR, sg = MulG, sb = MulB, sa = MulA;
                const uint32_t* st = Texture;
                static const uint32_t White = 0xFFFFFFFFu;

                SetMulBytes( ClearColor.R, ClearColor.G, ClearColor.B, ClearColor.A );
                Texture = &White;
                SolidTexel = true;

                V32::GPUQuad Q;
                Q.Vertices[ 0 ] = { 0, 0, 0.5f, 0.5f };
                Q.Vertices[ 1 ] = { (float)W, 0, 0.5f, 0.5f };
                Q.Vertices[ 2 ] = { 0, (float)H, 0.5f, 0.5f };
                Q.Vertices[ 3 ] = { (float)W, (float)H, 0.5f, 0.5f };
                Draw( Q );

                SolidTexel = false;
                Texture = st;
                SetMulBytes( sr, sg, sb, sa );
            }

            void Draw( const V32::GPUQuad& Q )
            {
                if( !Texture ) return;
                QuadsDrawn++;
                if( Rectangle( Q ) ) { RectangleQuads++; return; }
                Triangle( Q.Vertices[ 0 ], Q.Vertices[ 1 ], Q.Vertices[ 2 ] );
                Triangle( Q.Vertices[ 1 ], Q.Vertices[ 2 ], Q.Vertices[ 3 ] );
            }

        private:
            uint32_t* Target;
            int BandY0, BandY1;
            const uint32_t* Texture;
            bool SolidTexel = false;
            BlendMode Mode;
            uint32_t MulR, MulG, MulB, MulA;
            bool MulWhite;      // the multiply colour is exactly (255,255,255,255) or just alpha 255
            bool MulOpaque;     // multiply colour is (255,255,255,*): no tint

            void SetMulBytes( uint32_t r, uint32_t g, uint32_t b, uint32_t a )
            {
                MulR = r; MulG = g; MulB = b; MulA = a;
                MulOpaque = ( r == 255 && g == 255 && b == 255 );
                MulWhite = MulOpaque && a == 255;
            }

            // ------------------------------------------------------------------ blending (integers)

            static inline uint32_t Div255( uint32_t x )          // round( x / 255 ), exact for x <= 65534
            {
                x += 128;
                return ( x + ( x >> 8 ) ) >> 8;
            }

            static inline uint32_t Clamp255( int v ) { return v < 0 ? 0 : v > 255 ? 255 : (uint32_t)v; }

            // one fragment: the texel, tinted by the multiply colour, blended over Dst (alpha stays opaque)
            inline uint32_t Blend( uint32_t Dst, uint32_t Texel ) const
            {
                uint32_t tr = Texel & 255, tg = ( Texel >> 8 ) & 255, tb = ( Texel >> 16 ) & 255, ta = Texel >> 24;
                uint32_t dr = Dst & 255, dg = ( Dst >> 8 ) & 255, db = ( Dst >> 16 ) & 255;

                if( MulOpaque )
                {
                    // no tint: source colour is the texel, source alpha is ta * MulA / 255 (all 8-bit arithmetic)
                    uint32_t a = MulA == 255 ? ta : Div255( ta * MulA );
                    switch( Mode )
                    {
                        case BlendAlpha:
                            if( a == 255 ) return 0xFF000000u | ( Texel & 0xFFFFFFu );
                            if( a == 0 )   return Dst | 0xFF000000u;
                            return 0xFF000000u | Div255( tr * a + dr * ( 255 - a ) )
                                 | ( Div255( tg * a + dg * ( 255 - a ) ) << 8 )
                                 | ( Div255( tb * a + db * ( 255 - a ) ) << 16 );
                        case BlendAdd:
                            return 0xFF000000u | Clamp255( dr + Div255( tr * a ) ) | ( Clamp255( dg + Div255( tg * a ) ) << 8 )
                                 | ( Clamp255( db + Div255( tb * a ) ) << 16 );
                        default:
                            return 0xFF000000u | Clamp255( (int)dr - (int)Div255( tr * a ) ) | ( Clamp255( (int)dg - (int)Div255( tg * a ) ) << 8 )
                                 | ( Clamp255( (int)db - (int)Div255( tb * a ) ) << 16 );
                    }
                }

                // tinted: keep the products at full precision, round once at the end
                //   s = texel * tint (0..65025), a = texel alpha * MulA (0..65025), den = 255 * 65025
                const uint64_t Den = 255ull * 65025ull;
                uint64_t sr = tr * MulR, sg = tg * MulG, sb = tb * MulB, a = (uint64_t)ta * MulA;

                switch( Mode )
                {
                    case BlendAlpha:
                    {
                        uint64_t k = 65025 - a;
                        return 0xFF000000u | (uint32_t)( ( sr * a + 255ull * dr * k + Den / 2 ) / Den )
                             | ( (uint32_t)( ( sg * a + 255ull * dg * k + Den / 2 ) / Den ) << 8 )
                             | ( (uint32_t)( ( sb * a + 255ull * db * k + Den / 2 ) / Den ) << 16 );
                    }
                    case BlendAdd:
                        return 0xFF000000u | Clamp255( dr + (int)( ( sr * a + Den / 2 ) / Den ) )
                             | ( Clamp255( dg + (int)( ( sg * a + Den / 2 ) / Den ) ) << 8 )
                             | ( Clamp255( db + (int)( ( sb * a + Den / 2 ) / Den ) ) << 16 );
                    default:
                        return 0xFF000000u | Clamp255( (int)dr - (int)( ( sr * a + Den / 2 ) / Den ) )
                             | ( Clamp255( (int)dg - (int)( ( sg * a + Den / 2 ) / Den ) ) << 8 )
                             | ( Clamp255( (int)db - (int)( ( sb * a + Den / 2 ) / Den ) ) << 16 );
                }
            }

            // ------------------------------------------------------------------ rectangle path

            // floor( ( A + i * B ) / D ) for i = 0, 1, 2 ... without a division per step (D > 0)
            struct Stepper
            {
                int64_t q, r, qb, rb, D;
                static int64_t FloorDiv( int64_t a, int64_t d ) { int64_t q = a / d; return ( a % d != 0 && ( a < 0 ) ) ? q - 1 : q; }
                void Init( int64_t A, int64_t B, int64_t Dd, int64_t First )   // value at index First
                {
                    D = Dd;
                    int64_t N = A + First * B;
                    q = FloorDiv( N, D ); r = N - q * D;
                    qb = FloorDiv( B, D ); rb = B - qb * D;
                }
                inline int64_t Next() { int64_t v = q; q += qb; r += rb; if( r >= D ) { r -= D; q++; } return v; }
            };

            static inline int64_t Snap( float v ) { return (int64_t)lrintf( v * 256.0f ); }
            // y snapped exactly as the triangle path does it (in window space, y up), mapped back to screen space
            static inline int64_t SnapY( float v ) { return (int64_t)H * 256 - (int64_t)lrintf( ( (float)H - v ) * 256.0f ); }

            bool Rectangle( const V32::GPUQuad& Q )
            {
                const V32::GPUPoint &p0 = Q.Vertices[ 0 ], &p1 = Q.Vertices[ 1 ], &p2 = Q.Vertices[ 2 ], &p3 = Q.Vertices[ 3 ];

                // positions snapped like the triangle path does; same corners and texture edges on both sides
                int64_t X0 = Snap( p0.x ), X1 = Snap( p1.x ), Y0 = SnapY( p0.y ), Y1 = SnapY( p2.y );
                if( Snap( p2.x ) != X0 || Snap( p3.x ) != X1 || SnapY( p1.y ) != Y0 || SnapY( p3.y ) != Y1 ) return false;
                if( p2.texture_x != p0.texture_x || p3.texture_x != p1.texture_x ) return false;
                if( p1.texture_y != p0.texture_y || p3.texture_y != p2.texture_y ) return false;

                if( X0 == X1 || Y0 == Y1 ) return true;      // no area: nothing to draw (as for the triangles)

                // covered pixels: centre inside [min,max) in each axis (top-left rule, in screen terms)
                int64_t xl = X0 < X1 ? X0 : X1, xr = X0 < X1 ? X1 : X0;
                int64_t yt = Y0 < Y1 ? Y0 : Y1, yb = Y0 < Y1 ? Y1 : Y0;
                // pixel x is covered when xl <= 256x+128 < xr, i.e. x in [ceil((xl-128)/256), ceil((xr-128)/256) )
                int cx0 = (int)CeilDiv( xl - 128, 256 ), cx1 = (int)CeilDiv( xr - 128, 256 ) - 1;
                int cy0 = (int)CeilDiv( yt - 128, 256 ), cy1 = (int)CeilDiv( yb - 128, 256 ) - 1;
                if( cx0 < 0 ) cx0 = 0;
                if( cy0 < 0 ) cy0 = 0;
                if( cx1 > W - 1 ) cx1 = W - 1;
                if( cy1 > H - 1 ) cy1 = H - 1;
                if( cy0 < BandY0 ) cy0 = BandY0;
                if( cy1 > BandY1 - 1 ) cy1 = BandY1 - 1;
                if( cx0 > cx1 || cy0 > cy1 ) return true;

                // texel index per column and per row: floor( texel coordinate ), u in 1/65536 texel units
                int16_t ColTexel[ W ];
                int16_t RowTexel[ H ];
                BuildTexels( ColTexel, cx0, cx1, X0, X1, p0.texture_x, p1.texture_x );
                BuildTexels( RowTexel, cy0, cy1, Y0, Y1, p0.texture_y, p2.texture_y );

                const int Count = cx1 - cx0 + 1;
                PixelsWritten += (uint64_t)Count * ( cy1 - cy0 + 1 );

                // every column the next texel after the previous one: a 1:1 copy, which needs no table lookup
                bool Unit = true;
                for( int i = 1; i < Count; i++ ) if( ColTexel[ cx0 + i ] != ColTexel[ cx0 ] + i ) { Unit = false; break; }

                for( int y = cy0; y <= cy1; y++ )
                {
                    uint32_t* Row = &Target[ y * W ];

                    if( SolidTexel )
                    {
                        for( int x = cx0; x <= cx1; x++ ) Row[ x ] = Blend( Row[ x ], 0xFFFFFFFFu );
                        continue;
                    }

                    const uint32_t* Src = &Texture[ RowTexel[ y ] * TextureSize ];

                    if( Unit )
                    {
                        const uint32_t* s = Src + ColTexel[ cx0 ];
                        if( Mode == BlendAlpha && MulWhite )
                        {   // sprites: opaque texels copied, transparent ones skipped, the rest blended
                            for( int i = 0; i < Count; i++ )
                            {
                                uint32_t t = s[ i ];
                                uint32_t a = t >> 24;
                                if( a == 255 ) Row[ cx0 + i ] = t;
                                else if( a ) Row[ cx0 + i ] = Blend( Row[ cx0 + i ], t );
                                else Row[ cx0 + i ] |= 0xFF000000u;
                            }
                        }
                        else
                            for( int i = 0; i < Count; i++ ) Row[ cx0 + i ] = Blend( Row[ cx0 + i ], s[ i ] );
                    }
                    else
                    {
                        if( Mode == BlendAlpha && MulWhite )
                            for( int x = cx0; x <= cx1; x++ )
                            {
                                uint32_t t = Src[ ColTexel[ x ] ];
                                uint32_t a = t >> 24;
                                if( a == 255 ) Row[ x ] = t;
                                else if( a ) Row[ x ] = Blend( Row[ x ], t );
                                else Row[ x ] |= 0xFF000000u;
                            }
                        else
                            for( int x = cx0; x <= cx1; x++ ) Row[ x ] = Blend( Row[ x ], Src[ ColTexel[ x ] ] );
                    }
                }
                return true;
            }

            static int64_t CeilDiv( int64_t a, int64_t d ) { int64_t q = a / d; return ( a % d != 0 && a > 0 ) ? q + 1 : q; }   // d > 0

            // Out[ i ] for i in [i0, i1]: texel = floor( T0 + (centre - P0) * (T1 - T0) / (P1 - P0) ) * size, clamped.
            // Positions are in 1/256 pixel, texture coordinates are scaled to 1/65536 texel.
            static void BuildTexels( int16_t* Out, int i0, int i1, int64_t P0, int64_t P1, float T0, float T1 )
            {
                int64_t U0 = (int64_t)llrintf( T0 * ( TextureSize * 65536.0f ) );   // exact for u = k/1024
                int64_t U1 = (int64_t)llrintf( T1 * ( TextureSize * 65536.0f ) );
                // value( i ) = ( U0 * (P1-P0) + (256 i + 128 - P0) * (U1-U0) ) / ( (P1-P0) * 65536 ), with a positive divisor
                int64_t Span = P1 - P0;
                int64_t Num0 = U0 * Span + ( 256 * (int64_t)i0 + 128 - P0 ) * ( U1 - U0 );
                int64_t Step = 256 * ( U1 - U0 );
                int64_t Den = Span * 65536;
                if( Den < 0 ) { Den = -Den; Num0 = -Num0; Step = -Step; }

                Stepper S; S.Init( Num0, Step, Den, 0 );
                for( int i = i0; i <= i1; i++ )
                {
                    int64_t t = S.Next();
                    Out[ i ] = (int16_t)( t < 0 ? 0 : t > TextureSize - 1 ? TextureSize - 1 : t );
                }
            }

            // ------------------------------------------------------------------ triangle path (rotated quads)

            struct FV { int64_t X, Y; float U, V; };

            static FV SnapVertex( const V32::GPUPoint& P )
            {
                // OpenGL window space has y pointing up, the console has it pointing down
                FV R;
                R.X = (int64_t)lrintf( P.x * 256.0f );
                R.Y = (int64_t)lrintf( ( (float)H - P.y ) * 256.0f );
                R.U = P.texture_x;
                R.V = P.texture_y;
                return R;
            }

            static inline int64_t Edge( const FV& a, const FV& b, int64_t px, int64_t py )
            {
                return (b.X - a.X) * (py - a.Y) - (b.Y - a.Y) * (px - a.X);
            }

            // for a counter-clockwise triangle in a y-up space
            static inline bool IsTopLeft( const FV& a, const FV& b )
            {
                int64_t dx = b.X - a.X, dy = b.Y - a.Y;
                return ( dy < 0 ) || ( dy == 0 && dx < 0 );
            }

            void Triangle( const V32::GPUPoint& pa, const V32::GPUPoint& pb, const V32::GPUPoint& pc )
            {
                FV v0 = SnapVertex( pa ), v1 = SnapVertex( pb ), v2 = SnapVertex( pc );

                int64_t Area = Edge( v0, v1, v2.X, v2.Y );
                if( Area == 0 ) return;
                if( Area < 0 ) { FV t = v1; v1 = v2; v2 = t; Area = -Area; }

                int64_t minx = v0.X, maxx = v0.X, miny = v0.Y, maxy = v0.Y;
                if( v1.X < minx ) minx = v1.X; if( v2.X < minx ) minx = v2.X;
                if( v1.X > maxx ) maxx = v1.X; if( v2.X > maxx ) maxx = v2.X;
                if( v1.Y < miny ) miny = v1.Y; if( v2.Y < miny ) miny = v2.Y;
                if( v1.Y > maxy ) maxy = v1.Y; if( v2.Y > maxy ) maxy = v2.Y;

                int x0 = (int)( minx >> 8 ), x1 = (int)( maxx >> 8 );
                int y0 = (int)( miny >> 8 ), y1 = (int)( maxy >> 8 );
                if( x0 < 0 ) x0 = 0;
                if( y0 < 0 ) y0 = 0;
                if( x1 > W - 1 ) x1 = W - 1;
                if( y1 > H - 1 ) y1 = H - 1;
                if( y0 < H - BandY1 ) y0 = H - BandY1;              // GL rows count from the bottom
                if( y1 > H - 1 - BandY0 ) y1 = H - 1 - BandY0;

                // edge i is opposite vertex i; zero-weight pixels count only on top/left edges
                const int64_t b0 = IsTopLeft( v1, v2 ) ? 0 : 1;
                const int64_t b1 = IsTopLeft( v2, v0 ) ? 0 : 1;
                const int64_t b2 = IsTopLeft( v0, v1 ) ? 0 : 1;
                const float InvArea = 1.0f / (float)Area;

                // the three edge functions are linear in x: per row find the covered span with
                // three divisions, then step them by constant increments (exact integers)
                const int64_t s0 = -( v2.Y - v1.Y ) * 256, s1 = -( v0.Y - v2.Y ) * 256, s2 = -( v1.Y - v0.Y ) * 256;
                const int64_t px0 = (int64_t)x0 * 256 + 128;

                for( int y = y0; y <= y1; y++ )
                {
                    int64_t py = (int64_t)y * 256 + 128;
                    uint32_t* Row = &Target[ ( H - 1 - y ) * W ];

                    int64_t a0 = Edge( v1, v2, px0, py ), a1 = Edge( v2, v0, px0, py ), a2 = Edge( v0, v1, px0, py );
                    int xl = x0, xr = x1;
                    if( !Span( a0, s0, b0, x0, xl, xr ) || !Span( a1, s1, b1, x0, xl, xr ) || !Span( a2, s2, b2, x0, xl, xr ) ) continue;

                    int64_t w0 = a0 + s0 * ( xl - x0 ), w1 = a1 + s1 * ( xl - x0 ), w2 = a2 + s2 * ( xl - x0 );

                    // texture coordinates are linear in x too: evaluate them at the span start from the weights, then
                    // step in double (the step error is about 1e-12 texel, far below the float reference's own)
                    double fu = 0, fv = 0, du = 0, dv = 0;
                    if( !SolidTexel )
                    {
                        const double k = (double)InvArea * TextureSize;
                        fu = ( (double)w0 * v0.U + (double)w1 * v1.U + (double)w2 * v2.U ) * k;
                        fv = ( (double)w0 * v0.V + (double)w1 * v1.V + (double)w2 * v2.V ) * k;
                        du = ( (double)s0 * v0.U + (double)s1 * v1.U + (double)s2 * v2.U ) * k;
                        dv = ( (double)s0 * v0.V + (double)s1 * v1.V + (double)s2 * v2.V ) * k;
                    }

                    for( int x = xl; x <= xr; x++, fu += du, fv += dv )
                    {
                        uint32_t Texel = 0xFFFFFFFFu;
                        if( !SolidTexel ) Texel = Texture[ TexIndexD( fv ) * TextureSize + TexIndexD( fu ) ];
                        Row[ x ] = Blend( Row[ x ], Texel );
                        PixelsWritten++;
                    }
                }
            }

            static inline int TexIndexD( double f )     // f = coordinate * TextureSize
            {
                if( !( f > 0.0 ) ) return 0;
                if( f >= (double)( TextureSize - 1 ) ) return TextureSize - 1;
                return (int)f;
            }

            // floor( c * TextureSize ) clamped to the texture, without a library call
            static inline int TexIndex( float c )
            {
                float f = c * (float)TextureSize;
                if( !( f > 0.0f ) ) return 0;                     // also catches NaN
                if( f >= (float)( TextureSize - 1 ) ) return TextureSize - 1;
                return (int)f;                                    // truncation = floor for f >= 0
            }

            // narrow [xl,xr] to the x with w0 + s * (x - base) >= bias (w0 is the value at x = base).
            static bool Span( int64_t w0, int64_t s, int64_t bias, int base, int& xl, int& xr )
            {
                if( s == 0 ) return w0 >= bias;
                if( s > 0 )
                {
                    int64_t n = w0 >= bias ? 0 : ( bias - w0 + s - 1 ) / s;      // first step that satisfies it
                    int64_t x = base + n;
                    if( x > xl ) { if( x > xr ) return false; xl = (int)x; }
                }
                else
                {
                    int64_t n = w0 < bias ? -1 : ( w0 - bias ) / ( -s );         // last step that satisfies it
                    int64_t x = base + n;
                    if( x < xr ) { if( x < xl ) return false; xr = (int)x; }
                }
                return xl <= xr;
            }
    };
}

#endif
