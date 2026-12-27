#!/bin/bash
set -e
mkdir -p /opt/OpenOrbis && cd /opt/OpenOrbis
export DEBIAN_FRONTEND=noninteractive
apt-get -o DPkg::Lock::Timeout=600 update -qq
apt-get -o DPkg::Lock::Timeout=600 install -y -qq curl make clang lld ca-certificates >/dev/null
if [ ! -d /opt/OpenOrbis/PS4Toolchain ]; then
  curl -fL --retry 3 -o tc.tar.gz https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/v0.5.4/toolchain-llvm-18.tar.gz
  ls -la tc.tar.gz
  tar xzf tc.tar.gz
fi
ls /opt/OpenOrbis
echo SETUP_DONE