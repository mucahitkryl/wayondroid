# Android 17 misafiri

Son güncelleme: 1 Ocak 2027. İlgili iş: [Issue #2](https://github.com/mucahitkryl/wayondroid/issues/2).

Android 17 misafiri henüz açılmadı. Hazır bir ARM64 imajı Aralık 2026 sonunda yayımlandı, sırada onu denemek var. Aynı düzeni kullanan **Android 16 ARM64 imajı Galaxy S22'de root olmadan açılıyor**: ana ekran, Ayarlar ve internet çalışıyor. Bu belge eldeki imajları, motorda gereken değişiklikleri ve seçilen yolu anlatır.

## İmaj kaynakları

| Kaynak | Android | ARM64 | Değerlendirme |
|---|---|---|---|
| Resmî Waydroid OTA | 13 | Var | Bugün kullandığımız imaj |
| Resmî Waydroid kaynağı, `dev/lineage-23.2` | 16 | `waydroid_arm64_only` hedefi var | Hazır imaj yayımlanmıyor |
| WayDroid-ATV kaynağı, `lineage-24.0` | 17 | `waydroid_arm64_only` hedefi var | Hazır imajlar yalnızca x86_64; ARM64 kendimiz derlenmeli |
| [webOS-ports sürümleri](https://github.com/webOS-ports/waydroid-images/releases), 30 Aralık 2026 | 17 (LineageOS 24.2) | `waydroid_arm64_only` var (sistem 934 MB, vendor 91 MB, zip) | Google'sız ve Google'lı; test anahtarlarıyla imzalı userdebug derlemesi. Henüz denenmedi |
| active-esl sürümü, 14 Eylül 2026 | 16 | Var (sistem 1,2 GB, vendor 88 MB) | i.MX8MM kartı için 2 GB RAM'e ayarlı "integration" derlemesi; yalnızca geliştirmede ara basamak |
| Google GSI | 17 | Var | Koşulları yalnızca uyumluluk testine izin veriyor, dağıtılamaz; vendor bölümü yok |
| redroid | 16 | Var | Çekirdek binder'ı bekleyen kapsayıcı imajı; grafik yolu bizimkinden farklı |

**Karar:** Dağıtılacak misafir, LineageOS 24 ve açık Waydroid kaynaklarından kendi derlememiz olacak. Motor değişiklikleri bu derlemeyi beklemeden, hazır Android 16 ARM64 imajıyla denenebilir: modül, dosya sistemi ve başlatma düzeni Android 17 ile büyük ölçüde aynı.

Tam derleme için yaklaşık 300-400 GB boş SSD ve 32-64 GB RAM gerekiyor. Geliştirme bilgisayarında 23,7 GB RAM var ve WSL kurulu değil; GitHub'ın ücretsiz makineleri de yetmiyor.

## Motorda gerekenler

| Parça | Android 13 imajı | Android 16/17 | Durum |
|---|---|---|---|
| Sistem imajı | ext4 | EROFS, LZ4 | Yapıldı: `rootless/erofs_extract.c` |
| Modüller (APEX) | Açılmış klasör | `.apex` dosyası; apexd loop ve device-mapper ile bağlıyor | Açma yapıldı: `rootless/rootless_apex.cpp` |
| apexd | Gerekmiyor | init `apexd.status` bekliyor; linkerconfig `/apex/apex-info-list.xml` okuyor; PackageManager `apexservice` çağırıyor | Yapıldı: modüller `/system/vine_apex` altına açılıyor, `vine_apex_mount` bunu `/apex` olarak bağlıyor, `vine_apexd` `apexservice`'i sunuyor |
| Binder | Var | Dondurma komutları (`BINDER_FREEZE`, `BC_REQUEST_FREEZE_NOTIFICATION` ve yanıtları) yok | Yapılacak; Android 16 bunlarsız açılıyor |
| BPF | Gerekmiyor | `netbpfload`, netd ve ağ modülü bekliyor | Yapıldı: `vine_bpf_maps` imajın `.o` dosyalarındaki haritaları dosya olarak kuruyor, tawcroot `bpf(2)` harita komutlarını bunların üzerinde yürütüyor. Programlar yüklenmiyor: uygulama başına ağ sayacı ve ağ kısıtlaması çalışmaz |
| Grafik | HWC 2.1, `vine` gralloc | Aynı yol çalışıyor; imajda yazılımsal Vulkan sürücüsü yok | GPU açıkken çalışıyor. GPU kütüphanesi için `05-promoted-command-names.patch` gerekli. GPU'suz kip için kendi Lavapipe derlememiz gerekecek |
| lmkd, vold araya girme | Android 13 arayüzü | Açılışı engellemiyor | Ayrıntılı incelenecek |
| `rootless_prep` ayarları | LineageOS 20'ye göre | Ek ayarlar gerekti (aşağıda) | Android 16 için yapıldı |

## Android 16 açılışında aşılan engeller

- **Bağlama ad alanları:** init, önyükleme ve asıl ad alanının farklı kimlikte olmasını bekliyor. Aynı görününce netd hiç başlamıyordu.
- **Salt okunur bölümler:** Android 14'ten beri yazılabilir APK ve DEX dosyaları yüklenmiyor. `/system`, `/vendor` ve `/apex` artık misafire salt okunur bağlanıyor, Android 13'te de.
- **Yeni sistem çağrıları:** `epoll_pwait2`, sahte ağda `writev` ve XFRM soketi.
- **init hizmetleri:** ueventd ve imajın bpfloader'ı yerine bizimkiler geçiyor; tuş birleşimi dinleyen hizmetlerin `keycodes` satırları siliniyor, çünkü init giriş borularında takılıyordu.
- **Grafik:** Adreno'da karşılığı olmayan BGRA tamponları reddediliyor; Vulkan 1.1 sürücüsünde çekirdek adı bulunmayan komutlar KHR/EXT adıyla aranıyor.
- **Düşük bellek kipi:** İmaj 2 GB'lık kart için hazırlanmış. RAM sınırı yoksa veya en az 2 GB ise kapatılıyor; açıkken SystemUI çöküyordu.

Bilinen eksikler: `wpa_supplicant` ve `mdnsd`, 1024'ün üzerindeki dosya numaralarında kapanıyor; `iptables-restore` çağrıları başarısız olup açılışı birkaç saniye uzatıyor.

## Doğrulananlar

Galaxy S22'de Android 16 imajı (LineageOS 23.2), GPU açık: `boot_completed=1`, kurulum ekranı, ana ekran, Ayarlar, DNS ve HTTPS. Dokunma, ses çıkışı (440 Hz, kesintisiz) ve yeniden başlatma sonrası veri kalıcılığı da doğrulandı. Uzun süreli kullanım henüz denenmedi. Aynı sürümle Android 13 hem GPU hem yazılımsal grafikle açıldı.

Ayarlar'da kaydırma, 120 Hz, telefon "orta" ısı durumunda: GPU köprüsünün önceliği (nice) 0 iken 91–95 FPS, -10 iken 97–100 FPS (açılışın hemen ardındaki tur dışında, ayar başına en az üç tur). Köprü varsayılan öncelikteydi; onu `sched_yield()` ile dönerek bekleyen çizim iş parçacıkları ise -4 ve daha yüksekte. Binder ve ekran süreçlerini de yükseltmek oynaklığın üzerinde bir kazanç göstermedi. Daha önce burada duraklama diye yazılan 40–60 ms'lik boşluklar kaydırma hareketlerinin arasındaki durma anlarıydı: bir saniyelik kesintisiz sürüklemelerde en uzun aralık 28 ms, 40 ms'yi aşan yok. 120 FPS'e ulaşılamıyor; çizim iş parçacığı süresinin büyük bölümünü GPU köprüsünü bekleyerek geçiriyor.

Geçişler (uygulama açma ve kapama, son uygulamalar, bildirim paneli) kaydırmadan daha düzensiz. GPU bir kareyi 3–5 ms'de bitiriyor; uygulamanın çizim iş parçacığı ise kare başına yaklaşık 11–12 ms harcıyor, 120 Hz'in bütçesi 8,3 ms. Sonuç: 120 Hz'te geçiş karelerinin %32–41'i, 60 Hz'te %8–10'u bir tazelemeyi kaçırıyor. Denenip elenenler:

- Köprünün uyumadan önceki 30 denemelik beklemesi: 1000'e çıkınca ana ekranda kaydırma 88'den 75 FPS'e düştü, 2'ye inince 85 oldu. Özgün değer kaldı.
- Orta çekirdekleri hızlandırmak geçişleri düzeltmedi. Android'in performans ipucu arayüzünü (`PerformanceHintManager`) S22 desteklemiyor.
- 90 ve 96 Hz: misafir daha düzenli çiziyor, ama S22 ekranı iki istekte de 60 Hz'te çalışıyor. 96 Hz'i `preferredDisplayModeId` ile istemek ekranı 24 Hz'te bıraktı. Bu yüzden iki seçenek de S22'de sunulmuyor.

Köprü trafiği sayıldı: uygulamanın her karesine 25–34 uyandırma mesajı düşüyordu. Hepsi kumquat'ın tek iş parçacıklı soketinden geçiyordu ve misafir yanıtları `sched_yield()` ile dönerek bekliyordu. Artık iki taraf birbirini ortak bellekteki futex ile uyandırıyor; misafir bunu yalnızca sunucu uyuyorsa yapıyor (gfxstream ve mesa yamaları 06). Aynı telefonda eski, yeni, eski, yeni sırasıyla, 120 Hz (eski 4, yeni 6 tur):

| | Eski | Yeni |
|---|---|---|
| Geçişler, FPS | 70–78 | 77–93 |
| Geçişlerde kaçan tazeleme | %33–47 | %20–29 |
| Ayarlar'da kaydırma, FPS | 103–107 | 112–115 |
| Kaydırırken misafirin işlemci kullanımı (çekirdek) | 3,8 | 3,3–3,5 |
| Ana ekranda sayfa kaydırma, FPS | 80–94 | 94–99 (bir tur 76) |

Geçişler hâlâ tam akıcı değil. Uygulama her karede yaklaşık 8 kez sunucunun yanıtını bekliyordu (286 karede 2310 yanıt). Mesa yaması 07 bunları azaltmak için yazıldı; yeni yanıt sayısı henüz ölçülmedi. 120 Hz'te, tur başına iki ölçüm:

| | Eski sürücü (4 tur) | Yama 07 (3 tur) |
|---|---|---|
| Geçişler, FPS | 81–92 | 83–93 |
| Geçişlerde kaçan tazeleme, turun ilk ölçümü | %28–32 | %22–24 |
| Geçişlerde kaçan tazeleme, ikinci ölçümü | %21–25 | %21 |
| Ana ekranda sayfa kaydırma, FPS | 92–102 | 98–100 (bir ölçüm 63) |
| Ayarlar'da kaydırma, FPS | 109–117 | 110–116 |
| Kaydırırken misafirin işlemci kullanımı (çekirdek) | 3,3–3,8 | 3,1–3,3 |

Kazanç küçük: her turun ilk geçişlerinde daha az kare kaçıyor, kaydırma hızı aynı. 63 FPS'lik tek ölçüm açılıştan hemen sonraydı; sonraki iki turda tekrarlanmadı, nedeni bilinmiyor. GPU köprüsünün açık "çizim bitti" dosyaları ise artık birikmiyor: birkaç kaydırmada eski sürücüyle 160'tan 444'e çıkarken yamayla 11–13'te kalıyor.

Yamanın ilk hali kaydırmayı 99–100 FPS'e düşürdü: düzelen bekleme, her gönderimden önce başka sürecin GPU işini işlemcide bekletiyordu. Son hali bu beklemeyi yapmıyor (eski sürücü de bir hata yüzünden yapmıyordu). Sıradaki aday, beklemeyi sunucuda GPU'ya bırakmak.

Misafirin GPU sürücüsü "çizim bitti" işaretlerini eventfd olarak veriyor. Çekirdek bunları birleştiremediği için (`SYNC_IOC_MERGE`) SurfaceFlinger'ın tampon bırakma işaretleri kayboluyordu; motor artık birleştirmeyi kendisi yapıyor (`tawcroot/src/syscalls_fd.c`). Bu, kaydırırken görülen kararmayı tek başına gidermedi. Telefon tarafında da tamponlar ekran bırakmadan geri veriliyordu (bir ölçümde 1100 karenin 262'sinde, ortalama 3,1 ms, en çok 11,6 ms erken); artık bırakma işareti bekleniyor. Bu da yetmedi: misafirin ekran sürücüsü (Waydroid hwcomposer) bırakma işaretini hiç dinlemiyor ve tamponu iki kare sonra yeniden kullanıyor. Yaklaşık 1200 karenin 12'sinde telefon ekranı bırakmadan üzerine yazıldığı ölçüldü. Artık ekrana GPU'da alınan kendi kopyamız veriliyor (`display/frame_copier.cpp`); aynı ölçümde üzerine yazılan kare 0, kopya ortalama 0,7 ms. Ekran kaydı kararmayı göstermediği için sonuç ancak gözle doğrulanabilir.


Galaxy S22'de, kurulu paketlere dokunmadan, geçici bir klasörde:

- Android 17 emülatör imajının (x86_64, EROFS) sistem ve vendor bölümleri yaklaşık 3 saniyede çıkarıldı. İçindeki 38 modülün hepsi açıldı. Çıkan 160 APK, JAR ve APEX ile modüllerin içindeki 102 APK ve JAR arşiv denetiminden (CRC) geçti.
- Telefonun kendi 39 modülü açıldı, dördü sıkıştırılmış (`.capex`). Telefonun fabrika sürümünü kullandığı 16 modülün okunabilen dosyaları, Android'in bağladığıyla aynı. Diğer 23 modül telefonda güncellendiği için karşılaştırılamadı.

Android 17 için bunlar yalnızca imajın doğru açıldığını gösterir. x86_64 imaj telefonda çalıştırılamaz; açılış ancak bir ARM64 imajla denenebilir.

## Uzun kullanım testi

Galaxy S22'de Android 16, 50 dakika boyunca yedi uygulama arasında gezildi (376 açılış), ardından 10 dakika ana ekranda bekletildi. Telefon USB'ye bağlıydı; pil tüketimi bu yüzden ölçülemedi.

- **Kararlılık:** Takılma olmadı, hiçbir Android süreci yeniden başlamadı. Yalnızca bilinen `wpa_supplicant` çökmesi görüldü.
- **Isı:** En çok 30,4 °C, ısı yavaşlatması yok.
- **Kaydırma:** 89–105 FPS, süreyle düşmedi (ilk ölçüm 103, son ölçüm 100).
- **Açık dosyalar:** Misafirin toplamı 13.090'dan 13.263'e çıktı; artışın çoğu ilk beş dakikada.
- **Bellek:** `surfaceflinger` 37 MB'tan 132 MB'a doğrusal büyüdü, boşta büyümedi. Yığında 25.512 tane 4 KB'lık kuyruk bloğu vardı: ANGLE, çizim engellerinde kullandığı `VkEvent` nesnelerini sıfırlanacaklar listesine koyuyor ve bu yükte liste boşalmıyor. ANGLE'ın `useVkEventForImageBarrier` ve `useVkEventForBufferBarrier` özellikleri misafirde kapatıldı. Sonra 63 açılışta `surfaceflinger` 33 MB'ta, GPU köprüsü 152 MB'ta sabit kaldı. Ayar akıcılığı değiştirmedi; 120 Hz'te, her biri baştan açılan ikişer turda, özellikler açıkken ve kapalıyken: geçişler 72–94 ve 61–92, ana ekranda sayfa kaydırma 95–102 ve 96–99, Ayarlar'da kaydırma 101–114 ve 99–114 FPS. Telefon 37 °C iken geçişler 70–81 FPS'e düşüyor.
- **Boşta işlemci:** Görüntü değişmezken yaklaşık 0,6 çekirdek. Ekran sürücüsü saniyede 120 yenileme sinyali göndermeyi sürdürüyor. Ayrıca motorun yakaladığı her sistem çağrısı, aynı süreçte bekleyen bütün Binder iş parçacıklarını uyandırıyor ([ayrıntı](rootless.md)). İkisi de henüz düzeltilmedi.
- **Android 13:** Aynı ayarla 26,8 saniyede açıldı; GPU, ağ ve Ayarlar çalıştı. Bu açılışta `system_server` bir kez sensör hizmetine bağlanırken (`defaultServiceManager1_2`) çöktü ve kendiliğinden yeniden başladı. Saklanan eski çökme kayıtlarında bu imza yok. Ardından ayarla beş, ayarsız dört açılışta tekrarlanmadı (20,9–22,2 saniye). Seyrek görülen bu çökmenin nedeni bilinmiyor.
- **Arayüzün yeniden başlaması:** Misafirde `stop; start` sonrasında `system_server` açılırken `android.display` iş parçacığında çöküyor ve döngüye giriyor. Eski uygulama süreçleri de kapanmadan kalıyor. Nedeni araştırılmadı; misafiri tümden yeniden başlatmak çalışıyor.

## Sıradaki adımlar

1. GPU köprüsünde beklemenin kısaltılması; bekleyen Binder iş parçacıklarının boşuna uyanması; arayüz yeniden başlayınca oluşan `system_server` çökme döngüsü (aşağıda).
2. Binder dondurma komutları ve bilinen eksikler.
3. Hazır Android 17 ARM64 imajıyla açılış ve aynı testler; Android 13 açılışının bozulmadığının kontrolü.
