#ifndef NT01_BOOT_ARGS_TOML_H_
#define NT01_BOOT_ARGS_TOML_H_

#ifdef NT01_HOST_TEST
#include <stddef.h>
#include <stdint.h>
typedef char     CHAR8;
typedef uint8_t  UINT8;
typedef size_t   UINTN;
typedef intptr_t INTN;
#define CONST    const
#define STATIC   static
#define VOID     void
#define IN
#else
#include <Base.h>
#endif

STATIC INTN
Nt01TomlIsSpace (
  IN CHAR8  Ch
  )
{
  return (Ch == ' ' || Ch == '\t');
}

STATIC INTN
Nt01TomlStrEq (
  CONST CHAR8  *A,
  UINTN        ALen,
  CONST CHAR8  *B
  )
{
  UINTN  Idx;

  for (Idx = 0; Idx < ALen; ++Idx) {
    if (B[Idx] == '\0' || A[Idx] != B[Idx]) {
      return 0;
    }
  }
  return B[ALen] == '\0';
}

STATIC INTN
Nt01TomlParseQuoted (
  CONST CHAR8  *Val,
  UINTN        ValLen,
  CONST CHAR8  **OutStart,
  UINTN        *OutLen
  )
{
  UINTN  Idx;

  if (ValLen < 2 || Val[0] != '"') {
    return -1;
  }
  for (Idx = 1; Idx < ValLen; ++Idx) {
    UINT8  Byte = (UINT8)Val[Idx];
    if (Byte == '\\') {
      if (Idx + 1 >= ValLen) {
        return -1;
      }
      Idx++;
      continue;
    }
    if (Byte == '"') {
      /* Remainder of line must be whitespace or # comment */
      UINTN  Tail = Idx + 1;
      while (Tail < ValLen && Nt01TomlIsSpace (Val[Tail])) {
        Tail++;
      }
      if (Tail < ValLen && Val[Tail] != '#') {
        return -1;
      }
      *OutStart = Val + 1;
      *OutLen   = Idx - 1;
      return 0;
    }
    if (Byte < 0x20) {
      return -1;
    }
  }
  return -1;
}

STATIC VOID
Nt01TomlSplitLine (
  CONST CHAR8  *Line,
  UINTN        Len,
  CONST CHAR8  **KeyOut,
  UINTN        *KeyLenOut,
  CONST CHAR8  **ValOut,
  UINTN        *ValLenOut
  )
{
  UINTN  Start = 0;
  UINTN  Eq    = 0;
  UINTN  KLen;
  UINTN  VStart;

  *KeyOut    = NULL;
  *KeyLenOut = 0;
  *ValOut    = NULL;
  *ValLenOut = 0;

  while (Start < Len && Nt01TomlIsSpace (Line[Start])) {
    Start++;
  }
  if (Start >= Len || Line[Start] == '#') {
    return;
  }
  for (Eq = Start; Eq < Len; ++Eq) {
    if (Line[Eq] == '=') {
      break;
    }
    if (Line[Eq] == '#') {
      return;
    }
  }
  if (Eq >= Len) {
    return;
  }
  KLen = Eq - Start;
  while (KLen > 0 && Nt01TomlIsSpace (Line[Start + KLen - 1])) {
    KLen--;
  }
  VStart = Eq + 1;
  while (VStart < Len && Nt01TomlIsSpace (Line[VStart])) {
    VStart++;
  }
  *KeyOut    = Line + Start;
  *KeyLenOut = KLen;
  *ValOut    = Line + VStart;
  *ValLenOut = Len - VStart;
}

STATIC INTN
Nt01TomlIsSection (
  CONST CHAR8  *Line,
  UINTN        Len,
  CONST CHAR8  *Target
  )
{
  UINTN  Start = 0;
  UINTN  End;

  while (Start < Len && Nt01TomlIsSpace (Line[Start])) {
    Start++;
  }
  if (Start >= Len || Line[Start] != '[') {
    return 0;
  }
  /* Trim trailing spaces and optional # comment outside brackets */
  End = Len;
  {
    UINTN  Idx;
    for (Idx = Start; Idx < Len; ++Idx) {
      if (Line[Idx] == '#') {
        End = Idx;
        break;
      }
    }
  }
  while (End > Start && Nt01TomlIsSpace (Line[End - 1])) {
    End--;
  }
  return Nt01TomlStrEq (Line + Start, End - Start, Target);
}

