plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.compose")
}

val uploadStore = providers.environmentVariable("CINE_ANDROID_KEYSTORE")
val uploadStorePassword = providers.environmentVariable("CINE_ANDROID_STORE_PASSWORD")
val uploadAlias = providers.environmentVariable("CINE_ANDROID_KEY_ALIAS")
val uploadKeyPassword = providers.environmentVariable("CINE_ANDROID_KEY_PASSWORD")

android {
    namespace = "org.cineencoder.mobile"
    compileSdk = 36
    defaultConfig {
        applicationId = "org.cineencoder.mobile"
        minSdk = 29
        targetSdk = 36
        versionCode = 7
        versionName = "1.0.0"
        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
    }
    buildFeatures { compose = true; buildConfig = true }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions { jvmTarget = "17" }
    signingConfigs {
        if (uploadStore.isPresent) {
            create("upload") {
                storeFile = file(uploadStore.get())
                storePassword = uploadStorePassword.orNull
                keyAlias = uploadAlias.orNull
                keyPassword = uploadKeyPassword.orNull
            }
        }
    }
    buildTypes {
        release {
            signingConfig = signingConfigs.findByName("upload")
            isMinifyEnabled = true
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"), "proguard-rules.pro")
        }
    }
    sourceSets["main"].assets.srcDir(layout.buildDirectory.dir("generated/licenseAssets"))
    sourceSets["main"].jniLibs.srcDir(layout.buildDirectory.dir("generated/ffmpegJni"))
    packaging.jniLibs.useLegacyPackaging = true
    packaging.resources.excludes += "/META-INF/{AL2.0,LGPL2.1}"
    testOptions {
        unitTests.isIncludeAndroidResources = true
        unitTests.all {
            val testHome = layout.buildDirectory.dir("robolectric-home").get().asFile
            it.doFirst { testHome.mkdirs() }
            it.systemProperty("user.home", testHome.absolutePath)
            it.systemProperty("robolectric.dependency.repo.url", "https://repo.maven.apache.org/maven2")
        }
    }
}

val copyLicense by tasks.registering(Copy::class) {
    from(rootProject.file("../LICENSE"))
    into(layout.buildDirectory.dir("generated/licenseAssets"))
    rename { "LICENSE.txt" }
}
tasks.named("preBuild").configure { dependsOn(copyLicense) }

// Use only FFmpeg's programs and shared libraries, without JavaCPP JNI wrappers.
// Android 10+ can execute code from the installed, read-only native library directory.
val ffmpegBinaries by configurations.creating { isTransitive = false }
val prepareFFmpeg by tasks.registering(Sync::class) {
    from({ ffmpegBinaries.map { zipTree(it) } }) {
        include("lib/*/*.so", "lib/*/ffmpeg", "lib/*/ffprobe")
        exclude("lib/*/libjni*.so")
        eachFile {
            path = path.removePrefix("lib/")
            name = when (name) { "ffmpeg" -> "libcine_ffmpeg.so"; "ffprobe" -> "libcine_ffprobe.so"; else -> name }
        }
        includeEmptyDirs = false
    }
    into(layout.buildDirectory.dir("generated/ffmpegJni"))
}
tasks.named("preBuild").configure { dependsOn(prepareFFmpeg) }

val hostFFmpeg by configurations.creating { isTransitive = false }
val hostPlatform = if (System.getProperty("os.name").startsWith("Windows")) "windows-x86_64" else "linux-x86_64"
val prepareHostFFmpeg by tasks.registering(Sync::class) {
    from({ hostFFmpeg.map { zipTree(it) } }) {
        include("org/bytedeco/ffmpeg/$hostPlatform-gpl/*")
        eachFile { path = name }
        includeEmptyDirs = false
    }
    into(layout.buildDirectory.dir("hostFfmpeg"))
    filePermissions { unix("rwxr-xr-x") }
}
tasks.withType<Test>().configureEach {
    dependsOn(prepareHostFFmpeg)
    systemProperty("cine.ffmpeg.dir", layout.buildDirectory.dir("hostFfmpeg").get().asFile.absolutePath)
}

dependencies {
    add(ffmpegBinaries.name, "org.bytedeco:ffmpeg:8.1.2-1.5.14:android-arm64-gpl")
    add(ffmpegBinaries.name, "org.bytedeco:ffmpeg:8.1.2-1.5.14:android-x86_64-gpl")
    add(hostFFmpeg.name, "org.bytedeco:ffmpeg:8.1.2-1.5.14:$hostPlatform-gpl")
    val composeBom = platform("androidx.compose:compose-bom:2025.05.01")
    implementation(composeBom)
    androidTestImplementation(composeBom)
    implementation("androidx.core:core-ktx:1.16.0")
    implementation("androidx.activity:activity-compose:1.10.1")
    implementation("androidx.lifecycle:lifecycle-runtime-compose:2.9.0")
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.ui:ui-tooling-preview")
    implementation("androidx.compose.material3:material3")
    implementation("androidx.compose.material:material-icons-extended")
    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-android:1.10.2")
    implementation("androidx.media3:media3-transformer:1.6.1")
    implementation("androidx.media3:media3-effect:1.6.1")
    implementation("androidx.media3:media3-common:1.6.1")
    debugImplementation("androidx.compose.ui:ui-tooling")
    debugImplementation("androidx.compose.ui:ui-test-manifest")
    testImplementation("junit:junit:4.13.2")
    testImplementation("org.robolectric:robolectric:4.15.1")
    testImplementation("androidx.test:core:1.6.1")
    testImplementation("androidx.compose.ui:ui-test-junit4")
    androidTestImplementation("androidx.test.ext:junit:1.2.1")
    androidTestImplementation("androidx.test:runner:1.6.2")
    androidTestImplementation("androidx.compose.ui:ui-test-junit4")
}
