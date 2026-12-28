/*
 * GOROS 2.4 - GRUB'suz El-Torito (No-Emulation) x86_64 Bootloader
 * VirtualBox (VT-x), QEMU, VMware ve gercek BIOS uyumlu:
 *   - Unreal Mode KULLANMAZ (INT 13h sonrasi segment cache bozulmasini onler)
 *   - Her 2048-bayt CD sektorunu saf 16-bit Real Mode'da 0x10000'e okur,
 *     gecici 32-bit Protected Mode'da 0x00100000+'a kopyalar.
 *   - Yukleme bitince 32-bit Protected Mode -> 64-bit Long Mode (0-4 GiB 1 GiB page)
 *     -> ELF e_entry (_start) adresine atlar.
 */

.section .text
.code16
.global _boot_start

_boot_start:
    cli
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movw $0x7C00, %sp
    cld
    jmp $0x0000, $boot_after_hdr

/* Patch tablosu: scripts/make_iso.py bu alani doldurur */
.balign 4
boot_magic:      .ascii "GORO"
kernel_lba:      .long  21          /* ISO icinde kernelin basladigi 2048-bayt LBA */
kernel_sectors:  .long  1           /* Kernelin kac 2048-bayt CD sektoru oldugu */
kernel_load:     .long  0x00100000  /* Fiziksel yukleme adresi */
kernel_entry:    .long  0x00100000  /* 64-bit giris noktasi (_start) */
boot_drive:      .byte  0xE0
.balign 4

boot_after_hdr:
    movb %dl, boot_drive

    /* Hizli A20 kapisi etkinlestirme (Port 0x92) */
    inb  $0x92, %al
    orb  $0x02, %al
    andb $0xFE, %al
    outb %al, $0x92

    /* Sayac degiskenlerini bellekte tut (register bozulmasina karsi guvenli) */
    movl kernel_lba, %eax
    movl %eax, cur_lba
    movl kernel_sectors, %eax
    movl %eax, rem_sectors
    movl kernel_load, %eax
    movl %eax, cur_dst

.load_loop:
    cmpl $0, rem_sectors
    je   .load_done

    /* 1. Saf 16-bit Real Mode: INT 13h AH=42h -> 0x1000:0x0000 (2048 bayt) */
    movb $0x10, dap_size
    movb $0x00, dap_res
    movw $1,    dap_count
    movw $0x0000, dap_off
    movw $0x1000, dap_seg
    movl cur_lba, %eax
    movl %eax, dap_lba_lo
    movl $0,   dap_lba_hi

    sti
    movb $0x42, %ah
    movb boot_drive, %dl
    movw $dap, %si
    int  $0x13
    cli
    jc   .disk_err

    /* 2. Gecici 32-bit Protected Mode'a gec -> 2048 bayti cur_dst'e kopyala */
    lgdt gdtr_32
    movl %cr0, %eax
    orb  $1, %al
    movl %eax, %cr0
    ljmpl $0x08, $.pm_copy

.code32
.pm_copy:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    movl $0x00010000, %esi
    movl cur_dst, %edi
    movl $512, %ecx         /* 512 * 4 = 2048 bayt */
    rep movsl
    movl %edi, cur_dst

    /* 16-bit Protected Mode -> Real Mode donusu (INT 13h icin) */
    movw $0x20, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss
    ljmp $0x18, $.pm16_back

.code16
.pm16_back:
    movl %cr0, %eax
    andb $0xFE, %al
    movl %eax, %cr0
    ljmp $0x0000, $.rm_resume

.rm_resume:
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movw $0x7C00, %sp

    incl cur_lba
    decl rem_sectors
    jmp  .load_loop

.disk_err:
    movw $msg_err, %si
.print_err:
    lodsb
    testb %al, %al
    jz   .halt
    movb $0x0E, %ah
    int  $0x10
    jmp  .print_err
.halt:
    cli
    hlt
    jmp  .halt

/* 3. Tum kernel yuklendi: VMware/VBox/PC icin opsiyonel VBE 1024x768 framebuffer hazirla */
.load_done:
    xorw %ax, %ax
    movw %ax, %ds
    movw %ax, %es
    movl $0, 0x8000             /* VBE handoff magic temizle */

    /* VBE Mod 0x118 (1024x768) bilgisini 0x8100'e sorgula */
    movw $0x4F01, %ax
    movw $0x0118, %cx
    movw $0x8100, %di
    sti
    int  $0x10
    cli
    cmpw $0x004F, %ax
    jne  .vbe_skip

    /* Linear framebuffer biti (bit 7 = 0x80) ve bpp >= 24 kontrolu */
    movw 0x8100, %ax
    testw $0x0080, %ax
    jz   .vbe_skip
    movb 0x8119, %al            /* bits per pixel */
    cmpb $24, %al
    jb   .vbe_skip
    movl 0x8128, %eax           /* phys_base_ptr */
    testl %eax, %eax
    jz   .vbe_skip

    /* VBE modu etkinlestir (0x4118 = LFB) */
    movw $0x4F02, %ax
    movw $0x4118, %bx
    sti
    int  $0x10
    cli
    cmpw $0x004F, %ax
    jne  .vbe_skip

    /* 0x8000'e GOROS VBE handoff blogunu yaz */
    movl $0x32454256, 0x8000    /* magic = 'VBE2' */
    movl 0x8128, %eax
    movl %eax, 0x8004           /* phys addr */
    movzwl 0x8112, %eax         /* width */
    movl %eax, 0x8008
    movzwl 0x8114, %eax         /* height */
    movl %eax, 0x800C
    movzwl 0x8110, %eax         /* pitch (bytesPerScanLine) */
    movl %eax, 0x8010
    movzbl 0x8119, %eax         /* bpp */
    movl %eax, 0x8014

