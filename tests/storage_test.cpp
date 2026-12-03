// Tests for the storage layer (patches/console-storage.patch) with synthetic images only.
// Stand-ins for raw USB devices are plain files that are LARGER than the image they hold.
#include "ConsoleLogic/V32Console.hpp"
#include "ConsoleLogic/Storage.hpp"
#include "../VirconDefinitions/FileFormats.hpp"
#include "storage_file.hpp"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <stdexcept>

using namespace V32;

static int Fails = 0, Checks = 0;
#define CHECK( cond, ... ) do { Checks++; if( !( cond ) ) { Fails++; printf( "FAIL %s:%d: ", __FILE__, __LINE__ ); printf( __VA_ARGS__ ); printf( "\n" ); } } while( 0 )

static void CB_Throw( const std::string& s ) { throw std::runtime_error( s ); }
static void CB_Log( const std::string& ) {}
static void CB_Nop() {}

// a RAM-backed read/write device, like the raw-device class that will wrap a USB stick
class RamDevice: public Storage
{
    public:
        explicit RamDevice( size_t n ): Data( n, 0 ) {}
        std::vector< uint8_t > Data;
        virtual uint64_t Size() { return Data.size(); }
        virtual bool Read( uint64_t o, void* b, size_t n ) { if( o + n > Data.size() ) return false; memcpy( b, &Data[ o ], n ); return true; }
        virtual bool Write( uint64_t o, const void* b, size_t n ) { if( o + n > Data.size() ) return false; memcpy( &Data[ o ], b, n ); return true; }
};

// the smallest valid cartridge: a program of 4 words, no textures, no sounds
static std::vector< uint8_t > MiniCartridge()
{
    ROMFileFormat::Header h; memset( &h, 0, sizeof h );
    memcpy( h.Signature, ROMFileFormat::CartridgeSignature, 8 );
    h.VirconVersion = Constants::VirconVersion; h.VirconRevision = Constants::VirconRevision;
    strcpy( h.Title, "storage-test" );
    h.ROMVersion = 1;
    uint32_t words = 4;
    h.ProgramROMLocation = { sizeof( h ), (uint32_t)( sizeof( BinaryFileFormat::Header ) + words * 4 ) };
    h.VideoROMLocation = { h.ProgramROMLocation.StartOffset + h.ProgramROMLocation.Length, 0 };
    h.AudioROMLocation = { h.VideoROMLocation.StartOffset, 0 };
    BinaryFileFormat::Header b; memcpy( b.Signature, BinaryFileFormat::Signature, 8 ); b.NumberOfWords = words;
    std::vector< uint8_t > v( sizeof h + sizeof b + words * 4, 0 );
    memcpy( &v[ 0 ], &h, sizeof h ); memcpy( &v[ sizeof h ], &b, sizeof b );
    return v;
}


int main()
{
    Callbacks::ThrowException = CB_Throw;
    Callbacks::LogLine = CB_Log;
    Callbacks::UnloadCartridgeTextures = CB_Nop;
    Callbacks::UnloadBiosTexture = CB_Nop;

    // ---- MemoryStorage and StorageStream
    {
        uint8_t src[ 8 ] = { 1, 2, 3, 4, 5, 6, 7, 8 }, dst[ 8 ] = { 0 };
        MemoryStorage m( src, 8 );
        CHECK( m.Size() == 8, "size" );
        CHECK( m.Read( 4, dst, 4 ) && dst[ 0 ] == 5 && dst[ 3 ] == 8, "read tail" );
        CHECK( !m.Read( 5, dst, 4 ), "read past the end must fail" );
        CHECK( !m.Write( 0, src, 1 ), "memory storage is read-only" );

        StorageStream s( &m );
        CHECK( s.tellg() == 8, "stream opens at the end, like ios::ate" );
        s.seekg( 2, V32::beg ); s.read( (char*)dst, 3 );
        CHECK( !s.fail() && dst[ 0 ] == 3 && s.tellg() == 5, "sequential read" );
        s.read( (char*)dst, 4 );
        CHECK( s.fail(), "overrun sets the failure flag" );
    }

    // ---- a memory card on a device larger than the image
    {
        RamDevice dev( 1 << 22 );
        V32Console* C = new V32Console();
        C->CreateMemoryCard( dev );
        CHECK( memcmp( &dev.Data[ 0 ], MemoryCardFileFormat::Signature, 8 ) == 0, "card signature written at byte 0" );
        CHECK( dev.Data[ 8 + Constants::MemoryCardSize * 4 ] == 0 && dev.Data[ 100 ] == 0, "card contents empty" );

        C->LoadMemoryCard( dev, "dev" );
        CHECK( C->HasMemoryCard(), "card loads from an oversize device" );
        CHECK( !C->WasMemoryCardModified(), "fresh card is not modified" );

        dev.Data[ 3 ] ^= 0xFF;  // damage the signature behind its back
        C->SaveMemoryCard();
        CHECK( memcmp( &dev.Data[ 0 ], MemoryCardFileFormat::Signature, 8 ) == 0, "save rewrites the card in place" );
        delete C;

        RamDevice tiny( 1000 );
        C = new V32Console();
        bool t1 = false, t2 = false;
        try { C->LoadMemoryCard( tiny, "tiny" ); } catch( std::runtime_error& ) { t1 = true; }
        CHECK( t1, "a device smaller than a card is refused" );
        RamDevice blank( 1 << 22 );
        try { C->LoadMemoryCard( blank, "blank" ); } catch( std::runtime_error& ) { t2 = true; }
        CHECK( t2, "an unformatted device is refused (it is never formatted implicitly)" );
        delete C;
    }

    // ---- a cartridge image at the start of a larger device
    {
        std::vector< uint8_t > img = MiniCartridge();
        for( int extra : { 0, 512, 1 << 20 } )
        {
            RamDevice dev( img.size() + extra );
            memcpy( &dev.Data[ 0 ], &img[ 0 ], img.size() );
            for( size_t i = img.size(); i < dev.Data.size(); i++ ) dev.Data[ i ] = 0xA5;   // junk after the image
            V32Console* C = new V32Console();
            bool ok = true;
            try { C->LoadCartridge( dev, "dev" ); } catch( std::runtime_error& e ) { ok = false; printf( "  (%s)\n", e.what() ); }
            CHECK( ok && C->HasCartridge(), "cartridge on a device with %d spare bytes", extra );
            CHECK( C->GetCartridgeTitle() == "storage-test", "title read from the header" );
            delete C;
        }
        // a device SMALLER than the image must still be refused
        RamDevice cut( img.size() - 4 );
        memcpy( &cut.Data[ 0 ], &img[ 0 ], img.size() - 4 );
        V32Console* C = new V32Console();
        bool t = false;
        try { C->LoadCartridge( cut, "cut" ); } catch( std::runtime_error& ) { t = true; }
        CHECK( t, "a truncated cartridge is refused" );
        delete C;
    }

    // ---- BIOS images stay strict: the embedded BIOS is exactly the file
    {
        std::vector< uint8_t > img = MiniCartridge();
        memcpy( &img[ 0 ], ROMFileFormat::BiosSignature, 8 );   // wrong shape for a BIOS (no texture/sound) on purpose
        MemoryStorage m( &img[ 0 ], img.size() );
        V32Console* C = new V32Console();
        bool t = false;
        try { C->LoadBios( m, "bad" ); } catch( std::runtime_error& ) { t = true; }
        CHECK( t, "an invalid BIOS is refused" );
        delete C;
    }

    printf( "storage_test: %d checks, %d failed\n", Checks, Fails );
    return Fails ? 1 : 0;
}
