#include "kernel.h"
#include <circle/startup.h>

int main( void )
{
    CKernel Kernel;
    if( !Kernel.Initialize() ) { halt(); return EXIT_HALT; }

    CStdlibApp::TShutdownMode Mode = Kernel.Run();
    Kernel.Cleanup();

    if( Mode == CStdlibApp::ShutdownReboot ) { reboot(); return EXIT_REBOOT; }
    halt();
    return EXIT_HALT;
}
