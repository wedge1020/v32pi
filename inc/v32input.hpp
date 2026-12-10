// Input mapping for v32pi: what a USB gamepad or keyboard reports -> the Vircon32 gamepad controls.
// No dependency on Circle or the console core, so the host tests run the same code as the Pi kernel.
#ifndef V32INPUT_HPP
#define V32INPUT_HPP

#include <stdint.h>

namespace Input
{
    // one bit per console control
    enum : uint16_t
    {
        Left = 1 << 0, Right = 1 << 1, Up = 1 << 2, Down = 1 << 3, Start = 1 << 4,
        A = 1 << 5, B = 1 << 6, X = 1 << 7, Y = 1 << 8, L = 1 << 9, R = 1 << 10
    };
    const int NumControls = 11;

    // A copy of what the USB layer reports for one gamepad (a snapshot, filled by the kernel).
    struct Pad
    {
        bool Known = false;             // Circle recognises the pad: Buttons use Circle's standard bit layout (below)
        unsigned Buttons = 0;           // digital buttons, bit n = button n+1 of the HID report on unknown pads
        int NAxes = 0;                  // the d-pad of many pads is on two axes (see AxisH, AxisV)
        static const int MaxAxes = 6;
        int Axis[ MaxAxes ] = {}, AxisMin[ MaxAxes ] = {}, AxisMax[ MaxAxes ] = {};   // value and range of each axis
        int NHats = 0;
        int Hat = 15;                   // 0..7 clockwise from up; anything else is neutral
        Pad() { for( int i = 0; i < MaxAxes; i++ ) AxisMax[ i ] = 255; }
    };

    // Circle's standard bit positions (enum TGamePadButton in circle/usb/usbgamepad.h; the kernel checks them).
    const unsigned K_LB = 1u << 5, K_RB = 1u << 6, K_Y = 1u << 7, K_B = 1u << 8, K_A = 1u << 9, K_X = 1u << 10,
                   K_Start = 1u << 14, K_Up = 1u << 15, K_Right = 1u << 16, K_Down = 1u << 17, K_Left = 1u << 18;

    // Raw button bit -> control, for pads that Circle does not know. Measured on the iNNEXT SNES USB pad (0079:0011):
    // bit 0 X, 1 A, 2 B, 3 Y, 4 L, 5 R, 8 Select (unused), 9 Start. Bits not listed do nothing.
    const uint16_t RawMap[ 16 ] = { X, A, B, Y, L, R, 0, 0, 0, Start, 0, 0, 0, 0, 0, 0 };

    // Which axes carry the d-pad. Ordinary pads report X and Y as the first two axes. The very common 0079:0011 style
    // SNES pads describe five axes in one report; measured on the iNNEXT pad: axes 0-2 are constant, the d-pad is axes 3 (left/right) and 4 (up/down).
    inline int AxisH( const Pad& p ) { return p.NAxes >= 5 ? 3 : 0; }
    inline int AxisV( const Pad& p ) { return p.NAxes >= 5 ? 4 : 1; }

    inline uint16_t FromPad( const Pad& p )
    {
        uint16_t r = 0;
        if( p.Known )
        {
            if( p.Buttons & K_A ) r |= A;
            if( p.Buttons & K_B ) r |= B;
            if( p.Buttons & K_X ) r |= X;
            if( p.Buttons & K_Y ) r |= Y;
            if( p.Buttons & K_LB ) r |= L;
            if( p.Buttons & K_RB ) r |= R;
            if( p.Buttons & K_Start ) r |= Start;
            if( p.Buttons & K_Up ) r |= Up;
            if( p.Buttons & K_Down ) r |= Down;
            if( p.Buttons & K_Left ) r |= Left;
            if( p.Buttons & K_Right ) r |= Right;
        }
        else
        {
            for( int i = 0; i < 16; i++ )
                if( p.Buttons >> i & 1 ) r |= RawMap[ i ];
        }

        if( p.NHats > 0 && p.Hat >= 0 && p.Hat <= 7 )
        {
            static const uint16_t H[ 8 ] = { Up, Up | Right, Right, Right | Down, Down, Down | Left, Left, Left | Up };
            r |= H[ p.Hat ];
        }

        for( int d = 0; d < 2; d++ )
        {
            int i = d == 0 ? AxisH( p ) : AxisV( p );
            if( i >= p.NAxes || i >= Pad::MaxAxes ) continue;
            int range = p.AxisMax[ i ] - p.AxisMin[ i ];
            if( range <= 0 ) continue;
            int lo = p.AxisMin[ i ] + range / 4, hi = p.AxisMax[ i ] - range / 4;
            if( p.Axis[ i ] < lo ) r |= d == 0 ? Left : Up;
            else if( p.Axis[ i ] > hi ) r |= d == 0 ? Right : Down;
        }
        return r;
    }

    // USB keyboard (HID usage codes of the keys held down, up to 6): arrows, Z X A S Q W, Enter or Space
    inline uint16_t FromKeys( const uint8_t keys[ 6 ] )
    {
        uint16_t r = 0;
        for( int i = 0; i < 6; i++ )
            switch( keys[ i ] )
            {
                case 0x50: r |= Left; break;     // arrow keys
                case 0x4F: r |= Right; break;
                case 0x52: r |= Up; break;
                case 0x51: r |= Down; break;
                case 0x28: case 0x2C: r |= Start; break;   // Enter, Space
                case 0x1D: r |= A; break;        // Z
                case 0x1B: r |= B; break;        // X
                case 0x04: r |= X; break;        // A
                case 0x16: r |= Y; break;        // S
                case 0x14: r |= L; break;        // Q
                case 0x1A: r |= R; break;        // W
            }
        return r;
    }

    inline bool HasKey( const uint8_t keys[ 6 ], uint8_t code )
    {
        for( int i = 0; i < 6; i++ )
            if( keys[ i ] == code ) return true;
        return false;
    }

    // What the on-screen display shows, so a pad can be mapped without a serial cable: one cell per raw button
    // bit (16), the two axes low/high (4), the eight hat directions (8) and the 11 controls after mapping.
    struct Overlay
    {
        uint8_t Raw[ 16 ], Axis[ 2 * Pad::MaxAxes ], Hat[ 8 ], Out[ NumControls ];
    };

    inline Overlay MakeOverlay( const Pad& p, uint16_t out )
    {
        Overlay o;
        for( int i = 0; i < 16; i++ ) o.Raw[ i ] = p.Buttons >> i & 1;
        for( int i = 0; i < 2 * Pad::MaxAxes; i++ ) o.Axis[ i ] = 0;
        for( int i = 0; i < p.NAxes && i < Pad::MaxAxes; i++ )
        {
            int range = p.AxisMax[ i ] - p.AxisMin[ i ];
            if( range <= 0 ) continue;
            o.Axis[ i * 2 ] = p.Axis[ i ] < p.AxisMin[ i ] + range / 4;
            o.Axis[ i * 2 + 1 ] = p.Axis[ i ] > p.AxisMax[ i ] - range / 4;
        }
        for( int i = 0; i < 8; i++ ) o.Hat[ i ] = p.NHats > 0 && p.Hat == i;
        for( int i = 0; i < NumControls; i++ ) o.Out[ i ] = out >> i & 1;
        return o;
    }
}

#endif
