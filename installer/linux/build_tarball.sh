#!/usr/bin/env bash
# ==============================================================================
# KMS Linux Tarball (.tar.gz) & Portable Package Builder
# ==============================================================================
set -e

VERSION="1.0.0"
TARGET_DIR="out/installer/kms-portable-v${VERSION}-linux-x64"

echo "Packaging KMS Linux Portable Release v${VERSION}..."

mkdir -p "${TARGET_DIR}/bin"
mkdir -p "${TARGET_DIR}/data"
mkdir -p "${TARGET_DIR}/config"

cp out/build/linux-release/apps/kms-server/kms-server "${TARGET_DIR}/bin/" 2>/dev/null || cp out/build/x64-debug/apps/kms-server/kms-server "${TARGET_DIR}/bin/"
cp out/build/linux-release/apps/kms-agent/kms-agent "${TARGET_DIR}/bin/" 2>/dev/null || cp out/build/x64-debug/apps/kms-agent/kms-agent "${TARGET_DIR}/bin/"
cp out/build/linux-release/apps/kms-tools/kms-certgen "${TARGET_DIR}/bin/" 2>/dev/null || cp out/build/x64-debug/apps/kms-tools/kms-certgen "${TARGET_DIR}/bin/"
cp data/kms_database.json "${TARGET_DIR}/data/"
cp README.md "${TARGET_DIR}/"

tar -czvf "out/installer/KMS-${VERSION}-linux-x64.tar.gz" -C out/installer "kms-portable-v${VERSION}-linux-x64"
echo "Generated Linux Archive: out/installer/KMS-${VERSION}-linux-x64.tar.gz"
