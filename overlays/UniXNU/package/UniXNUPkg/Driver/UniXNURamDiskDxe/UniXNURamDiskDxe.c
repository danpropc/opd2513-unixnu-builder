/** @file
  Publish the FAT initrd from a Mu-Silicium FDT handoff as a read-only block device.

  SPDX-License-Identifier: BSD-2-Clause
**/

#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/FdtLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/Decompress.h>

// Mu-Silicium SEC stores the incoming x0 value in this HOB as a UINT64.
STATIC CONST EFI_GUID mEntryArgHobGuid = {
  0xDAEE82E6, 0x8090, 0x4E72, { 0xBF, 0xB9, 0x78, 0xC1, 0x3C, 0xD4, 0xE3, 0x59 }
};

STATIC
UINT64
ReadCells (
  IN CONST VOID  *Data,
  IN UINT32      Cells
  )
{
  if (Cells == 2) {
    return Fdt64ToCpu (ReadUnaligned64 (Data));
  }

  return Fdt32ToCpu (ReadUnaligned32 (Data));
}

#define RAM_BLOCK_SIZE  512

#pragma pack(1)
typedef struct {
  VENDOR_DEVICE_PATH          Vendor;
  EFI_DEVICE_PATH_PROTOCOL    End;
} RAM_BLOCK_DEVICE_PATH;
#pragma pack()

STATIC RAM_BLOCK_DEVICE_PATH  mDevicePath = {
  {
    { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { (UINT8)sizeof (VENDOR_DEVICE_PATH), (UINT8)(sizeof (VENDOR_DEVICE_PATH) >> 8) } },
    { 0xA9C6827C, 0x1BD8, 0x410C, { 0x88, 0x5A, 0xC4, 0x65, 0x00, 0xF7, 0xD8, 0x36 } }
  },
  { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof (EFI_DEVICE_PATH_PROTOCOL), 0 } }
};

STATIC UINT8                    *mRamBase;
STATIC EFI_BLOCK_IO_MEDIA       mMedia;
STATIC EFI_DECOMPRESS_PROTOCOL  *mDecompress;
STATIC UINTN                    mSourceBytes;
STATIC UINT64                   mLogicalBytes;
STATIC UINT32                   mChunkCount;
STATIC UINT8                    *mChunkCache;
STATIC VOID                     *mScratch;
STATIC UINT32                   mScratchBytes;
STATIC UINT32                   mCachedChunk = MAX_UINT32;

#define PACKED_HEADER_SIZE  24
#define PACKED_CHUNK_SIZE   (1024 * 1024)

STATIC
EFI_STATUS
ReadPackedChunk (
  IN UINT32  Index
  )
{
  EFI_STATUS  Status;
  UINT32      Offset;
  UINT32      Length;
  UINT32      DestinationBytes;
  UINT32      ScratchBytes;
  UINT32      Expected;

  if (Index == mCachedChunk) {
    return EFI_SUCCESS;
  }
  if (Index >= mChunkCount) {
    return EFI_INVALID_PARAMETER;
  }
  Offset = ReadUnaligned32 ((CONST UINT32 *)(mRamBase + PACKED_HEADER_SIZE + Index * 8));
  Length = ReadUnaligned32 ((CONST UINT32 *)(mRamBase + PACKED_HEADER_SIZE + Index * 8 + 4));
  if ((Offset < PACKED_HEADER_SIZE + mChunkCount * 8) || (Length < 8) ||
      ((UINT64)Offset + Length > mSourceBytes)) {
    return EFI_COMPROMISED_DATA;
  }
  Status = mDecompress->GetInfo (mDecompress, mRamBase + Offset, Length,
                               &DestinationBytes, &ScratchBytes);
  Expected = (UINT32)MIN ((UINT64)PACKED_CHUNK_SIZE, mLogicalBytes - (UINT64)Index * PACKED_CHUNK_SIZE);
  if (EFI_ERROR (Status) || (DestinationBytes != Expected)) {
    return EFI_COMPROMISED_DATA;
  }
  if (ScratchBytes > mScratchBytes) {
    if (mScratch != NULL) {
      FreePool (mScratch);
    }
    mScratch = AllocatePool (ScratchBytes);
    mScratchBytes = mScratch == NULL ? 0 : ScratchBytes;
    if (mScratch == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }
  }
  Status = mDecompress->Decompress (mDecompress, mRamBase + Offset, Length,
                                  mChunkCache, DestinationBytes, mScratch, ScratchBytes);
  if (!EFI_ERROR (Status)) {
    mCachedChunk = Index;
  }
  return Status;
}

