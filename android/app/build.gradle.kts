plugins {
    alias(libs.plugins.android.application)
}

android {
    namespace = "com.lupbyte.ledbridge"
    compileSdk {
        version = release(37)
    }

    defaultConfig {
        applicationId = "com.lupbyte.ledbridge"
        minSdk = 24 // ZXing 3.4+ crashes on Android 6: it needs List.sort()
        targetSdk = 37
        versionCode = 2
        versionName = "2.0.0"
    }
    androidResources {
        localeFilters += listOf("en", "ro")
    }
    sourceSets["main"].resources.directories.add("../../protocol/data")
    sourceSets["test"].resources.directories.add("../../protocol/test")

    val keystore = System.getenv("ANDROID_KEYSTORE")
    signingConfigs {
        if (!keystore.isNullOrEmpty())
            create("release") {
                storeFile = file(keystore)
                storePassword = System.getenv("ANDROID_KEYSTORE_PASSWORD")
                keyAlias = System.getenv("ANDROID_KEY_ALIAS")
                keyPassword = System.getenv("ANDROID_KEY_PASSWORD")
            }
    }

    buildTypes {
        release {
            signingConfig = signingConfigs.getByName(if (keystore.isNullOrEmpty()) "debug" else "release")
            optimization {
                enable = true
                packageScope = setOf("androidx.**", "kotlin.**", "kotlinx.**")
            }
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }
}

dependencies {
    implementation("com.journeyapps:zxing-android-embedded:4.3.0")
    implementation(libs.activity.ktx)
    implementation(libs.appcompat)
    implementation(libs.constraintlayout)
    implementation(libs.material)
    testImplementation(libs.junit)
    testImplementation(libs.json)
}

