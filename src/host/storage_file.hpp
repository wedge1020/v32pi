// Host-side Storage over a file or raw block device (pread/pwrite).
// On the Pi this is replaced by a class wrapping CUSBBulkOnlyMassStorageDevice
// (Seek/Read/Write/GetSize), which has the same shape.
#ifndef STORAGE_FILE_HPP
#define STORAGE_FILE_HPP
#include "ConsoleLogic/Storage.hpp"
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <string>

class FileStorage: public V32::Storage
{
    public:
        explicit FileStorage( const std::string& Path, bool Writable = false )
        {
            Fd = Path.empty() ? -1 : open( Path.c_str(), Writable ? ( O_RDWR | O_CREAT ) : O_RDONLY, 0644 );
        }
        ~FileStorage() { if( Fd >= 0 ) close( Fd ); }
        bool Ok() const { return Fd >= 0; }
        // make a regular file of the given size (a raw device already has one)
        bool Resize( uint64_t Bytes ) { return Fd >= 0 && ftruncate( Fd, Bytes ) == 0; }
        virtual uint64_t Size() { struct stat st; return Fd >= 0 && fstat( Fd, &st ) == 0 ? (uint64_t)st.st_size : 0; }
        virtual bool Read( uint64_t Off, void* Buf, size_t N )
        {
            size_t Got = 0;
            while( Got < N ) { ssize_t r = pread( Fd, (char*)Buf + Got, N - Got, Off + Got ); if( r <= 0 ) return false; Got += r; }
            return true;
        }
        virtual bool Write( uint64_t Off, const void* Buf, size_t N )
        {
            size_t Put = 0;
            while( Put < N ) { ssize_t r = pwrite( Fd, (const char*)Buf + Put, N - Put, Off + Put ); if( r <= 0 ) return false; Put += r; }
            return true;
        }
    private:
        int Fd;
};
#endif
