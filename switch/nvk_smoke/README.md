# M0: NVK smoke test

This is the first milestone of the Switch port ([feasibility study](../../docs/SWITCH_HOMEBREW_FEASIBILITY.md)). It checks that the nxvk build of NVK (Mesa's Vulkan driver) runs on a real Switch and supports what ScarletNX's `gles_vk.c` needs.

## Build

The build runs in a docker or podman container based on devkitA64, with the nxvk portlib added.

```bash
switch/build.sh nvk_smoke -j$(nproc)
```

This produces `switch/nvk_smoke/nvk_smoke.nro`.

## Run

1. Copy the `.nro` to `sdmc:/switch/nvk_smoke/nvk_smoke.nro`.
2. **Launch it in title takeover mode**: hold R while starting a game. Applet (album) mode doesn't leave enough memory.
3. Read the result:
   - A **green** background with a rotating triangle means every check passed.
   - A **red** background means at least one check failed.
   - Press + to exit.
4. Collect the log from `sdmc:/switch/nvk_smoke/log.txt`. Running `nxlink -s nvk_smoke.nro` instead also streams it live.

## What it checks

1. **Device report.**
   - The device name, Vulkan version and memory heaps.
   - The features `gles_vk.c` enables, such as dynamicRendering, ETC2/ASTC, wideLines and anisotropy.
   - The extensions ScarletNX uses.
   - Format support for RGBA8, RGB8, ETC2, ASTC, BC7 and the depth formats.
2. **`imageStore` into an rgba8 storage image.** This takes the same path as `gles_rgb.comp`. mesa-switch has reported faults on storage-image writes.
3. **Storage buffer → storage buffer.** This takes the same path as `gles_expand.comp`.
4. **Dynamic rendering into a `VK_NN_vi_surface` swapchain** with FIFO present. The log reports fps.

The log also records pipeline compile times, which give a first estimate of how much shader compilation will stutter.

`source/nvk_compat.c` fills in the POSIX functions the static Mesa build needs but newlib lacks (posix_memalign, sysconf, flock, regex, and others).
