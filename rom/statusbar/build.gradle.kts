// A resource overlay for the guest's framework, without code. The app ships it
// as libvine_statusbar.so; the rootless engine writes the phone's own height
// in it (app/src/main/cpp/rootless/overlay.cpp).
plugins {
    alias(libs.plugins.android.application)
}

android {
    namespace = "com.hexadecinull.vineos.overlay.statusbar"
    compileSdk = 37
    enableKotlin = false
    defaultConfig {
        minSdk = 30
        targetSdk = 37
    }
    // The guest trusts it for being in /product, whatever its key
    buildTypes { release { signingConfig = signingConfigs.getByName("debug") } }
}
