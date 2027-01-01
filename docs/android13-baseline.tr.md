# Rootsuz Android 13 doğrulaması

Projenin hedefi ve sıralı aşamaları: [Yol haritası](yol-haritasi.tr.md).

## Kaynak incelemesi

Wayondroid tabanı `99f64b19a62500f03ee3b82175fe06ebcf54299c`. Upstream, Galaxy S24 Exynos üzerinde Android 17 ana sisteminde LineageOS 20 (Android 13) misafirini açtığını bildiriyor. Samsung Galaxy S22 SM-S901E, Android 16, Snapdragon 8 Gen 1, Adreno 730 ve 8 GB RAM ilk fiziksel test hedefi. Uygulamanın `compileSdk = 37` ve `targetSdk = 37` değerleri ana sistem APK’sına ait. [Wayondroid kaynak ve test kapsamı](https://github.com/yoro1836/wayondroid/tree/99f64b19a62500f03ee3b82175fe06ebcf54299c)

| Katman | Kaynakta görülen uygulama |
| --- | --- |
| Açılış | `VineVMManager` ramdisksiz imajı rootsuz yardımcıya yönlendirir. `rootless_prep.cpp` ext4 imajlarını açar ve misafir yapılandırmasını hazırlar. `rootless_instance.cpp` gerçek ARM64 `init`, `zygote64`, `system_server`, SurfaceFlinger ve uygulamaları başlatan süreç ağacını yönetir. Misafir `init`, `sys.boot_completed=1` olduğunda açılış işaretini yazar. |
| Çalışma zamanı | `tawcroot/src/filter.c` ve `handler.c` seçilen çağrıları seccomp/SIGSYS ile çalışma zamanına yönlendirir. Yol çözümleme, sanal UID, bağlama tablosu ve cihaz arayüzleri kullanıcı alanında yürütülür. |
| Binder | `tawcroot/src/binder.c` ve `tawcroot/binderd/` Binder, HwBinder ve VndBinder işlevlerini Unix soketleri, paylaşılan bellek ve dosya tanıtıcısı aktarımı üzerinden karşılar. Android 17 için kullanılan ioctl ve işlem davranışları yeni misafir sürümüyle doğrulanacak. |
| Grafik ve girdi | Waydroid composer, `vine_wl` sunucusuna bağlanır. İlk cihaz testi yazılımsal yol ile yapılacak. Ayrı GPU bileşenleri hazırlandığında gfxstream, Vulkan ve `AHardwareBuffer` üzerinden SurfaceControl aktarımı için mevcut kod kullanılabilir. Adreno 730 desteği ve kare hızı cihaz üzerinde ölçüm bekliyor. |
| Donanım | Kaynakta Wayland üzerinden dokunma ve tuş, PulseAudio/AAudio üzerinden ses yolu ve ana bağlantı üzerinden IP trafiği bulunuyor. Telefon, SIM/SMS, kamera, konum ve sensörler için misafirden ana sisteme izin denetimli köprüler sonraki aşamalarda geliştirilecek. |

Droidmony incelemesi `c97ff10ee431d954cc7968002802d55186cb16ea` sürümüne dayanıyor. HarmonyOS süreçleri yerel çalışıyor. Bazı sistem çağrıları misafir libc üzerinden, diğerleri seccomp ile yönlendiriliyor. Paylaşılan bellekli Binder kuyrukları, AAudio tampon yönetimi ve görünmeyen misafir için çizim zamanlamasını durdurma ölçülebilecek optimizasyonlar. Turnip ve PanVK donanıma göre seçiliyor. Kamera, konum ve sensör köprüleri ayrı sürücülerden ana Android API’lerine ulaşıyor. Droidmony AGPL-3.0 lisanslı. Bu prototip Wayondroid’in GPL-3.0 koduna ve mevcut bağımlılıklarına dayanıyor. [Droidmony mimarisi](https://github.com/NarYuki/Droidmony/blob/c97ff10ee431d954cc7968002802d55186cb16ea/docs/how-it-works.md), [Droidmony bileşen lisansları](https://github.com/NarYuki/Droidmony/blob/c97ff10ee431d954cc7968002802d55186cb16ea/THIRD_PARTY.md)

## İzolasyon, Android 17 ve güncellemeler

- Misafir süreçler aynı gerçek ana UID’yi paylaşır. Sanal dosya sahipliği tek başına çekirdek seviyesinde izolasyon sağlamaz. İlk testlerde yalnızca doğrulanmış imaj ve zararsız yerel test uygulamaları kullanın. Güvenilmeyen uygulamalar ve hassas donanım köprüleri için çekirdek tarafından uygulanan erişim sınırı gerekli. Belgelenmiş `isolatedProcess` ile dosya tanıtıcısı aracılığıyla aktarım, yerel mimarinin izin verdiği ölçüde araştırılacak. [Android uygulama sandbox’ı](https://source.android.com/docs/security/app-sandbox)
- Android 17 portu, ARM64 AOSP sistem ve vendor çiftini seçip APEX/ART, VINTF, composer ve Binder uyumunu doğrulamayı gerektirir. Android 13 açılış hazırlığı ayrı tutulacak. Android 17 kabulü için gerçek ana ekran, görüntü, dokunma ve bir misafir uygulamasının açılışı gözlenmeli. [Android 17 ve AOSP kaynağı](https://developer.android.com/blog/posts/android-17-is-here), [APEX](https://source.android.com/docs/core/ota/apex), [VINTF](https://source.android.com/docs/core/architecture/vintf)
- İmzalı güncelleme için uyumlu sistem ve vendor çifti etkin olmayan bir yuvada doğrulanmalı. Etkinleştirme sağlık kontrolü ve veri şemasıyla uyumlu bir geri dönüş noktası gerektirir. İlk imaj paketleri bütünlük kontrolü içerir. Upstream hazırlık, mevcut imaj değiştiğinde veriyi koruma garantisi vermez. Misafir güncellemeleri ana cihazın çekirdek, modem ve donanım sürücüsü açıklarını gidermez. [AOSP sistem ve çekirdek güvenliği](https://source.android.com/docs/security/overview/kernel-security)

## Derleme ve imaj kurulumu

Linux x86_64 ortamında JDK 17, Android SDK Platform 37.0, NDK `28.2.13676358` ve CMake `3.22.1` kullanılır. GitHub Actions debug APK, APK SHA-256 ve birim test çıktısı üretir. Actions APK’sı `com.hexadecinull.vineos.debug.ci` kimliğiyle yerel `com.hexadecinull.vineos.debug` sürümünün yanına kurulabilir. Yerel Linux ortamında SDK kurulduktan sonra `./gradlew :app:assembleDebug :app:testDebugUnitTest` çalıştırılabilir. Upstream `tawcroot/build.sh` Linux NDK araç dizinini bekler. Windows için Linux CI veya Linux geliştirme ortamı kullanılabilir.

Android 13 eşlemesi 27 Eylül 2026 VANILLA sistemini ve 22 Ekim 2026 MAINLINE vendor imajını kullanır. Paketleyici iki arşivi resmî katalogdaki sabit SHA-256 değerlerine göre doğrular. İndirilen arşivler toplam 810.366.568 bayt. Oluşturulan `.vrom` 1.868.849.879 bayt. Telefonda `.vrom`, çıkarılan imajlar ve açılışta oluşturulan dosyalar ayrı yer kaplar. [Waydroid sistem kataloğu](https://ota.waydro.id/system/lineage/waydroid_arm64_only/VANILLA.json), [Waydroid vendor kataloğu](https://ota.waydro.id/vendor/waydroid_arm64_only/MAINLINE.json)

```sh
python3 rom/prepare_waydroid13.py \
  lineage-20.0-20260927-VANILLA-waydroid_arm64_only-system.zip \
  lineage-20.0-20261022-MAINLINE-waydroid_arm64_only-vendor.zip \
  waydroid-lineage20-arm64.vrom
```

Kendi uyumlu imajınız için `rom/package_vrom.py` kullanılabilir. Yeni paketler her imaj için bir SHA-256 değeri taşımalı. Uygulama arşiv yapısını içe aktarırken, imaj özetlerini ise ortamı oluştururken doğrular. Gömülü özetler yayıncı kimliğini doğrulamaz. Bu test ROM’u APK’dan ayrı tutulur.

## Galaxy S22 cihaz kabul testi

1. Test APK’sının SHA-256 değerini CI dosyasıyla karşılaştırın. `adb devices -l` ile cihazı doğrulayıp `adb install -r app-debug.apk` komutunu çalıştırın.
2. **ROMs** bölümünden `.vrom` dosyasını seçip yeni bir örnek oluşturun. İlk denemede GPU hızlandırmayı kapalı tutun. Telefonun mevcut kilit ve güç ayarlarıyla başlayın. Bir hata oluşursa uygulamadaki tanılama çıktısını kaydedin.
3. İlk ve sonraki açılışları ayrı zamanlayın. Uygulamada durumun `Running` olduğunu doğrulayın. Misafir **Settings → About phone** ekranında Android 13 sürümünü, ikinci bir misafir uygulamasında dokunma ve geri gezinmeyi kontrol edin. Misafirin ağ ve ses çıkışını ayrı deneyin.
4. Misafir çalışırken gerçek ekranı kilitleyip açın. Ana sisteme dönüp misafiri tekrar açın. Misafirde bir yerel ayar değiştirin, misafiri durdurup başlatın ve ayarın korunduğunu doğrulayın.
5. Cihaz modelini, ana Android sürümünü, APK ve ROM özetlerini, boş depolamayı ve her adımın sonucunu kaydedin. `adb shell dumpsys meminfo com.hexadecinull.vineos.debug.ci` Actions sürümünün ana uygulama bellek ölçümüne, `adb shell dumpsys thermalservice` termal durum ölçümüne yardımcı olur. Kare hızı, CPU/GPU ve pil karşılaştırmalarında aynı iş yüküyle ayrı Perfetto ölçümleri alın.

| Cihaz | Ana sistem | Misafir | Durum |
| --- | --- | --- | --- |
| Galaxy S24, Exynos 2400 | Android 17 | Android 13 | Upstream açılış bildirimi |
| Galaxy S22 SM-S901E, Snapdragon 8 Gen 1 | Android 16 | Android 13 | SVE düzeltmesiyle fiziksel açılış, Ayarlar ve yeniden başlatma sonrası dosya ve ayar kalıcılığı doğrulandı. Bir yeniden başlatma denemesi grafik hizmetini bekledi, normal tekrar tamamlandı. |
| Diğer Qualcomm, MediaTek ve Exynos cihazlar | Cihaza bağlı | Android 13 | Bu fork için fiziksel cihaz testi bekliyor |

Kabul için gerçek misafir ana ekranı, `sys.boot_completed`, ikinci bir misafir uygulaması, yeniden başlatma sonrası veri kalıcılığı ve ana cihazın kullanılabilirliği doğrulanmalı.
