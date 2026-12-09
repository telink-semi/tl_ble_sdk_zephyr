#!/bin/bash
# gen_test_bin.sh - generate test firmware by test category and pack to tar.gz
#
# Build method is exactly the same as build_xxx jobs in .gitlab-ci.yml:
#   $TELINK_IDE_BUILD -data <workspace> -import <project> -cleanBuild <project>/<target>
#
# Usage: bash gen_test_bin.sh <chip_name>
#   chip_name: B91 | B92 | TL321X | TL322X | TL323X | TL521X | TL523X | TL721X
#   TL523X uses CMake (run_cmake.sh); other chips use Eclipse headless build.
#
# Flow (per test bin):
#   1. git apply test patch
#   2. Eclipse headless build
#   3. find build outputs (bin + lst)
#   4. rename and copy to output directory
#   5. git apply --reverse to restore source
# Finally pack to test_bin_<chip_name>.tar.gz
#
# Output directory structure:
#   test_bin/
#   ├── OTA_test/               OTA upgrade switch test (blue/green)
#   ├── stability_test/         stability test (1S long connection)
#   ├── compatibility_test/     compatibility test (0_/1_ device names)
#   ├── current_test/           current test (adv 1S / conn 35ms)
#   └── basic_test/             basic function test
# ============================================================================
set -euo pipefail
# ---------------------------------------------------------------------------
# chip arg -> Eclipse project path/name (same as build_xxx jobs in .gitlab-ci.yml)
# ---------------------------------------------------------------------------
CHIP_NAME="${1:-B92}"
BUILD_SYSTEM="eclipse"
case "${CHIP_NAME}" in
    B91)    ECLIPSE_PROJECT_PATH='./tl_ble_sdk/build/B91';     ECLIPSE_PROJECT_NAME='TL_BLE_SDK_B91' ;;
    B92)    ECLIPSE_PROJECT_PATH='./tl_ble_sdk/build/B92';     ECLIPSE_PROJECT_NAME='TL_BLE_SDK_B92' ;;
    TL321X) ECLIPSE_PROJECT_PATH='./tl_ble_sdk/build/TL321X';  ECLIPSE_PROJECT_NAME='TL_BLE_SDK_321X' ;;
    TL322X) ECLIPSE_PROJECT_PATH='./tl_ble_sdk/build/TL322X';  ECLIPSE_PROJECT_NAME='TL_BLE_SDK_322X' ;;
    TL323X) ECLIPSE_PROJECT_PATH='./tl_ble_sdk/build/TL323X';  ECLIPSE_PROJECT_NAME='TL_BLE_SDK_323X' ;;
    TL521X) ECLIPSE_PROJECT_PATH='./tl_ble_sdk/build/TL521X';  ECLIPSE_PROJECT_NAME='TL_BLE_SDK_521X' ;;
    TL523X) BUILD_SYSTEM="cmake"; CMAKE_PROJECT_NAME='TL_BLE_SDK_523X' ;;
    TL721X) ECLIPSE_PROJECT_PATH='./tl_ble_sdk/build/TL721X';  ECLIPSE_PROJECT_NAME='TL_BLE_SDK_721X' ;;
    *) echo "ERROR: unsupported chip '${CHIP_NAME}'"; exit 1 ;;
esac

SDK_DIR="$(cd "$(dirname "$0")/.." && pwd)"      # repo root directory
PATCH_DIR="${SDK_DIR}/test_bin_patches"
OUT_DIR="${SDK_DIR}/test_bin"
OUT_FILE="${SDK_DIR}/test_bin_${CHIP_NAME}.tar.gz"
WS_NAME="ws_${CHIP_NAME}"                        # Eclipse workspace, removed after build
if [ "${BUILD_SYSTEM}" = "cmake" ]; then
    # TL523X uses CMake (see run_cmake.sh); legacy output layout puts bin/lst in the build dir
    BUILD_OUTPUT="${SDK_DIR}/tl_ble_sdk/cmake_builds/${CMAKE_PROJECT_NAME}/xPack_GNU_RISC-V_GCC14_2"
else
    BUILD_OUTPUT="${SDK_DIR}/tl_ble_sdk/build/${CHIP_NAME}"  # build output search root
fi

if [ "${BUILD_SYSTEM}" = "eclipse" ] && [ -z "${TELINK_IDE_BUILD:-}" ]; then
    echo "ERROR: TELINK_IDE_BUILD is not set"
    exit 1
fi

if [ "${BUILD_SYSTEM}" = "cmake" ]; then
    # TL523X proj_lib is built with GCC14.2 (ZSTD LTO), only riscv-none-elf-gcc 14.2 can link it
    if [ -z "${TOOLCHAIN_PATH:-}" ]; then
        if command -v riscv-none-elf-gcc >/dev/null 2>&1; then
            TOOLCHAIN_PATH="$(dirname "$(dirname "$(command -v riscv-none-elf-gcc)")")"
        else
            _tc_bin=$(find "${HOME}/.Telink_Tools" /opt /usr/local -maxdepth 5 -type f -name riscv-none-elf-gcc 2>/dev/null | head -n 1)
            if [ -n "${_tc_bin}" ]; then
                TOOLCHAIN_PATH="$(dirname "$(dirname "${_tc_bin}")")"
            fi
        fi
        export TOOLCHAIN_PATH
    fi
    if [ -z "${TOOLCHAIN_PATH:-}" ]; then
        echo "ERROR: TOOLCHAIN_PATH is not set (riscv-none-elf-gcc 14.2 is required for TL523X)"
        exit 1
    fi
    echo "[INFO] TOOLCHAIN_PATH=${TOOLCHAIN_PATH}"
fi

rm -rf "${WS_NAME}" "${OUT_DIR}"
mkdir -p "${OUT_DIR}"

