#!/bin/bash
# run_cmake.sh - configure and build a CMake project of this SDK
# Usage: bash run_cmake.sh <project_name> <target_name|all|clean>

CMAKELISTS_COUNT=$(find . -maxdepth 3 -name "CMakeLists.txt" | wc -l)
if [ "$CMAKELISTS_COUNT" -eq 0 ]; then
    echo "Error: CMakeLists.txt file not found"
    exit 1
elif [ "$CMAKELISTS_COUNT" -gt 1 ]; then
    echo "Error: Multiple CMakeLists.txt files found:"
    find . -maxdepth 2 -name "CMakeLists.txt"
    exit 1
fi

CMAKELISTS_PATH=$(find . -maxdepth 3 -name "CMakeLists.txt")
CMAKELIST_DIR=$(dirname "$CMAKELISTS_PATH")

PROJECT_NAME=$1
TARGET_NAME=$2

if [ -z "$PROJECT_NAME" ]; then
    echo "Usage: $0 [project_name] [target_name]"
    echo "Available projects:"
    ls -1 "${CMAKELIST_DIR}/cmake_configs" | grep -E '^[^_].*_cmake.json$' | sed 's/_cmake.json//'
    exit 1
fi

JSON_FILE="${CMAKELIST_DIR}/cmake_configs/${PROJECT_NAME}_cmake.json"
if [ ! -f "$JSON_FILE" ]; then
    echo "Error: Configuration file $JSON_FILE not found"
    exit 1
fi

if [ -z "$TARGET_NAME" ]; then
    echo "Usage: $0 $PROJECT_NAME [target_name]"
    echo "$PROJECT_NAME Available targets:"
    TARGETS_LIST=$(jq -r --arg project "$PROJECT_NAME" '.targets[].name' "$JSON_FILE" | tr '\n' ' ' | sed 's/ $//')
    echo "$TARGETS_LIST"
    exit 1
fi

TARGET_TOOLCHAIN_VERSION_NAME=$(jq -r --arg target "$TARGET_NAME" '.targets[] | select(.name==$target) | .toolchainVersionName' "$JSON_FILE")
TOOLCHAIN_VERSION_NAMES=$(jq -r '.targets[].toolchainVersionName' "$JSON_FILE" | sort -u)
readarray -t TOOLCHAIN_ARRAY <<<"$TOOLCHAIN_VERSION_NAMES"
if [ -z "$TOOLCHAIN_VERSION_NAMES" ]; then
    echo "Error:TOOLCHAIN_VERSION_NAMES is empty, please check target name"
    exit 1
fi


for TOOLCHAIN_VERSION_NAME in "${TOOLCHAIN_ARRAY[@]}"; do

    if [ "$TARGET_NAME" != "all" ] && [ "$TARGET_NAME" != "clean" ] && [ "$TARGET_TOOLCHAIN_VERSION_NAME" != "$TOOLCHAIN_VERSION_NAME" ]; then
        continue
    fi

    echo "Processing: $TOOLCHAIN_VERSION_NAME"

    TOOLCHAIN_BUILD=$(echo "$TOOLCHAIN_VERSION_NAME" | tr ' .' '_')

    if [ -z "$TOOLCHAIN_PATH" ]; then
        if [ "${TOOLCHAIN_VERSION_NAME}" = "TL32 ELF MCULIB V5F GCC12.2" ]; then
            TOOLCHAIN_PATH=${TL32_ELF_MCULIB_V5F_GCC12_2}
        elif [ "${TOOLCHAIN_VERSION_NAME}" = "TL32 ELF MCULIB V5 GCC12.2" ]; then
            TOOLCHAIN_PATH=${TL32_ELF_MCULIB_V5_GCC12_2}
        elif [ "${TOOLCHAIN_VERSION_NAME}" = "TL32 ELF MCULIB V5F GCC10.3" ]; then
            TOOLCHAIN_PATH=${TL32_ELF_MCULIB_V5F_GCC10_3}
        elif [ "${TOOLCHAIN_VERSION_NAME}" = "TL32 ELF MCULIB V5F GCC7.4" ]; then
            TOOLCHAIN_PATH=${TL32_ELF_MCULIB_V5F_GCC7_4}
        elif [ "${TOOLCHAIN_VERSION_NAME}" = "TC32-GCC Toolchain" ]; then
            TOOLCHAIN_PATH=${TC32_GCC_Toolchain}
        elif [ "${TOOLCHAIN_VERSION_NAME}" = "xPack GNU RISC-V GCC14.2" ]; then
            TOOLCHAIN_PATH=${XPACK_RISCV_NONE_ELF_GCC14_2}
        else
            echo "Error: Unknown toolchain version name: ${TOOLCHAIN_VERSION_NAME}"
            exit 1
        fi
    fi

    BUILD_DIR="${CMAKELIST_DIR}/cmake_builds/${PROJECT_NAME}/${TOOLCHAIN_BUILD}"
    mkdir -p "$BUILD_DIR"

    if [ -z "$TOOLCHAIN_PATH" ]; then
        echo "Error: TOOLCHAIN PATH is empty"
        toolchain_env_name=$(echo "$TOOLCHAIN_VERSION_NAME" | tr ' .' '_')
        echo "e.g. export ${toolchain_env_name}=/path/to/toolchain/nds32le-elf-mculib-v5f"
        echo "Please set the TOOLCHAIN_PATH environment variable and try again."
        exit 1
    fi

    echo "Running cmake configuration..."
    echo "TOOLCHAIN_NAME: ${TOOLCHAIN_VERSION_NAME}"
    echo "TOOLCHAIN_PATH: ${TOOLCHAIN_PATH}"
    echo "CONFIG_JSON_PATH: ${JSON_FILE}"
    echo "BUILD_DIR: ${BUILD_DIR}"

    cmake -S "${CMAKELIST_DIR}" -Wno-dev -DPROJECT_NAME="${PROJECT_NAME}" -DTOOLCHAIN_NAME="${TOOLCHAIN_VERSION_NAME}" -DTOOLCHAIN_PATH="${TOOLCHAIN_PATH}" -B "${BUILD_DIR}" -G "Unix Makefiles" -DCMAKE_C_COMPILER_FORCED:STRING=1

    if [ $? -ne 0 ]; then
        echo "Error: CMake configuration failed"
        exit 1
    fi

    echo "Building target $TARGET_NAME..."
    cmake --build "${BUILD_DIR}" --target "${TARGET_NAME}" -j16

    if [ $? -ne 0 ]; then
        echo "Error: Build failed"
        exit 1
    fi

    echo "Build completed successfully!"
done
