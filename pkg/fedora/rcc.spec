%global srcver %{version}-src

Name:           rcc
Version:        1.2.6
Release:        1%{?dist}
Summary:        Small, fast C23 compiler with its own assembler and linker

# LGPL-2.1-or-later: rcc, lib/libdfp/rcc_dec_rt.c
# MIT: src/bitint_rt.c (from slimcc/chibicc)
# GPL-3.0-or-later WITH GCC-exception-3.1: lib/libdfp (libbid from GCC)
# (Apache-2.0 OR GPL-2.0-or-later) AND Unicode-3.0: src/u8ident-tr39.c,
#   src/unitr39.h (libu8ident, tables from the Unicode Character Database)
License:        LGPL-2.1-or-later AND MIT AND GPL-3.0-or-later WITH GCC-exception-3.1 AND (Apache-2.0 OR GPL-2.0-or-later) AND Unicode-3.0
URL:            https://github.com/rurban/rcc
Source0:        %{url}/releases/download/v%{version}/%{name}-%{srcver}.tar.xz
Source1:        %{name}.rpmlintrc

# x86_64 and arm64 code generators only
ExclusiveArch:  x86_64 aarch64

BuildRequires:  gcc
# the krampus plugin
BuildRequires:  gcc-c++
BuildRequires:  make
BuildRequires:  binutils
BuildRequires:  libdwarf-devel
BuildRequires:  perl-podlators
# the -fsanitize tests
BuildRequires:  libubsan
BuildRequires:  libasan
# the --prove tests of the krampus plugin
BuildRequires:  z3

# rcc links with the system crt files, libc and libgcc
Requires:       gcc
Requires:       glibc-devel
Requires:       binutils

# libdfp.a is rcc's own runtime support archive (the _Decimal helpers,
# like tcc's libtcc1.a and gcc's libgcc.a): rcc links it into programs
# using decimal types from its private %%{_libdir}/rcc.
Provides:       %{name}-static = %{version}-%{release}
Provides:       bundled(libbid)
Provides:       bundled(libu8ident) = 0.7

%description
rcc is a small and fast C compiler for C89 up to C23, with most GNU
extensions, for x86_64 and arm64. It has its own optimizer, assembler,
object writer, DWARF generator and linker, and implements Unicode
identifier security (TR31/TR39 via libu8ident) and _Decimal types.

%package -n rcc-lib
Summary:        Library to embed the rcc C compiler
# compiles with rcc's headers and links with gcc
Requires:       %{name}%{?_isa} = %{version}-%{release}

%description -n rcc-lib
rcc_lib.so: compile C files or strings in-process to a shared object
and look up its symbols, like libtcc.

%package -n rcc-lib-devel
Summary:        Development files to embed the rcc C compiler
Requires:       rcc-lib%{?_isa} = %{version}-%{release}
Provides:       rcc-lib-static = %{version}-%{release}

%description -n rcc-lib-devel
rcc_lib.h, and rcc_lib.so and the static rcc_lib.a to link programs
which embed rcc. Static linking also needs libdfp.a from rcc and the
libdwarf libraries.

%package krampus
Summary:        KRAMPUS memory checks for rcc: the --krampus and --prove plugin
# MIT: plugins/krampus/krampus (KRAMPUS)
License:        LGPL-2.1-or-later AND MIT
# rcc loads the plugin, and runs objdump (binutils) for it
Requires:       %{name}%{?_isa} = %{version}-%{release}
# --prove asks z3; the other checks work without it
Recommends:     z3
Provides:       bundled(krampus)

%description krampus
A plugin that rcc loads for --krampus, --prove and -Wkrampus-...: the
checks of KRAMPUS on the source and on the machine code of each file.
It warns of copies without a limit, stack of a computed size, results
of fclose or write that nobody looks at, recursion and more, at the
line of the source. With --prove the z3 solver is asked whether the
stack and the allocations of each function are bounded.

