/** @file
  UniXNULogDumpDxe - mirror the Mu AdvancedLogger in-memory log into a
  non-volatile EFI variable on a periodic timer so the boot log survives
  into Android (uefivarstore partition) when bring-up has no serial console.

  Copyright (c) 2027, UniXNU-myron contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Protocol/AdvancedLogger.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/DebugLib.h>
#include <Library/AdvancedLoggerAccessLib.h>

#define LOG_VAR_NAME     L"UniXNULog"
#define LOG_VAR_ATTRIBS  (EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS)
#define LOG_KEEP_BYTES   (96 * 1024)
#define LOG_WORK_BYTES   (1024 * 1024)
#define LOG_TICK_MS      2000

STATIC EFI_EVENT  mTickEvent;
STATIC CHAR8      *mScratch;
STATIC CHAR8      *mLast;
STATIC UINTN      mLastLen;

STATIC
BOOLEAN
SnapshotAndStore (
  VOID
  )
{
  ADVANCED_LOGGER_ACCESS_MESSAGE_BLOCK_ENTRY   Block;
  UINTN                                      Total;
  UINTN                                      Skip;
  CHAR8                                      *Tail;
  UINTN                                      TailLen;

  ZeroMem (mScratch, LOG_WORK_BYTES);
  Total = 0;
  ZeroMem (&Block, sizeof (Block));
  while (AdvancedLoggerAccessLibGetNextMessageBlock (&Block) != EFI_END_OF_FILE) {
    if ((Block.MessageLen > 0) && (Total + Block.MessageLen < LOG_WORK_BYTES)) {
      CopyMem (mScratch + Total, Block.Message, Block.MessageLen);
      Total += Block.MessageLen;
    }
  }

  if (Total == 0) {
    return FALSE;
  }

  //
  // Keep the most recent LOG_KEEP_BYTES, starting on a line boundary.
  //
  Skip    = (Total > LOG_KEEP_BYTES) ? (Total - LOG_KEEP_BYTES) : 0;
  Tail    = mScratch + Skip;
  TailLen = Total - Skip;
  while ((TailLen > 0) && (*Tail != '\n')) {
    Tail++;
    TailLen--;
  }
  if ((TailLen == 0) && (Skip > 0)) {
    // no newline found in the kept window; fall back to the untrimmed head
    Tail    = mScratch;
    TailLen = (Total < LOG_KEEP_BYTES) ? Total : LOG_KEEP_BYTES;
  }

  if ((TailLen == mLastLen) && (CompareMem (Tail, mLast, TailLen) == 0)) {
    return FALSE;
  }

  CopyMem (mLast, Tail, TailLen);
  mLastLen = TailLen;
  return TRUE;
}

STATIC
VOID
EFIAPI
OnTick (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  EFI_STATUS  Status;

  if (!SnapshotAndStore ()) {
    return;
  }

  Status = gRT->SetVariable (
                  LOG_VAR_NAME,
                  &gEfiGlobalVariableGuid,
                  LOG_VAR_ATTRIBS,
                  mLastLen,
                  mLast
                  );
  if (EFI_ERROR (Status)) {
    DEBUG ((DEBUG_ERROR, "UniXNULogDump: SetVariable %r\n", Status));
    mLastLen = 0;  // retry next tick
  }
}

EFI_STATUS
EFIAPI
UniXNULogDumpDxeEntry (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  mScratch = AllocateZeroPool (LOG_WORK_BYTES);
  mLast    = AllocatePool (LOG_KEEP_BYTES);
  if ((mScratch == NULL) || (mLast == NULL)) {
    return EFI_OUT_OF_RESOURCES;
  }

  Status = gBS->CreateEvent (
                  EVT_NOTIFY_SIGNAL,
                  TPL_CALLBACK,
                  OnTick,
                  NULL,
                  &mTickEvent
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  return gBS->SetTimer (
                mTickEvent,
                TimerPeriodic,
                (UINT64)LOG_TICK_MS * 10000
                );
}
