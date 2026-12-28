#!/bin/sh
set -eu

project_dir=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build_dir=$(mktemp -d)
trap 'rm -rf "$build_dir"' EXIT HUP INT TERM

coverage=0
coverage_result=0
profile_flags=
case "${1:-}" in
    "") ;;
    --coverage) coverage=1 ;;
    *) echo "Usage: $0 [--coverage]" >&2; exit 2 ;;
esac

compiler=${CXX:-c++}
if [ "$coverage" = 1 ]; then
    profile_flags='-O0 -fprofile-instr-generate -fcoverage-mapping'
    export LLVM_PROFILE_FILE="$build_dir/%m-%p.profraw"
    compiler=${CXX:-clang++}
    if command -v xcrun >/dev/null 2>&1; then
        llvm_cov=${LLVM_COV:-$(xcrun --find llvm-cov)}
        llvm_profdata=${LLVM_PROFDATA:-$(xcrun --find llvm-profdata)}
    else
        llvm_cov=${LLVM_COV:-llvm-cov}
        llvm_profdata=${LLVM_PROFDATA:-llvm-profdata}
    fi
    coverage_dir=${COVERAGE_DIR:-$project_dir/.amp/in/artifacts/firmware-coverage}
    mkdir -p "$coverage_dir"
fi


# The firmware verifies update signatures with mbedTLS (2.28 or 3.x); the host tests link the real code.
mbedtls_prefix=${MBEDTLS_PREFIX:-}
if [ -z "$mbedtls_prefix" ]; then
    for candidate in "$(brew --prefix mbedtls@3 2>/dev/null || true)" /usr; do
        if [ -n "$candidate" ] && [ -f "$candidate/include/mbedtls/ecdsa.h" ]; then
            mbedtls_prefix=$candidate
            break
        fi
    done
fi
if [ ! -f "$mbedtls_prefix/include/mbedtls/ecdsa.h" ]; then
    echo "Error: mbedTLS 3.x (or 2.28) development files are required: brew install mbedtls@3," >&2
    echo "apt install libmbedtls-dev, or set MBEDTLS_PREFIX to their install prefix." >&2
    exit 127
fi
mbedtls_cflags=
mbedtls_ldflags=
if [ "$mbedtls_prefix" != /usr ]; then
    mbedtls_cflags="-isystem $mbedtls_prefix/include"
    mbedtls_ldflags="-L$mbedtls_prefix/lib"
fi
mbedtls_ldflags="$mbedtls_ldflags -lmbedcrypto"

# Exercise manifest parsing with the same JSON library as ESP-IDF.
cjson_prefix=${CJSON_PREFIX:-$(brew --prefix cjson 2>/dev/null || true)}
cjson_prefix=${cjson_prefix:-/usr}
cjson_include="$cjson_prefix/include"
if [ -f "$cjson_include/cjson/cJSON.h" ]; then
    cjson_include="$cjson_include/cjson"
fi
if [ ! -f "$cjson_include/cJSON.h" ]; then
    echo "Error: install cJSON development files (brew install cjson or apt install libcjson-dev), or set CJSON_PREFIX." >&2
    exit 127
fi

# The real signature check on files; test_tooling.py runs it on signatures made by tools/sign-firmware.py.
# shellcheck disable=SC2086 # The flags are lists.
"$compiler" $profile_flags -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    $mbedtls_cflags -I "$project_dir/src" \
    "$project_dir/src/ota/Signature.cpp" "$project_dir/tests/ota_signature.cpp" \
    $mbedtls_ldflags -o "$build_dir/ota_signature"
OTA_SIGNATURE_CHECK="$build_dir/ota_signature" python3 -m unittest discover -s "$project_dir/tests"
# This decision target has only application headers: no Arduino, radio, or NVS doubles.
# shellcheck disable=SC2086
"$compiler" $profile_flags -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I "$project_dir/src" "$project_dir/tests/dose_decisions.cpp" "$project_dir/src/input/Preset.cpp" \
    "$project_dir/src/storage/DoseSettings.cpp" "$project_dir/src/state/RollingCorrection.cpp" -o "$build_dir/dose_decisions"
