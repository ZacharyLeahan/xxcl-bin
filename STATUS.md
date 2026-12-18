# XXCL geliştirme durumu

## 18 Aralık 2026

İlk gerçek oyun görüntüsüne ulaşıldı. *Sega GT 2002* Avrupa sürümü, çıkarılmış DVD dizini ve boş geçici HDD ile başlatıldı. SEGA, WOW Entertainment, Sofdec/ADX ekranları, hareketli giriş videosu ve **PRESS START BUTTON** başlık ekranı görüldü. Oyun video dosyasını kendi okuyor ve çözüyor. XXCL oyunun GPU komutlarını yürütüyor.

Üç bağımsız koşuda başlık ekranı 7.250, 7.370 ve 7.401 numaralı tampon değişimlerinde SDL'den geri okundu. Bunlar 640 × 480 boyutunda ekran kayıtları. Belirli bir sahnenin kare numarası çalışma hızına göre değişiyor. Örnek disk, kayıtlar ve ekran görüntüleri kaynak ağacına dahil edilmiyor.

## Doğrulama

- Debug ve RelWithDebInfo ile 13/13 CTest hedefi geçti. Çekirdek, dosya sistemi, bellek, DSP, MMIO, PFIFO ve görüntü testleri çalışıyor. Python 3 varsa iki uçtan uca test de ekleniyor.
- `first_frame` bağımsız bir XBE üretiyor. x86 kodu FIFO'yu kuruyor, renkli alanları çiziyor ve GET'i bekliyor. SDL'den okunan tüm 307.200 piksel beklenen görüntüyle karşılaştırılıyor.
- `loader_contract` perakende ve hata ayıklama başlıklarını, büyük içe aktarma tablolarını ve hatalı bölüm sınırlarını sınayıp geçersiz girdilerin kontrollü olarak reddedildiğini kontrol ediyor.
- Kısa açılışlar farklı süreç adres yerleşimleriyle tekrarlandı. Bir uzun denemede tampon değişimleri sürerken ilk video başlamadı. Sonraki 14 başarılı başlatmada ilk 120 tampon değişimi boyunca çoklu çizim görüldü. Aralıklı takılmanın nedeni hâlâ araştırılıyor.

## Sınırlar

- Geometrik çizim şu anda hazır ekran koordinatlı dikdörtgenleri, doku örneklemeyi ve belirli karıştırma işlemlerini kapsıyor. Başlıktan sonraki otomatik demo, 128 × 128 R5G6B5/Z16 yüzey ve ışık ayarlarından sonra indeksli üçgen şeritleri gönderiyor. Genel 3B çizici eksik. GET desteği eksik `ARRAY_ELEMENT16` paketinde kalıyor. Örnek paket başlığı `0x41BC1800`.
- Bazı uzun koşularda başlıktan sonraki geçişte DSOUND içinde boş nesne erişimi gözlendi. Bu hatayı atlayan bir yama yok.
- GP DSP eski `P[0x072]` engelini geçti. Son izde `P[0x174] = 0x0CC4A0` henüz desteklenmiyordu. Duyulabilir ses çıkışı yok.
- Başlık ekranı, oyun menüsü veya yarışın kontrol edilebildiğini kanıtlamıyor. USB kumanda aktarımı sıradaki iş.

[Kullanım](README.md) · [Mimari](PROJECT_ARCHITECTURE.md) · [Devir notu](SESSION_HANDOFF.md)

30 Ekim 2026 ve öncesindeki ayrıntılı araştırma geçmişi Git'teki `6a7a27b` sürümünde bulunuyor.
