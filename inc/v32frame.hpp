// A frame's drawing commands, recorded so that several rasterizers (one per screen band, one per core) can each
// replay all of them into their own rows of one shared buffer.
//
//   FrameList L;  L.Clear(c); L.Select(tex); L.Draw(q); ...
//   band i:       L.Replay( Rasterizers[ i ] );     // after Rasterizer::SetBand
//
// A texture pointer is recorded as it is, so the textures must not change while a recorded list is waiting to be
// replayed: Flush before loading or unloading one (see src/host/main.cpp).
#ifndef V32_FRAME_HPP
#define V32_FRAME_HPP

#include "v32raster.hpp"
#include <vector>

namespace SW
{
    class FrameList
    {
        public:
            enum Kind : uint8_t { CmdClear, CmdDraw, CmdMultiply, CmdBlend, CmdTexture };

            struct Command
            {
                Kind Type;
                int Value;                      // blend mode
                const uint32_t* Pixels;         // texture
                V32::GPUColor Color;            // clear / multiply colour
                V32::GPUQuad Quad;
            };

            void Clear( V32::GPUColor C )       { Command c = Make( CmdClear ); c.Color = C; List.push_back( c ); }
            void Draw( const V32::GPUQuad& Q )  { Command c = Make( CmdDraw ); c.Quad = Q; List.push_back( c ); }
            void Multiply( V32::GPUColor C )    { Command c = Make( CmdMultiply ); c.Color = C; List.push_back( c ); }
            void Blend( int Mode )              { Command c = Make( CmdBlend ); c.Value = Mode; List.push_back( c ); }
            void Texture( const uint32_t* P )   { Command c = Make( CmdTexture ); c.Pixels = P; List.push_back( c ); }

            size_t Size() const { return List.size(); }
            void Empty() { List.clear(); }

            // the rasterizer keeps its state (texture, blend, tint) across frames, like the console
            void Replay( Rasterizer& R ) const
            {
                for( const Command& c : List )
                    switch( c.Type )
                    {
                        case CmdClear:    R.Clear( c.Color ); break;
                        case CmdDraw:     R.Draw( c.Quad ); break;
                        case CmdMultiply: R.SetMultiply( c.Color ); break;
                        case CmdBlend:    R.SetBlend( c.Value ); break;
                        case CmdTexture:  R.SetTexture( c.Pixels ); break;
                    }
            }

        private:
            std::vector< Command > List;
            static Command Make( Kind K ) { Command c; c.Type = K; c.Value = 0; c.Pixels = 0; c.Color = V32::GPUColor(); c.Quad = V32::GPUQuad(); return c; }
    };

    // Band edges for N workers: rows [Edge(i), Edge(i+1)), equal heights, the last one takes the remainder.
    inline int BandEdge( int Worker, int Workers ) { return Worker >= Workers ? Rasterizer::H : Worker * ( Rasterizer::H / Workers ); }
}

#endif