"$build_dir/dose_decisions"
scales="$project_dir/src/ble/scales"
# shellcheck disable=SC2086
"$compiler" $profile_flags -std=c++20 -pthread -fno-rtti -Wall -Wextra -Werror \
    -Wno-unused-parameter -Wno-unused-private-field \
    -fsanitize=address,undefined -fno-sanitize-recover=all -DARDUINO \
    -I "$project_dir/tests/scale" -I "$project_dir/src" \
    "$project_dir/src/ble/ScaleClient.cpp" "$scales"/*.cpp \
    "$project_dir/tests/scale_packets.cpp" -o "$build_dir/scale_packets"
"$build_dir/scale_packets"
unity="$project_dir/tests/vendor/unity"
# The host loop links test doubles for the ESP32 radio and flash adapters.
sources=$(find "$project_dir/src" -name '*.cpp' \
    ! -path '*/ble/Ble.cpp' ! -path '*/ota/FirmwareUpdate.cpp' ! -path '*/ota/Signature.cpp' \
    ! -path '*/ble/ScaleClient.cpp' \
    ! -path '*/ble/scales/*' ! -path '*/network/Network.cpp' \
    ! -path '*/ota/ReleaseService.cpp' ! -path '*/ota/HttpsGet.cpp' ! -path '*/ota/Manifest.cpp' | LC_ALL=C sort)
firmware_tests=$(find "$project_dir/tests/firmware" -name '*.cpp' ! -name 'AcceptanceNetwork.cpp' | LC_ALL=C sort)
"${CC:-cc}" -std=c99 -DUNITY_EXCLUDE_SETJMP_H -c "$unity/unity.c" -o "$build_dir/unity.o"

text_utils="$project_dir/src/utils/Json.cpp $project_dir/src/utils/Hex.cpp"

adapter() {
    test_name=$1
    shift
    # shellcheck disable=SC2086
    "$compiler" $profile_flags -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
        -DBREWPILOT_MACHINE_"$machine" '-DBREWPILOT_PCB_REV="0.3"' '-DBREWPILOT_FIRMWARE_VERSION="v1.0.0"' \
        "$project_dir/tests/$test_name.cpp" "$@" -I "$project_dir/src" -o "$out/$test_name"
    "$out/$test_name" > "$out/$test_name.jsonl"
}

