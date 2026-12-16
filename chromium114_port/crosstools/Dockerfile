# The Chromium 114 build container: debian:bookworm (arm64) with the packages
# port/build114.sh installs, so that gn, ninja and the Haiku cross compiler all
# run natively on an Apple Silicon host. See BUILDING.md, "The build
# container".
#
# It holds no build state. Everything the scripts hard-code under /build
# (the cross tools, the Chromium tree, out/haiku-x86, the compiler wrappers)
# lives in a named volume mounted there:
#
#   docker build --platform linux/arm64 -t rchromium114-build \
#       chromium114_port/crosstools
#   docker run -d --name rch114 -v haikubuild:/build \
#       -v "$PWD":/work rchromium114-build
#   docker exec rch114 bash /work/chromium114_port/port/build114.sh
#
# A first-time volume is filled by the steps in BUILDING.md: build-x86-only.sh
# and install-sysroot.sh (which install their own packages), the Chromium
# release tarball at /build/chromium114, the port scripts, setup-wrappers.sh
# and gngen.sh.
FROM debian:bookworm

ENV DEBIAN_FRONTEND=noninteractive

# The same list as port/build114.sh (a superset of gngen.sh's and
# build-gn-arm64.sh's): gcc-i686-linux-gnu builds mksnapshot as a 32-bit x86
# process, nodejs/npm run the devtools-frontend steps and fetch an arm64
# esbuild.
RUN apt-get -qq update && \
    apt-get -qq install -y \
        build-essential python3 pkg-config ninja-build libnss3-dev \
        nodejs npm gperf gcc-i686-linux-gnu g++-i686-linux-gnu && \
    rm -rf /var/lib/apt/lists/*

# clang compiles Skia's SkOpts.cpp (port/clang-x86). setup-wrappers.sh installs
# it on demand, so the first recorded container went without it; it is here so
# that a rebuild of SkOpts.o does not depend on that. WITH_CLANG=0 leaves it out.
ARG WITH_CLANG=1
RUN if [ "$WITH_CLANG" = 1 ]; then \
        apt-get -qq update && apt-get -qq install -y clang && \
        rm -rf /var/lib/apt/lists/*; \
    fi

# No PATH or WORKDIR here: the scripts set both themselves.
CMD ["sleep", "infinity"]
