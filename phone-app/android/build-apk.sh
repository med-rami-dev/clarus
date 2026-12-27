#!/usr/bin/env bash
# Builds Clarus Mic without Gradle, with the plain Android build tools: a signed APK
# to install by hand, and an unsigned app bundle (.aab) for Google Play.
# Android Studio users can simply open this folder instead.
#
# Needs: JDK 17+, aapt2, dx (or d8), zipalign and apksigner from Android build-tools,
# an android.jar for API 36 (Android 16, from the Android SDK's platforms/android-36),
# the Kotlin compiler (kotlinc) with its kotlin-stdlib.jar, ZXing core 3.5.3 (core-3.5.3.jar
# from Maven Central, com.google.zxing:core, for reading the QR code) and ProGuard, which
# drops the parts of the libraries the app does not use.
#   ANDROID_JAR=/path/to/android.jar KOTLIN_STDLIB=/path/to/kotlin-stdlib.jar \
#   ZXING=/path/to/core-3.5.3.jar PROGUARD=/path/to/proguard.jar ./build-apk.sh
# The APK is signed with a local test key in keystore/ (made on the first run).
# The .aab is left unsigned: sign it with your own upload key before uploading it to
# Google Play (see "Publishing on Google Play" in README.md).
# An aapt2 older than build-tools 35 can't read the Android 16 android.jar's resources;
# with one of those, set RES_ANDROID_JAR to an older android.jar (API 34) for aapt2 only.
set -euo pipefail
cd "$(dirname "$0")"

ANDROID_JAR=${ANDROID_JAR:?set ANDROID_JAR to an android.jar for API 36}
RES_ANDROID_JAR=${RES_ANDROID_JAR:-$ANDROID_JAR}
AAPT2=${AAPT2:-aapt2}
DX=${DX:-dx}
ZIPALIGN=${ZIPALIGN:-zipalign}
APKSIGNER=${APKSIGNER:-apksigner}
KOTLINC=${KOTLINC:-kotlinc}          # kotlinc 2.0 or newer
KOTLIN_STDLIB=${KOTLIN_STDLIB:?set KOTLIN_STDLIB to kotlin-stdlib.jar}
ZXING=${ZXING:?set ZXING to ZXing core-3.5.3.jar}
PROGUARD=${PROGUARD:?set PROGUARD to proguard.jar (proguard-base, with proguard-core beside it)}
PACKAGE=dev.medrami.clarusmic
VERSION_CODE=4
VERSION_NAME=1.3
MIN_SDK=23
TARGET_SDK=36   # Google Play asks for Android 16 (API 36) from August 31, 2026
OUT=build
SRC=app/src/main

rm -rf "$OUT"
mkdir -p "$OUT/res" "$OUT/gen" "$OUT/classes" "$OUT/kt" "$OUT/dex" "$OUT/bundle"

# The source manifest leaves the package to Gradle; put it in for aapt2
sed "s|<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\">|<manifest xmlns:android=\"http://schemas.android.com/apk/res/android\" package=\"$PACKAGE\">|" \
  "$SRC/AndroidManifest.xml" > "$OUT/AndroidManifest.xml"

"$AAPT2" compile --dir "$SRC/res" -o "$OUT/res/res.zip"
"$AAPT2" link -o "$OUT/base.apk" -I "$RES_ANDROID_JAR" --manifest "$OUT/AndroidManifest.xml" \
  --min-sdk-version $MIN_SDK --target-sdk-version $TARGET_SDK --version-code $VERSION_CODE --version-name $VERSION_NAME \
  --java "$OUT/gen" --auto-add-overlay "$OUT/res/res.zip"
# The same resources in the protobuf form that an app bundle uses
"$AAPT2" link --proto-format -o "$OUT/proto.apk" -I "$RES_ANDROID_JAR" --manifest "$OUT/AndroidManifest.xml" \
  --min-sdk-version $MIN_SDK --target-sdk-version $TARGET_SDK --version-code $VERSION_CODE --version-name $VERSION_NAME \
  --auto-add-overlay "$OUT/res/res.zip"

