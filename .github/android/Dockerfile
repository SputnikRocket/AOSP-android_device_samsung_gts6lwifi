# Copyright (C) 2026 The Android Open Source Project
# SPDX-License-Identifier: Apache-2.0
#
# The host that every runner builds on: the few tools and libraries that AOSP
# and Mesa take from the build machine. Its packages come from Ubuntu's archive
# as it was on SNAPSHOT, so the same file always makes the same host. To move
# on, change the date, and the base image's digest with it.
FROM ubuntu:24.04@sha256:541f4bc68ba6724c7bbf055e3f8e9fd1be134f690a5521a22e7904249ed82f09

ARG SNAPSHOT=20261215T000000Z
ENV DEBIAN_FRONTEND=noninteractive LANG=C.UTF-8

# The snapshots are served over HTTPS only, for which the base has no certificates
RUN apt-get update \
	&& apt-get install -y --no-install-recommends ca-certificates \
	&& apt-get update --snapshot "$SNAPSHOT" \
	&& apt-get install -y --no-install-recommends --snapshot "$SNAPSHOT" \
		bc bison build-essential ccache cpio curl file flex fontconfig git \
		glslang-tools gnupg libc6-dev-i386 libgl1-mesa-dev libncurses-dev \
		libx11-dev libxml2-utils lz4 ninja-build openssh-client openssl \
		procps psmisc python3 python3-mako python3-packaging python3-pip \
		python3-yaml rsync unzip x11proto-dev xsltproc xz-utils zip \
		zlib1g-dev zstd \
	&& apt-get clean

# Mesa needs a later one than Ubuntu has
ARG MESON_VERSION=1.13.1
ARG MESON_SHA256=a00d772ab99f1388b360f9641563927261b27856f61d0f34e3efee791967acf7
RUN echo "meson==$MESON_VERSION --hash=sha256:$MESON_SHA256" > /tmp/meson.txt \
	&& pip install --break-system-packages --no-cache-dir --no-deps \
		--only-binary :all: --require-hashes -r /tmp/meson.txt

# repo copies itself from here into each checkout, and wants a branch for that
ARG REPO_VERSION=v2.75
RUN git clone -q --branch "$REPO_VERSION" \
		https://android.googlesource.com/tools/repo /opt/repo \
	&& git -C /opt/repo switch -q -C stable \
	&& ln -s /opt/repo/repo /usr/local/bin/repo \
	&& git config --system user.name build-user \
	&& git config --system user.email build-user@build-host \
	&& git config --system color.ui false \
	&& git config --system --add safe.directory '*'
