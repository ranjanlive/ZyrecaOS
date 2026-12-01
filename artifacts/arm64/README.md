# ARM64 (`aarch64`) Kernel Artifacts (Planned)

Future universal **ARM64** builds (for Raspberry Pi, ARM servers, QEMU `virt` / Snapdragon ARM targets) will be stored here using the same `source\linux-7.3.7\linux-7.3.7.tar.xz` source tree.

Quick reference cross-compile command in WSL2 (`Ubuntu-24.04`):

```bash
sudo apt-get install -y gcc-aarch64-linux-gnu
make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- O=~/linux-os/build-arm64 defconfig
make -j$(nproc) ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- O=~/linux-os/build-arm64 Image modules dtbs
```
