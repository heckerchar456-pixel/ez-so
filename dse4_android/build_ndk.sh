#!/bin/bash
# build_ndk.sh — compila libdse4.so para Android arm64 (y x86_64 para emulador)
# requiere: Android NDK r26+ en $NDK o como argumento
# uso: ./build_ndk.sh [/ruta/al/ndk]

NDK=${1:-$NDK}
if [ -z "$NDK" ]; then
    echo "ERROR: NDK no encontrado."
    echo "  uso: ./build_ndk.sh /ruta/al/ndk"
    echo "  o define la variable NDK"
    exit 1
fi

API=33
BUILD_DIR=build_android

echo "NDK: $NDK | API: $API"

build_abi() {
    ABI=$1
    echo ""
    echo "── Building $ABI ──"
    cmake -S . -B $BUILD_DIR/$ABI \
        -DCMAKE_TOOLCHAIN_FILE=$NDK/build/cmake/android.toolchain.cmake \
        -DANDROID_ABI=$ABI \
        -DANDROID_PLATFORM=android-$API \
        -DCMAKE_BUILD_TYPE=Release \
        -DANDROID_STL=c++_shared \
        -DCMAKE_EXPORT_COMPILE_COMMANDS=OFF \
        > /dev/null 2>&1

    cmake --build $BUILD_DIR/$ABI --parallel $(nproc 2>/dev/null || echo 4)

    if [ -f "$BUILD_DIR/$ABI/libdse4.so" ]; then
        mkdir -p jniLibs/$ABI
        cp $BUILD_DIR/$ABI/libdse4.so jniLibs/$ABI/libdse4.so
        echo "OK: jniLibs/$ABI/libdse4.so"
        file jniLibs/$ABI/libdse4.so
    else
        echo "FAIL: $ABI build failed"
        return 1
    fi
}

build_abi arm64-v8a   || exit 1
build_abi x86_64      # optional — for emulator

echo ""
echo "── DONE ──"
echo "Copy jniLibs/ into OpenLoid.Android/:"
echo "  OpenLoid.Android/jniLibs/arm64-v8a/libdse4.so"
echo "  OpenLoid.Android/jniLibs/x86_64/libdse4.so  (emulator)"
echo ""
echo "Add to OpenLoid.Android.csproj:"
echo '  <ItemGroup>'
echo '    <AndroidNativeLibrary Include="jniLibs\arm64-v8a\libdse4.so">'
echo '      <Abi>arm64-v8a</Abi>'
echo '    </AndroidNativeLibrary>'
echo '  </ItemGroup>'
