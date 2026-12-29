#ifndef SAEOS_DRM_IOCCOM_H
#define SAEOS_DRM_IOCCOM_H
#include <sys/ioctl.h>
#define IOC_VOID 0U
#define IOC_IN 1U
#define IOC_OUT 2U
#define IOC_INOUT 3U
#define _IOC(d,t,n,s) (((unsigned long)(d)<<30)|((unsigned long)(s)<<16)|((unsigned long)(t)<<8)|(n))
#define _IO(t,n) _IOC(IOC_VOID,t,n,0)
#define _IOR(t,n,s) _IOC(IOC_OUT,t,n,sizeof(s))
#define _IOW(t,n,s) _IOC(IOC_IN,t,n,sizeof(s))
#define _IOWR(t,n,s) _IOC(IOC_INOUT,t,n,sizeof(s))
#endif
