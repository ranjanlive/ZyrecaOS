param(
    [switch]$Graphical,
    [switch]$Uefi
)

$iso = "/mnt/g/CustomOS-Research/artifacts/x86_64/linux-7.3.7-universal/zyreca-os-7.3.7-x86_64-live.iso"
$kernel = "/mnt/g/CustomOS-Research/artifacts/x86_64/linux-7.3.7-universal/vmlinuz-7.3.7-universal"
$initrd = "/mnt/g/CustomOS-Research/artifacts/x86_64/linux-7.3.7-universal/initramfs-7.3.7-universal.cpio.gz"

if ($Uefi) {
    Write-Host "Booting Linux 7.3.7-universal Hybrid Live ISO in QEMU UEFI (OVMF)..."
    wsl -d Ubuntu-24.04 -- qemu-system-x86_64 -bios /usr/share/ovmf/OVMF.fd -cdrom $iso -m 1024M -smp 4
} elseif ($Graphical) {
    Write-Host "Booting Linux 7.3.7-universal Live ISO in QEMU BIOS (graphical)..."
    wsl -d Ubuntu-24.04 -- qemu-system-x86_64 -cdrom $iso -m 1024M -smp 4
} else {
    Write-Host "Booting Linux 7.3.7-universal in QEMU serial console (run 'osctl status' or 'osctl poweroff')..."
    wsl -d Ubuntu-24.04 -- qemu-system-x86_64 -kernel $kernel -initrd $initrd -m 512M -smp 2 -nographic -no-reboot -append "console=ttyS0 quiet"
}
