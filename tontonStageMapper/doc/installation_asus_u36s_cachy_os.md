# NVIDIA GPU Setup on ASUS U36SG with CachyOS

**Last Updated**: 2026-03-16  
**System**: ASUS U36SG Laptop, CachyOS Linux  
**GPU**: NVIDIA GeForce 610M (GF119M)  
**Status**: ✓ Working with nvidia-390xx driver on kernel 6.18 LTS

---

## Overview

The **GeForce 610M** is a 2012 Kepler-era GPU that presents unique challenges on modern Linux:

- ❌ **Not supported** by nvidia-470xx, 535xx, 550xx, 580xx, 590+ drivers (Kepler end-of-life)
- ✓ **Only supported** by nvidia-390xx legacy driver branch
- ⚠️ **Compilation issue**: nvidia-390xx (2019) has kernel API incompatibilities with 6.19+ kernels (2024+)
- ✓ **Solution**: Use CachyOS LTS kernel (6.18) where nvidia-390.157 is pre-compiled

This guide walks through the complete setup for a working GPU that will persist across reboots.

---

## Prerequisites

You must be starting from a clean CachyOS installation. Verify your system before proceeding:

```bash
# Check GPU is present
lspci | grep -i nvidia
# Expected output: 01:00.0 VGA compatible controller: NVIDIA Corporation GF119M [GeForce 610M]

# Check kernel version (you may have both standard and LTS)
uname -r
# If you're on 6.19+, you'll need to boot into LTS kernel first

# Check for conflicting drivers
lsmod | grep nouveau
# (Should be empty - we'll blacklist if needed)
```

---

## Step 1: Install NVIDIA 390xx Driver Packages

These packages provide the utilities and kernel module sources. Installation is fast (no compilation yet).

```bash
# Uninstall any conflicting drivers (if present from previous attempts)
sudo pacman -R nvidia-open-dkms nvidia-utils lib32-nvidia-utils \
                nvidia-470xx-dkms nvidia-470xx-utils lib32-nvidia-470xx-utils \
                2>/dev/null || true

# Install nvidia-390xx packages
sudo pacman -S nvidia-390xx-dkms nvidia-390xx-utils lib32-nvidia-390xx-utils
```

**What this does:**
- `nvidia-390xx-dkms`: NVIDIA kernel module source code + DKMS build system
- `nvidia-390xx-utils`: OpenGL libraries, nvidia-smi utility, X server driver
- `lib32-nvidia-390xx-utils`: 32-bit OpenGL support for legacy applications

---

## Step 2: Blacklist Nouveau (Open-Source NVIDIA Driver)

The nouveau driver conflicts with proprietary NVIDIA - it must be disabled.

```bash
# Add blacklist entry
echo "blacklist nouveau" | sudo tee -a /etc/modprobe.d/blacklist.conf

# Rebuild initramfs to apply blacklist at boot
sudo mkinitcpio -P
```

**What this does:**
- Prevents nouveau from loading at boot
- Allows NVIDIA driver to claim the GPU
- Takes effect on next reboot

---

## Step 3: Select CachyOS LTS Kernel (6.18)

The LTS kernel is where nvidia-390.157 is pre-compiled and ready to use. Modern kernels (6.19+) require recompiling which fails due to kernel API changes.

```bash
# Install LTS kernel (if not already installed)
sudo pacman -S linux-cachyos-lts linux-cachyos-lts-headers

# Reboot and select LTS kernel from GRUB menu
sudo reboot
```

**At the GRUB boot menu:**
- Look for an entry like "CachyOS Linux LTS" or similar
- Select it to boot kernel 6.18.16-1-cachyos-lts
- (Hit 'e' to edit GRUB menu if needed, or use arrow keys to select)

**After reboot, verify**:
```bash
uname -r
# Expected output: 6.18.16-1-cachyos-lts (or similar 6.18.x version)
```

---

## Step 4: Enable GPU Hardware in ACPI/PCI

**Critical step**: The GPU may be disabled at the PCI level by BIOS/firmware. You must enable it.

```bash
# Check GPU enable status
cat /sys/bus/pci/devices/0000:01:00.0/enable
# Output: 0 or 1 (0 = disabled, 1 = enabled)

# If output was 0, enable it:
echo 1 | sudo tee /sys/bus/pci/devices/0000:01:00.0/enable

# Verify it's enabled
cat /sys/bus/pci/devices/0000:01:00.0/enable
# Expected output: 1
```

**What this does:**
- Tells the kernel to activate the GPU device on the PCI bus
- This is transient (lost on reboot) - we'll make it permanent in Step 6

**If this shows an error:**
- The PCI device path might differ on your system (not 0000:01:00.0)
- Run `lspci` to find your GPU and note the Bus ID (e.g., "01:00.0")
- Adjust the path: `/sys/bus/pci/devices/0000:[BUS]:[SLOT].[FUNC]/enable`

---

## Step 5: Load NVIDIA Driver and Verify

