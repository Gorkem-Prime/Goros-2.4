# GOROS 2.4 - 64-bit VGA Desktop

GOROS 2.4, x86_64 icin freestanding bir cekirdek ve QEMU RAMFB tabanli grafik masaustu ortamidir. Bu surum masaustu secimi/surukleme, dosya gezgini baglam menusu, calisma aninda cozunurluk ve DPI olcegi, masaustu duvar kagidi onbellegi ve ELF icine gomulu acilis sesi ekler.

## Windows + QEMU ile baslatma

1. QEMU System x86_64 kurulu ve `qemu-system-x86_64.exe` PATH'te olsun.
2. `başlat.bat` dosyasina cift tiklayin.
3. QEMU 512 MiB RAM, RAMFB, IDE FAT paylasimi, Sound Blaster 16 ve PS/2 fare/klavye ile baslar.
4. Seri cekirdek gunlugu `build/qemu_serial.log` dosyasina yazilir.

QEMU penceresi `ramfb` ile 1024x768 baslar. Ayarlar > Ekran bolumunden 800x600, 1024x768, 1280x720, 1600x900 veya 1920x1080 secilebilir.

## Dosya sistemi ve Windows tarzi yollar

GOROS icinde C: surucusu `/C` VFS baglama noktasidir:

- `C:\\` - C: kok dizini
- `C:\\Users\\GOROS\\Desktop` - masaustu dosyalari
- `C:\\Users\\GOROS\\Documents` - belgeler
- `C:\\Users\\GOROS\\Downloads` - indirilenler
- `C:\\Users\\GOROS\\Pictures` - resimler
- `C:\\Users\\GOROS\\Music` - muzik

Ana makinedeki `goros_data` klasoru sanal C: diskinin kalici icerigidir. Dosya gezgininde klasore tek tik secim, cift tik giris yapar; dosyaya cift tiklama metin goruntuleyicisini acar. Adres cubuguna `C:\\Users\\GOROS\\Documents` gibi bir yol yazip Enter'a basarak dogrudan gidebilirsiniz. Yol adlari buyuk/kucuk harfe duyarsizdir.

Dosya gezgini icinde bos alana sag tiklayin: **Yeni klasor**, **Yeni metin belgesi** veya **Yenile** secenekleri o an acik olan klasorde calisir. Olusturulan metin dosyasi baslangic icerigi ile birlikte gercek FAT dosya sistemine yazilir.

QEMU `fat:rw:` paylasimi gelistirme/test amaclidir. VM calisirken ayni `goros_data` klasorunu Windows Dosya Gezgini veya baska programlarla degistirmeyin. Once GOROS'u kapatin, sonra host klasorunu duzenleyin. Dosya adlarinda ASCII karakter kullanmak en sorunsuz yoldur.

## Masaustu secimi ve ikon konumlari

- Bos alanda sol tusa basip surukleyin: Windows benzeri mavi secim dikdortgeni olusur.
- Dikdortgen yarı saydam mavi Windows secim alanidir; birden fazla masaustu simgesi secilebilir.
- Secili simgelerden birini suruklemek tum secili simgeleri grup halinde tasir.
- Simgeye tek tik secim, cift tik acma yapar.
- Simge konumlari `C:\\Users\\GOROS\\.goros_desktop.layout` dosyasina kaydedilir; yeniden acilista geri yuklenir.
- Masaustunde sag tik: Yeni klasor, Yeni metin belgesi ve Yenile.

## Ekran ayarlari

Ayarlar > Goruntu ve masaustu bolumunde su RAMFB cozunurlukleri secilebilir: 800x600, 1024x768, 1280x720, 1600x900 ve 1920x1080. Arayuz olcegi 100%, 125% veya 150% olarak degistirilebilir. Degisiklikler yeniden baslatma gerektirmeden uygulanir; mantiksal masaustu boyutu ve fare koordinatlari birlikte donusturulur. Secilen cozunurluk ve olcek C: surucusundeki gizli `.goros_display` kaydina yazilir ve sonraki acilista otomatik uygulanir.

