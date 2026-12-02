param(
    [switch]$Graphical,
    [switch]$Uefi,
    [switch]$Desktop
)

$iso = "/mnt/g/CustomOS-Research/artifacts/x86_64/linux-7.3.7-universal/zyreca-os-7.3.7-x86_64-live.iso"
if ($Desktop) {
    $iso = "/mnt/g/CustomOS-Research/artifacts/x86_64/linux-7.3.7-universal/zyreca-os-7.3.7-x86_64-desktop.iso"
} elseif (Test-Path "G:\CustomOS-Research\artifacts\x86_64\linux-7.3.7-universal\zyreca-os-7.3.7-x86_64-cli.iso") {
    $iso = "/mnt/g/CustomOS-Research/artifacts/x86_64/linux-7.3.7-universal/zyreca-os-7.3.7-x86_64-cli.iso"
}
$kernel = "/mnt/g/CustomOS-Research/artifacts/x86_64/linux-7.3.7-universal/vmlinuz-7.3.7-universal"
$initrd = "/mnt/g/CustomOS-Research/artifacts/x86_64/linux-7.3.7-universal/initramfs-7.3.7-universal.cpio.gz"

if ($Desktop) {
    Write-Host "Booting ZyrecaOS 0.5 Desktop GUI ISO in QEMU UEFI (OVMF + VirtIO GPU + Intel HDA)..."
    wsl -d Ubuntu-24.04 -- test -S /mnt/wslg/PulseServer
    if ($LASTEXITCODE -eq 0) {
        $audiodev = "pa,id=snd0"
    } else {
        $audiodev = "none,id=snd0"
    }
    $env:GDK_BACKEND = "x11"
    if ($env:WSLENV -notmatch "GDK_BACKEND") {
        $env:WSLENV = if ($env:WSLENV) { "$($env:WSLENV):GDK_BACKEND" } else { "GDK_BACKEND" }
    }
    wsl -d Ubuntu-24.04 -- qemu-system-x86_64 -bios /usr/share/ovmf/OVMF.fd -cdrom $iso -vga virtio -audiodev $audiodev -device intel-hda -device hda-duplex,audiodev=snd0 -usb -device usb-tablet -m 2048M -smp 4
} elseif ($Uefi) {
    Write-Host "Booting Linux 7.3.7-universal Hybrid Live ISO in QEMU UEFI (OVMF)..."
    wsl -d Ubuntu-24.04 -- qemu-system-x86_64 -bios /usr/share/ovmf/OVMF.fd -cdrom $iso -m 1024M -smp 4
} elseif ($Graphical) {
    Write-Host "Booting Linux 7.3.7-universal Live ISO in QEMU BIOS (graphical)..."
    wsl -d Ubuntu-24.04 -- qemu-system-x86_64 -cdrom $iso -m 1024M -smp 4
} else {
    Write-Host "Booting Linux 7.3.7-universal in QEMU serial console (run 'osctl status' or 'osctl poweroff')..."
    wsl -d Ubuntu-24.04 -- qemu-system-x86_64 -kernel $kernel -initrd $initrd -m 512M -smp 2 -nographic -no-reboot -append "console=ttyS0 quiet"
}
