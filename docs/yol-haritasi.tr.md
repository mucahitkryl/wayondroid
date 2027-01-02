# Yol haritası

Son güncelleme: 1 Ocak 2027.

## Hedef

Root, bootloader kilidi açma veya sistem bölümü değişikliği olmadan, telefonda gerçek bir Android'i yerel ARM64 olarak çalıştıran açık kaynaklı bir uygulama. Kullanıcı bu Android'i günlük kullanımda ana sisteminin yerine tercih edebilmeli ve üreticinin güncelleme desteği bittikten sonra da güncel sürüm alabilmeli.

İlk optimizasyon cihazı Galaxy S22 (SM-S901E, Snapdragon 8 Gen 1, Adreno 730, 8 GB RAM, Android 16). Mimari bu modele bağımlı olmamalı.

### Geliştirme ilkesi

Proje tek bir uygulamayı temel almaz. Wayondroid, Waydroid, Droidmony ve benzerlerinden işe yarayan yöntemler lisansları uygunsa alınır, yaramayanlar bırakılır. Mantığı tamamen farklı ama daha makul bir yol varsa o da denenir. Seçim alışkanlığa göre değil, cihazdaki ölçüm ve testlere göre yapılır. Öncelik S22'de iyi çalışmaktır; yapı, başka telefonlarda da denenebilecek kadar genel tutulur.

## Aşamalar

Durum, kaynak koda ve kayıtlı cihaz testlerine göre yazıldı. Bir aşama, kabul ölçütü gerçek cihazda doğrulanınca biter.

