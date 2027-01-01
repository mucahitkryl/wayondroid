// A resource overlay for the guest's SystemUI, without code. The app ships it
// as libvine_corners.so and the rootless engine installs it in the guest.
plugins {
    alias(libs.plugins.android.application)
}

android {
    namespace = "com.hexadecinull.vineos.overlay.corners"
    compileSdk = 37
    enableKotlin = false
    defaultConfig {
        minSdk = 30
        targetSdk = 37
    }
    // The guest trusts it for being in /product, whatever its key
    buildTypes { release { signingConfig = signingConfigs.getByName("debug") } }
}
