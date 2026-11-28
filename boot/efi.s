;
; efi.s - UEFI boot loader for the 0.01 kernel.
;
; This is the UEFI counterpart of boot/boot.s. Instead of a 512-byte
; real-mode boot sector that the BIOS loads at 0x7c00, the UEFI firmware
; loads this PE/COFF image and calls efi_main() - in 32-bit protected
; mode for IA32 firmware, or in 64-bit long mode for X64 firmware. The
; loader stages the system and the root filesystem exactly where the
; kernel expects them, then jumps to startup_32 (boot/head.s) at 0x0.
;
; It is built twice (see the Makefile):
;   nasm -f elf32          -> PE32  image -> BOOTIA32.EFI (32-bit UEFI)
;   nasm -f elf64 -DEFI64  -> PE32+ image -> BOOTX64.EFI (64-bit UEFI)
;
; Steps, in order:
;   1. print "Loading system ..." on the UEFI console (ConOut)
;   2. locate the Graphics Output Protocol (GOP) and, if present, record
;      the framebuffer geometry at EFI_FB_INFO_ADDR (0x90200) for head.s
;      and kernel/console.c
;   3. copy the embedded system image to 0x0
;   4. copy the embedded root filesystem image to FD_FS_RAM_ADDR (0x60000)
;   5. store the cursor position at 0x901FE (con_init reads it there)
;   6. clear the 80x25 text screen
;   7. switch the display to 80x25 VGA text mode - but only when step 2
;      found no GOP framebuffer; when the kernel will render into the
;      linear framebuffer the VGA must stay in graphics mode
;   8. reprogram the 8259 PIC (vectors 0x20/0x28, all masked)
;   9. (64-bit only) load a 32-bit GDT and exit long mode
;   10. far jump to 0x08:0x0 -> startup_32
;
; The system image (build/tools/system) and the fs image (build/fs.img)
; are embedded with incbin, so the .efi is a single self-contained boot
; artifact - the UEFI analogue of build/floppy.img.
;
; NOTE: when the GOP framebuffer is available the kernel console
; (kernel/console.c) renders into the linear framebuffer with an embedded
; 8x16 font, so console output is visible on whatever GPU OVMF's GOP is
; attached to. When there is no GOP - or the framebuffer is above 4GB,
; which a 32-bit kernel cannot map - the loader falls back to 80x25 text
; mode and the console writes 0xb8000, which is only visible on the
; onboard VGA.

%ifdef EFI64
bits 64
%else
bits 32
%endif

; --- staging addresses (must match include/linux/config.h) --------------
%define SYS_ADDR   0x0        ; the system image (head.s expects 0x0)
%define FS_ADDR    0x60000    ; FD_FS_RAM_ADDR
%define CURSOR_POS 0x901FE    ; con_init reads gotoxy([0x901FE],[0x901FF])

; --- UEFI structures ----------------------------------------------------
; Member offsets of EFI_SYSTEM_TABLE and EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL.
; They differ between the 32-bit (4-byte pointers) and 64-bit (8-byte
; pointers) ABIs, so they are defined per ABI.
;
; EFI_SYSTEM_TABLE (Hdr is a 24-byte EFI_TABLE_HEADER at 0x00):
;   32-bit: FirmwareVendor 0x18, FirmwareRevision 0x1C, ConsoleInHandle
;           0x20, ConIn 0x24, ConsoleOutHandle 0x28, ConOut 0x2C
;   64-bit: FirmwareVendor 0x18, FirmwareRevision 0x20, [4-byte pad 0x24],
;           ConsoleInHandle 0x28, ConIn 0x30, ConsoleOutHandle 0x38,
;           ConOut 0x40
; EFI_SIMPLE_TEXT_OUTPUT_PROTOCOL (OutputString is the 2nd member):
;   32-bit: Reset 0x00, OutputString 0x04
;   64-bit: Reset 0x00, OutputString 0x08
%ifdef EFI64
%define ST_ConOut  0x40
%define TXT_OutputString 0x08
%else
%define ST_ConOut  0x2C
%define TXT_OutputString 0x04
%endif

; --- GOP framebuffer handoff (see include/linux/efifb.h) ----------------
; The loader records the GOP framebuffer geometry at EFI_FB_INFO_ADDR; the
; kernel's head.s maps it and kernel/console.c renders the console into it.
; The BIOS path never writes this, so the magic stays 0 and the console
; uses the 0xb8000 text buffer instead.
%define EFI_FB_MAGIC  0x474F5031
%define EFI_FB_INFO   0x90200

