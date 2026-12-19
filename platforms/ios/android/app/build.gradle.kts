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
        ndk { abiFilters += "arm64-v8a" }
    }
    buildTypes.getByName("release") { proguardFiles("proguard-rules.pro") }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
}
flutter { source = "../.." }

val axis = layout.buildDirectory.dir("axis")
val buildAxis = tasks.register<Exec>("buildAxis") {
    val mobile = rootProject.file("..")
    inputs.files(mobile.resolve("native/android.sh"), mobile.resolve("native/android.c"), mobile.resolve("vendor/fetch-axis.sh"))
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