| Aşama | Durum | Kabul ölçütü |
|---|---|---|
| 1. Teknik analiz ve kurulum | Tamam | Fork, CI ve [kaynak incelemesi](android13-baseline.tr.md) hazır |
| 2. Çalışan temel sistem | Sürüyor | S22'de Android 13 tekrarlı açılışta takılmıyor; uygulama, veri kalıcılığı, ses, ağ ve ekran kilidi doğrulandı |
| 3. Android 17 misafiri | Sürüyor: imaj ve modül açma hazır, açılış denenmedi ([ayrıntılar](android17-port.tr.md)) | Gerçek Android 17 ana ekranı, dokunma ve bir uygulama çalışıyor ([Issue #2](https://github.com/mucahitkryl/wayondroid/issues/2)) |
| 4. Günlük kullanım | Küçük bir kısmı var | Ana ekran rolü, otomatik başlatma, kontrol menüsü ve ekran sabitleme çalışıyor; normal ana ekrana dönüş kolay |
| 5. Telefon ve iletişim | Başlamadı | Arama ve SMS gerçek modem üzerinden çalışıyor; misafir kapalıyken de gerçek aramalar alınıyor |
| 6. Donanım | Ses çıkışı ve pil durumu var | Her köprü kullanıcı iznine bağlı ve ayrı ayrı test edilmiş |
| 7. Veri ve güncelleme | Başlamadı | İmzalı güncelleme veriyi koruyor, başarısız olursa geri dönüyor |
| 8. Optimizasyon ve güvenlik | GPU kısmı sürüyor | Ölçülmüş performans, pil ve ısı; misafir uygulamaları birbirinin verisine erişemiyor |
| 9. Dağıtım | Başlamadı | İmzalı APK, uyumluluk tablosu ve sürüm notları GitHub Releases'ta |
| 10. Root'lu cihazlar | İleride | Root'suz sürüm oturduktan sonra, root'un sağladığı ek olanaklar için ayrı ve isteğe bağlı bir yöntem. Ön adım: bilgisayarda Linux üzerinde Waydroid ile çekirdek Binder'ını kendi Binder hizmetimizle aynı makinede karşılaştırmak. Galaxy S22'de bootloader kilidi açılamadığı için telefonda root denemesi başka bir cihaz gerektirir |

## Aşama 2'de kalanlar

- [x] Açılış, Ayarlar, dosya ve ayar kalıcılığı (yazılımsal grafik).
- [x] GPU hızlandırmayla açılış ve kaydırma. S22'de 2 GB RAM'li misafirde açılış 50,5–57,5 saniyeden 25,1–26,6 saniyeye indi, Ayarlar'da kaydırma 20–21,5 FPS'ten 51,5–54,7 FPS'e çıktı.
- [x] Grafik hizmeti takılması. GPU açıkken hizmet 90 kez başlatıldı, takılma olmadı; düzeltmesiz 60 başlatmada 4 takılma vardı.
- [x] GPU açıkken dosya ve ayar kalıcılığı (bir yeniden başlatma).
- [x] Ağ: DNS, HTTP, HTTPS ve misafir tarayıcısı.
- [x] Ana sisteme geçip dönme ve ekranı 20 saniye kilitleyip açma.
- [x] Ses çıkışı. Akış ara sıra yaklaşık 0,3 saniye kesiliyordu, düzeltildi.
- [ ] Uzun süre kapalı ekranda arka planda çalışma.
- [ ] Uzun süreli kullanım: bellek ve sıcaklık bir saatlik testte ölçüldü ([sonuçlar](android17-port.tr.md)), pil ölçümü kaldı.

## Sonraki aşamaların kapsamı

**4. Günlük kullanım.** Misafir ekranı tam ekran açılıyor, misafir uygulamalarına kısayol eklenebiliyor, koyu tema var. Eksikler: elle, otomatik ve varsayılan ana ekran (`ROLE_HOME`) başlatma seçenekleri, üç parmakla açılan kontrol menüsü ve erişilebilir alternatifi, ekran sabitleme, tekrarlanan çökmede otomatik başlatmayı durdurma, bildirim köprüsü, alarmlar, ortak pano, uyumluluk kontrolü. Arayüz metinleri kodun içinde ve yalnızca İngilizce; Türkçe için önce kaynak dosyalarına taşınmalı.

**5. Telefon ve iletişim.** Önce `ACTION_DIAL`, sonra `ROLE_DIALER`, `TelecomManager`, `InCallService` ve `ROLE_SMS`. SIM ve sinyal bilgisi, arama geçmişi, çift SIM, rehber. Acil aramalar her zaman ana sistemde kalır.

**6. Donanım.** Mikrofon, kamera, konum, sensörler, titreşim, pil, parlaklık, el feneri, Bluetooth, NFC, USB ve kullanıcı onaylı biyometri. Misafirdeki parlaklık, el feneri ve ses seviyesi ayarları telefonun gerçek donanımını kontrol etmeli. Telefonun ses tuşları misafirin sesini zaten kontrol ediyor.

Kamera için ön inceleme: Galaxy S22 normal uygulamalara arka kamerayı 0,6–10x yakınlaştırma, RAW, elle ayar, optik sabitleme ve yüksek hızlı video ile sunuyor; üretici uzantıları (CameraX Extensions) da açık görünüyor. Plan: (a) telefonun kendi kamera uygulamasını misafirden açıp çekilen dosyayı misafire vermek, (b) telefonun bildirdiği özellikleri misafire Camera2 olarak aktarmak, (c) gece ve portre gibi uzantıları eklemek. Hangi uzantıların kullanılabildiği henüz denenmedi.

**7. Veri ve güncelleme.** Yedekleme, anlık görüntü (bugün yalnızca eski root motorunda var), ortam dışa ve içe aktarma, duraklatılabilir imaj indirme. A/B benzeri imaj yuvaları, tam ve artımlı imzalı güncellemeler, kararlı, beta ve deneysel kanallar, ana sürüm geçişinde veri koruma.

**8. Optimizasyon ve güvenlik.** Misafir uygulamaları bugün aynı ana uygulama UID'si altında çalışıyor, bu yüzden çekirdek birbirlerinden ayırmıyor. Hassas donanım köprüleri ve sürüm duyurusu bu sorun çözülmeden yapılmamalı. Ayrıca performans profilleri, 90/120 Hz, güvenli mod, performans paneli, Mali ve diğer GPU'lar. Telefon ısı uyarısı verdiğinde (`PowerManager` ısı durumu) misafirin kare hızı ve arka plan yükü azaltılır: S22'de "ciddi" durumda yazılımsal grafik yaklaşık 13 FPS'ten 4-5 FPS'e düştü.

## Değişmeyen kurallar

- Ana sistemin güvenliği, kilit ekranı ve acil arama mekanizması korunur.
- Play Integrity, biyometri, donanım doğrulaması veya cihaz kimliği taklit edilmez.
- Google'ın kapalı bileşenleri dağıtılmaz; hesapsız saf AOSP seçeneği kalır.
- Veri izinsiz toplanmaz veya dışarı gönderilmez; veri silen işlemler önce onay ister.
- Ölçülmemiş performans, test edilmemiş özellik çalışıyor diye yazılmaz.
- Misafir güncellemeleri ana cihazın çekirdek, modem ve sürücü açıklarını gidermez. Yalıtım doğrulanana kadar bankacılık gibi hassas işlemler için güvenli olduğu söylenmez.
- GPL-3.0 ve diğer bileşenlerin lisanslarına uyulur. Droidmony AGPL-3.0'dır; kodu alınmadan önce lisans ayrıca değerlendirilir.
