@echo off
cd /d "%~dp0"
"C:\Program Files\qemu\qemu-system-x86_64.exe" -boot d -cdrom "build\goros2.4.iso" -m 512M -display sdl -vga none -device ramfb -drive "file=goros_disk.img,format=raw,if=ide,index=0" -netdev user,id=net0 -device rtl8139,netdev=net0 -audiodev dsound,id=audio0 -device sb16,audiodev=audio0 -serial file:"build\qemu_serial.log"
pause