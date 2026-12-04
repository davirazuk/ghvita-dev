#!/bin/bash
# The Android APK released from this machine (GitHub Actions is off): the toolchain from ~/opt/android/setup.sh (JDK
# 17, SDK 34, NDK 27, Gradle 8.7, vcpkg's libraries for the three ABIs), the art with World Tour's band and venues
# packed into disc_bake.bin (unpacked on the first run: nothing to import from a disc), signed with
# android/ghvita.keystore (the key every installed copy has, so it installs over them), put on the public "android"
# release with version.txt (what the phone's updater reads)
set -e
cd "$(dirname "$0")/.."
A=$HOME/opt/android
export JAVA_HOME=$A/jdk17 ANDROID_HOME=$A/sdk ANDROID_SDK_ROOT=$A/sdk ANDROID_NDK_HOME=$A/sdk/ndk/27.2.12479018
export PATH=$JAVA_HOME/bin:$A/gradle-8.7/bin:$PATH
N=${GHV_BUILD:-$(git rev-list --count HEAD)}
export GHV_BUILD=$N
# SDL2's source and its Java side
SDLV=2.30.9
[ -d $A/SDL2-$SDLV ] || (cd $A && curl -sSL https://github.com/libsdl-org/SDL/releases/download/release-$SDLV/SDL2-$SDLV.tar.gz | tar xz)
export SDL_SRC=$A/SDL2-$SDLV
mkdir -p android/app/src/main/java/org/libsdl/app
cp $SDL_SRC/android-project/app/src/main/java/org/libsdl/app/*.java android/app/src/main/java/org/libsdl/app/
# the libraries, by ABI
D=$A/deps; mkdir -p $D
ln -sfn $A/vcpkg/installed/arm64-android $D/arm64-v8a
ln -sfn $A/vcpkg/installed/arm-neon-android $D/armeabi-v7a
ln -sfn $A/vcpkg/installed/x64-android $D/x86_64
export GHV_DEPS=$D
# the art
G=android/app/src/main/assets/ghv
rm -rf $G; mkdir -p $G
python3 tools/disc_bake.py            # the band's and the venues' bake: the game unpacks it on the first run
rsync -a assets/ $G/
rm -rf $G/disc $G/update_token
# the icon
python3 - <<'PY'
import os
from PIL import Image
im = Image.open('vita/icons/icon0.png').convert('RGBA')
for d, px in (('mdpi', 48), ('hdpi', 72), ('xhdpi', 96), ('xxhdpi', 144), ('xxxhdpi', 192)):
    out = 'android/app/src/main/res/mipmap-%s' % d
    os.makedirs(out, exist_ok=True)
    im.resize((px, px), Image.LANCZOS).save(out + '/ic_launcher.png')
PY
echo "sdk.dir=$ANDROID_HOME" > android/local.properties
(cd android && gradle --no-daemon -q assembleRelease)
W=$(mktemp -d)
cp android/app/build/outputs/apk/release/app-release.apk $W/GHVita-android.apk
echo $N > $W/version.txt
P=davirazuk/ghvita
gh release view android -R $P >/dev/null 2>&1 || gh release create android -R $P --prerelease --title "Guitar Hero: Stage Dive for Android" --notes "Sideload GHVita-android.apk. It updates itself after that."
gh release upload android -R $P $W/GHVita-android.apk $W/version.txt --clobber
ls -la $W/GHVita-android.apk
echo "android release: build $N"