STATIC
EFI_STATUS
EFIAPI
RamBlockReset (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN BOOLEAN                ExtendedVerification
  )
{
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
RamBlockRead (
  IN  EFI_BLOCK_IO_PROTOCOL  *This,
  IN  UINT32                 MediaId,
  IN  EFI_LBA                Lba,
  IN  UINTN                  BufferSize,
  OUT VOID                   *Buffer
  )
{
  if (Buffer == NULL) {
    return EFI_INVALID_PARAMETER;
  }

  if (MediaId != mMedia.MediaId) {
    return EFI_MEDIA_CHANGED;
  }

  if ((BufferSize % RAM_BLOCK_SIZE) != 0) {
    return EFI_BAD_BUFFER_SIZE;
  }

  if ((Lba > mMedia.LastBlock) || ((BufferSize / RAM_BLOCK_SIZE) > (mMedia.LastBlock + 1 - Lba))) {
    return EFI_INVALID_PARAMETER;
  }

  if (mDecompress != NULL) {
    UINT64      Position = Lba * RAM_BLOCK_SIZE;
    UINTN       Copied = 0;
    EFI_STATUS  Status;
    while (Copied < BufferSize) {
      UINT32  Index = (UINT32)(Position / PACKED_CHUNK_SIZE);
      UINTN   Offset = (UINTN)(Position % PACKED_CHUNK_SIZE);
      UINTN   Bytes = MIN (BufferSize - Copied, PACKED_CHUNK_SIZE - Offset);
      Status = ReadPackedChunk (Index);
      if (EFI_ERROR (Status)) {
        return Status;
      }
      CopyMem ((UINT8 *)Buffer + Copied, mChunkCache + Offset, Bytes);
      Copied += Bytes;
      Position += Bytes;
    }
  } else {
    CopyMem (Buffer, mRamBase + Lba * RAM_BLOCK_SIZE, BufferSize);
  }
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
RamBlockWrite (
  IN EFI_BLOCK_IO_PROTOCOL  *This,
  IN UINT32                 MediaId,
  IN EFI_LBA                Lba,
  IN UINTN                  BufferSize,
  IN VOID                   *Buffer
  )
{
  return EFI_WRITE_PROTECTED;
}

STATIC
EFI_STATUS
EFIAPI
RamBlockFlush (
  IN EFI_BLOCK_IO_PROTOCOL  *This
  )
{
  return EFI_SUCCESS;
}

STATIC EFI_BLOCK_IO_PROTOCOL  mBlockIo = {
  EFI_BLOCK_IO_PROTOCOL_REVISION,
  &mMedia,
  RamBlockReset,
  RamBlockRead,
  RamBlockWrite,
  RamBlockFlush
};

STATIC CONST EFI_GUID mRamDiskDiagGuid = {
  0x9A812513, 0x4F50, 0x4433, { 0x52, 0x41, 0x4D, 0x44, 0x49, 0x53, 0x4B, 0x01 }
};

typedef struct {
  UINT32  Stage;   // 1=no-hob, 2=bad-dtb, 3=no-chosen, 4=no-initrd, 5=empty, 6=ok-offset0, 7=ok-scanned, 8=ok-raw
  UINT32  Status;
  UINT64  Dtb;
  UINT64  Start;
  UINT64  End;
  UINT64  Offset;
  UINT64  Logical;
} UNIXNU_RAMDISK_DIAG;

STATIC UNIXNU_RAMDISK_DIAG mDiag;

STATIC
BOOLEAN
IsFatBootSector (
  IN  CONST UINT8  *P,
  IN  UINT64       MaxBytes,
  OUT UINT64       *OutSize
  )
{
  UINT16  BytesPerSec;
  UINT32  TotSec;
  UINT64  VolBytes;

  if (MaxBytes < 512) {
    return FALSE;
  }
  if ((P[0] != 0xEB) && (P[0] != 0xE9)) {
    return FALSE;
  }
  if ((P[510] != 0x55) || (P[511] != 0xAA)) {
    return FALSE;
  }
  BytesPerSec = ReadUnaligned16 ((CONST UINT16 *)(P + 11));
  if (BytesPerSec != 512) {
    return FALSE;
  }
  if ((CompareMem (P + 82, "FAT32   ", 8) != 0) &&
      (CompareMem (P + 54, "FAT16   ", 8) != 0))
  {
    return FALSE;
  }
  TotSec = ReadUnaligned16 ((CONST UINT16 *)(P + 19));
  if (TotSec == 0) {
    TotSec = ReadUnaligned32 ((CONST UINT32 *)(P + 32));
  }
  VolBytes = (UINT64)TotSec * 512ULL;
  if ((VolBytes < 65536ULL) || (VolBytes > MaxBytes)) {
    return FALSE;
  }
  *OutSize = VolBytes;
  return TRUE;
}

STATIC CONST EFI_GUID mEmbedPayloadHobGuid = {
  0x9A812513, 0x4F50, 0x4433, { 0x45, 0x4D, 0x42, 0x45, 0x44, 0x50, 0x41, 0x59 }
};

typedef struct {
  UINT64 Base;
  UINT64 Size;
} EMBED_PAYLOAD_HOB;

STATIC
VOID
PublishMemoryRange (
  IN UINT64  Start,
  IN UINT64  End
  )
{
  EFI_STATUS  Status;
  UINT64      RawSize;
  UINT64      FatSize;
  UINT64      ScanOff;
  BOOLEAN     FoundScanned;
  EFI_HANDLE  Handle;

  mDiag.Start = Start;
  mDiag.End   = End;
  if (End <= Start) {
    mDiag.Stage = 5;
    DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: empty volume 0x%lx-0x%lx\n", Start, End));
    return;
  }

  RawSize = End - Start;
  FoundScanned = FALSE;
  FatSize = 0;

  if ((RawSize >= PACKED_HEADER_SIZE) && (CompareMem ((CONST VOID *)(UINTN)Start, "UNXNFAT1", 8) == 0)) {
    mDiag.Stage = 6;
  } else if (IsFatBootSector ((CONST UINT8 *)(UINTN)Start, RawSize, &FatSize)) {
    mDiag.Stage = 6;
    End = Start + FatSize;
  } else if (RawSize > 512) {
    CONST UINT8  *Base = (CONST UINT8 *)(UINTN)Start;
    UINT64       Limit = RawSize - 512;
    for (ScanOff = 4; ScanOff <= Limit; ScanOff += 4) {
      CONST UINT8  *P = Base + ScanOff;
      if (((P[0] == 0xEB) || (P[0] == 0xE9)) && (P[510] == 0x55) && (P[511] == 0xAA) &&
          IsFatBootSector (P, RawSize - ScanOff, &FatSize))
      {
        Start += ScanOff;
        End = Start + FatSize;
        mDiag.Offset = ScanOff;
        FoundScanned = TRUE;
        break;
      }
      if ((RawSize - ScanOff >= PACKED_HEADER_SIZE) && (P[0] == 'U') && (P[1] == 'N') &&
          (CompareMem (P, "UNXNFAT1", 8) == 0))
      {
        Start += ScanOff;
        mDiag.Offset = ScanOff;
        FoundScanned = TRUE;
        break;
      }
    }
    mDiag.Stage = FoundScanned ? 7 : 8;
  } else {
    mDiag.Stage = 8;
  }

  mRamBase = (UINT8 *)(UINTN)Start;
  mSourceBytes = (UINTN)(End - Start);
  mLogicalBytes = End - Start;
  if ((mSourceBytes >= PACKED_HEADER_SIZE) && (CompareMem (mRamBase, "UNXNFAT1", 8) == 0)) {
    UINT32 ChunkSize = ReadUnaligned32 ((CONST UINT32 *)(mRamBase + 16));
    mLogicalBytes = ReadUnaligned64 ((CONST UINT64 *)(mRamBase + 8));
    mChunkCount = ReadUnaligned32 ((CONST UINT32 *)(mRamBase + 20));
    if ((ChunkSize != PACKED_CHUNK_SIZE) || (mLogicalBytes == 0) ||
        (mLogicalBytes > 1024ULL * 1024 * 1024) || ((mLogicalBytes % RAM_BLOCK_SIZE) != 0) ||
        (mChunkCount != (mLogicalBytes + PACKED_CHUNK_SIZE - 1) / PACKED_CHUNK_SIZE) ||
        ((UINT64)PACKED_HEADER_SIZE + (UINT64)mChunkCount * 8 > mSourceBytes)) {
      mDiag.Stage = 9;
      DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: invalid packed geometry\n"));
      return;
    }
    Status = gBS->LocateProtocol (&gEfiDecompressProtocolGuid, NULL, (VOID **)&mDecompress);
    if (EFI_ERROR (Status)) {
      mDiag.Stage = 10;
      mDiag.Status = (UINT32)Status;
      DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: decompressor %r\n", Status));
      return;
    }
    mChunkCache = AllocatePool (PACKED_CHUNK_SIZE);
    if (mChunkCache == NULL) {
      mDiag.Stage = 11;
      return;
    }
    Status = ReadPackedChunk (0);
    if (EFI_ERROR (Status)) {
      mDiag.Stage = 12;
      mDiag.Status = (UINT32)Status;
      DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: first packed chunk %r\n", Status));
      return;
    }
    DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: packed %lu decoded %lu chunks %u\n",
            (UINT64)mSourceBytes, mLogicalBytes, mChunkCount));
  }

  if ((mLogicalBytes % RAM_BLOCK_SIZE) != 0) {
    UINT64  Rounded = (mLogicalBytes + RAM_BLOCK_SIZE - 1) / RAM_BLOCK_SIZE * RAM_BLOCK_SIZE;
    DEBUG ((DEBUG_WARN, "UNIXNURAMDISK: initrd 0x%lx-0x%lx rounded to 0x%lx bytes\n", Start, End, Rounded));
    mLogicalBytes = Rounded;
  }

  mDiag.Logical           = mLogicalBytes;
  mRamBase                = (UINT8 *)(UINTN)Start;
  mMedia.MediaId          = 1;
  mMedia.RemovableMedia   = FALSE;
  mMedia.MediaPresent     = TRUE;
  mMedia.LogicalPartition = FALSE;
  mMedia.ReadOnly         = TRUE;
  mMedia.WriteCaching     = FALSE;
  mMedia.BlockSize        = RAM_BLOCK_SIZE;
  mMedia.IoAlign          = 1;
  mMedia.LastBlock        = mLogicalBytes / RAM_BLOCK_SIZE - 1;

  Handle = NULL;
  Status = gBS->InstallMultipleProtocolInterfaces (
                  &Handle,
                  &gEfiDevicePathProtocolGuid,
                  &mDevicePath,
                  &gEfiBlockIoProtocolGuid,
                  &mBlockIo,
                  NULL
                  );
  mDiag.Status = (UINT32)Status;
  DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: block device 0x%lx (off 0x%lx) size 0x%lx %r\n",
          Start, mDiag.Offset, mLogicalBytes, Status));
}

