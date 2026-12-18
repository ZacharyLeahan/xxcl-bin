# XXCL oturum devri

Güncel hedef, doğrulanan başlık ekranından kontrol edilebilir bir menüye ilerlemek. Kullanıcı kararları kendiliğinden alarak ilerlemeyi, sade Türkçe açıklamaları ve modüler, genel çözümleri tercih ediyor. Önce `git status --short --branch` ve `git log -5 --oneline` ile mevcut durumu kontrol edin.

## Tekrarlama

[README](README.md) derleme ve bağımsız XBE denemesini anlatıyor. `ctest --test-dir xbe-inspect/build --output-on-failure` ile testleri çalıştırın. Entegrasyon için yalnızca güvenilir yerel XBE kullanın.

```bash
XBE="/path/to/game/default.xbe"
HDD="$(mktemp -d /tmp/xxcl-guest.XXXXXX)"
SDL_VIDEODRIVER=dummy XXCL_CAPTURE_NONBLACK=1 \
  XXCL_CAPTURE_DRAW=19600 XXCL_CAPTURE_FRAME="$HDD/title.bmp" \
  timeout -k 3s 270s ./xxcl "$XBE" --run \
  --dvd-root "$(dirname "$XBE")" --hdd-root "$HDD" >"$HDD/session.log" 2>&1
grep -E 'Captured|blocked|draws=|CRASH|UNIMPLEMENTED' "$HDD/session.log" | tail -12
```

Bu örnekteki çizim sayısı *Sega GT 2002* Avrupa sürümünün girişinden sonraki görüntüyü hedefliyor. Tam zamanı garanti etmez. Yakalama yürütmeyi sonlandırmaz. `timeout` dönüşü 124 olduğunda günlük ve görüntüyü ayrıca inceleyin. `XXCL_CAPTURE_FLIP=55` ile, çizim sınırını kaldırarak daha kısa bir açılış denemesi yapılabilir.

## Sıradaki adımlar

1. USB0 OHCI denetleyicisinin HCCA adresi, IRQ1 bağlantısı ve kontrol listesi gerçek açılışta yazılıyor. Kumanda için kök port değişimi, cihaz tanımlayıcıları, aktarım tamamlama ve giriş raporlarını bağımsız testlerle doğrulayın.
2. Otomatik demo çizimleri için `SET_TEXTURE_MATRIX_ENABLE`, ışık ayarları, vertex dizileri ve `ARRAY_ELEMENT16` zincirini izleyin. Geometri ve kamera dönüşümü uygulanmadan çizimi tamamlanmış saymayın.
3. DSP çalışmasını `P[0x174]` ve çevresindeki komutlardan başlayarak inceleyin. Ses durumunu veya CPU bekleme işaretlerini elle değiştirmeyin.

## Değişmezler

- Oyun adına, kimliğine, dosya adına veya gözlenen komut adresine özel davranış eklemeyin.
- Çekirdek dış arayüzünde veri ihracı ile işlev ihracını ayırın. Xbox çağrı düzenini koruyun.
- DMA hedeflerini işlemden önce doğrulayın. GET yalnızca işlenen komutla ilerler.
- SDL ve görüntü okuma ana iş parçacığında kalır. Tanılama katmanını konuk görüntüsüne eklemeyin.
- Entegrasyon denemelerinde ayrı HDD kullanın. Oyun dosyalarını, kayıtları ve bellek dökümlerini Git'e eklemeyin.
- [Durum notu](STATUS.md) ölçümleri ve açık sorunları, [mimari notu](PROJECT_ARCHITECTURE.md) modül sınırlarını içeriyor.
