# The Linux build's machine as GitHub's linux.yml has it (Ubuntu 22.04 and its libraries), for tools/local_linux.sh:
# the game built here links against the same libraries the AppImage carries
FROM ubuntu:22.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -q && apt-get install -y -q cmake ninja-build pkg-config gcc g++ libsdl2-dev libgl1-mesa-dev zlib1g-dev \
    libcurl4-openssl-dev libarchive-dev libopusfile-dev libopus-dev libvorbis-dev libogg-dev libmpg123-dev git \
    && rm -rf /var/lib/apt/lists/*