Duvar kagidi ilk cizimde arka tampon/onbellege alinir. Pencere, masaustu veya gorev cubugu degisikliklerinde gradient ve buyuk G logosu yeniden hesaplanmaz. Compositor ekran sabitken kare cizmez; yalnizca fare hareketinde pencere/gorev cubugu katmanlarini yeniden olusturmak yerine kaydedilmis birlesik kareden sadece imleci gunceller.

## Acilis sesi (WAV -> ELF)

`assets/gorosboot.wav` derleme sirasinda `objcopy` ile salt-okunur bir ELF nesnesine donusturulur ve dogrudan `build/goros.elf` icine baglanir. Cekirdek acilisinda WAV, QEMU Sound Blaster 16 PCM cikisi uzerinden otomatik calinir; QEMU'ya ayri bir WAV surucusu takilmaz.

Bu paketteki `assets/gorosboot.wav`: RIFF/WAVE PCM, 16-bit stereo, 48 kHz, 1.65 saniyedir. Cekirdek bunu 11025 Hz mono 8-bit PCM'e donusturur; SB16 ISA DMA tamponu 16 MiB altinda baglayici betigi tarafindan ayrilmis bolumde tutulur.

## Derleme

Windows PowerShell (Clang + Zig + objcopy/llvm-objcopy):

```powershell
powershell -ExecutionPolicy Bypass -File scripts\\build.ps1
```

Linux/MSYS2:

```sh
make CC=x86_64-linux-gnu-gcc LD=x86_64-linux-gnu-ld
```

Cikti: `build/goros.elf`.

## Bilinen sinirlar

GOROS halen gelistirme asamasindadir. Uygulamalar cekirdek icinde calisir; tam Unicode dosya adlari, NTFS/exFAT, USB HID, GPU hizlandirmasi, ag yigininin tamami, gercek coklu surec GUI izolasyonu ve gelismis izin/ACL sistemi henuz desteklenmez. Ekran modlari QEMU RAMFB icindir; baska framebuffer aygitlari icin mod degistirme desteklenmez. Dosya onizleyici su an metin dosyalarinin ilk 4 KiB bolumunu gosterir.


## GOROS 2.4 masaustu / pencere / QEMU girdisi

- Sol veya sag Windows tusu (PS/2 E0 5B / E0 5C) G Baslat menusunu acar/kapatir.
- Pencereler olusturulurken bos bir alan aranir; gorunen pencereler ust uste bindirilmez. Alan kalmazsa eski pencere gorev cubuguna kucultulur.
- Pencere surukleme, pencerenin kendi genisligi/yuksekligi + 16 px adimlarla hareket eder. Dolu hedef konum reddedilir.
- Tam ekran pencere tek basina gosterilir; diger pencereler gecici gizlenir ve geri alindiginda geri gelir.
- 1920x1080 RAMFB ve arka tampon destegi eklendi.
- QEMU SDL fare yakalamasi etkin: sanal makine penceresine tikla. Fareyi ana sisteme geri birakmak icin Ctrl+Alt+G kullan.


## PE64 / MinGW runtime senkronizasyon düzeltmesi

- `kernel32` Critical Section API artık Windows x64 `RTL_CRITICAL_SECTION` bellek düzenini kullanır.
- Sahip thread kimliği ve recursion sayacı izlenir; aynı thread içinden yeniden giriş deadlock oluşturmaz.
- `InitializeCriticalSection`, `InitializeCriticalSectionEx`, `TryEnterCriticalSection`, `EnterCriticalSection`, `LeaveCriticalSection` ve `DeleteCriticalSection` aynı ABI ile çalışır.
- Bu düzeltme özellikle `libstdc++-6.dll` gibi MinGW çalışma zamanı DLL'lerinin `DllMain` başlatmasında görülen kilitlenme sınıfını hedefler.
- Donmanın kesin olarak çözüldüğü hedef makinede GOROS derlemesi ve GorkemNET.exe testiyle doğrulanmalıdır; bu ortamda QEMU/GOROS çalıştırması yapılamadı.
