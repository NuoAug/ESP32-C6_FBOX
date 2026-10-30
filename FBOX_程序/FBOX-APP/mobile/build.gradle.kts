plugins {
    id("com.android.application") version "8.11.1" apply false
    id("org.jetbrains.kotlin.android") version "2.1.20" apply false
    id("org.jetbrains.kotlin.plugin.compose") version "2.1.20" apply false
}
allprojects {
    val cache = providers.gradleProperty("fboxBuildRoot").orElse("D:/Desktop/项目/日志-缓存/FBOX-android-build")
    layout.buildDirectory.set(file("${cache.get()}/${project.name}"))
}
