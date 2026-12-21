#include "Elf.h"
#include "Graphics.h"
#include "MemoryMap.h"
#include "Paging.h"
#include "boot_info.hpp"
#include "frame_buffer_config.hpp"

#include <Guid/Acpi.h>
#include <Guid/FileInfo.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/DevicePath.h>
#include <Protocol/LoadedImage.h>
#include <Protocol/SimpleFileSystem.h>
#include <Uefi.h>

void Halt(void) {
  while (1)
    __asm__("hlt");
}

EFI_STATUS OpenRootDir(EFI_HANDLE image_handle, EFI_FILE_PROTOCOL **root) {
  EFI_STATUS status;
  EFI_LOADED_IMAGE_PROTOCOL *loaded_image;
  EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs;

  status = gBS->OpenProtocol(image_handle, &gEfiLoadedImageProtocolGuid,
                             (VOID **)&loaded_image, image_handle, NULL,
                             EFI_OPEN_PROTOCOL_BY_HANDLE_PROTOCOL);
  if (EFI_ERROR(status)) {
    return status;
  }

  status = gBS->OpenProtocol(
      loaded_image->DeviceHandle, &gEfiSimpleFileSystemProtocolGuid,
      (VOID **)&fs, image_handle, NULL, EFI_OPEN_PROTOCOL_BY_HANDLE_PROTOCOL);
  if (EFI_ERROR(status)) {
    return status;
  }

  return fs->OpenVolume(fs, root);
}

EFI_STATUS FindBootPartitionGuid(EFI_HANDLE image_handle, UINT8 guid[16]) {
  EFI_LOADED_IMAGE_PROTOCOL *loaded_image;
  EFI_STATUS status = gBS->OpenProtocol(
      image_handle, &gEfiLoadedImageProtocolGuid, (VOID **)&loaded_image,
      image_handle, NULL, EFI_OPEN_PROTOCOL_BY_HANDLE_PROTOCOL);
  if (EFI_ERROR(status)) {
    return status;
  }
  EFI_DEVICE_PATH_PROTOCOL *path;
  status = gBS->OpenProtocol(
      loaded_image->DeviceHandle, &gEfiDevicePathProtocolGuid, (VOID **)&path,
      image_handle, NULL, EFI_OPEN_PROTOCOL_BY_HANDLE_PROTOCOL);
  if (EFI_ERROR(status)) {
    return status;
  }
  for (; path->Type != END_DEVICE_PATH_TYPE;
       path = (EFI_DEVICE_PATH_PROTOCOL *)((UINT8 *)path +
                                           (path->Length[0] |
                                            path->Length[1] << 8))) {
    HARDDRIVE_DEVICE_PATH *hd = (HARDDRIVE_DEVICE_PATH *)path;
    if (path->Type == MEDIA_DEVICE_PATH && path->SubType == MEDIA_HARDDRIVE_DP &&
        hd->SignatureType == SIGNATURE_TYPE_GUID) {
      CopyMem(guid, hd->Signature, 16);
      return EFI_SUCCESS;
    }
  }
  return EFI_NOT_FOUND;
}

EFI_STATUS OpenFile(EFI_FILE_PROTOCOL *root, CHAR16 *path,
                    EFI_FILE_PROTOCOL **file, UINTN *size) {
  EFI_STATUS status =
      root->Open(root, file, path, EFI_FILE_MODE_READ, 0);
  if (EFI_ERROR(status)) {
    return status;
  }
  UINTN info_size = sizeof(EFI_FILE_INFO) + sizeof(CHAR16) * 32;
  UINT8 info_buffer[info_size];
  status = (*file)->GetInfo(*file, &gEfiFileInfoGuid, &info_size, info_buffer);
  if (EFI_ERROR(status)) {
    return status;
  }
  *size = ((EFI_FILE_INFO *)info_buffer)->FileSize;
  return EFI_SUCCESS;
}

