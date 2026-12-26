%global srcver %{version}-src

Name:           rcc
Version:        1.2.5
Release:        5%{?dist}
Summary:        Small, fast C23 compiler with its own assembler and linker

# LGPL-2.1-or-later: rcc, lib/libdfp/rcc_dec_rt.c
# MIT: src/bitint_rt.c (from slimcc/chibicc)
# GPL-3.0-or-later WITH GCC-exception-3.1: lib/libdfp (libbid from GCC)
# (Apache-2.0 OR GPL-2.0-or-later) AND Unicode-3.0: src/u8ident-tr39.c,
#   src/unitr39.h (libu8ident, tables from the Unicode Character Database)
License:        LGPL-2.1-or-later AND MIT AND GPL-3.0-or-later WITH GCC-exception-3.1 AND (Apache-2.0 OR GPL-2.0-or-later) AND Unicode-3.0
URL:            https://github.com/rurban/rcc
Source0:        %{url}/releases/download/v%{version}/%{name}-%{srcver}.tar.xz
# upstream 0fe23fb0: use the Mach-O section names for the -S objdump on darwin
Patch0:         rcc-1.2.5-darwin-objdump-sections.patch
# native aarch64: build rcc and run_tests, not the cross rcc-arm64 names
Patch1:         rcc-1.2.5-aarch64-native-names.patch
# test_ir_arith_abi, test_ir_lowering: expect unsigned plain char on aarch64
Patch2:         rcc-1.2.5-unsigned-char-tests.patch
# upstream f47ecd52: the 120s compile timeout of test_long_cond_branch also
# for unit tests (30s were too short on the koji aarch64 builders)
Patch3:         rcc-1.2.5-unit-compile-timeout.patch
# upstream 204247da: _Decimal with integer operands, compound assignment,
# ?:, ++/-- and constant static initializers
Patch4:         rcc-1.2.5-decimal-int-operands.patch
Source1:        %{name}.rpmlintrc

# x86_64 and arm64 code generators only
ExclusiveArch:  x86_64 aarch64

BuildRequires:  gcc
BuildRequires:  make
BuildRequires:  binutils
BuildRequires:  libdwarf-devel
BuildRequires:  perl-podlators
# the -fsanitize tests
BuildRequires:  libubsan
BuildRequires:  libasan

# rcc links with the system crt files, libc and libgcc
Requires:       gcc
Requires:       glibc-devel
Requires:       binutils
# links the _Decimal runtime libdfp.a into programs using _Decimal types
Requires:       %{name}-static%{?_isa} = %{version}-%{release}

Provides:       bundled(libbid)
Provides:       bundled(libu8ident) = 0.7

%description
rcc is a small and fast C compiler for C89 up to C23, with most GNU
extensions, for x86_64 and arm64. It has its own optimizer, assembler,
object writer, DWARF generator and linker, and implements Unicode
identifier security (TR31/TR39 via libu8ident) and _Decimal types.

%package static
Summary:        Decimal floating-point runtime archive for rcc
License:        LGPL-2.1-or-later AND GPL-3.0-or-later WITH GCC-exception-3.1

%description static
libdfp.a, rcc's runtime support archive for the _Decimal32, _Decimal64
and _Decimal128 types (libbid from GCC with rcc's wrappers), like
libgcc.a for gcc. rcc links it into programs which use decimal types.

%prep
%autosetup -p1 -n %{name}-%{srcver}
# use the Fedora build flags, never -march=native
sed -i -e 's/^CFLAGS = -std=c11 -Wall -Wextra -O3 -g -Isrc$/CFLAGS = -std=c11 -Wall -Wextra -Isrc $(RPM_CFLAGS)/' \
       -e '/^CFLAGS += -march=native$/d' Makefile

%global rcc_make \\\
  CC=gcc RPM_CFLAGS="%{build_cflags}" LDFLAGS="%{build_ldflags}" \\\
  VERSION=v%{version} HAVE_LIBDWARF=1 \\\
  PREFIX=%{_prefix} LIBDIR=%{_libdir}/rcc INCDIR=%{_libdir}/rcc/include \\\
  DOCDIR=%{_pkgdocdir}

%build
%make_build %{rcc_make} all rcc-inst rcc_lib-inst.so

%install
%make_install %{rcc_make}
# the embedding library is unversioned (no SONAME), nothing uses it
rm %{buildroot}%{_libdir}/rcc/rcc_lib.so
rm %{buildroot}%{_pkgdocdir}/LICENSE

%check
# the tinycc and c-testsuite submodules are not in the release tarball
./run_tests ./rcc --unit-tests --parallel
./run_tests ./rcc --compliance --parallel
./test/test-link.sh ./rcc
# skips itself on aarch64
./test/test-g3.sh ./rcc

%files
%license LICENSE lib/libdfp/COPYING3 lib/libdfp/COPYING.RUNTIME
%{_pkgdocdir}/
%{_bindir}/rcc
%dir %{_libdir}/rcc
# compiler-private headers, like gcc's and clang's
%{_libdir}/rcc/include/
%{_mandir}/man1/rcc.1*

%files static
%license lib/libdfp/COPYING3 lib/libdfp/COPYING.RUNTIME
%dir %{_libdir}/rcc
%{_libdir}/rcc/libdfp.a

%changelog
* Sat Dec 26 2026 Reini Urban <reini.urban@gmail.com> - 1.2.5-5
- Split libdfp.a into rcc-static (packaging guidelines: static libraries
  in -static)
- Don't ship the unversioned embedding library rcc_lib.so

* Sat Dec 26 2026 Reini Urban <reini.urban@gmail.com> - 1.2.5-4
- Upstream 204247da: fix _Decimal arithmetic and comparisons with integer
  operands, compound assignment, ?:, ++/-- and static initializers
- License: add MIT for src/bitint_rt.c; libu8ident is Apache-2.0 OR
  GPL-2.0-or-later

* Sat Dec 26 2026 Reini Urban <reini.urban@gmail.com> - 1.2.5-3
- Move the compiler-private headers from /usr/include/rcc to
  %%{_libdir}/rcc/include, like gcc and clang
- Provide rcc-static for the libdfp.a runtime archive
- Add an rpmlintrc for the expected compiler findings

* Sat Dec 26 2026 Reini Urban <reini.urban@gmail.com> - 1.2.5-2
- Build and test on aarch64 natively: rcc, not rcc-arm64; unsigned char
  test expectations; upstream f47ecd52 unit test compile timeout

* Sat Dec 26 2026 Reini Urban <reini.urban@gmail.com> - 1.2.5-1
- Initial package
