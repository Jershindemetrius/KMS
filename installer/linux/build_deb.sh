#!/usr/bin/env bash
# ==============================================================================
# KMS Linux Debian/Ubuntu (.deb) Package Builder
# ==============================================================================
set -e

VERSION="1.0.0"
ARCH="amd64"
PKG_DIR="out/installer/deb/kms_${VERSION}_${ARCH}"

echo "Building KMS Debian package v${VERSION} (${ARCH})..."

mkdir -p "${PKG_DIR}/DEBIAN"
mkdir -p "${PKG_DIR}/opt/kms/bin"
# Server data dir is created empty (Phase 2, KMS-D-013): data/kms_database.json
# is not checked in and must never be baked into packages. The server
# initializes its database on first start (admin via setup-admin API).
mkdir -p "${PKG_DIR}/opt/kms/data"
# (no seed database copied by design)
mkdir -p "${PKG_DIR}/opt/kms/share/kms"
mkdir -p "${PKG_DIR}/usr/share/applications"
mkdir -p "${PKG_DIR}/etc/systemd/system"

# Copy binaries
cp out/build/linux-release/apps/kms-server/kms-server "${PKG_DIR}/opt/kms/bin/" 2>/dev/null || cp out/build/x64-debug/apps/kms-server/kms-server "${PKG_DIR}/opt/kms/bin/"
cp out/build/linux-release/apps/kms-agent/kms-agent "${PKG_DIR}/opt/kms/bin/" 2>/dev/null || cp out/build/x64-debug/apps/kms-agent/kms-agent "${PKG_DIR}/opt/kms/bin/"
cp out/build/linux-release/apps/kms-tools/kms-certgen "${PKG_DIR}/opt/kms/bin/" 2>/dev/null || cp out/build/x64-debug/apps/kms-tools/kms-certgen "${PKG_DIR}/opt/kms/bin/"

# Copy system files & shortcuts
cp installer/linux/kms.desktop "${PKG_DIR}/usr/share/applications/"
cp installer/linux/kms-agent.service "${PKG_DIR}/etc/systemd/system/"
README.md "${PKG_DIR}/opt/kms/share/kms/"

# Control metadata
cat <<EOF > "${PKG_DIR}/DEBIAN/control"
Package: kms
Version: ${VERSION}
Section: utils
Priority: optional
Architecture: ${ARCH}
Maintainer: Karunya IT Services <support@karunya.edu>
Description: Karunya Monitoring System (KMS)
 Enterprise University Laboratory Management & Academic Session Coordinator Platform.
EOF

# Post-installation script
cat <<EOF > "${PKG_DIR}/DEBIAN/postinst"
#!/bin/sh
set -e
systemctl daemon-reload
echo "KMS installed successfully in /opt/kms"
EOF
chmod 755 "${PKG_DIR}/DEBIAN/postinst"

dpkg-deb --build "${PKG_DIR}" "out/installer/KMS_${VERSION}_${ARCH}.deb"
echo "Generated Debian package: out/installer/KMS_${VERSION}_${ARCH}.deb"
