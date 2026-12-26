# GCC and binutils for the C6000 (TI C64x) from Fedora's packages, pinned. Needs no TI tools and no account.
#   docker build -t c6x-gcc com/c64avc/gcc
FROM fedora:43@sha256:f01112b9a1f1d0504ad962d9adfa401425033f8ab067e0a821904ebdde5b8ca5
RUN dnf -q install -y gcc-c6x-linux-gnu-15.2.1-1.fc43 binutils-c6x-linux-gnu-2.45-1.fc43 python3 && dnf -q clean all
# The package's libgcc.a is C674x code, which the DM642 cannot run: the divide helpers are built from GCC's source
# (GPLv3 with the GCC Runtime Library Exception) for the plain C64x instead.
ADD --checksum=sha256:523bcb5094a4e2de6eaf9a0c512467ed681cc8f13e2f5ef33af8ad5870265be3 \
    https://raw.githubusercontent.com/gcc-mirror/gcc/releases/gcc-15.2.0/libgcc/config/c6x/lib1funcs.S \
    /opt/c6x/lib1funcs.S
RUN chmod 644 /opt/c6x/lib1funcs.S