STATIC INTN
Nt01TomlCopySlice (
  CONST CHAR8  *Src,
  UINTN        SrcLen,
  CHAR8        *OutBuf,
  UINTN        OutCap
  )
{
  UINTN  Idx;
  UINTN  OutIdx = 0;

  if (OutCap == 0) {
    return -1;
  }
  for (Idx = 0; Idx < SrcLen; ++Idx) {
    UINT8  Byte = (UINT8)Src[Idx];
    if (Byte == '\\') {
      if (Idx + 1 >= SrcLen) {
        return -1;
      }
      Idx++;
      Byte = (UINT8)Src[Idx];
    } else if (Byte < 0x20) {
      return -1;
    }
    if (OutIdx + 1 >= OutCap) {
      return -1;
    }
    OutBuf[OutIdx++] = (CHAR8)Byte;
  }
  OutBuf[OutIdx] = '\0';
  return (INTN)OutIdx;
}

/*
 * Parse unixnu.toml and extract the `args` string for the active XNU [[entry]]
 * (matching [boot].default, or falling back to the first type = "xnu" entry).
 * Returns copied ASCII byte length (>0) on success, 0 if absent/empty, -1 on
 * syntax error or OutCap truncation.
 */
STATIC INTN
Nt01ExtractXnuBootArgs (
  CONST CHAR8  *Toml,
  UINTN        TomlLen,
  CHAR8        *OutBuf,
  UINTN        OutCap
  )
{
  CHAR8        DefaultId[64];
  UINTN        DefaultLen = 3;
  INTN         Section    = 0; /* 0: none, 1: [boot], 2: [[entry]] */
  CONST CHAR8  *CurId     = NULL;
  UINTN        CurIdLen   = 0;
  CONST CHAR8  *CurType   = NULL;
  UINTN        CurTypeLen = 0;
  CONST CHAR8  *CurArgs   = NULL;
  UINTN        CurArgsLen = 0;
  INTN         FoundExact = 0;
  INTN         FoundType  = 0;
  INTN         BestLen    = 0;
  UINTN        Pos;

  if (Toml == NULL || OutBuf == NULL || OutCap == 0) {
    return -1;
  }
  OutBuf[0]    = '\0';
  DefaultId[0] = 'x';
  DefaultId[1] = 'n';
  DefaultId[2] = 'u';
  DefaultId[3] = '\0';

  /* Pass 1: find [boot].default */
  Pos = 0;
  while (Pos < TomlLen) {
    UINTN  LineEnd = Pos;
    UINTN  TrimEnd;
    while (LineEnd < TomlLen && Toml[LineEnd] != '\n') {
      LineEnd++;
    }
    TrimEnd = LineEnd;
    if (TrimEnd > Pos && Toml[TrimEnd - 1] == '\r') {
      TrimEnd--;
    }
    if (Nt01TomlIsSection (Toml + Pos, TrimEnd - Pos, "[boot]")) {
      Section = 1;
    } else if (Nt01TomlIsSection (Toml + Pos, TrimEnd - Pos, "[[entry]]") ||
               Nt01TomlIsSection (Toml + Pos, TrimEnd - Pos, "[kits]")) {
      Section = 0;
    } else if (Section == 1) {
      CONST CHAR8  *Key;
      CONST CHAR8  *Val;
      UINTN        KeyLen;
      UINTN        ValLen;
      Nt01TomlSplitLine (Toml + Pos, TrimEnd - Pos, &Key, &KeyLen, &Val, &ValLen);
      if (Key != NULL && Nt01TomlStrEq (Key, KeyLen, "default")) {
        CONST CHAR8  *QStart;
        UINTN        QLen;
        if (Nt01TomlParseQuoted (Val, ValLen, &QStart, &QLen) == 0 &&
            QLen > 0 && QLen < sizeof (DefaultId)) {
          UINTN  Idx;
          for (Idx = 0; Idx < QLen; ++Idx) {
            DefaultId[Idx] = QStart[Idx];
          }
          DefaultId[QLen] = '\0';
          DefaultLen      = QLen;
        }
      }
    }
    Pos = (LineEnd < TomlLen) ? LineEnd + 1 : TomlLen;
  }

  /* Pass 2: inspect [[entry]] blocks */
  Section = 0;
  Pos     = 0;
  while (Pos <= TomlLen) {
    UINTN  IsEof   = (Pos == TomlLen);
    UINTN  LineEnd = Pos;
    UINTN  TrimEnd = Pos;
    INTN   IsEntry = 0;
    INTN   IsOther = 0;

    if (!IsEof) {
      while (LineEnd < TomlLen && Toml[LineEnd] != '\n') {
        LineEnd++;
      }
      TrimEnd = LineEnd;
      if (TrimEnd > Pos && Toml[TrimEnd - 1] == '\r') {
        TrimEnd--;
      }
      IsEntry = Nt01TomlIsSection (Toml + Pos, TrimEnd - Pos, "[[entry]]");
      if (!IsEntry) {
        UINTN  S = Pos;
        while (S < TrimEnd && Nt01TomlIsSpace (Toml[S])) {
          S++;
        }
        if (S < TrimEnd && Toml[S] == '[') {
          IsOther = 1;
        }
      }
    }

    if (IsEof || IsEntry || IsOther) {
      if (Section == 2 && CurArgs != NULL) {
        INTN  ExactMatch = (CurId != NULL && CurIdLen == DefaultLen &&
                            Nt01TomlStrEq (CurId, CurIdLen, DefaultId));
        INTN  TypeMatch  = (CurType != NULL && Nt01TomlStrEq (CurType, CurTypeLen, "xnu"));
        if (ExactMatch) {
          INTN  Copied = Nt01TomlCopySlice (CurArgs, CurArgsLen, OutBuf, OutCap);
          if (Copied < 0) {
            return -1;
          }
          BestLen    = Copied;
          FoundExact = 1;
        } else if (!FoundExact && !FoundType && TypeMatch) {
          INTN  Copied = Nt01TomlCopySlice (CurArgs, CurArgsLen, OutBuf, OutCap);
          if (Copied < 0) {
            return -1;
          }
          BestLen   = Copied;
          FoundType = 1;
        }
      }
      if (IsEof) {
        break;
      }
      if (IsEntry) {
        Section    = 2;
        CurId      = NULL;
        CurIdLen   = 0;
        CurType    = NULL;
        CurTypeLen = 0;
        CurArgs    = NULL;
        CurArgsLen = 0;
      } else {
        Section = 0;
      }
    } else if (Section == 2) {
      CONST CHAR8  *Key;
      CONST CHAR8  *Val;
      UINTN        KeyLen;
      UINTN        ValLen;
      Nt01TomlSplitLine (Toml + Pos, TrimEnd - Pos, &Key, &KeyLen, &Val, &ValLen);
      if (Key != NULL) {
        if (Nt01TomlStrEq (Key, KeyLen, "id")) {
          CONST CHAR8  *QStart;
          UINTN        QLen;
          if (Nt01TomlParseQuoted (Val, ValLen, &QStart, &QLen) == 0) {
            CurId    = QStart;
            CurIdLen = QLen;
          }
        } else if (Nt01TomlStrEq (Key, KeyLen, "type")) {
          CONST CHAR8  *QStart;
          UINTN        QLen;
          if (Nt01TomlParseQuoted (Val, ValLen, &QStart, &QLen) == 0) {
            CurType    = QStart;
            CurTypeLen = QLen;
          }
        } else if (Nt01TomlStrEq (Key, KeyLen, "args")) {
          CONST CHAR8  *QStart;
          UINTN        QLen;
          if (Nt01TomlParseQuoted (Val, ValLen, &QStart, &QLen) != 0) {
            return -1;
          }
          CurArgs    = QStart;
          CurArgsLen = QLen;
        }
      }
    }

    Pos = (LineEnd < TomlLen) ? LineEnd + 1 : TomlLen;
  }

  return (FoundExact || FoundType) ? BestLen : 0;
}

#endif
