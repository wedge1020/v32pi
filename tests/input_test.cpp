// Input mapping tests (host): pads, hats, axes, keyboards and the on-screen mapping display.
#include "v32input.hpp"
#include <stdio.h>

static int Failures = 0;
#define CHECK( cond, what ) do { if( !( cond ) ) { printf( "FAIL: %s\n", what ); Failures++; } } while( 0 )

int main()
{
    using namespace Input;

    // unknown pad (raw bits): iNNEXT SNES order X A B Y L R .. Select Start (measured)
    Pad p;
    p.Buttons = 1u << 2;                 CHECK( FromPad( p ) == B, "raw bit 2 is B" );
    p.Buttons = 1u << 0 | 1u << 3;       CHECK( FromPad( p ) == ( X | Y ), "raw bits 0 and 3 are X and Y" );
    p.Buttons = 1u << 9;                 CHECK( FromPad( p ) == Start, "raw bit 9 is Start" );
    p.Buttons = 1u << 8;                 CHECK( FromPad( p ) == 0, "Select does nothing" );
    p.Buttons = 1u << 12;                CHECK( FromPad( p ) == 0, "unmapped bit does nothing" );

    // d-pad as two axes, 0..255, centre 127
    p = Pad(); p.NAxes = 2; p.Axis[ 0 ] = 127; p.Axis[ 1 ] = 127;
    CHECK( FromPad( p ) == 0, "centred axes press nothing" );
    p.Axis[ 0 ] = 0;                     CHECK( FromPad( p ) == Left, "X at 0 is Left" );
    p.Axis[ 0 ] = 255;                   CHECK( FromPad( p ) == Right, "X at 255 is Right" );
    p.Axis[ 0 ] = 127; p.Axis[ 1 ] = 0;  CHECK( FromPad( p ) == Up, "Y at 0 is Up" );
    p.Axis[ 1 ] = 255;                   CHECK( FromPad( p ) == Down, "Y at 255 is Down" );
    p.Axis[ 0 ] = 0;                     CHECK( FromPad( p ) == ( Left | Down ), "diagonal" );
    p.Axis[ 0 ] = 80;                    CHECK( ( FromPad( p ) & Left ) == 0, "a small push is ignored" );
    // signed axes (-128..127)
    p = Pad(); p.NAxes = 2; p.AxisMin[ 0 ] = p.AxisMin[ 1 ] = -128; p.AxisMax[ 0 ] = p.AxisMax[ 1 ] = 127;
    p.Axis[ 0 ] = -128; p.Axis[ 1 ] = 0; CHECK( FromPad( p ) == Left, "signed axis Left" );
    p.Axis[ 0 ] = 127;                   CHECK( FromPad( p ) == Right, "signed axis Right" );
    // an axis with no range is ignored
    p = Pad(); p.NAxes = 2; p.AxisMin[ 0 ] = p.AxisMax[ 0 ] = 0; p.Axis[ 0 ] = 1; p.Axis[ 1 ] = 127;
    CHECK( FromPad( p ) == 0, "empty axis range ignored" );

    // hat: 0 up, clockwise; 8 and above neutral
    p = Pad(); p.NHats = 1;
    static const uint16_t H[ 8 ] = { Up, Up | Right, Right, Right | Down, Down, Down | Left, Left, Left | Up };
    for( int i = 0; i < 8; i++ ) { p.Hat = i; CHECK( FromPad( p ) == H[ i ], "hat direction" ); }
    p.Hat = 8;                           CHECK( FromPad( p ) == 0, "hat 8 is neutral" );
    p.Hat = 15;                          CHECK( FromPad( p ) == 0, "hat 15 is neutral" );
    p.NHats = 0; p.Hat = 0;              CHECK( FromPad( p ) == 0, "no hat, no direction" );

    // known pad (Circle's standard layout)
    p = Pad(); p.Known = true;
    p.Buttons = K_A | K_Start;           CHECK( FromPad( p ) == ( A | Start ), "known A + Start" );
    p.Buttons = K_X | K_Y | K_B;         CHECK( FromPad( p ) == ( X | Y | B ), "known X Y B" );
    p.Buttons = K_LB | K_RB;             CHECK( FromPad( p ) == ( L | R ), "known shoulders" );
    p.Buttons = K_Up | K_Left;           CHECK( FromPad( p ) == ( Up | Left ), "known d-pad buttons" );
    p.Buttons = 1u << 2;                 CHECK( FromPad( p ) == 0, "known pads ignore the raw table" );

    // buttons and d-pad together
    p = Pad(); p.Buttons = 1u << 1; p.NAxes = 2; p.Axis[ 0 ] = 255; p.Axis[ 1 ] = 127;
    CHECK( FromPad( p ) == ( A | Right ), "button and d-pad together" );

    // five-axis report (X, X, Y, Z, Rz): the d-pad is axes 3 and 4
    p = Pad(); p.NAxes = 5; for( int i = 0; i < 5; i++ ) p.Axis[ i ] = 127;
    CHECK( FromPad( p ) == 0, "five centred axes: nothing" );
    p.Axis[ 3 ] = 0;                     CHECK( FromPad( p ) == Left, "five axes: axis 3 low is Left" );
    p.Axis[ 3 ] = 127; p.Axis[ 4 ] = 255; CHECK( FromPad( p ) == Down, "five axes: axis 4 high is Down" );
    p.Axis[ 4 ] = 127; p.Axis[ 0 ] = 0; p.Axis[ 1 ] = 0; p.Axis[ 2 ] = 0; CHECK( FromPad( p ) == 0, "five axes: other axes ignored" );

    // keyboard
    uint8_t k[ 6 ] = { 0, 0, 0, 0, 0, 0 };
    CHECK( FromKeys( k ) == 0, "no keys" );
    k[ 0 ] = 0x50; k[ 1 ] = 0x1D;        CHECK( FromKeys( k ) == ( Left | A ), "Left arrow and Z" );
    k[ 0 ] = 0x28; k[ 1 ] = 0;           CHECK( FromKeys( k ) == Start, "Enter" );
    k[ 0 ] = 0x2C;                       CHECK( FromKeys( k ) == Start, "Space" );
    k[ 0 ] = 0x14; k[ 1 ] = 0x1A; k[ 2 ] = 0x1B; k[ 3 ] = 0x04; k[ 4 ] = 0x16; k[ 5 ] = 0x4F;
    CHECK( FromKeys( k ) == ( L | R | B | X | Y | Right ), "six keys at once" );
    k[ 5 ] = 0x52;                       CHECK( HasKey( k, 0x52 ) && !HasKey( k, 0x3A ), "HasKey" );

    // on-screen mapping display
    p = Pad(); p.Buttons = 1u << 3 | 1u << 15; p.NAxes = 2; p.Axis[ 0 ] = 0; p.Axis[ 1 ] = 127; p.NHats = 1; p.Hat = 2;
    Overlay o = MakeOverlay( p, X | Left );
    CHECK( o.Raw[ 3 ] && o.Raw[ 15 ] && !o.Raw[ 0 ], "overlay raw cells" );
    CHECK( o.Axis[ 0 ] && !o.Axis[ 1 ] && !o.Axis[ 2 ] && !o.Axis[ 3 ] && !o.Axis[ 4 ], "overlay axis cells" );
    CHECK( o.Hat[ 2 ] && !o.Hat[ 0 ], "overlay hat cell" );
    CHECK( o.Out[ 7 ] && o.Out[ 0 ] && !o.Out[ 1 ], "overlay output cells (X is bit 7, Left bit 0)" );

    if( Failures ) { printf( "input_test: %d failure(s)\n", Failures ); return 1; }
    printf( "input_test: all mappings agree\n" );
    return 0;
}