```bash
# Load the nvidia kernel module
sudo modprobe nvidia

# Check if it loaded successfully
lsmod | grep nvidia
# Expected output: Shows nvidia, nvidia_modeset, etc.

# Verify GPU is detected and working
nvidia-smi
# Expected output:
# +-------------+
# | NVIDIA-SMI  |
# +-------------+
# GPU  Name           Temp  Power  Usage |
# 0    GeForce 610M   ...
```

**If nvidia-smi shows your GPU**: ✓ Success! Go to Step 6 to make it permanent.

**If you get errors:**
- Check kernel logs: `sudo dmesg | grep -i nvidia | tail -20`
- Common errors and solutions:
  - "No NVIDIA GPU found": Likely GPU not enabled in Step 4
  - "Module not found": Check uname returns 6.18 (not 6.19+)
  - "Probe failed with error": GPU may need BIOS settings

---

## Step 6: Make GPU Enable Permanent with Udev Rule

Currently the GPU enable in Step 4 is temporary. Create a udev rule to auto-enable it at every boot.

```bash
# Create udev rule file
sudo tee /etc/udev/rules.d/99-nvidia-enable.rules > /dev/null << 'EOF'
ACTION=="add", SUBSYSTEM=="pci", ATTR{vendor}=="0x10de", ATTR{enable}=="0", ATTR{enable}="1"
EOF

# Reload udev rules (or they take effect on next boot)
sudo udevadm control --reload
sudo udevadm trigger
```

**What this does:**
- When PCI devices are enumerated, if an NVIDIA GPU (vendor 0x10de) is found and disabled, udev enables it
- Applies automatically at every boot
- Ensures GPU is ready before NVIDIA driver probes

**Verify it works:**
```bash
sudo reboot
# After reboot:
cat /sys/bus/pci/devices/0000:01:00.0/enable  # Should show: 1
lsmod | grep nvidia                             # Should show nvidia driver loaded
nvidia-smi                                      # Should show GPU info
```

---

## Step 7: Verify OpenGL is Using NVIDIA

Your application will only use GPU acceleration if OpenGL is routed to NVIDIA drivers.

```bash
# Install glxinfo if needed
sudo pacman -S mesa-utils

# Check OpenGL renderer and version
glxinfo | grep "OpenGL version"
glxinfo | grep "OpenGL renderer"

# Expected output (should mention NVIDIA, not Mesa):
# OpenGL version string: 3.1 NVIDIA 390.157
# OpenGL renderer string: GeForce 610M/PCIe/SSE2
```

**If glxinfo shows "Mesa" or no NVIDIA mention:**
- NVIDIA GLX driver not activated
- Check: `ls /usr/lib/libGL.so*` - should link to NVIDIA libGL, not Mesa
- Try: `sudo update-alternatives --config libGL.so.1` (if available) or manually symlink
- May require X11 configuration (see Troubleshooting section)

---

## Step 8: Test with Your Application

```bash
cd ~/openFrameworks/apps/myApps/tontonStageMapper

# Rebuild your app to ensure it uses new drivers
make clean
make

# Run and monitor GPU usage
./bin/tontonStageMapper &

# In another terminal, watch GPU:
watch -n 1 nvidia-smi
# Should show GPU memory and compute usage increasing
```

**Expected behavior:**
- GPU usage > 0% when shaders are rendering
- CPU usage drops compared to software rendering
- Smooth playback without stuttering

**If CPU is still high:**
- Shaders may have inefficiencies (see below)
- GPU 610M is weak and may struggle with complex effects
- Apply shader optimizations from GPU_SETUP_AND_OPTIMIZATION.md

---

## Troubleshooting

### Problem: "No such device" error when running modprobe nvidia

**Causes and solutions:**
1. **GPU not enabled in PCI**: Run Step 4 again
2. **Wrong kernel version**: Check `uname -r` returns 6.18.x, not 6.19+
3. **Nouveau still loaded**: Check `lsmod | grep nouveau` - if present, reboot after blacklist
4. **BIOS ACPI disabled GPU**: Some ASUS BIOS versions disable discrete GPU by default
   - Reboot into BIOS (usually F2 or DEL key at POST)
   - Locate GPU/Discrete Graphics setting
   - Ensure it's set to "Auto" or "On" (not "Disabled")

### Problem: glxinfo shows Mesa, not NVIDIA

**Causes:**
- NVIDIA libGL not linked
- X server not using NVIDIA DDX driver

**Solutions:**
```bash
# Check what libGL is linked to
ls -la /usr/lib/libGL.so*
# Should point to libGL.so.1 -> libGL.so.1.2 -> /usr/lib/*/libGL.so.1.2

# Force NVIDIA libGL:
sudo rm /usr/lib/libGL.so.1
sudo ln -s /usr/lib/nvidia/libGL.so.1 /usr/lib/libGL.so.1

# Verify X server using NVIDIA driver (if using X11):
grep -i "driver.*nvidia" /var/log/Xorg.0.log
```

### Problem: nvidia-smi works but app doesn't use GPU