.vbe_skip:
    cli
    lgdt gdtr_32
    movl %cr0, %eax
    orb  $1, %al
    movl %eax, %cr0
    ljmpl $0x08, $.pm_enter64

.code32
.pm_enter64:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movl $0x00090000, %esp

    /* PML4 (0x1000), PDPT (0x2000) ve 4 x PD (0x3000..0x6000) temizle (24 KiB) */
    xorl %eax, %eax
    movl $0x1000, %edi
    movl $6144, %ecx
    rep stosl

    /* PML4[0] -> 0x2000 | P | RW | U */
    movl $0x2007, 0x1000

    /* PDPT[0..3] -> 4 adet 1 GiB alani icin 2 MiB PD tablolari (Page1GB=0 uyumlu!) */
    movl $0x3007, 0x2000    /* 0 - 1 GiB PD */
    movl $0x4007, 0x2008    /* 1 - 2 GiB PD */
    movl $0x5007, 0x2010    /* 2 - 3 GiB PD */
    movl $0x6007, 0x2018    /* 3 - 4 GiB PD */

    /* 2048 x 2 MiB page = 0 - 4 GiB identity map */
    movl $0x3000, %edi
    movl $0x00000087, %eax  /* P | RW | U | PS (2 MiB) */
    movl $2048, %ecx
.fill_pd:
    cmpl $512, %ecx
    ja   .pd_wb
    movl %eax, %ebx
    orl  $0x18, %ebx        /* 3 - 4 GiB: PCD | PWT (MMIO/UC) */
    movl %ebx, (%edi)
    jmp  .pd_next
.pd_wb:
    movl %eax, (%edi)
.pd_next:
    movl $0, 4(%edi)
    addl $0x00200000, %eax
    addl $8, %edi
    decl %ecx
    jnz  .fill_pd

    /* PAE | OSFXSR | OSXMMEXCPT */
    movl %cr4, %eax
    orl  $0x620, %eax
    movl %eax, %cr4

    /* IA32_EFER.LME */
    movl $0xC0000080, %ecx
    rdmsr
    orl  $0x100, %eax
    wrmsr

    /* CR3 = PML4 */
    movl $0x1000, %eax
    movl %eax, %cr3

    /* Paging etkinlestir -> Compatibility Mode */
    movl %cr0, %eax
    orl  $0x80000000, %eax
    movl %eax, %cr0

    lgdt gdtr_64
    ljmpl $0x08, $boot_long64

.code64
boot_long64:
    movw $0x10, %ax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %fs
    movw %ax, %gs
    movw %ax, %ss
    movq $0x00090000, %rsp
    movl kernel_entry(%rip), %eax
    jmp  *%rax

/* Veriler */
msg_err: .asciz "GOROS ISO: Disk okuma hatasi!"

.balign 4
cur_lba:     .long 21
rem_sectors: .long 1
cur_dst:     .long 0x00100000

dap:
dap_size:   .byte 0x10
dap_res:    .byte 0x00
dap_count:  .word 1
dap_off:    .word 0x0000
dap_seg:    .word 0x1000
dap_lba_lo: .long 21
dap_lba_hi: .long 0

.balign 8
gdt_32:
    .quad 0x0000000000000000    /* 0x00: null */
    .quad 0x00CF9A000000FFFF    /* 0x08: 32-bit code */
    .quad 0x00CF92000000FFFF    /* 0x10: 32-bit flat data */
    .quad 0x00009A000000FFFF    /* 0x18: 16-bit code (real mode donusu) */
    .quad 0x000092000000FFFF    /* 0x20: 16-bit data (real mode donusu) */
gdt_32_end:
gdtr_32:
    .word gdt_32_end - gdt_32 - 1
    .long gdt_32

.balign 8
gdt_64:
    .quad 0x0000000000000000    /* 0x00: null */
    .quad 0x00209A0000000000    /* 0x08: 64-bit code */
    .quad 0x0000920000000000    /* 0x10: 64-bit data */
gdt_64_end:
gdtr_64:
    .word gdt_64_end - gdt_64 - 1
    .long gdt_64

/* 2048-bayt El-Torito CD sektor dolgu ve boot imzasi */
.org 2046
.word 0xAA55