for machine in RANCILIO_S27 LA_CIMBALI_M29_SELECT; do
    echo "Testing $machine"
    variant="$machine"
    out="$build_dir/$variant"
    mkdir -p "$out"
    export LLVM_PROFILE_FILE="$out/%m-%p.profraw"
    # shellcheck disable=SC2086
    adapter firmware_update_loop $mbedtls_cflags -I "$project_dir/tests/ota" -include "$project_dir/tests/ota/SignatureFaults.h" \
        "$project_dir/src/ota/FirmwareUpdate.cpp" "$project_dir/src/ota/HttpsGet.cpp" "$project_dir/src/ota/Signature.cpp" $mbedtls_ldflags
    # The default run covers a pending image. Each other boot needs fresh static state.
    for boot in download usb factory valid read-error mark-error no-slot; do
        "$out/firmware_update_loop" "$boot"
    done
    adapter ble_loop -I "$project_dir/tests/ble" "$project_dir/src/ble/Ble.cpp" "$project_dir/src/protocol/Envelope.cpp" \
        "$project_dir/src/protocol/Published.cpp"
    # shellcheck disable=SC2086 # $text_utils is a list.
    adapter network_loop -I "$project_dir/tests/network" -I "$project_dir/tests/ota" -I "$project_dir/tests/firmware" -idirafter "$project_dir/tests/ble" \
        "$project_dir/src/network/Network.cpp" "$project_dir/src/network/HomeAssistantDetails.cpp" "$project_dir/src/storage/DoseSettings.cpp" \
        "$project_dir/src/network/HomeAssistantUpdate.cpp" "$project_dir/src/storage/RetryDelay.cpp" "$project_dir/src/storage/StoredRecord.cpp" "$project_dir/src/state/State.cpp" $text_utils
    # shellcheck disable=SC2086
    adapter release_update_loop -pthread -I "$project_dir/tests/release" -I "$project_dir/tests/ota" \
        -I "$project_dir/tests/firmware" -isystem "$cjson_include" \
        "$project_dir/src/ota/ReleaseService.cpp" "$project_dir/src/ota/HttpsGet.cpp" "$project_dir/src/ota/Manifest.cpp" \
        "$project_dir/src/ota/UpdateController.cpp" $text_utils "-L$cjson_prefix/lib" -lcjson
    # Each scenario is one start of the ESP.
    for start in no-wifi slow-start failed-check broken-manifest big-manifest lost-manifest cut-manifest refused-manifest wifi-lost failed-begin bluetooth-kept \
        install-ok install-timeout install-busy install-wifi-lost install-busy-write install-flash-error install-contended \
        install-no-offer install-other install-no-wifi install-never-ready; do
        "$out/release_update_loop" "+$start"
    done
    "$out/release_update_loop" reboot
    "$out/release_update_loop" 2 v1.1.0 failed
    "$out/release_update_loop" 2 v1.0.0 confirmed
    "$out/release_update_loop" 1 v1.0.0 unconfirmed
    "$out/release_update_loop" 1 v1.1.0 failed
    "$out/release_update_loop" 3 v1.1.0 failed
    "$out/release_update_loop" 0 v1.0.0 none
    "$out/release_update_loop" 7 v1.0.0 none
    "$out/release_update_loop" 2 invalid none
    "$out/release_update_loop" 2 v1.0.0! none
    "$out/release_update_loop" 8 v1.0.0 none
    "$out/release_update_loop" 9 v1.0.0 none
    "$out/release_update_loop" closed
    adapter network_settings
    # shellcheck disable=SC2086
    adapter home_assistant "$project_dir/src/network/HomeAssistantDetails.cpp" "$project_dir/src/storage/DoseSettings.cpp" $text_utils
    python3 -c 'import json, sys; [json.loads(line) for line in sys.stdin]' < "$build_dir/$variant/home_assistant.jsonl"
    # Integration check: actual machine loop and scale drivers, with only the hardware boundaries replaced.
    # The separately instrumented firmware and scale suites supply the coverage report.
    old_ifs=$IFS
    IFS='
