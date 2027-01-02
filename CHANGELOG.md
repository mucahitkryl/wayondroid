# Değişiklik günlüğü

## Yayımlanmamış

- Android 17 hazırlığı: kurulum, EROFS sistem imajlarını ve `.apex` modüllerini root olmadan açabiliyor. Android 17 misafiri henüz açılmıyor ([durum](docs/android17-port.tr.md)).
- Android 16 misafiri (LineageOS 23.2, deneysel) Galaxy S22'de GPU açıkken ana ekrana kadar açılıyor.
- Misafirin `/system` ve `/vendor` bölümleri artık salt okunur.
- RAM sınırı isteğe bağlı ve varsayılan olarak kapalı: misafirin arka plan uygulamaları yalnızca telefonun belleği azaldığında kapatılıyor. Mevcut ortamların sınırı ortam sayfasından değiştirilebiliyor.
- Misafir, telefonun gerçek pil düzeyini ve şarj durumunu gösteriyor.
- Misafirin kendi menüsündeki Kapat ve Yeniden başlat çalışıyor. Kapanış "Shutting down" ekranında takılıyordu; artık S22'de Android 16 yaklaşık 7 saniyede kapanıyor.
- Misafirin durum çubuğu, telefonun yuvarlak köşelerinin altında kalmıyor; saat ve pil kamera deliğinin ortasıyla aynı hizada.
- Misafir, telefon ekranının hâlâ okuduğu tampona çizemiyor: ekrana GPU'da alınan kendi kopyamız veriliyor.
- Misafirin ekran birleştiricisi, uygulamalara tamponların ne zaman boşaldığını doğru bildiriyor. Bu bilgi kayboluyordu ve uygulamalar, ekranın hâlâ okuduğu görüntünün üzerine çizebiliyordu.
- HIDL ile gönderilen dosyalar, çağrı bitince alıcıda kapanıyor. Ekran hizmeti her karede birkaç dosyayı açık bırakıyordu; Galaxy S22'de 12.000'den fazlası birikmişti (sınır 32.768).
- GPU köprüsü, onu bekleyen çizim iş parçacıklarından düşük öncelikte çalışmıyor: Galaxy S22'de Ayarlar'da kaydırma yaklaşık %6 daha akıcı (120 Hz).
- Misafir ile GPU köprüsü birbirini soket mesajıyla değil, ortak bellek üzerinden uyandırıyor. Galaxy S22'de geçişler 70–78 FPS'ten 77–93 FPS'e, Ayarlar'da kaydırma 103–107'den 112–115 FPS'e çıktı (120 Hz) ve işlemci kullanımı azaldı.
- GPU sürücüsü, biten çizim işaretlerini yeniden kullanıyor; eskiden her karede yenisini açıyor ve eskileri biriktiriyordu. Galaxy S22'de ilk geçişlerde kaçan tazeleme %28–32'den %22–24'e indi (120 Hz).
- Misafirin ekran birleştiricisi uygulama açıp kapattıkça büyümüyor: ANGLE, kullandığı GPU olaylarını hiç bırakmıyordu. Galaxy S22'de bir saatlik testte bellek kullanımı 37 MB'tan 132 MB'a çıkmıştı; artık 63 uygulama açılışında 33 MB'ta sabit.
- Misafir hata ayıklama kanalından durdurulunca ekranda son kare donup kalmıyor; uygulama misafirin kapandığını gösteriyor.
- Kare hızı listesi yalnızca telefon ekranının gösterebildiği hızları sunuyor. Galaxy S22'de 90 Hz seçilince ekran 60 Hz'te çalışıyordu.
- Açılış animasyonu ağır çekimde oynamıyor: kareler, grafiğin yetişebildiği hıza seyreltiliyor.
- Misafirin sesi kısa bir gecikmede artık yaklaşık 0,3 saniye kesilmiyor: ses sunucusu akışı yeniden açtırmıyor.
- Debug APK, GPU hızlandırma kütüphanelerini (`libvine_kumquat`, `libgfxstream_backend`, `libvine_vk_gfxstream`) içeriyor. Kütüphaneler GitHub Actions'ta derleniyor.
- GPU hızlandırma, Vulkan 1.1 sürücülü Adreno telefonlarda (Galaxy S22) GPU sunucusunu çökertmiyor.
- Çekirdeği SVE sunmayan ARM64 cihazlarda Lavapipe, yazılımsal çizim için işlemci modelinden SVE türetmeden başlatılıyor.
- GitHub Actions üzerinde debug APK derlemesi, ARM64 çalışma zamanı denetimi, APK imza kontrolü, SHA-256 ve birim testleri.
- Waydroid ARM64-only Android 13 VANILLA imaj çifti için sabit kaynak özetleriyle `.vrom` hazırlama aracı.
- Yeni ROM içe aktarmalarında arşiv yapısı ve özet alanları denetleniyor. Ortam hazırlanırken her imajın SHA-256 değeri doğrulanıyor. Başarısız hazırlık daha önce oluşturulmuş ortam dizinine dokunmadan sonlanıyor.
- [Kaynak incelemesi ve Galaxy S22 test adımları](docs/android13-baseline.tr.md).
