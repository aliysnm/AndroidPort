$root = Split-Path $PSScriptRoot
$buildOut = "$root\output\apk"
[void](New-Item -ItemType Directory -Force -Path $buildOut)
& "$PSScriptRoot\build_java.ps1" -Source 'test\apk\MainActivity.java' -Output 'output\apk\classes.jar' | Out-Null
python -I "$PSScriptRoot\make_apk.py" "$buildOut\classes.jar" "$buildOut\test.apk"
$keyRef = "$buildOut\test.keystore"
if (-not (Test-Path $keyRef)) {
    keytool -genkeypair -keystore $keyRef -storepass android -keypass android -alias test -keyalg RSA -keysize 2048 -validity 10000 -dname 'CN=AndroidPort Test' | Out-Null
}
jarsigner -keystore $keyRef -storepass android -keypass android -digestalg SHA1 -sigalg SHA1withRSA "$buildOut\test.apk" test | Out-Null
[pscustomobject]@{
    Apk = Test-Path "$buildOut\test.apk"
    FileSize = (Get-Item "$buildOut\test.apk" -ErrorAction SilentlyContinue).Length
}
