# Project Lazarus build environment: dependencies only.
# The PS3 toolchain itself is NOT baked into this image. It is built by env/build_toolchain.sh into a
# bind-mounted prefix under $LZ_BUILD (see BUILD.md), so Docker storage on / only holds this small image.
FROM debian:13-slim@sha256:8aa5a7bf5a1955bddbe7d74fcdd0b91ab30e74362a8b73af672b0481b35b44a0

ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8

RUN apt-get update \
 && apt-get install -y --no-install-recommends \
      autoconf automake bison build-essential bzip2 ca-certificates curl file flex git \
      libelf-dev libgmp-dev libncurses-dev libssl-dev libtool libtool-bin make patch pkg-config \
      python-is-python3 python3 python3-dev python3-setuptools texinfo wget xz-utils zlib1g-dev \
 && apt-get clean \
 && rm -rf /var/lib/apt/lists/* /var/cache/apt/*

ENV PS3DEV=/opt/ps3dev PSL1GHT=/opt/ps3dev
ENV PATH=/opt/ps3dev/bin:/opt/ps3dev/ppu/bin:/opt/ps3dev/spu/bin:/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin
WORKDIR /work
