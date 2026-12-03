// REFERENCE rasterizer: the original, simple float version of v32raster.hpp, kept only as the oracle for
// tests/raster_diff_test.cpp. Slow on purpose; every pixel goes through the triangle path and float blending.
//
// Written to be portable to bare metal: no STL, no I/O, no allocation inside
// the drawing path. It follows the OpenGL rules used by the desktop emulator:
//   - a quad is two triangles (0,1,2) and (1,2,3)
//   - vertices are snapped to 1/256 pixel, samples are taken at pixel centres
//   - top-left fill rule, evaluated in OpenGL window space (y up)
//   - nearest-neighbour texture sampling, clamp to edge
//   - fragment = MultiplyColor * texel, then blended with the framebuffer
#ifndef SWREF_RASTER_HPP
#define SWREF_RASTER_HPP

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>
#include "ConsoleLogic/ExternalInterfaces.hpp"

namespace SWRef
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
            uint64_t PixelsWritten;
            uint32_t QuadsDrawn;

            Rasterizer() { Reset(); }

            void Reset()
            {
                for( int i = 0; i < W * H; i++ ) Framebuffer[ i ] = 0xFF000000u;
                Texture = 0;
                Mode = BlendAlpha;
                MulR = MulG = MulB = MulA = 255;
                PixelsWritten = 0;
                QuadsDrawn = 0;
            }

            void SetTexture( const uint32_t* Pixels ) { Texture = Pixels; }
            void SetBlend( int Value ) { Mode = (BlendMode)Value; }

            void SetMultiply( V32::GPUColor C )
            {
                MulR = C.R; MulG = C.G; MulB = C.B; MulA = C.A;
            }

            // The desktop emulator clears by drawing a full-screen quad of one
            // white texel, tinted by the clear colour, with the CURRENT blend mode.
            // So clearing with alpha < 255 blends instead of replacing.
            void Clear( V32::GPUColor ClearColor )
            {
                uint8_t sr = MulR, sg = MulG, sb = MulB, sa = MulA;
                const uint32_t* st = Texture;

                static const uint32_t White = 0xFFFFFFFFu;
                MulR = ClearColor.R; MulG = ClearColor.G; MulB = ClearColor.B; MulA = ClearColor.A;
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
                MulR = sr; MulG = sg; MulB = sb; MulA = sa;
            }

            void Draw( const V32::GPUQuad& Q )
            {
                if( !Texture ) return;
                QuadsDrawn++;
                Triangle( Q.Vertices[ 0 ], Q.Vertices[ 1 ], Q.Vertices[ 2 ] );
                Triangle( Q.Vertices[ 1 ], Q.Vertices[ 2 ], Q.Vertices[ 3 ] );
            }

        private:
            const uint32_t* Texture;
            bool SolidTexel = false;
            BlendMode Mode;
            uint8_t MulR, MulG, MulB, MulA;

            struct FV { int64_t X, Y; float U, V; };

            static FV Snap( const V32::GPUPoint& P )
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

            static inline uint8_t ToByte( float v )
            {
                if( v <= 0.0f ) return 0;
                if( v >= 1.0f ) return 255;
                return (uint8_t)( v * 255.0f + 0.5f );
            }

            void Triangle( const V32::GPUPoint& pa, const V32::GPUPoint& pb, const V32::GPUPoint& pc )
            {
                FV v0 = Snap( pa ), v1 = Snap( pb ), v2 = Snap( pc );

                int64_t Area = Edge( v0, v1, v2.X, v2.Y );
                if( Area == 0 ) return;
                if( Area < 0 ) { FV t = v1; v1 = v2; v2 = t; Area = -Area; }

                // bounding box in pixels (window space)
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

                // edge i is opposite vertex i; zero-weight pixels count only on top/left edges
                const int64_t b0 = IsTopLeft( v1, v2 ) ? 0 : 1;
                const int64_t b1 = IsTopLeft( v2, v0 ) ? 0 : 1;
                const int64_t b2 = IsTopLeft( v0, v1 ) ? 0 : 1;
                const float InvArea = 1.0f / (float)Area;

                for( int y = y0; y <= y1; y++ )
                {
                    int64_t py = (int64_t)y * 256 + 128;
                    uint32_t* Row = &Framebuffer[ ( H - 1 - y ) * W ];

                    for( int x = x0; x <= x1; x++ )
                    {
                        int64_t px = (int64_t)x * 256 + 128;
                        int64_t w0 = Edge( v1, v2, px, py );
                        int64_t w1 = Edge( v2, v0, px, py );
                        int64_t w2 = Edge( v0, v1, px, py );

                        if( w0 < b0 || w1 < b1 || w2 < b2 ) continue;

                        uint32_t Texel;
                        if( SolidTexel )
                            Texel = 0xFFFFFFFFu;
                        else
                        {
                            float u = ( (float)w0 * v0.U + (float)w1 * v1.U + (float)w2 * v2.U ) * InvArea;
                            float v = ( (float)w0 * v0.V + (float)w1 * v1.V + (float)w2 * v2.V ) * InvArea;
                            int tx = (int)floorf( u * TextureSize );
                            int ty = (int)floorf( v * TextureSize );
                            if( tx < 0 ) tx = 0; else if( tx > TextureSize - 1 ) tx = TextureSize - 1;
                            if( ty < 0 ) ty = 0; else if( ty > TextureSize - 1 ) ty = TextureSize - 1;
                            Texel = Texture[ ty * TextureSize + tx ];
                        }

                        Blend( Row[ x ], Texel );
                        PixelsWritten++;
                    }
                }
            }

            inline void Blend( uint32_t& Dst, uint32_t Texel ) const
            {
                const float k = 1.0f / 255.0f;
                float sr = ( Texel & 255 ) * k * MulR * k;
                float sg = ( ( Texel >> 8 ) & 255 ) * k * MulG * k;
                float sb = ( ( Texel >> 16 ) & 255 ) * k * MulB * k;
                float sa = ( ( Texel >> 24 ) & 255 ) * k * MulA * k;

                float dr = ( Dst & 255 ) * k;
                float dg = ( ( Dst >> 8 ) & 255 ) * k;
                float db = ( ( Dst >> 16 ) & 255 ) * k;

                float r, g, b;
                switch( Mode )
                {
                    case BlendAdd:
                        r = dr + sr * sa; g = dg + sg * sa; b = db + sb * sa; break;
                    case BlendSubtract:
                        r = dr - sr * sa; g = dg - sg * sa; b = db - sb * sa; break;
                    default:
                        r = sr * sa + dr * ( 1.0f - sa );
                        g = sg * sa + dg * ( 1.0f - sa );
                        b = sb * sa + db * ( 1.0f - sa );
                        break;
                }

                // destination alpha is never read back, keep it opaque
                Dst = (uint32_t)ToByte( r ) | ( (uint32_t)ToByte( g ) << 8 )
                    | ( (uint32_t)ToByte( b ) << 16 ) | 0xFF000000u;
            }
    };
}

#endif