; EFI_SYSTEM_TABLE.BootServices and EFI_BOOT_SERVICES.LocateProtocol, plus
; the GOP protocol member offsets. Per ABI (4-byte vs 8-byte pointers).
;
; EFI_SYSTEM_TABLE.BootServices: 32-bit 0x3C; 64-bit 0x60 (the 64-bit table
; has a 4-byte pad after FirmwareRevision, shifting every later field).
;
; EFI_BOOT_SERVICES.LocateProtocol is the 38th function pointer after the
; 24-byte header: 32-bit 24+37*4 = 0xAC, 64-bit 24+37*8 = 0x140.
;
; EFI_GRAPHICS_OUTPUT_PROTOCOL: QueryMode, SetMode, Blt, Mode (Mode is the
; 4th member): 32-bit 0x0C, 64-bit 0x18.
; EFI_GRAPHICS_OUTPUT_PROTOCOL_MODE: MaxMode, Mode, Info, SizeOfInfo,
; FrameBufferBase, FrameBufferSize -> FbBase/FbSize: 32-bit 0x10/0x14,
; 64-bit 0x18/0x20.
%ifdef EFI64
%define ST_BootServices   0x60
%define BS_LocateProtocol 0x140
%define GOP_Mode          0x18
%define GOP_FbBase        0x18
%define GOP_FbSize        0x20
%else
%define ST_BootServices   0x3C
%define BS_LocateProtocol 0xAC
%define GOP_Mode          0x0C
%define GOP_FbBase        0x10
%define GOP_FbSize        0x14
%endif

; --- VGA index ports (data port is index+1) -----------------------------
%define VGA_SEQ_IDX  0x3c4
%define VGA_ATT_IDX  0x3c0
%define VGA_GR_IDX   0x3ce
%define VGA_CRT_IDX  0x3d4

