FROM ubuntu:20.04

RUN apt-get -qq update && \
    DEBIAN_FRONTEND="noninteractive" apt-get -qq install -y wget unzip build-essential cmake ninja-build git python3 python3-pip unzip xxd libarchive-zip-perl

RUN mkdir tools

# Install gcc_arm_none_eabi_10_2020_q4_major
RUN wget -q https://armkeil.blob.core.windows.net/developer/Files/downloads/gnu-rm/10-2020q4/gcc-arm-none-eabi-10-2020-q4-major-x86_64-linux.tar.bz2 && \
    tar -xjf gcc-arm-none-eabi-10-2020-q4-major-x86_64-linux.tar.bz2 -C /tools && \
    rm gcc-arm-none-eabi-10-2020-q4-major-x86_64-linux.tar.bz2
ENV PATH="/tools/gcc-arm-none-eabi-10-2020-q4-major/bin:$PATH"
ENV GNU_INSTALL_ROOT="/tools/gcc-arm-none-eabi-10-2020-q4-major/bin/"

# Install nRF Command Line Tools (for mergehex). Nordic relocated the legacy
# 10.13.0 archive; the 10.24.2 .deb is the current officially distributed file
# and installs mergehex into /usr/bin which is already on PATH.
RUN wget -q https://nsscprodmedia.blob.core.windows.net/prod/software-and-other-downloads/desktop-software/nrf-command-line-tools/sw/versions-10-x-x/10-24-2/nrf-command-line-tools_10.24.2_amd64.deb && \
    DEBIAN_FRONTEND="noninteractive" apt-get -qq update && \
    DEBIAN_FRONTEND="noninteractive" apt-get -qq install -y ./nrf-command-line-tools_10.24.2_amd64.deb && \
    rm nrf-command-line-tools_10.24.2_amd64.deb

# Install nrfutil (legacy Python CLI; nrfutil 7+ has a different command set
# that is incompatible with the build scripts used in the Jenkinsfile)
RUN pip3 install 'nrfutil==6.1.7'
