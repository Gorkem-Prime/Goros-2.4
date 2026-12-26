
# ============================================================
# GOROS 2.4 - BUILD SYSTEM
# x86_64 | Clang + Zig ELF LLD
# Kernel ve Userland ayri ELF dosyalari
# ============================================================

param(
    [string]$Zig = $env:ZIG
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
Push-Location $root

try {
    # --------------------------------------------------------
    # TOOLS
    # --------------------------------------------------------

    $clangCommand = Get-Command clang -ErrorAction Stop
    $clang = $clangCommand.Source

    if (-not $Zig) {
        $zigCommand = Get-Command zig -ErrorAction SilentlyContinue

        if ($zigCommand) {
            $Zig = $zigCommand.Source
        }
        else {
            $Zig = Join-Path $env:LOCALAPPDATA 'Temp\opencode\zig\ziglang\zig.exe'
        }
    }

    if (-not (Test-Path $Zig)) {
        throw "Zig bulunamadi: $Zig"
    }

    $objcopyCommand = Get-Command llvm-objcopy -ErrorAction SilentlyContinue

    if (-not $objcopyCommand) {
        $objcopyCommand = Get-Command objcopy -ErrorAction SilentlyContinue
    }

    # --------------------------------------------------------
    # BUILD DIRECTORY
    # --------------------------------------------------------

    Remove-Item -Recurse -Force build -ErrorAction SilentlyContinue

    New-Item -ItemType Directory -Force build | Out-Null
    New-Item -ItemType Directory -Force userland\bin | Out-Null

    $base = (Get-Location).Path.TrimEnd('\')

    # --------------------------------------------------------
    # COMPILER FLAGS
    # --------------------------------------------------------

    $commonFlags = @(
        '-target', 'x86_64-unknown-none',
        '-m64',
        '-march=x86-64',
        '-ffreestanding',
        '-fno-stack-protector',
        '-fno-pic',
        '-fno-pie',
        '-mno-red-zone',
        '-std=gnu11',
        '-Wall',
        '-Wextra',
        '-O2',
        '-Iinclude'
    )

    $kernelFlags = $commonFlags + @(
        '-mcmodel=kernel'
    )

    $userFlags = $commonFlags + @(
        '-mcmodel=small'
    )

    # --------------------------------------------------------
    # COMPILE FUNCTION
    # --------------------------------------------------------

    function Compile-Source {
        param(
            [string]$Source,
            [string]$Output,
            [string[]]$Flags
        )

        Write-Host "[CC] $Source" -ForegroundColor Cyan

        & $clang @Flags -c $Source -o $Output

        if ($LASTEXITCODE -ne 0) {
            throw "Derleme hatasi: $Source"
        }
    }

    # --------------------------------------------------------
    # KERNEL SOURCE COLLECTION
    # --------------------------------------------------------

    $kernelSources = Get-ChildItem -Path boot,kernel,drivers,filesystem,gui,hal,lib,system,apps,net `
        -Recurse -File |
        Where-Object {
            $_.Extension -eq '.c' -or $_.Extension -eq '.S'
        } |
        Sort-Object FullName

    $kernelObjects = @()

    foreach ($source in $kernelSources) {
        $relative = $source.FullName.Substring($base.Length + 1)

        $objectName = ($relative -replace '[\\/]', '_' -replace '\.', '_') + '.o'

        $object = Join-Path 'build' $objectName

        Compile-Source `
            -Source $source.FullName `
            -Output $object `
            -Flags $kernelFlags

        $kernelObjects += $object
    }

    # --------------------------------------------------------
    # EMBED BOOT WAV INTO KERNEL
    # --------------------------------------------------------

    $wavPath = Join-Path $base 'assets\gorosboot.wav'

    if (Test-Path $wavPath) {

        if (-not $objcopyCommand) {
            throw 'WAV icin llvm-objcopy veya objcopy gerekli.'
        }

        $wavObject = Join-Path $base 'build\gorosboot_wav.o'

        & $objcopyCommand.Source `
            -I binary `
            -O elf64-x86-64 `
            -B i386:x86-64 `
            --rename-section .data=.rodata,alloc,load,readonly,data,contents `
            'assets/gorosboot.wav' `
            $wavObject

        if ($LASTEXITCODE -ne 0) {
            throw 'WAV ELF nesnesine donusturulemedi.'
        }

        $kernelObjects += $wavObject

        Write-Host '[ASSET] GOROS acilis sesi eklendi.' -ForegroundColor Green
    }
    else {
        Write-Warning 'gorosboot.wav bulunamadi.'
    }

    # --------------------------------------------------------
    # LINK KERNEL
    # --------------------------------------------------------

    Write-Host ''
    Write-Host '[LD] Kernel ELF baglaniyor...' -ForegroundColor Yellow

    & $Zig cc `
        -target x86_64-freestanding-none `
        -nostdlib `
        '-Wl,-T,linker/linker.ld' `
        '-Wl,-z,max-page-size=0x1000' `
        '-Wl,--build-id=none' `
        -o build/goros.elf `
        @kernelObjects

    if ($LASTEXITCODE -ne 0) {
        throw 'Kernel baglama hatasi.'
    }

    Write-Host '[OK] build/goros.elf' -ForegroundColor Green

    # --------------------------------------------------------
    # USERLAND BUILD FUNCTION
    # --------------------------------------------------------

    function Build-UserProgram {
        param(
            [string]$Name,
            [string]$Source
        )

        $sourcePath = Join-Path $base $Source
        $crtPath = Join-Path $base 'userland\crt0.S'

        if (-not (Test-Path $sourcePath)) {
            throw "Userland kaynak dosyasi bulunamadi: $Source"
        }

        if (-not (Test-Path $crtPath)) {
            throw 'userland/crt0.S bulunamadi.'
        }

        $crtObject = "build\userland_${Name}_crt0.o"
        $programObject = "build\userland_${Name}.o"

        Compile-Source `
            -Source $crtPath `
            -Output $crtObject `
            -Flags $userFlags

        Compile-Source `
            -Source $sourcePath `
            -Output $programObject `
            -Flags $userFlags

        $outputPath = "userland\bin\$Name.elf"

        Write-Host "[LD] Userland: $Name" -ForegroundColor Yellow

        & $Zig cc `
            -target x86_64-freestanding-none `
            -nostdlib `
            '-Wl,-T,userland/linker_user.ld' `
            '-Wl,-z,max-page-size=0x1000' `
            '-Wl,--build-id=none' `
            -o $outputPath `
            $crtObject `
            $programObject

        if ($LASTEXITCODE -ne 0) {
            throw "Userland baglama hatasi: $Name"
        }

        Write-Host "[OK] $outputPath" -ForegroundColor Green
    }

    # --------------------------------------------------------
    # BUILD USER PROGRAMS
    # --------------------------------------------------------

    Build-UserProgram `
        -Name 'hello' `
        -Source 'userland\hello.c'

    Build-UserProgram `
        -Name 'filecat' `
        -Source 'userland\filecat.c'

    Build-UserProgram `
        -Name 'httpget' `
        -Source 'userland\httpget.c'

    # --------------------------------------------------------
    # FINISH
    # --------------------------------------------------------

    Write-Host ''
    Write-Host '========================================' -ForegroundColor Green
    Write-Host ' GOROS 2.4 BUILD TAMAMLANDI' -ForegroundColor Green
    Write-Host '========================================' -ForegroundColor Green

    Write-Host 'Kernel:   build\goros.elf'
    Write-Host 'Hello:    userland\bin\hello.elf'
    Write-Host 'Filecat:  userland\bin\filecat.elf'

}
finally {
    Pop-Location
}
