// SPDX-FileCopyrightText: 2026 NERV Systems Lab
// SPDX-License-Identifier: AGPL-3.0-only

plugins {
    id("com.android.application")
    id("dev.flutter.flutter-gradle-plugin")
}

android {
    namespace = "org.axisnetwork.xtrim"
    compileSdk = flutter.compileSdkVersion
    ndkVersion = "28.2.13676358"
    defaultConfig {
        applicationId = "org.axisnetwork.xtrim"
        minSdk = 28 // AXIS calls getentropy() from bionic.
        targetSdk = flutter.targetSdkVersion
        versionCode = flutter.versionCode
        versionName = flutter.versionName
    }
    val supported = mapOf("android-arm64" to "arm64-v8a", "android-x64" to "x86_64")
    val targets = providers.gradleProperty("target-platform").orNull?.split(",") ?: supported.keys
    val abis = targets.mapNotNull { supported[it] }
    require(abis.isNotEmpty()) { "AXIS requires arm64-v8a or x86_64" }
    if (splits.abi.isEnable) {
        splits.abi.reset()
        splits.abi.include(*abis.toTypedArray())
        splits.abi.isUniversalApk = true
    } else {
        buildTypes.configureEach { ndk.abiFilters.retainAll(abis) }
    }
    buildTypes.getByName("release") { proguardFiles("proguard-rules.pro") }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
// APKs are sideloaded. Flutter's per-ABI Play version offsets prevent
// switching back to the universal APK without uninstalling.
if (android.splits.abi.isEnable) {
    @Suppress("DEPRECATION")
    android.applicationVariants.configureEach {
        outputs.forEach {
            (it as com.android.build.gradle.api.ApkVariantOutput).versionCodeOverride = flutter.versionCode
        }
    }
}
flutter { source = "../.." }

val axis = layout.buildDirectory.dir("axis")
val buildAxis = tasks.register<Exec>("buildAxis") {
    val mobile = rootProject.file("..")
    inputs.files(mobile.resolve("native/android.sh"), mobile.resolve("native/android.c"), mobile.resolve("native/invite.c"), mobile.resolve("../../axis.sh"),
        mobile.resolve("../../patches/axis-loss-link.patch"),
        mobile.resolve("pubspec.yaml"), mobile.resolve("../../packages/version.sh"))
    inputs.files(fileTree(mobile.resolve("../../mesh")) { include("connect/*", "native/*.c", "native/*.h", "native/deps.sh", "ios/packet-flow.sh", "ios/*.c", "ios/*.h"); exclude("native/exit_dns.c") })
    inputs.files(mobile.resolve("../../LICENSE"), mobile.resolve("../../LICENSING.md"), mobile.resolve("../../LICENSES"), mobile.resolve("../../packages/notices.sh"))
    inputs.files(fileTree(mobile.resolve("../../mesh/native")) { include("NOTICE", "notices/*") })
    inputs.property("ndk", android.ndkVersion!!)
    inputs.property("api", android.defaultConfig.minSdk!!)
    outputs.dir(axis)
    commandLine("sh", mobile.resolve("native/android.sh"), axis.get().asFile,
        androidComponents.sdkComponents.ndkDirectory.get().asFile, android.defaultConfig.minSdk!!)
}
android.sourceSets["main"].apply {
    jniLibs.srcDir(axis.map { it.dir("jni") })
    assets.srcDir(axis.map { it.dir("assets") })
}
tasks.named("preBuild") { dependsOn(buildAxis) }
