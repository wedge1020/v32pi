// v32pi bare-metal kernel, milestone 1: BIOS (and optionally an embedded cartridge) on the HDMI output.
#ifndef V32PI_KERNEL_H
#define V32PI_KERNEL_H

#include <circle_stdlib_app.h>
#include <circle/bcmframebuffer.h>
#include <circle/usb/usbhcidevice.h>
#include <circle/sound/hdmisoundbasedevice.h>

class CKernel : public CStdlibApp
{
public:
    CKernel( void );
    bool Initialize( void );
    TShutdownMode Run( void );

private:
    CSerialDevice m_Serial;
    CTimer m_Timer;
    CLogger m_Logger;
    CBcmFrameBuffer* m_pFrameBuffer;
    CUSBHCIDevice m_USBHCI;
    bool m_bUSB;
    CHDMISoundBaseDevice* m_pSound;

    void PollUSB( void );
};

#endif
