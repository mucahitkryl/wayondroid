# Değişiklik günlüğü

## Yayımlanmamış

- Çekirdeği SVE sunmayan ARM64 cihazlarda Lavapipe, yazılımsal çizim için işlemci modelinden SVE türetmeden başlatılıyor.
- GitHub Actions üzerinde debug APK derlemesi, ARM64 çalışma zamanı denetimi, APK imza kontrolü, SHA-256 ve birim testleri.
- Waydroid ARM64-only Android 13 VANILLA imaj çifti için sabit kaynak özetleriyle `.vrom` hazırlama aracı.
- Yeni ROM içe aktarmalarında arşiv yapısı ve özet alanları denetleniyor. Ortam hazırlanırken her imajın SHA-256 değeri doğrulanıyor. Başarısız hazırlık daha önce oluşturulmuş ortam dizinine dokunmadan sonlanıyor.
- [Kaynak incelemesi ve Galaxy S22 test adımları](docs/android13-baseline.tr.md).
