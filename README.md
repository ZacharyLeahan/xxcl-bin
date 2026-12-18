# XXCL (Xbox Compatibility Layer)

**English** · [Türkçe](#türkçe)

XXCL is an experimental compatibility layer that runs original Xbox executables (XBE) on Linux. It executes 32-bit x86 guest code natively, maps Xbox kernel calls onto Linux services and models memory-mapped devices (NV2A GPU, APU/DSP) in software.

**Only run XBE files you trust.** Guest code runs in the XXCL process with your user permissions. A separate virtual HDD keeps saves apart but provides no sandbox.

**Status (December 2026):** a retail title boots through its publisher logos and FMV intro to the 640 × 480 title screen, rendered by NV2A command emulation and presented through SDL2. Controller input, general 3D geometry and audible audio output are not done yet. See [STATUS.md](STATUS.md).

### Quick start

Requires a Linux host able to run 32-bit programs, a multilib C++20 compiler, CMake ≥ 3.13 and 32-bit SDL2 development files. Python 3 enables the end-to-end tests.

```bash
cmake -S xbe-inspect -B xbe-inspect/build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build xbe-inspect/build -j"$(nproc)"
ctest --test-dir xbe-inspect/build --output-on-failure

# Run a self-made test XBE (no game files needed)
python3 xbe-inspect/tests/first_frame.py --write xbe-inspect/build/night-watch.xbe
./xxcl xbe-inspect/build/night-watch.xbe --run --hdd-root "$(mktemp -d)"

# Run an extracted game directory you own
./xxcl /path/to/game/default.xbe --run --dvd-root /path/to/game --hdd-root "$(mktemp -d)"
```

`F1` toggles the diagnostics overlay. `XXCL_TRACE_GPU=1` / `XXCL_TRACE_APU=1` enable device traces. Without `--run`, XXCL only prints XBE header information.

### Repository layout

| Path | Contents |
| --- | --- |
| `xxcl` | Launcher script for the built executable |
| `xbe-inspect/src` | Loader, Xbox kernel exports and device models |
| `xbe-inspect/tests` | Contract tests and generated-XBE end-to-end tests |
| `docs/` | Design specs and implementation plans |
| [PROJECT_ARCHITECTURE.md](PROJECT_ARCHITECTURE.md) | Module boundaries and execution model |
| [SESSION_HANDOFF.md](SESSION_HANDOFF.md) | Reproduction steps and next tasks (Turkish) |

No game files, BIOS/kernel images, saves or dumps are included, and none should be committed. XXCL is not affiliated with Microsoft, Sega or any game publisher.

---

## Türkçe

XXCL, orijinal Xbox yürütülebilir dosyalarını (XBE) Linux üzerinde çalıştıran deneysel bir uyumluluk katmanıdır. 32 bit x86 kodunu doğrudan çalıştırır. Xbox çekirdek çağrılarını Linux hizmetlerine bağlar ve bellek eşlemeli aygıtları yazılımla modeller.

**Yalnızca güvendiğiniz XBE dosyalarını çalıştırın.** Oyun kodu XXCL ile aynı süreçte, sizin kullanıcı izinlerinizle yürütülür. Ayrı bir sanal HDD seçmek kayıtları ayırır. Süreç yalıtımı sağlamaz.

## İlk görüntü

NV2A komutları artık bellekteki renk ve derinlik tamponlarına yazıyor. SDL tamamlanan görüntüyü ana iş parçacığında gösteriyor. *Sega GT 2002* ile SEGA, WOW Entertainment ve Sofdec/ADX açılışları ile giriş videosu doğrulandı. Oyun daha sonra 640 × 480 **PRESS START BUTTON** ekranını çiziyor. Kumanda, yarış sahnesi ve ses çıktısı üzerindeki çalışmalar sürüyor. Video verisini oyunun kendisi okuyor ve çözüyor. Ayrıntılar [durum notunda](STATUS.md).

## Derleme ve test

Linux üzerinde 32 bit program çalıştırma desteği, multilib özellikli bir C++20 derleyicisi, CMake 3.13 veya üstü ve 32 bit SDL2 geliştirme dosyaları gerekir. Python 3 bulunduğunda CTest ilk görüntü ve yükleyici testlerini de ekler.

```bash
cmake -S xbe-inspect -B xbe-inspect/build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build xbe-inspect/build -j"$(nproc)"
ctest --test-dir xbe-inspect/build --output-on-failure
```

Depo kökündeki `./xxcl` komutu `xbe-inspect/build/xbe-inspect` dosyasını çalıştırır. `--run` olmadan yalnızca XBE bilgilerini gösterir.

### Oyun dosyası olmadan deneme

```bash
python3 xbe-inspect/tests/first_frame.py --write xbe-inspect/build/night-watch.xbe
./xxcl xbe-inspect/build/night-watch.xbe --run --hdd-root "$(mktemp -d)"
```

*Night Watch* bağımsız bir test programıdır. Kendi x86 koduyla RAMHT, DMA ve FIFO kayıtlarını hazırlar. Renkli dikdörtgenleri NV2A temizleme komutlarıyla çizer. `ctest -R first_frame` aynı programı görüntü sunucusu olmadan çalıştırır ve SDL'den geri okunan 640 × 480 görüntünün her pikselini sınar.

### Çıkarılmış DVD diziniyle çalıştırma

```bash
XBE="/path/to/game/default.xbe"
HDD=$(mktemp -d /tmp/xxcl-run.XXXXXX)
./xxcl "$XBE" --run --dvd-root "$(dirname "$XBE")" --hdd-root "$HDD"
```

- `--dvd-root` salt okunur `D:` sürücüsünün köküdür. Belirtilmezse HDD kökündeki `D` dizini kullanılır. Oyun verilerinin XBE'nin yanında bulunduğu durumlarda bu seçeneği verin.
- `--hdd-root` kayıt ve ayarların konumunu belirler. Varsayılan değer `./hdd`. Oyun yeniden başlatma isterse aynı HDD ile tekrar çalıştırın.
- **F1** tanılama panelini açar ve kapatır. İlk görüntüden sonra panel kendiliğinden gizlenir. Host FPS, SDL döngüsünün hızıdır. `flips` sayacı oyunun tamamladığı tampon değişimlerini sayar.
- `XXCL_TRACE_GPU=1` ayrıntılı FIFO kaydını, `XXCL_TRACE_APU=1` ses aygıtının MMIO yazma kaydını açar. Desteklenmeyen GPU komutu GET konumunda bekler. Desteklenmeyen çekirdek çağrısı adı ve sıra numarasıyla raporlanır.

### Kare kaydetme

```bash
XXCL_CAPTURE_FRAME=/tmp/xxcl.bmp XXCL_CAPTURE_FLIP=128 XXCL_CAPTURE_NONBLACK=1 \
  ./xxcl "$XBE" --run --dvd-root "$(dirname "$XBE")" --hdd-root "$HDD"
```

`XXCL_CAPTURE_FRAME` tek bir BMP dosyası yazar. İsteğe bağlı `XXCL_CAPTURE_FLIP` en erken tampon değişimini seçer. `XXCL_CAPTURE_DRAW` tamamlanan çizimler için bir alt sınır koyar. İkisi birlikte seçilirse iki sınırın da geçilmesi gerekir. `XXCL_CAPTURE_NONBLACK=1` tümü siyah görüntüleri atlar. Kayıt, tanılama paneli çizilmeden önce SDL üzerinden alınır. Başsız denemelerde `SDL_VIDEODRIVER=dummy` kullanılabilir. Yakalama sonrasında program çalışmaya devam eder.

## Geliştirme ilkeleri

- Çekirdek ve aygıt davranışlarını ortak arayüzlerde uygulayın. Oyun adına, kimliğine veya gözlenen bir komut adresine özel geçiş eklemeyin.
- Oyun dosyalarını ve kayıtları depoya eklemeyin. Entegrasyon denemelerinde ayrı bir HDD kökü kullanın.
- Türkçe ve İngilizce destek hedefini koruyun. [Mimari notu](PROJECT_ARCHITECTURE.md) bileşen sınırlarını, [devir notu](SESSION_HANDOFF.md) tekrarlanabilir kontrol adımlarını anlatır.
