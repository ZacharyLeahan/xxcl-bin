---
name: unslop
description: "LoC için yeni veya mevcut Godot menüsü, HUD, harita etiketi, panel, tema ve arayüz incelemesinde uygula. Metin taşması, odak, görsel hiyerarşi ve yerleşim değişikliklerini kapsar."
license: CC-BY-4.0
---

# Unslop · Lords of Countries

[Damir Sokolovsky (@heydamir)](https://x.com/heydamir) tarafından oluşturulan [Unslop](https://github.com/heydamir/unslop) rehberinin [896748a sürümünden](https://github.com/heydamir/unslop/blob/896748a3220f50b16070b065941d9abba9e9b4f3/skills/unslop/SKILL.md) Türkçe ve Godot için kısaltılmış uyarlama. [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/). Web, görsel üretimi ve video adımları çıkarıldı. LoC yerleşim ve doğrulama örnekleri eklendi.

## Ekranın görevini belirle

Oyuncunun önce hangi bilgiyi okuyacağını ve hangi kararı vereceğini belirle. Mevcut sahne, tema, görünümü kuran GDScript ve çevirileri birlikte incele. Varsa aynı sürüme ait görüntüden yararlan. [Kota kuralını](../../../GPT.md#4-doğrulama-ve-kota) uygula. İşlevsel testleri gerektiğinde çalıştır. Görsel test, yeni ekran görüntüsü veya video için kullanıcı o görevde zaten istemediyse önce onay al.

Önce gözlenen sorunu ve yerini yaz. Örneğin ülke adı daraldığında hangi Control kesiyor, ordu paneli açıldığında hangi ipucu örtülüyor? Görüntü yoksa olası taşmayı risk olarak belirt. Sorunsuz alanları koru.

## Sırayla gözden geçir

1. **Boşluk ve hizalama.** Ortak tema ölçülerini, Container ayrımlarını, kenar boşluklarını ve minimum boyutları izle. İkon, etiket ve sayıları kendi sütunlarında hizala.
2. **Renk ve simge.** Haritadaki ülke renkleriyle yarışmayan yüzeyler kullan. Vurguyu seçime ve öncelikli eyleme ayır. Seçili, odaklı ve devre dışı durumları yalnız renkle anlatma. Mevcut simge ailesini ve dönem üslubunu koru.
3. **Metin ve sayı.** TR ve EN için en uzun ülke adı, büyük bakiye, eksi değer ve birim etiketini düşün. Kısaltma gerekiyorsa tam metne erişim sağla. Gelir ile mevcut bakiyeyi ayırt et.
4. **Yerleşim.** Üst şerit, açık yan panel, sağ liste, sol alt ipuçları ve Rocket Deck için kalan alanı birlikte hesapla. En küçük ve en büyük desteklenen arayüz ölçeğinde taşma, odak sırası ve haritaya sızan tıklama riskini denetle.
5. **Ayrıntı ve hareket.** Mevcut Theme ve StyleBox kaynaklarını yeniden kullan. Geçişler durumu açıklasın. Animasyon süresi simülasyonun kararlarını etkilemesin.

## Teslimden önce

Değişikliği oyuncunun yapacağı işlemle ilişkilendir. Görsel düzeltmenin seçim, kamera, zaman veya emir davranışını istemeden değiştirmediğini kod üzerinden kontrol et. Statik bulgularla gerçekten görüntülenmiş sonuçları ayır. Görsel test onaylandıysa aynı çözünürlük, dil ve ölçekle önce ve sonra karşılaştırması yap.
