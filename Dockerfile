FROM debian:trixie-slim
ARG HTTP_PROXY=http://192.168.14.242:7897
ARG HTTPS_PROXY=http://192.168.14.242:7897
ENV http_proxy=$HTTP_PROXY https_proxy=$HTTPS_PROXY
RUN sed -i 's@http://deb.debian.org/debian-security@http://mirrors.ustc.edu.cn/debian-security@g; s@http://deb.debian.org/debian@http://mirrors.ustc.edu.cn/debian@g' /etc/apt/sources.list.d/debian.sources \
 && apt-get -o Acquire::http::Proxy=DIRECT update \
 && DEBIAN_FRONTEND=noninteractive apt-get -o Acquire::http::Proxy=DIRECT install -y --no-install-recommends \
 ca-certificates curl git xz-utils zstd make gcc gcc-aarch64-linux-gnu libc6-dev-arm64-cross \
 binutils-aarch64-linux-gnu clang-18 llvm-18 lld-18 dwarves bc bison flex libssl-dev libelf-dev \
 python3 python3-pyelftools python3-capstone python3-unicorn cpio rsync file kmod \
 device-tree-compiler patch pkg-config qemu-user strace erofs-utils
WORKDIR /work
CMD ["sleep", "infinity"]