STATIC
VOID
PublishInitrd (
  IN CONST VOID  *Fdt
  )
{
  INT32       Chosen;
  CONST VOID  *StartProp;
  CONST VOID  *EndProp;
  INT32       StartLength;
  INT32       EndLength;
  UINT64      Start;
  UINT64      End;

  Chosen = FdtPathOffset (Fdt, "/chosen");
  if (Chosen < 0) {
    mDiag.Stage = 3;
    DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: no /chosen\n"));
    return;
  }

  StartProp = FdtGetProp (Fdt, Chosen, "linux,initrd-start", &StartLength);
  EndProp   = FdtGetProp (Fdt, Chosen, "linux,initrd-end", &EndLength);
  if ((StartProp == NULL) || (EndProp == NULL) ||
      ((StartLength != 4) && (StartLength != 8)) || ((EndLength != 4) && (EndLength != 8)))
  {
    mDiag.Stage = 4;
    DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: no initrd in /chosen\n"));
    return;
  }

  Start = ReadCells (StartProp, StartLength / 4);
  End   = ReadCells (EndProp, EndLength / 4);
  PublishMemoryRange (Start, End);
}

EFI_STATUS
EFIAPI
UniXNURamDiskDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_HOB_GUID_TYPE  *Hob;
  EFI_HOB_GUID_TYPE  *EmbedHob;
  UINT64             Dtb;

  ZeroMem (&mDiag, sizeof (mDiag));
  gBS->InstallConfigurationTable ((EFI_GUID *)&mRamDiskDiagGuid, &mDiag);

  Hob = GetFirstGuidHob (&mEntryArgHobGuid);
  if ((Hob != NULL) && (GET_GUID_HOB_DATA_SIZE (Hob) >= sizeof (UINT64))) {
    mDiag.Dtb = ReadUnaligned64 ((CONST UINT64 *)GET_GUID_HOB_DATA (Hob));
  }

  // Prefer BootShim embedded payload (used on Android GKI v4 where ABL discards boot.img ramdisk).
  EmbedHob = GetFirstGuidHob (&mEmbedPayloadHobGuid);
  if ((EmbedHob != NULL) && (GET_GUID_HOB_DATA_SIZE (EmbedHob) >= sizeof (EMBED_PAYLOAD_HOB))) {
    EMBED_PAYLOAD_HOB  Embed;
    CopyMem (&Embed, GET_GUID_HOB_DATA (EmbedHob), sizeof (Embed));
    if ((Embed.Base != 0) && (Embed.Size >= 512)) {
      DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: using embedded kernel payload at 0x%lx size 0x%lx\n",
              Embed.Base, Embed.Size));
      PublishMemoryRange (Embed.Base, Embed.Base + Embed.Size);
      return EFI_SUCCESS;
    }
  }

  if (Hob == NULL) {
    mDiag.Stage = 1;
    DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: no entry argument HOB\n"));
    return EFI_SUCCESS;
  }

  if (GET_GUID_HOB_DATA_SIZE (Hob) < sizeof (UINT64)) {
    mDiag.Stage = 1;
    return EFI_COMPROMISED_DATA;
  }

  Dtb = mDiag.Dtb;
  if ((Dtb == 0) || ((Dtb & 3) != 0) || (FdtCheckHeader ((VOID *)(UINTN)Dtb) != 0)) {
    mDiag.Stage = 2;
    DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: x0 0x%lx is not a device tree\n", Dtb));
    return EFI_SUCCESS;
  }

  DEBUG ((DEBUG_ERROR, "UNIXNURAMDISK: device tree at 0x%lx, %u bytes\n", Dtb, (UINT32)FdtTotalSize ((VOID *)(UINTN)Dtb)));

  PublishInitrd ((VOID *)(UINTN)Dtb);
  return EFI_SUCCESS;
}
