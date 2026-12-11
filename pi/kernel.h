// v32pi bare-metal kernel, milestone 1: BIOS (and optionally an embedded cartridge) on the HDMI output.
#ifndef V32PI_KERNEL_H
#define V32PI_KERNEL_H

#include <circle_stdlib_app.h>
#include <circle/bcmframebuffer.h>
#include <circle/usb/usbhcidevice.h>
#include <circle/sound/hdmisoundbasedevice.h>
#include <circle/cputhrottle.h>
#include "screenlog.h"

namespace V32 { class V32Console; }

class CKernel : public CStdlibApp
{
public:
    CKernel( void );
    bool Initialize( void );
    TShutdownMode Run( void );

private:
    CSerialDevice m_Serial;
    CScreenLog m_ScreenLog;
    CTimer m_Timer;
    CLogger m_Logger;
    CBcmFrameBuffer* m_pFrameBuffer;
    CUSBHCIDevice m_USBHCI;
    bool m_bUSB;
    CHDMISoundBaseDevice* m_pSound;
    CCPUThrottle* m_pThrottle;

    void PollUSB( void );
    // Find the cartridge and memory card sticks, load them into the console; true if a cartridge was loaded
    bool LoadMedia( V32::V32Console* C, uint8_t* Base, unsigned Pitch );
};

#endif
