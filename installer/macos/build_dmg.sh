#!/usr/bin/env bash
# ==============================================================================
# KMS macOS Disk Image (.dmg) & App Bundle Builder (Like VS Code for Mac)
# ==============================================================================
set -e

VERSION="1.0.0"
APP_BUNDLE="out/installer/KMS.app"
DMG_NAME="out/installer/KMS-Setup-${VERSION}-macOS.dmg"

echo "Building macOS Application Bundle: ${APP_BUNDLE}..."

rm -rf "${APP_BUNDLE}"
mkdir -p "${APP_BUNDLE}/Contents/MacOS"
mkdir -p "${APP_BUNDLE}/Contents/Resources"
mkdir -p "${APP_BUNDLE}/Contents/SharedSupport/data"

cp out/build/macos-release/apps/kms-server/kms-server "${APP_BUNDLE}/Contents/MacOS/" 2>/dev/null || cp out/build/x64-debug/apps/kms-server/kms-server "${APP_BUNDLE}/Contents/MacOS/"
cp out/build/macos-release/apps/kms-agent/kms-agent "${APP_BUNDLE}/Contents/MacOS/" 2>/dev/null || cp out/build/x64-debug/apps/kms-agent/kms-agent "${APP_BUNDLE}/Contents/MacOS/"
cp out/build/macos-release/apps/kms-tools/kms-certgen "${APP_BUNDLE}/Contents/MacOS/" 2>/dev/null || cp out/build/x64-debug/apps/kms-tools/kms-certgen "${APP_BUNDLE}/Contents/MacOS/"

cp installer/macos/Info.plist "${APP_BUNDLE}/Contents/"
cp data/kms_database.json "${APP_BUNDLE}/Contents/SharedSupport/data/"
cp README.md "${APP_BUNDLE}/Contents/Resources/"

echo "Creating macOS DMG: ${DMG_NAME}..."
hdiutil create -volname "Karunya Monitoring System" -srcfolder "${APP_BUNDLE}" -ov -format UDZO "${DMG_NAME}" 2>/dev/null || tar -czvf "out/installer/KMS-${VERSION}-macOS.tar.gz" -C out/installer "KMS.app"

echo "macOS Packaging Completed: ${DMG_NAME}"
