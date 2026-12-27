#!/bin/bash
set -e
mkdir -p /opt/ssl11 && cd /opt/ssl11
base=http://security.ubuntu.com/ubuntu/pool/main/o/openssl
f=libssl1.1_1.1.1f-1ubuntu2.24_amd64.deb
echo "picked $f"
curl -fsSL -o libssl.deb $base/$f
dpkg -x libssl.deb /opt/ssl11/root
find /opt/ssl11/root -name "libssl.so.1.1" -o -name "libcrypto.so.1.1"