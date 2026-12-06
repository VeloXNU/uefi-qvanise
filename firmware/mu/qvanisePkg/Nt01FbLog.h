#ifndef _NT01_FB_LOG_H_
#define _NT01_FB_LOG_H_

#include <Uefi.h>

#ifndef NT01_FB_LOG
#define NT01_FB_LOG 1
#endif
#ifndef NT01_FB_LOGO
#define NT01_FB_LOGO 1
#endif

VOID Nt01GuardMark (UINT32 Id, UINT32 A, UINT32 B, UINT32 C, UINT32 D, UINT32 E, UINT32 F);
VOID Nt01FbInit (VOID);
VOID Nt01FbDisplay (VOID);
#if NT01_FB_LOGO
VOID Nt01FbStage (CONST CHAR8 *Title, CONST CHAR8 *Detail);
#else
#define Nt01FbStage(Title, Detail) ((VOID)0)
#endif
VOID Nt01FbLog (CONST CHAR8 *Fmt, ...);
VOID Nt01FbHandoff (VOID);

#endif /* _NT01_FB_LOG_H_ */
