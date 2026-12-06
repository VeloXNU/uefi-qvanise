#ifndef NT01_BOOT_UI_STRING_H
#define NT01_BOOT_UI_STRING_H

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>

#define memcpy(Destination, Source, Length) CopyMem ((Destination), (Source), (Length))
#define memset(Buffer, Value, Length) SetMem ((Buffer), (Length), (UINT8)(Value))
#define strlen(String) AsciiStrLen (String)

#endif