UINT64 FindAcpiRsdp(EFI_SYSTEM_TABLE *system_table) {
  for (UINTN i = 0; i < system_table->NumberOfTableEntries; ++i) {
    EFI_CONFIGURATION_TABLE *entry = &system_table->ConfigurationTable[i];
    if (CompareGuid(&entry->VendorGuid, &gEfiAcpi20TableGuid)) {
      return (UINT64)entry->VendorTable;
    }
  }
  return 0;
}

static const UINTN kStackPages = 8;
static const UINTN kMemmapPages = 4;

EFI_STATUS EFIAPI UefiMain(EFI_HANDLE image_handle,
                           EFI_SYSTEM_TABLE *system_table) {
  EFI_STATUS status;

  Print(L"Hello, KEMOS World!\n");

  CHAR8 memmap_buf[4096 * 4];
  struct MemoryMap memmap = {sizeof(memmap_buf), memmap_buf, 0, 0, 0, 0};
  status = GetMemoryMap(&memmap);
  if (EFI_ERROR(status)) {
    Print(L"failed to get memory map: %r\n", status);
    Halt();
  }

  UINT64 acpi_rsdp = FindAcpiRsdp(system_table);
  if (acpi_rsdp == 0) {
    Print(L"ACPI 2.0 RSDP not found\n");
    Halt();
  }

  EFI_FILE_PROTOCOL *root_dir;
  status = OpenRootDir(image_handle, &root_dir);
  if (EFI_ERROR(status)) {
    Print(L"failed to open root directory: %r\n", status);
    Halt();
  }

  EFI_FILE_PROTOCOL *live_file;
  UINT64 live = !EFI_ERROR(root_dir->Open(root_dir, &live_file,
                                          L"\\kemos-live",
                                          EFI_FILE_MODE_READ, 0));
  if (live) {
    live_file->Close(live_file);
  }

  UINT8 boot_partition_guid[16] = {0};
  status = FindBootPartitionGuid(image_handle, boot_partition_guid);
  if (EFI_ERROR(status)) {
    Print(L"boot partition GUID unavailable: %r\n", status);
  }

  EFI_GRAPHICS_OUTPUT_PROTOCOL *gop;
  status = OpenGOP(image_handle, &gop);
  if (EFI_ERROR(status)) {
    Print(L"failed to open GOP: %r\n", status);
    Halt();
  }

  Print(L"Resolution: %ux%u, Pixel Format: %s, %u pixels/line\n",
        gop->Mode->Info->HorizontalResolution,
        gop->Mode->Info->VerticalResolution,
        GetPixelFormatUnicode(gop->Mode->Info->PixelFormat),
        gop->Mode->Info->PixelsPerScanLine);
  Print(L"Frame Buffer: 0x%0lx - 0x%0lx, Size: %lu bytes\n",
        gop->Mode->FrameBufferBase,
        gop->Mode->FrameBufferBase + gop->Mode->FrameBufferSize,
        gop->Mode->FrameBufferSize);

  EFI_FILE_PROTOCOL *kernel_file;
  UINTN kernel_file_size;
  status = OpenFile(root_dir, L"\\kernel.elf", &kernel_file, &kernel_file_size);
  if (EFI_ERROR(status)) {
    Print(L"failed to read file '\\kernel.elf': %r\n", status);
    Halt();
  }

  VOID *kernel_buffer;
  status = gBS->AllocatePool(EfiLoaderData, kernel_file_size, &kernel_buffer);
  if (EFI_ERROR(status)) {
    Print(L"failed to allocate pool: %r\n", status);
    Halt();
  }

  status = kernel_file->Read(kernel_file, &kernel_file_size, kernel_buffer);
  if (EFI_ERROR(status)) {
    Print(L"error: %r", status);
    Halt();
  }

  Elf64_Ehdr *kernel_ehdr = (Elf64_Ehdr *)kernel_buffer;
  if (kernel_ehdr->e_ident[0] != ELFMAG0 || kernel_ehdr->e_ident[1] != 'E' ||
      kernel_ehdr->e_ident[2] != 'L' || kernel_ehdr->e_ident[3] != 'F') {
    Print(L"Invalid ELF magic: %02x %02x %02x %02x\n", kernel_ehdr->e_ident[0],
          kernel_ehdr->e_ident[1], kernel_ehdr->e_ident[2],
          kernel_ehdr->e_ident[3]);
    Halt();
  }
  if (kernel_ehdr->e_type != ET_EXEC && kernel_ehdr->e_type != ET_DYN) {
    Print(L"not an executable ELF file (e_type=%u)\n", kernel_ehdr->e_type);
    Halt();
  }

  UINT64 kernel_first_addr, kernel_last_addr;
  CalcLoadAdrrRange(kernel_ehdr, &kernel_first_addr, &kernel_last_addr);
  UINTN num_pages = (kernel_last_addr - kernel_first_addr + 0xfff) / 0x1000;
  status = gBS->AllocatePages(AllocateAddress, EfiLoaderData, num_pages,
                              &kernel_first_addr);
  if (EFI_ERROR(status)) {
    Print(L"failed to allocate pages: %r", status);
    Halt();
  }

  CopyLoadSegments(kernel_ehdr);
  Print(L"Kernel: 0x%0lx (%lu bytes)\n", kernel_first_addr, kernel_file_size);

  UINT64 entry_addr = kernel_ehdr->e_entry;
  Print(L"ELF Entry Point: 0x%0lx\n", entry_addr);

  EFI_FILE_PROTOCOL *loader_file;
  UINTN loader_file_size;
  status = OpenFile(root_dir, L"\\EFI\\BOOT\\BOOTX64.EFI", &loader_file,
                    &loader_file_size);
  if (EFI_ERROR(status)) {
    Print(L"failed to read file '\\EFI\\BOOT\\BOOTX64.EFI': %r\n", status);
    Halt();
  }

  EFI_FILE_PROTOCOL *sdk_file;
  UINTN sdk_file_size;
  status = OpenFile(root_dir, L"\\sdk.tar", &sdk_file, &sdk_file_size);
  if (EFI_ERROR(status)) {
    Print(L"failed to read file '\\sdk.tar': %r\n", status);
    Halt();
  }

  UINTN table_pages = CountPageTablePages(CalcRamEnd(&memmap));
  UINTN kernel_file_pages = (kernel_file_size + PAGE_SIZE - 1) / PAGE_SIZE;
  UINTN loader_file_pages = (loader_file_size + PAGE_SIZE - 1) / PAGE_SIZE;
  UINTN sdk_file_pages = (sdk_file_size + PAGE_SIZE - 1) / PAGE_SIZE;
  UINTN block_pages = kStackPages + kMemmapPages + 1 + table_pages +
                      kernel_file_pages + loader_file_pages + sdk_file_pages;
  EFI_PHYSICAL_ADDRESS block;
  status = gBS->AllocatePages(AllocateAnyPages, EfiLoaderData, block_pages,
                              &block);
  if (EFI_ERROR(status)) {
    Print(L"failed to allocate boot memory: %r\n", status);
    Halt();
  }
  UINT64 stack_top = block + kStackPages * PAGE_SIZE;
  UINT64 memmap_base = stack_top;
  UINT64 info_base = memmap_base + kMemmapPages * PAGE_SIZE;
  UINT64 table_base = info_base + PAGE_SIZE;
  UINT64 kernel_file_base = table_base + table_pages * PAGE_SIZE;
  UINT64 loader_file_base = kernel_file_base + kernel_file_pages * PAGE_SIZE;
  UINT64 sdk_file_base = loader_file_base + loader_file_pages * PAGE_SIZE;

  CopyMem((VOID *)kernel_file_base, kernel_buffer, kernel_file_size);
  status = gBS->FreePool(kernel_buffer);
  if (EFI_ERROR(status)) {
    Print(L"failed to free pool: %r\n", status);
    Halt();
  }
  status = kernel_file->Close(kernel_file);
  if (EFI_ERROR(status)) {
    Print(L"failed to close kernel file: %r\n", status);
    Halt();
  }
  status = loader_file->Read(loader_file, &loader_file_size,
                             (VOID *)loader_file_base);
  if (EFI_ERROR(status)) {
    Print(L"failed to read loader file: %r\n", status);
    Halt();
  }
  status = loader_file->Close(loader_file);
  if (EFI_ERROR(status)) {
    Print(L"failed to close loader file: %r\n", status);
    Halt();
  }

  status = sdk_file->Read(sdk_file, &sdk_file_size, (VOID *)sdk_file_base);
  if (EFI_ERROR(status)) {
    Print(L"failed to read sdk file: %r\n", status);
    Halt();
  }
  status = sdk_file->Close(sdk_file);
  if (EFI_ERROR(status)) {
    Print(L"failed to close sdk file: %r\n", status);
    Halt();
  }

  struct PageTableBuilder tables;
  InitPageTableBuilder(&tables, (VOID *)table_base, table_pages);
  BOOLEAN mapped = MapRamRanges(&tables, &memmap, 0) &&
                   MapRamRanges(&tables, &memmap, KEMOS_HHDM_BASE);
  for (UINT64 phys = kernel_first_addr & ~(HUGE_PAGE_SIZE - 1);
       mapped && phys < kernel_last_addr; phys += HUGE_PAGE_SIZE) {
    mapped = MapHuge(&tables, KEMOS_KERNEL_BASE + phys, phys);
  }
  if (!mapped) {
    Print(L"failed to build page tables\n");
    Halt();
  }

  struct FrameBufferConfig config = {(UINT8 *)gop->Mode->FrameBufferBase,
                                     gop->Mode->Info->PixelsPerScanLine,
                                     gop->Mode->Info->HorizontalResolution,
                                     gop->Mode->Info->VerticalResolution, 0};
  switch (gop->Mode->Info->PixelFormat) {
  case PixelRedGreenBlueReserved8BitPerColor:
    config.pixel_format = kPixelRGBResv8BitPerColor;
    break;
  case PixelBlueGreenRedReserved8BitPerColor:
    config.pixel_format = kPixelBGRResv8BitPerColor;
    break;
  default:
    Print(L"Unimplemented pixel format: %d\n", gop->Mode->Info->PixelFormat);
    Halt();
  }

  struct MemoryMap final_map = {kMemmapPages * PAGE_SIZE, (VOID *)memmap_base,
                                0, 0, 0, 0};
  status = GetMemoryMap(&final_map);
  if (EFI_ERROR(status)) {
    Print(L"failed to get memory map: %r\n", status);
    Halt();
  }
  status = gBS->ExitBootServices(image_handle, final_map.map_key);
  if (EFI_ERROR(status)) {
    status = GetMemoryMap(&final_map);
    if (EFI_ERROR(status)) {
      Print(L"failed to get memory map: %r\n", status);
      Halt();
    }
    status = gBS->ExitBootServices(image_handle, final_map.map_key);
    if (EFI_ERROR(status)) {
      Print(L"Could not exit boot service: %r\n", status);
      Halt();
    }
  }

  final_map.buffer = (VOID *)(memmap_base + KEMOS_HHDM_BASE);
  struct BootInfo *boot_info = (struct BootInfo *)info_base;
  *boot_info = (struct BootInfo){config,
                                 final_map,
                                 kernel_first_addr,
                                 kernel_last_addr,
                                 acpi_rsdp,
                                 block,
                                 block + block_pages * PAGE_SIZE,
                                 {kernel_file_base, kernel_file_size},
                                 {loader_file_base, loader_file_size},
                                 {sdk_file_base, sdk_file_size},
                                 live};
  CopyMem(boot_info->boot_partition_guid, boot_partition_guid, 16);

  __asm__ volatile("cli\n"
                   "mov %[cr3], %%cr3\n"
                   "mov %[stack], %%rsp\n"
                   "xor %%ebp, %%ebp\n"
                   "call *%[entry]\n"
                   :
                   : [cr3] "r"((UINT64)tables.pml4),
                     [stack] "r"(stack_top + KEMOS_HHDM_BASE),
                     [entry] "r"(entry_addr),
                     "D"(info_base + KEMOS_HHDM_BASE)
                   : "memory");
  Halt();
  return EFI_SUCCESS;
}
