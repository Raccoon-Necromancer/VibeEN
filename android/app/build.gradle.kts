plugins {
    id("com.android.application")
}

android {
    namespace = "dev.raccoonforge.player"
    // TODO: перед публикацией поднять compileSdk/targetSdk до уровня, который требует Google Play.
    compileSdk = 35
    ndkVersion = providers.gradleProperty("rccfrg.ndkVersion").get()

    defaultConfig {
        applicationId = "dev.raccoonforge.player"
        minSdk = 28 // Android 9: Vulkan 1.1 (ADR-0001)
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0"

        ndk {
            // arm64-v8a — телефоны и планшеты; x86_64 — эмулятор при разработке.
            abiFilters += listOf("arm64-v8a", "x86_64")
        }
        externalNativeBuild {
            cmake {
                arguments += listOf(
                    "-DRCCFRG_BUILD_TESTS=OFF",
                    "-DANDROID_STL=c++_static",
                )
                targets += listOf("main", "SDL3-shared")
            }
        }
    }

    externalNativeBuild {
        cmake {
            // Весь движок собирается тем же CMake, что и на десктопе.
            path = file("../../CMakeLists.txt")
            version = providers.gradleProperty("rccfrg.cmakeVersion").get()
        }
    }

    sourceSets {
        getByName("main") {
            // Демо-проект M1 (game.rccfrg, data/, assets/) лежит в корне ресурсов APK.
            assets.srcDirs("../../samples/demo")
        }
    }

    buildTypes {
        getByName("release") {
            isMinifyEnabled = false
            // Временно: подпись отладочным ключом, пока не настроен ключ выпуска.
            signingConfig = signingConfigs.getByName("debug")
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    packaging {
        jniLibs {
            useLegacyPackaging = false
        }
    }
}
