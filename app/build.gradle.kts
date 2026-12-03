plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.androidvrhost.windows"
    compileSdk = 35

    defaultConfig {
        applicationId = "com.androidvrhost.windows"
        minSdk = 30
        targetSdk = 35
        versionCode = 1
        versionName = "0.2.0"
        ndk { abiFilters += "arm64-v8a" }
    }

    // Native runtime artifacts will be packaged after the ARM64 Wine/FEX
    // runtime and Android host bridge are built. Do not compile legacy win32core.
    sourceSets["main"].jniLibs.srcDir("src/main/jniLibs")
}