# Test patches are regenerated against the current source with the default
# 3-line context, so no reduced-context option is needed.
GIT_APPLY_OPTS=""

apply_patch() {
    git -C "${SDK_DIR}" apply ${GIT_APPLY_OPTS} "$1"
}

revert_patch() {
    git -C "${SDK_DIR}" apply ${GIT_APPLY_OPTS} --reverse "$1"
}

# ---------------------------------------------------------------------------
# build one test bin
#   build_one <patch_file> <eclipse_target> <out_subdir> <out_name>
#     patch_file   : test patch to apply
#     eclipse_target: Eclipse build target (e.g. acl_peripheral_demo / acl_connection_demo)
#     out_subdir   : output sub directory (e.g. OTA_test / stability_test / ...)
#     out_name     : output file name (without .bin/.lst suffix)
# ---------------------------------------------------------------------------
build_one() {
    local patch_file="$1"
    local eclipse_target="$2"
    local out_subdir="$3"
    local out_name="$4"

    echo "--------------------------------------------"
    echo "[BUILD] ${out_name}"
    echo "  patch : ${patch_file##*/}"
    echo "  target: ${eclipse_target}"

    # 1. apply patch
    apply_patch "${patch_file}"

    # 2. record build start timestamp, used to locate this build's outputs
    local time_marker
    time_marker="$(date +%s)"

    # 3. build: Eclipse headless build, or CMake for TL523X
    local build_ok=1
    if [ "${BUILD_SYSTEM}" = "cmake" ]; then
        ( cd "${SDK_DIR}" && bash ./run_cmake.sh "${CMAKE_PROJECT_NAME}" "${eclipse_target}" ) || build_ok=0
    else
        # TELINK_IDE_BUILD contains command + args (unquoted to allow word splitting)
        ${TELINK_IDE_BUILD} \
            -data "${SDK_DIR}/${WS_NAME}" \
            -import "${SDK_DIR}/${ECLIPSE_PROJECT_PATH}" \
            -cleanBuild "${ECLIPSE_PROJECT_NAME}/${eclipse_target}" || build_ok=0
    fi
    if [ "${build_ok}" -ne 1 ]; then
        echo "ERROR: build failed target=${eclipse_target}"
        revert_patch "${patch_file}" 2>/dev/null || true
        exit 1
    fi

    # 4. locate build outputs (generated after timestamp, name matches target)
    local src_bin=""
    local src_lst=""
    local f
    if [ "${BUILD_SYSTEM}" = "cmake" ]; then
        src_bin="${BUILD_OUTPUT}/${eclipse_target}.bin"
        src_lst="${BUILD_OUTPUT}/${eclipse_target}.lst"
    else
        for f in $(find "${BUILD_OUTPUT}" -name "${eclipse_target}.bin" -newermt "@${time_marker}" 2>/dev/null); do
            src_bin="${f}"
            break   # cleanBuild only builds one target, take the first one
        done
        for f in $(find "${BUILD_OUTPUT}" -name "${eclipse_target}.lst" -newermt "@${time_marker}" 2>/dev/null); do
            src_lst="${f}"
            break
        done
    fi

    if [ -z "${src_bin}" ] || [ -z "${src_lst}" ]; then
        echo "ERROR: build output not found target=${eclipse_target}"
        echo "  bin: '${src_bin}'"
        echo "  lst: '${src_lst}'"
        revert_patch "${patch_file}" 2>/dev/null || true
        exit 1
    fi

    # 5. rename and copy to output directory
    mkdir -p "${OUT_DIR}/${out_subdir}"
    cp "${src_bin}" "${OUT_DIR}/${out_subdir}/${out_name}.bin"
    cp "${src_lst}" "${OUT_DIR}/${out_subdir}/${out_name}.lst"

    # 6. restore source
    revert_patch "${patch_file}"

    echo "[DONE] ${out_name}"
}

# ---------------------------------------------------------------------------
# build plan
# ---------------------------------------------------------------------------
build_one "${PATCH_DIR}/ota_test/ota_blue.patch"       acl_peripheral_demo OTA_test          "acl_peripheral_demo_blue"
build_one "${PATCH_DIR}/ota_test/ota_green.patch"       acl_peripheral_demo OTA_test          "acl_peripheral_demo_green"
build_one "${PATCH_DIR}/stability_test/c0_p1.patch"    acl_peripheral_demo stability_test    "acl_peripheral_demo_1S"
build_one "${PATCH_DIR}/compatibility_test/c0p1_35ms_0.patch" acl_peripheral_demo compatibility_test "0_periphrdemoOs"
build_one "${PATCH_DIR}/compatibility_test/c0p1_35ms_1.patch" acl_peripheral_demo compatibility_test "1_periphrdemoOs"
build_one "${PATCH_DIR}/current_test/adv1s_nc.patch"   acl_peripheral_demo current_test      "acl_peripheral_demo_1S_adv"
build_one "${PATCH_DIR}/current_test/1S_conn.patch"    acl_peripheral_demo current_test      "acl_peripheral_demo_1S_conn"
build_one "${PATCH_DIR}/basic_test/c0p4_35ms.patch"    acl_peripheral_demo basic_test        "acl_peripheral_demo_c0p4"
build_one "${PATCH_DIR}/basic_test/c4p4_50ms.patch"    acl_connection_demo basic_test        "acl_connection_demo_c4p4_0x121212"

# ---------------------------------------------------------------------------
# pack
# ---------------------------------------------------------------------------
tar -czf "${OUT_FILE}" -C "${SDK_DIR}" test_bin
rm -rf "${WS_NAME}"

echo "============================================"
echo "Output: ${OUT_FILE}"
echo "Contents:"
tar -tzf "${OUT_FILE}"
