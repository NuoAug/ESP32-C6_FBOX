param(
    [string]$CacheRoot = 'D:\Desktop\Project\Log-Cache',
    [string]$Sdk = 'F:\AndroidStudio\SDK',
    [string]$JavaHome = 'D:\Desktop\Project\Log-Cache\jdk21\jdk-21.0.13+9',
    [string]$Gradle = 'D:\Desktop\Project\Log-Cache\gradle\gradle-8.13\bin\gradle.bat'
)
$ErrorActionPreference='Stop'
$env:JAVA_HOME=$JavaHome; $env:ANDROID_HOME=$Sdk
$env:ANDROID_USER_HOME=Join-Path $CacheRoot 'android-user'
$env:GRADLE_USER_HOME=Join-Path $CacheRoot 'gradle-user'
$env:TEMP=$CacheRoot; $env:TMP=$CacheRoot
$build=Join-Path $CacheRoot 'FBOX-android-build'
New-Item -ItemType Directory -Force -Path $build | Out-Null
$key=Join-Path $build 'debug.keystore'
if(!(Test-Path -LiteralPath $key)) {
    # Standard development key, never a production signing credential.
    & "$JavaHome\bin\keytool.exe" -genkeypair -keystore $key -storepass android -alias androiddebugkey -keypass android -dname 'CN=Android Debug,O=Android,C=US' -keyalg RSA -validity 10000
    if($LASTEXITCODE -ne 0){throw 'Debug key generation failed'}
}
& $Gradle -p $PSScriptRoot --project-cache-dir (Join-Path $CacheRoot 'FBOX-gradle-project-cache') "-PfboxBuildRoot=$($build.Replace('\','/'))" "-Pkotlin.project.persistent.dir=$((Join-Path $CacheRoot 'FBOX-kotlin').Replace('\','/'))" assembleDebug testDebugUnitTest --no-daemon
if($LASTEXITCODE -ne 0){throw 'Android build/tests failed'}
