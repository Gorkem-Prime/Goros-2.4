$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Push-Location $root

try {
    if (-not (Test-Path 'build\goros.elf')) {
        Write-Host '[BILGI] build\goros.elf bulunamadi, once scripts\build.ps1 calistiriliyor...' -ForegroundColor Yellow
        & powershell -NoProfile -ExecutionPolicy Bypass -File 'scripts\build.ps1'
    }

    $clang = (Get-Command clang -ErrorAction Stop).Source
    $objcopy = (Get-Command llvm-objcopy -ErrorAction SilentlyContinue)
    if (-not $objcopy) { $objcopy = Get-Command objcopy -ErrorAction Stop }
    $python = (Get-Command python -ErrorAction SilentlyContinue)
    if (-not $python) { $python = Get-Command python3 -ErrorAction Stop }

    Write-Host '[AS] scripts\el_torito_boot.S derleniyor...' -ForegroundColor Cyan
    & $clang -target i386-unknown-none -m32 -ffreestanding -fno-pic -fno-pie -c 'scripts\el_torito_boot.S' -o 'build\el_torito_boot.o'
    if ($LASTEXITCODE -ne 0) { throw 'el_torito_boot.S derlenemedi.' }

    Write-Host '[LD] El-Torito duz binary (0x7C00) baglaniyor...' -ForegroundColor Cyan
    & ld.lld -m elf_i386 --image-base=0x0 --oformat binary -Ttext 0x7C00 -e _boot_start 'build\el_torito_boot.o' -o 'build\el_torito_boot.bin'
    if ($LASTEXITCODE -ne 0) { throw 'el_torito_boot.bin olusturulamadi.' }

    Write-Host '[ISO] GRUB''suz goros2.4.iso olusturuluyor...' -ForegroundColor Green
    & $python.Source 'scripts\make_iso.py' 'build\goros.elf' 'build\el_torito_boot.bin' 'build\goros2.4.iso'
    if ($LASTEXITCODE -ne 0) { throw 'ISO olusturulamadi.' }

    Write-Host '[TAMAM] Test etmek icin: qemu-system-x86_64 -cdrom build\goros2.4.iso -m 512M -vga none -device ramfb' -ForegroundColor Green
}
finally {
    Pop-Location
}
