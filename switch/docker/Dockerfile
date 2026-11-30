# SPDX-License-Identifier: MIT
# Switch homebrew build environment for Priconne_X86: devkitA64 + libnx + nxvk (NVK) portlib.
FROM docker.io/devkitpro/devkita64:latest

# glslangValidator for the SPIR-V shaders; the Vulkan headers are copied out of /usr/include so the
# cross compiler never sees the host's other headers.
RUN apt-get update \
 && apt-get install -y --no-install-recommends glslang-tools libvulkan-dev xz-utils curl ca-certificates \
        clang lld llvm \
 && mkdir -p /opt/vkheaders \
 && cp -r /usr/include/vulkan /usr/include/vk_video /opt/vkheaders/ \
 && rm -rf /var/lib/apt/lists/*

# nxvk links against zlib and expat
RUN dkp-pacman -Syu --noconfirm --needed switch-zlib switch-libexpat \
 && dkp-pacman -Scc --noconfirm

ARG NXVK_URL=https://github.com/nx-mod/vulkan-nx/releases/download/v26.2.2-nx-mod-v1/nxvk-switch-portlib-26.2.2.tar.xz
ARG NXVK_SHA256=9bbf12732d81891a2f03633b752d8f4f106b268861a8982fef956c1945a8e4e2
RUN curl -fsSL -o /tmp/nxvk.tar.xz "$NXVK_URL" \
 && echo "$NXVK_SHA256  /tmp/nxvk.tar.xz" | sha256sum -c - \
 && tar -C "$DEVKITPRO/portlibs/switch" -xJf /tmp/nxvk.tar.xz \
 && rm /tmp/nxvk.tar.xz

ENV VK_HEADERS=/opt/vkheaders
WORKDIR /src