%prep
%autosetup -p1 -n %{name}-%{srcver}
# use the Fedora build flags, never -march=native
sed -i -e 's/^CFLAGS = -std=c11 -Wall -Wextra -O3 -g -Isrc$/CFLAGS = -std=c11 -Wall -Wextra -Isrc $(RPM_CFLAGS)/' \
       -e '/^CFLAGS += -march=native$/d' Makefile

%global rcc_make \\\
  CC=gcc RPM_CFLAGS="%{build_cflags}" LDFLAGS="%{build_ldflags}" \\\
  VERSION=v%{version} HAVE_LIBDWARF=1 \\\
  PREFIX=%{_prefix} LIBDIR=%{_libdir}/rcc INCDIR=%{_libdir}/rcc/include \\\
  DOCDIR=%{_pkgdocdir} \\\
  PLUGIN_CXXFLAGS="-std=c++20 -Isrc %{build_cxxflags}"

%build
%make_build %{rcc_make} all plugins rcc-inst rcc_lib-inst.so rcc_lib-inst.a

%install
%make_install %{rcc_make}
# the embedding library goes to %%{_libdir}, where the dynamic linker
# finds it; executable, for its debuginfo
mv %{buildroot}%{_libdir}/rcc/rcc_lib.so.1 %{buildroot}%{_libdir}/
chmod 0755 %{buildroot}%{_libdir}/rcc_lib.so.1
rm %{buildroot}%{_libdir}/rcc/rcc_lib.so
ln -s rcc_lib.so.1 %{buildroot}%{_libdir}/rcc_lib.so
install -pm 0644 rcc_lib-inst.a %{buildroot}%{_libdir}/rcc_lib.a
install -Dpm 0644 src/rcc_lib.h %{buildroot}%{_includedir}/rcc_lib.h
rm %{buildroot}%{_pkgdocdir}/LICENSE

%check
# the tinycc and c-testsuite submodules are not in the release tarball
./run_tests ./rcc --unit-tests --parallel
./run_tests ./rcc --compliance --parallel
./test/test-link.sh ./rcc
# skips itself on aarch64
./test/test-g3.sh ./rcc
%ifarch x86_64
# the expected lines and proofs are those of the x86_64 code
make %{rcc_make} check-plugins
%endif

%files
%license LICENSE lib/libdfp/COPYING3 lib/libdfp/COPYING.RUNTIME
%{_pkgdocdir}/
%{_bindir}/rcc
%dir %{_libdir}/rcc
# compiler-private headers, like gcc's and clang's
%{_libdir}/rcc/include/
%{_libdir}/rcc/libdfp.a
%{_mandir}/man1/rcc.1*

%files krampus
%license LICENSE plugins/krampus/krampus/LICENSE
%{_libdir}/rcc/rcc_plugin_krampus.so

%files -n rcc-lib
%license LICENSE
%{_libdir}/rcc_lib.so.1

%files -n rcc-lib-devel
%{_includedir}/rcc_lib.h
%{_libdir}/rcc_lib.so
%{_libdir}/rcc_lib.a

%changelog
* Wed Dec 30 2026 Reini Urban <reini.urban@gmail.com> - 1.2.6-1
- Update to 1.2.6, which has all the patches
- New rcc-krampus package: the plugin for --krampus and --prove, with the
  bundled KRAMPUS sources
* Sun Dec 27 2026 Reini Urban <reini.urban@gmail.com> - 1.2.5-6
- Rename the librcc and librcc-devel subpackages to rcc-lib and
  rcc-lib-devel: librcc is a retired, unrelated Fedora package

* Sat Dec 26 2026 Reini Urban <reini.urban@gmail.com> - 1.2.5-5
- Upstream 07130a9c: rcc_lib produced empty shared objects; it is now
  versioned (rcc_lib.so.1), with a static rcc_lib.a
- New librcc (rcc_lib.so.1) and librcc-devel (rcc_lib.h, rcc_lib.so,
  rcc_lib.a) packages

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
