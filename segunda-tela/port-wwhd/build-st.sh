#!/bin/bash
# Build incremental do Wind Waker HD v1.1.0 (PT-BR, ícones, giroscópio) com a segunda tela, na VM build-ps5.
set -uo pipefail
export PATH="$HOME/.venv-build/bin:$PATH"
export LLVM_CONFIG=/usr/lib/llvm-22/bin/llvm-config PS5_CLANG=/usr/lib/llvm-22/bin/clang WWHD_FONTE_PRONTA=1
export RADV_ARCHIVE=$HOME/wwhd-ps5/kitx/wwhd-ps5-kit-1.1.0/vulkan/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a
cd ~/wwhd-ps5/PS5_WindWakerHD
T0=$(date +%s)
# o ps5-native-tool (PS5_Vulkan) com o trecho 2b do aplicar.py: recompilado quando o código dele muda, como o build.sh
# do PS5_Vulkan faz
v=~/wwhd-ps5/PS5_Vulkan n=$v/tooling/native tool=$v/build/host/ps5-native-tool
if [[ $n/elf_object.cpp -nt $tool ]]; then
    zlib=$(find "$v/.deps/native/zlib/root" -type f -name libz.a -print -quit)
    clang++ -std=c++20 -O2 -Wall -Wextra -Werror -I "$v/.deps/native/zlib/root/usr/include" \
        "$n/native_app_builder.cpp" "$n/self_container.cpp" "$n/elf_object.cpp" "$n/sce_module_writer.cpp" \
        "$zlib" -o "$tool" || { echo "ps5-native-tool: não compilou"; exit 1; }
    echo "ps5-native-tool recompilado"
fi
nice -n 5 bash ps5/tools/build.sh -j14 wwhd > ~/wwhd-ps5/meus-patches/build-st.log 2>&1
r=$?
echo "build: saída $r em $(( $(date +%s) - T0 )) s"
grep -E "error|FAILED|warning: .*(segunda_tela|st_encoder|st_cor|present\.cpp)|imports that|link-title" ~/wwhd-ps5/meus-patches/build-st.log | grep -v "^error: patch" | head -40
ls -la --time-style=+%H:%M dist/PPSA99306/eboot.bin
sha256sum dist/PPSA99306/eboot.bin
exit $r
