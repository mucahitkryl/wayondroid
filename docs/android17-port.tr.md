# Android 17 misafiri

Son güncelleme: 1 Ocak 2027. İlgili iş: [Issue #2](https://github.com/mucahitkryl/wayondroid/issues/2).

Android 17 misafiri henüz açılmadı. Bu belge eldeki imajları, motorda gereken değişiklikleri ve seçilen yolu anlatır.

## İmaj kaynakları

| Kaynak | Android | ARM64 | Değerlendirme |
|---|---|---|---|
| Resmî Waydroid OTA | 13 | Var | Bugün kullandığımız imaj |
| Resmî Waydroid kaynağı, `dev/lineage-23.2` | 16 | `waydroid_arm64_only` hedefi var | Hazır imaj yayımlanmıyor |
| WayDroid-ATV kaynağı, `lineage-24.0` | 17 | `waydroid_arm64_only` hedefi var | Hazır imajlar yalnızca x86_64; ARM64 kendimiz derlenmeli |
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
| apexd | Gerekmiyor | init `apexd.status` bekliyor; linkerconfig `/apex/apex-info-list.xml` okuyor; PackageManager `apexservice` çağırıyor | Yapılacak: root istemeyen bir yerine geçen hizmet |
| Binder | Var | Dondurma komutları (`BINDER_FREEZE`, `BC_REQUEST_FREEZE_NOTIFICATION` ve yanıtları) yok | Yapılacak; libbinder dondurma bildirimini özellik dosyasından denetliyor |
| BPF | Gerekmiyor | `netbpfload` ve ağ modülü bekliyor | Waydroid yamaları BPF'siz açılışı destekliyor; denenecek |
| Grafik | HWC 2.1, `vine` gralloc | Resmî 23.2 dalı SurfaceFlinger yerine kendi birleştiricisini de sunuyor | Denenecek |
| lmkd, vold araya girme | Android 13 arayüzü | Değişmiş olabilir | İncelenecek |
| `rootless_prep` ayarları | LineageOS 20'ye göre | Dosya adları ve VINTF farklı | İncelenecek |

## Doğrulananlar

Galaxy S22'de, kurulu paketlere dokunmadan, geçici bir klasörde:

- Android 17 emülatör imajının (x86_64, EROFS) sistem ve vendor bölümleri yaklaşık 3 saniyede çıkarıldı. İçindeki 38 modülün hepsi açıldı. Çıkan 160 APK, JAR ve APEX ile modüllerin içindeki 102 APK ve JAR arşiv denetiminden (CRC) geçti.
- Telefonun kendi 39 modülü açıldı, dördü sıkıştırılmış (`.capex`). Telefonun fabrika sürümünü kullandığı 16 modülün okunabilen dosyaları, Android'in bağladığıyla aynı. Diğer 23 modül telefonda güncellendiği için karşılaştırılamadı.

Bunlar yalnızca imajın doğru açıldığını gösterir. x86_64 imaj telefonda çalıştırılamaz; açılış ancak bir ARM64 imajla denenebilir.

## Sıradaki adımlar

1. apexd'nin yerine geçen hizmet ve `apex-info-list.xml`.
2. Android 16 ARM64 imajıyla `servicemanager`, zygote ve `system_server` açılışı.
3. Binder dondurma komutları, grafik ve ağ.
4. Android 17 ARM64 derlemesi ve aynı testler; Android 13 açılışının bozulmadığının kontrolü.