'
    # shellcheck disable=SC2086 # Split $sources on newlines only.
    "$compiler" -std=c++20 -pthread -fno-rtti -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-private-field \
        -fsanitize=address,undefined -fno-sanitize-recover=all -DARDUINO -DBREWPILOT_TEST_RADIO_LOOP \
        -DBREWPILOT_MACHINE_"$machine" '-DBREWPILOT_PCB_REV="0.3"' '-DBREWPILOT_FIRMWARE_VERSION="test"' \
        -I "$project_dir/tests/scale" -I "$project_dir/tests/firmware" -I "$project_dir/src" \
        $sources "$project_dir/tests/firmware/PanelModel.cpp" "$project_dir/src/ble/ScaleClient.cpp" "$scales"/*.cpp \
        "$project_dir/tests/weight_recovery_loop.cpp" -o "$out/weight_recovery_loop"
    IFS=$old_ifs
    "$out/weight_recovery_loop"
    # Measure network headers in the adapter binaries. LLVM can select the machine
    # binary's empty inline mappings over the covered network adapter mappings.
    "$compiler" -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
        -DBREWPILOT_MACHINE_"$machine" '-DBREWPILOT_PCB_REV="9.8"' '-DBREWPILOT_FIRMWARE_VERSION="v7.6.5-test"' \
        -I "$project_dir/src" -c "$project_dir/tests/firmware/AcceptanceNetwork.cpp" -o "$out/acceptance_network.o"
    binary="$build_dir/$variant/tests"
    set -- -std=c++20 -O2 -g -Wall -Wextra -Werror -Wundef -fsanitize=address,undefined -fno-sanitize-recover=all \
        -DBREWPILOT_MACHINE_"$machine" '-DBREWPILOT_PCB_REV="9.8"' '-DBREWPILOT_FIRMWARE_VERSION="v7.6.5-test"' \
        -DUNITY_EXCLUDE_SETJMP_H -I "$unity" -I "$project_dir/tests/firmware" -I "$project_dir/src" \
        "$build_dir/unity.o" "$out/acceptance_network.o" -o "$binary"
    if [ "$coverage" = 1 ]; then
        set -- "$@" -O0 -fprofile-instr-generate -fcoverage-mapping
    fi
    old_ifs=$IFS
    IFS='
'
    # shellcheck disable=SC2086 # Split source lists on newlines only.
    "$compiler" "$@" $sources $firmware_tests
    IFS=$old_ifs
    LLVM_PROFILE_FILE="$build_dir/$variant/tests.profraw" "$binary"
    # Start each legacy mode with fresh firmware globals.
    LLVM_PROFILE_FILE="$out/acceptance.profraw" "$binary" --acceptance
    LLVM_PROFILE_FILE="$out/acceptance-weight.profraw" "$binary" --acceptance-weight

    # Run the real OTA adapter through the machine loop and BLE protocol requests.
    # shellcheck disable=SC2086 # Compiler flags are lists.
    set -- $profile_flags -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
        -DTEST_OTA_MACHINE_LOOP -DBREWPILOT_MACHINE_"$machine" '-DBREWPILOT_PCB_REV="0.3"' '-DBREWPILOT_FIRMWARE_VERSION="test"' \
        $mbedtls_cflags -I "$project_dir/tests/ota" -I "$project_dir/tests/firmware" -I "$project_dir/src" \
        "$project_dir/tests/firmware/boot.cpp" "$project_dir/tests/firmware/PanelModel.cpp" \
        "$project_dir/src/ota/FirmwareUpdate.cpp" "$project_dir/src/ota/HttpsGet.cpp" "$project_dir/src/ota/Signature.cpp" \
        $mbedtls_ldflags -o "$out/ota_machine_loop"
    IFS='
'
    # shellcheck disable=SC2086 # Split source paths on newlines only.
    "$compiler" "$@" $sources
    IFS=$old_ifs
    LLVM_PROFILE_FILE="$out/ota-machine-loop.profraw.tmp" "$out/ota_machine_loop"

    if [ "$coverage" = 1 ]; then
        report_dir="$coverage_dir/$variant"
        mkdir -p "$report_dir"
        # Its hardware doubles produce different LLVM mappings for shared functions. Report this run separately.
        "$llvm_profdata" merge -sparse "$out/ota-machine-loop.profraw.tmp" -o "$out/ota-machine-loop.profdata"
        "$llvm_cov" report "$out/ota_machine_loop" -instr-profile "$out/ota-machine-loop.profdata" \
            "$project_dir/src" > "$report_dir/ota-machine-loop.txt"
        "$llvm_profdata" merge -sparse "$build_dir"/*.profraw "$out"/*.profraw -o "$out/coverage.profdata"
        set -- "$binary" -instr-profile "$out/coverage.profdata" -object "$build_dir/scale_packets" \
            -object "$build_dir/dose_decisions" -object "$build_dir/ota_signature" -object "$out/firmware_update_loop" -object "$out/network_loop" \
            -object "$out/network_settings" -object "$out/home_assistant" -object "$out/ble_loop" \
            -object "$out/release_update_loop" "$project_dir/src"
        "$llvm_cov" report "$@" > "$report_dir/summary.txt"
        cat "$report_dir/summary.txt"
        "$llvm_cov" show "$@" -show-branches=count -format=html -output-dir="$report_dir/html"
        "$llvm_cov" export "$@" > "$report_dir/coverage.json"
        # Report both machines even when one misses the coverage gate.
        python3 "$project_dir/tools/check-firmware-coverage.py" "$machine" < "$report_dir/coverage.json" || coverage_result=1
    fi
done
exit "$coverage_result"