# R.java first, then the Kotlin code against it
javac --release 8 -nowarn -encoding UTF-8 -cp "$ANDROID_JAR" -d "$OUT/classes" $(find "$OUT/gen" -name '*.java')
# Plain classes for lambdas, so the older dx tool can read them too
"$KOTLINC" -jvm-target 1.8 -no-stdlib -no-reflect -Xlambdas=class -Xsam-conversions=class -Xstring-concat=inline -cp "$ANDROID_JAR:$KOTLIN_STDLIB:$ZXING:$OUT/classes" -d "$OUT/kt" \
  $(find "$SRC/kotlin" -name '*.kt')
cp -r "$OUT/kt/." "$OUT/classes/"

# Keep the app, and only the bits of the Kotlin library and ZXing it calls. Some
# android.jar copies leave out java.*, so the JDK's own classes are added too.
HERE=$(pwd)
JAVA_HOME_DIR=$(dirname "$(dirname "$(readlink -f "$(command -v java)")")")
JAVA_BASE=""
[ -f "$JAVA_HOME_DIR/jmods/java.base.jmod" ] && JAVA_BASE="-libraryjars $JAVA_HOME_DIR/jmods/java.base.jmod(!**.jar;!module-info.class)"
cat > "$OUT/keep.pro" <<PRO
-injars $HERE/$OUT/classes
-injars $KOTLIN_STDLIB(!META-INF/**)
-injars $ZXING(!META-INF/**)
-outjars $HERE/$OUT/app.jar
-libraryjars $ANDROID_JAR
$JAVA_BASE
-dontobfuscate
-dontoptimize
-dontwarn
-ignorewarnings
-keep class $PACKAGE.** { *; }
PRO
java -cp "$PROGUARD:$(dirname "$PROGUARD")/*" proguard.ProGuard @"$OUT/keep.pro" >/dev/null

# d8 (newer build-tools) or dx (older ones), whichever DX points to
if [ "$(basename "$DX")" = d8 ] || { [ "$DX" = dx ] && command -v d8 >/dev/null 2>&1; }; then
  D8=$DX; [ "$DX" = dx ] && D8=d8
  "$D8" --min-api $MIN_SDK --lib "$ANDROID_JAR" --output "$OUT/dex" "$OUT/app.jar"
else
  "$DX" --dex --min-sdk-version=$MIN_SDK --output="$OUT/dex/classes.dex" "$OUT/app.jar"
fi

cp "$OUT/base.apk" "$OUT/unsigned.apk"
(cd "$OUT/dex" && zip -q -j ../unsigned.apk classes.dex)
"$ZIPALIGN" -f -p 4 "$OUT/unsigned.apk" "$OUT/aligned.apk"

mkdir -p keystore
if [ ! -f keystore/clarus-mic.jks ]; then
  keytool -genkeypair -keystore keystore/clarus-mic.jks -storepass clarusmic -keypass clarusmic \
    -alias clarusmic -keyalg RSA -keysize 2048 -validity 10000 \
    -dname "CN=Clarus Mic, O=Mohamed Rami" >/dev/null 2>&1
fi
"$APKSIGNER" sign --ks keystore/clarus-mic.jks --ks-pass pass:clarusmic --key-pass pass:clarusmic \
  --out "$OUT/clarus-mic.apk" "$OUT/aligned.apk"
"$APKSIGNER" verify "$OUT/clarus-mic.apk"
echo "Built $OUT/clarus-mic.apk"

# App bundle for Google Play: one base module with its manifest, resources and code,
# laid out as https://developer.android.com/guide/app-bundle/app-bundle-format describes.
B="$OUT/bundle"
mkdir -p "$B/base/manifest" "$B/base/dex"
(cd "$B/base" && unzip -q ../../proto.apk)
mv "$B/base/AndroidManifest.xml" "$B/base/manifest/AndroidManifest.xml"
cp "$OUT/dex/"*.dex "$B/base/dex/"
# BundleConfig.pb: { bundletool { version: "1.17.2" } }, written out byte by byte
printf '\x0a\x08\x12\x061.17.2' > "$B/BundleConfig.pb"
rm -f "$OUT/clarus-mic-unsigned.aab"
(cd "$B" && zip -q -X -D -r ../clarus-mic-unsigned.aab BundleConfig.pb base)
echo "Built $OUT/clarus-mic-unsigned.aab (sign it with your upload key before uploading)"