**Likely causes:**
1. App still loading old Mesa libGL - restart terminal/session
2. Shaders have compilation errors - check app stderr:
   ```bash
   ./bin/tontonStageMapper 2>&1 | grep -i "shader\|glsl\|error"
   ```
3. GPU 610M too weak for current shaders - simplify effects

**Test GPU directly:**
```bash
# Installation test app (if available)
glxgears
# Should run smoothly with GPU
```

### Problem: GPU enable didn't persist after reboot

**Check udev rule:**
```bash
cat /etc/udev/rules.d/99-nvidia-enable.rules
# Should contain the ACTION=="add" line from Step 6

# Check if it ran:
sudo udevadm test /sys/bus/pci/devices/0000:01:00.0 2>&1 | grep NVIDIA
```

**Alternative (if udev not working):**
Add to `/etc/rc.local` (create if doesn't exist):
```bash
#!/bin/bash
echo 1 > /sys/bus/pci/devices/0000:01:00.0/enable
exit 0
```

Then make executable: `sudo chmod +x /etc/rc.local`

---

## Complete Fresh Installation Script

If you need to reinstall from scratch, run this consolidated script:

```bash
#!/bin/bash
set -e  # Exit on error

echo "=== NVIDIA 610M Setup for CachyOS LTS (6.18) ==="

# Step 1: Install packages
echo "Installing nvidia-390xx packages..."
sudo pacman -S --noconfirm nvidia-390xx-dkms nvidia-390xx-utils lib32-nvidia-390xx-utils

# Step 2: Blacklist nouveau
echo "Blacklisting nouveau driver..."
echo "blacklist nouveau" | sudo tee -a /etc/modprobe.d/blacklist.conf
sudo mkinitcpio -P

# Step 3: Install LTS kernel (if not present)
echo "Ensuring LTS kernel is installed..."
sudo pacman -S --noconfirm linux-cachyos-lts linux-cachyos-lts-headers

# Step 4: Create udev rule for GPU enable
echo "Creating udev rule for GPU auto-enable..."
sudo tee /etc/udev/rules.d/99-nvidia-enable.rules > /dev/null << 'EOF'
ACTION=="add", SUBSYSTEM=="pci", ATTR{vendor}=="0x10de", ATTR{enable}=="0", ATTR{enable}="1"
EOF
sudo udevadm control --reload
sudo udevadm trigger

echo ""
echo "=== Installation Complete ==="
echo ""
echo "Next steps:"
echo "1. REBOOT into CachyOS Linux LTS kernel (select from GRUB menu)"
echo "2. After reboot, run: nvidia-smi"
echo "3. If GPU appears: ✓ Success!"
echo "4. Run your OpenFrameworks app"
```

Save as `setup_nvidia_610m.sh`, make executable: `chmod +x setup_nvidia_610m.sh`, then run: `./setup_nvidia_610m.sh`

---

## Summary Checklist

For any reinstall, this checklist ensures nothing is missed:

- [ ] NVIDIA 390xx packages installed (`pacman -S nvidia-390xx-dkms...`)
- [ ] Nouveau blacklisted (`/etc/modprobe.d/blacklist.conf`)
- [ ] Initramfs rebuilt (`sudo mkinitcpio -P`)
- [ ] LTS kernel (6.18) installed and booted into
- [ ] Udev rule created (`/etc/udev/rules.d/99-nvidia-enable.rules`)
- [ ] GPU enable checked: `cat /sys/bus/pci/devices/0000:01:00.0/enable` = 1
- [ ] nvidia-smi returns GPU info
- [ ] glxinfo shows NVIDIA OpenGL, not Mesa
- [ ] Application uses GPU (monitor with `watch nvidia-smi`)

---

## References & Additional Resources

- NVIDIA Legacy Drivers: https://www.nvidia.com/object/unix.html
- CachyOS Wiki: https://wiki.cachyos.org/
- Kepler Architecture docs: https://en.wikipedia.org/wiki/GeForce_600_series#Kepler
- OpenFrameworks GPU optimizations: See `GPU_SETUP_AND_OPTIMIZATION.md` in this project

---

## Notes

**Why 6.18 LTS instead of 6.19+?**
- nvidia-390.157 was released in 2019, codebase targets older kernel APIs
- Kernel 6.19+ (2024) changed struct dma_map_ops and other core interfaces
- Compilation fails with "no member named 'map_resource'" in nv-dma.o
- LTS kernel (6.18) maintains stable APIs - no recompilation needed

**GPU still underperforming?**
- 610M from 2012 with 1GB VRAM is a weak mobile GPU
- Even with driver, complex shaders may be slow
- Refer to `GPU_SETUP_AND_OPTIMIZATION.md` for shader caching and optimization strategies
- Consider reducing resolution or shader complexity for smooth playback

**Can't boot into LTS kernel?**
- Check if it's installed: `pacman -Q linux-cachyos-lts`
- Install if needed: `sudo pacman -S linux-cachyos-lts linux-cachyos-lts-headers`
- Reboot and wait for GRUB menu, look for "LTS" option

