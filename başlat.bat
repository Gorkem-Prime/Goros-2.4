@echo off
setlocal EnableExtensions
cd /d "%~dp0"

set "QEMU_EXE="
where qemu-system-x86_64.exe >nul 2>&1
if not errorlevel 1 set "QEMU_EXE=qemu-system-x86_64.exe"

if not defined QEMU_EXE if exist "%ProgramFiles%\qemu\qemu-system-x86_64.exe" set "QEMU_EXE=%ProgramFiles%\qemu\qemu-system-x86_64.exe"
if not defined QEMU_EXE if exist "%LOCALAPPDATA%\Programs\qemu\qemu-system-x86_64.exe" set "QEMU_EXE=%LOCALAPPDATA%\Programs\qemu\qemu-system-x86_64.exe"
if not defined QEMU_EXE if exist "%ProgramFiles(x86)%\qemu\qemu-system-x86_64.exe" set "QEMU_EXE=%ProgramFiles(x86)%\qemu\qemu-system-x86_64.exe"
if not defined QEMU_EXE if exist "C:\QEMU\qemu-system-x86_64.exe" set "QEMU_EXE=C:\QEMU\qemu-system-x86_64.exe"

if not defined QEMU_EXE (
    echo [HATA] QEMU bulunamadi.
    echo QEMU'yu kurup qemu-system-x86_64.exe dosyasini PATH'e ekle.
    echo Ornek: https://www.qemu.org/download/
    pause
    exit /b 1
)

if not exist "build\goros.elf" (
    echo [BILGI] build\goros.elf bulunamadi, cekirdek derleniyor...
    powershell -NoProfile -ExecutionPolicy Bypass -File "scripts\build.ps1"
    if errorlevel 1 (
        echo [HATA] Derleme basarisiz. scripts\build.ps1 ciktisini kontrol et.
        pause
        exit /b 1
    )
)

rem C: diskinin kalici ana makine klasoru. QEMU bu klasoru FAT16 disk olarak sunar.
if not exist "goros_data" mkdir "goros_data"
if not exist "goros_data\Users" mkdir "goros_data\Users"
if not exist "goros_data\Users\GOROS" mkdir "goros_data\Users\GOROS"
if not exist "goros_data\Users\GOROS\Desktop" mkdir "goros_data\Users\GOROS\Desktop"
if not exist "goros_data\Users\GOROS\Documents" mkdir "goros_data\Users\GOROS\Documents"
if not exist "goros_data\Users\GOROS\Downloads" mkdir "goros_data\Users\GOROS\Downloads"
if not exist "goros_data\Users\GOROS\Pictures" mkdir "goros_data\Users\GOROS\Pictures"
if not exist "goros_data\Users\GOROS\Music" mkdir "goros_data\Users\GOROS\Music"
if not exist "goros_data\README.txt" (
    >"goros_data\README.txt" echo GOROS C: surucusu. Bu klasor kalici depolamadir.
)

if exist "build\qemu_serial.log" del /q "build\qemu_serial.log"
type nul > "build\qemu_serial.log"

rem C: diskinin kalici gercek FAT32 disk imaji (QEMU vvfat cökmesini onler).
if not exist "goros_disk.img" (
    echo [BILGI] goros_disk.img bulunamadi, goros_data\ klasorunden olusturuluyor...
    python "scripts\make_disk.py" "goros_data" "goros_disk.img"
    if errorlevel 1 (
        echo [HATA] goros_disk.img olusturulamadi. Python kurulu oldugundan emin olun.
        pause
        exit /b 1
    )
)

echo GOROS 2.4 baslatiliyor...
echo RAMFB 1920x1080 ^| C: FAT32 disk imaji (goros_disk.img) ^| RTL8139 Ag ^| xHCI USB ^| SB16 + AC97 Ses
echo Kalici disk imaji: goros_disk.img (ilk olusturmada goros_data\ icerigi aktarilir)
echo Fare yakalama: QEMU penceresine tikla. Ana sisteme birak: Ctrl+Alt+G.

rem Intel E1000 denemek icin: -device rtl8139,netdev=net0 yerine -device e1000,netdev=net0 yazin.
rem Intel HDA denemek icin:  -device AC97,audiodev=audio0 yerine -device intel-hda -device hda-duplex,audiodev=audio0 yazin.

"%QEMU_EXE%" -name "GOROS 2.4 - 64-bit Desktop" -machine pc,accel=tcg -rtc base=localtime -m 512M -smp 1 -display sdl -vga none -device ramfb -kernel "build\goros.elf" -drive "file=goros_disk.img,format=raw,if=ide,index=0" -netdev user,id=net0 -device rtl8139,netdev=net0 -device qemu-xhci -audiodev dsound,id=audio0 -device sb16,audiodev=audio0 -serial file:"build\qemu_serial.log" -monitor none -no-reboot -no-shutdown
set "QEMU_EXIT=%ERRORLEVEL%"

echo.
echo QEMU kapandi. Seri sistem gunlugu: build\qemu_serial.log
echo Fareyi sanal makineye almak icin QEMU ekranina tikla. Birakmak icin Ctrl+Alt+G kullan.
if not "%QEMU_EXIT%"=="0" echo QEMU cikis kodu: %QEMU_EXIT%
pause
exit /b %QEMU_EXIT%