; write one VGA (index,data) register pair. %1=index port %2=index %3=data
; (the nops after each out let the VGA latch the write, as with the
; outb_p() calls in the kernel's own console code)
%macro vga_w 3
	mov al, %2
	out %1, al
	nop
	mov al, %3
	out %1 + 1, al
	nop
%endmacro

section .text
align 16

global efi_main
efi_main:
%ifdef EFI64
	; 64-bit UEFI calling convention (Microsoft x64): ImageHandle in rcx,
	; SystemTable in rdx
	mov [st], rdx
%else
	; 32-bit UEFI calling convention is the C (cdecl) convention: the
	; arguments are on the stack. After `call efi_main`:
	;   [esp+0] = return address, [esp+4] = ImageHandle,
	;   [esp+8] = SystemTable
	mov eax, [esp + 8]
	mov [st], eax
%endif

	; --- 1. print "Loading system ..." via ConOut ----------------------
	; OutputString(ConOut, msg); the string is UTF-16 (Char16)
%ifdef EFI64
	; 64-bit (Microsoft x64): ConOut -> rcx, String -> rdx
	mov rax, [st]
	mov rcx, [rax + ST_ConOut]
	lea rdx, [rel msg16]
	mov rax, [rcx + TXT_OutputString]
	call rax
%else
	; 32-bit (cdecl): push the arguments right-to-left; the caller cleans
	; the stack. OutputString(ConOut, String)
	mov eax, [st]
	mov edx, [eax + ST_ConOut]
	lea esi, [msg16]
	mov eax, [edx + TXT_OutputString]
	push esi
	push edx
	call eax
	add esp, 8
%endif

	; --- 2. GOP framebuffer info (recorded for the kernel) -----------
	; LocateProtocol(&gop_guid, NULL, &gop); on success (eax==0) record
	; the framebuffer geometry at EFI_FB_INFO_ADDR for head.s/console.c.
	; If the GOP is unavailable the magic is left 0 and the kernel falls
	; back to the 0xb8000 text buffer.
%ifdef EFI64
	; LocateProtocol(Protocol, Registry, Interface) -> rcx, rdx, r8
	mov rax, [st]
	mov rax, [rax + ST_BootServices]
	lea rcx, [rel gop_guid]	; Protocol = &gop_guid
	xor edx, edx		; Registry = NULL
	lea r8, [rel gop]		; Interface = &gop
	mov rax, [rax + BS_LocateProtocol]
	call rax
	test eax, eax
	jne no_fb
	lea rdx, [rel gop]
	mov rax, [rdx]		; rax = gop
	mov rsi, [rax + GOP_Mode]
	mov rbx, [rsi + 8]	; Info (3rd member: MaxMode, Mode, Info)
	mov eax, [rbx + 4]
	mov [EFI_FB_INFO + 12], eax	; width
	mov eax, [rbx + 8]
	mov [EFI_FB_INFO + 16], eax	; height
	mov eax, [rbx + 12]
	mov [EFI_FB_INFO + 20], eax	; pixel_format
	mov rax, [rsi + GOP_FbBase]	; rax = 64-bit FrameBufferBase
	mov [EFI_FB_INFO + 4], eax	; base (low 32 bits)
	mov rdx, rax
	shr rdx, 32
	mov [EFI_FB_INFO + 24], edx	; base_hi (high 32 bits)
	mov eax, [rsi + GOP_FbSize]
	mov [EFI_FB_INFO + 8], eax	; size
	mov dword [EFI_FB_INFO], EFI_FB_MAGIC
%else
	mov eax, [st]
	mov eax, [eax + ST_BootServices]
	mov ebx, eax			; ebx = BootServices
	lea ecx, [gop_guid]
	lea edx, [gop]
	mov eax, [ebx + BS_LocateProtocol]
	push edx
	push 0
	push ecx
	call eax
	add esp, 12
	test eax, eax
	jne no_fb
	mov eax, [gop]		; eax = gop
	mov esi, [eax + GOP_Mode]
	mov ebx, [esi + 8]	; Info (3rd member: MaxMode, Mode, Info)
	mov eax, [ebx + 4]
	mov [EFI_FB_INFO + 12], eax	; width
	mov eax, [ebx + 8]
	mov [EFI_FB_INFO + 16], eax	; height
	mov eax, [ebx + 12]
	mov [EFI_FB_INFO + 20], eax	; pixel_format
	mov eax, [esi + GOP_FbBase]
	mov [EFI_FB_INFO + 4], eax	; base
	mov dword [EFI_FB_INFO + 24], 0	; base_hi = 0 (32-bit system)
	mov eax, [esi + GOP_FbSize]
	mov [EFI_FB_INFO + 8], eax	; size
	mov dword [EFI_FB_INFO], EFI_FB_MAGIC
%endif
no_fb:

	; UEFI does not guarantee the direction flag is clear, and the
	; rep-movs/stos below depend on it - clear it explicitly.
	cld

	; --- 3. copy the system image to 0x0 --------------------------------
	; --- 4. copy the fs image to FD_FS_RAM_ADDR -------------------------
%ifdef EFI64
	lea rsi, [rel sys_start]
	xor rdi, rdi
	mov rcx, sys_end - sys_start
	rep movsb
	lea rsi, [rel fs_start]
	mov rdi, FS_ADDR
	mov rcx, fs_end - fs_start
	rep movsb
%else
	lea esi, [sys_start]
	xor edi, edi
	mov ecx, sys_end - sys_start
	rep movsb
	lea esi, [fs_start]
	mov edi, FS_ADDR
	mov ecx, fs_end - fs_start
	rep movsb
%endif

	; --- 5. cursor position for con_init --------------------------------
	mov byte [CURSOR_POS], 0
	mov byte [CURSOR_POS + 1], 0

	; --- 6. clear the text screen (80x25 = 2000 cells = 1000 dwords) ----
%ifdef EFI64
	mov rdi, 0xb8000
	mov eax, 0x07200720
	mov ecx, 1000
	rep stosd
%else
	mov edi, 0xb8000
	mov eax, 0x07200720
	mov ecx, 1000
	rep stosd
%endif

	; --- 7. switch the display to 80x25 text mode -----------------------
	; Only when there is no GOP framebuffer. If the UEFI loader found a GOP
	; linear framebuffer, the kernel renders into it, so the VGA must stay in
	; graphics (linear framebuffer) mode. Calling text_mode disables the
	; linear framebuffer (misc-output reg 0x06) and leaves the device in a
	; state where it stops capturing writes to the framebuffer BAR.
	mov eax, [EFI_FB_INFO]
	cmp eax, EFI_FB_MAGIC
	je skip_text_mode
	call text_mode
skip_text_mode:

	; --- 8. reprogram the 8259 PIC (as boot/boot.s does) ----------------
	call pic_init

%ifdef EFI64
	; --- 9. exit long mode ----------------------------------------------
	cli
	lea rax, [rel gdt48]
	lgdt [rax]
	; CR0.PG = 0 FIRST. In 64-bit mode with paging on, PAE is implicitly
	; required, so paging must be disabled before PAE can be cleared
	; (SDM exit-long-mode order: PG off, PAE off, LME off, far jump).
	; 0x7fffffff keeps bits 0-30, clears PG=bit 31; the reserved CR0 bits
	; 32-63 read as 0 so clearing them is a no-op.
	mov rax, cr0
	and rax, 0x7fffffff
	mov cr0, rax
	; CR4.PAE = 0
	mov rax, cr4
	and rax, ~0x20
	mov cr4, rax
	; EFER.LME = 0
	mov ecx, 0xC0000080
	rdmsr
	and eax, ~0x100
	wrmsr
	; far jump to 32-bit code at 0x0 (startup_32): EA off32 seg16.
	; nasm 3.x cannot encode "jmp seg:off" in 64-bit mode, so emit the
	; bytes directly (as boot/boot.s does in real mode).
	db 0xEA
	dd 0x0
	dw 0x08
%else
	; 32-bit UEFI is already in 32-bit protected mode. Load our own GDT
	; (the kernel's startup_32 expects CS=0x08/DS=0x10 8Mb flat segments)
	; and clear PAE + PG: the kernel builds 2-level page tables and sets
	; CR3=0/PG itself, so it must not inherit OVMF's PAE/4-level state.
	cli
	lgdt [gdt48]
	; CR4.PAE = 0
	mov eax, cr4
	and eax, ~0x20
	mov cr4, eax
	; CR0.PG = 0
	mov eax, cr0
	and eax, 0x7fffffff
	mov cr0, eax
	; far jump to 32-bit code at 0x0 (startup_32); reloads CS, flushes
	; the prefetch queue
	jmp 0x08:0x0
%endif

; ------------------------------------------------------------------------
; text_mode: switch the VGA to 80x25 text mode. Called only when step 2
; found no GOP framebuffer: in that case the kernel console writes
; character+attribute cells directly to 0xb8000, so the display must be in
; text mode, not linear framebuffer mode. This is the standard 80x25
; text-mode register set (sequence, attribute, CRT).
; ------------------------------------------------------------------------
text_mode:
	; graphics sequence controller: enable all four memory planes for
	; read/write (the kernel writes char+attr cells)
	vga_w VGA_SEQ_IDX, 0x03, 0x03	; enable planes 1-2
	vga_w VGA_SEQ_IDX, 0x06, 0x03	; odd/even enable for planes 1-2
	vga_w VGA_SEQ_IDX, 0x01, 0x01	; read/write mode 0
	vga_w VGA_SEQ_IDX, 0x02, 0xC0	; reset color compare
	vga_w VGA_SEQ_IDX, 0x05, 0x0F	; enable all planes
	; attribute controller: read 0x3c1 to reset the write flip-flop, then
	; index 0 with value 0x0F enables all attribute planes for writes
	in al, 0x3c1
	vga_w VGA_ATT_IDX, 0x00, 0x0F
	; graphics controller: select text mode (not VBE linear framebuffer),
	; read from plane 0, write to all planes. Without this the VGA stays in
	; the OVMF GOP/linear mode and the 0xb8000 text buffer is not displayed.
	vga_w VGA_GR_IDX, 0x00, 0x00	; mode: text (not graphics/linear)
	vga_w VGA_GR_IDX, 0x01, 0x00	; color compare
	vga_w VGA_GR_IDX, 0x02, 0x00	; miss key
	vga_w VGA_GR_IDX, 0x03, 0x00	; read map: plane 0
	vga_w VGA_GR_IDX, 0x04, 0x0F	; write map: all planes
	vga_w VGA_GR_IDX, 0x05, 0x00	; color mode (DAC)
	vga_w VGA_GR_IDX, 0x06, 0x00	; misc output: linear framebuffer off
	; CRT controller: 80x25 text (mode 0x03)
	vga_w VGA_CRT_IDX, 0x00, 0x03	; mode: 80 columns, text, 25 lines
	vga_w VGA_CRT_IDX, 0x01, 0x00	; cursor start high
	vga_w VGA_CRT_IDX, 0x02, 0x18	; cursor end high
	vga_w VGA_CRT_IDX, 0x03, 0x00	; start address high
	vga_w VGA_CRT_IDX, 0x0C, 0x00	; color palette
	vga_w VGA_CRT_IDX, 0x0D, 0x0D	; max scan line
	vga_w VGA_CRT_IDX, 0x0E, 0x00	; start address low
	vga_w VGA_CRT_IDX, 0x0F, 0x4F	; end address low
	vga_w VGA_CRT_IDX, 0x10, 0x0D	; max scan line
	vga_w VGA_CRT_IDX, 0x11, 0x00	; line compare
	vga_w VGA_CRT_IDX, 0x12, 0x0F	; underline position
	vga_w VGA_CRT_IDX, 0x13, 0x08	; mode control (no cursor blink)
	vga_w VGA_CRT_IDX, 0x14, 0x00	; cursor start low
	vga_w VGA_CRT_IDX, 0x15, 0x00	; cursor end low
	vga_w VGA_CRT_IDX, 0x17, 0x73	; colormap expansion
	vga_w VGA_CRT_IDX, 0x18, 0x3F	; character height
	vga_w VGA_CRT_IDX, 0x19, 0xFF	; offset
	vga_w VGA_CRT_IDX, 0x1A, 0x1F	; start of horizontal blanking
	vga_w VGA_CRT_IDX, 0x1B, 0xD8	; end of horizontal blanking
	vga_w VGA_CRT_IDX, 0x1C, 0x0A	; start of input clock
	vga_w VGA_CRT_IDX, 0x1D, 0xE8	; end of input clock
	vga_w VGA_CRT_IDX, 0x1E, 0x8D	; start of horizontal display
	vga_w VGA_CRT_IDX, 0x1F, 0xE7	; end of horizontal display
	ret

; ------------------------------------------------------------------------
; pic_init: reprogram the 8259 PICs - master base 0x20, slave base 0x28,
; all interrupts masked. Identical to the sequence in boot/boot.s; the
; kernel relies on IRQ0->0x20 (timer) and IRQ1->0x21 (keyboard).
; ------------------------------------------------------------------------
pic_init:
	mov al, 0x11
	out 0x20, al
	nop
	nop
	out 0xA0, al
	nop
	nop
	mov al, 0x20
	out 0x21, al
	nop
	nop
	mov al, 0x28
	out 0xA1, al
	nop
	nop
	mov al, 0x04
	out 0x21, al
	nop
	nop
	mov al, 0x02
	out 0xA1, al
	nop
	nop
	mov al, 0x01
	out 0x21, al
	nop
	nop
	out 0xA1, al
	nop
	nop
	mov al, 0xFF
	out 0x21, al
	nop
	nop
	out 0xA1, al
	nop
	nop
	ret

section .data
%ifdef EFI64
st:	resq 1		; SystemTable pointer
gop:	resq 1		; GOP protocol pointer
%else
st:	resd 1		; SystemTable pointer
gop:	resd 1		; GOP protocol pointer
%endif

section .rodata
; the UEFI console message (UTF-16, null-terminated)
msg16:
	dw 13, 10
	dw "Loading system ..."
	dw 13, 10
	dw 0

; gEfiGraphicsOutputProtocolGuid
; { 0x9042a9de, 0x23dc, 0x4a38, { 0x96, 0xfb, 0x7a, 0xde, 0xd0, 0x80, 0x51, 0x6a } }
gop_guid:
	dd 0x9042A9DE
	dw 0x23DC
	dw 0x4A38
	db 0x96, 0xFB, 0x7A, 0xDE, 0xD0, 0x80, 0x51, 0x6A

; 32-bit GDT loaded before the far jump into the kernel (both the 32-bit
; and the 64-bit loader use it). Entry 1 (0x08) is an 8Mb 32-bit code
; segment and entry 2 (0x10) an 8Mb 32-bit data segment - the same values
; as the kernel's own gdt in boot/head.s, so after startup_32 does its
; lgdt the CS/DS selectors keep working unchanged.
align 16
gdt48:
	dw 0x001F		; limit: 3 entries (24 bytes - 1)
	dq gdt
gdt:
	dq 0x0000000000000000	; null
	dq 0x00c09a00000007ff	; 8Mb 32-bit code
	dq 0x00c09200000007ff	; 8Mb 32-bit data

; --- embedded images (placed by tools/efi.lds) --------------------------
section .sysimg
sys_start:
incbin "build/tools/system"
sys_end:

section .fsimg
fs_start:
incbin "build/fs.img"
fs_end:
