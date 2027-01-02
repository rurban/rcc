# $NetBSD$

DISTNAME=	rcc-1.2.6-src
PKGNAME=	${DISTNAME:S/-src//}
CATEGORIES=	lang
MASTER_SITES=	${MASTER_SITE_GITHUB:=rurban/}
GITHUB_PROJECT=	rcc
GITHUB_RELEASE=	v${PKGVERSION_NOREV}
EXTRACT_SUFX=	.tar.xz

MAINTAINER=	reini.urban@gmail.com
HOMEPAGE=	https://github.com/rurban/rcc
COMMENT=	Small, fast C23 compiler with its own assembler and linker
LICENSE=	gnu-lgpl-v2.1

# The code generators are for x86-64 and arm64 only.
ONLY_FOR_PLATFORM=	*-*-x86_64 *-*-aarch64

USE_TOOLS+=	gmake perl

MAKE_FLAGS+=	CC=${CC:Q}
MAKE_FLAGS+=	PKGSRC_CFLAGS=${CFLAGS:Q}
MAKE_FLAGS+=	LDFLAGS=${LDFLAGS:Q}
MAKE_FLAGS+=	PREFIX=${PREFIX}
MAKE_FLAGS+=	INCDIR=${PREFIX}/lib/rcc/include
MAKE_FLAGS+=	MANDIR=${PREFIX}/${PKGMANDIR}/man1
MAKE_FLAGS+=	HAVE_LIBDWARF=0
MAKE_FLAGS+=	VERSION=v${PKGVERSION_NOREV}

# The predefined macros and the system include paths of rcc are taken
# from the compiler: not from the wrapper with its hardening flags and
# buildlink directories.
MAKE_FLAGS+=	PROBE_CC=${CCPATH:Q}

# Honor the pkgsrc flags instead of -O3 -g. The Makefile of 1.2.6 has no
# PROBE_CC yet: the last two expressions go with the next release.
SUBST_CLASSES+=		cflags
SUBST_STAGE.cflags=	pre-configure
SUBST_MESSAGE.cflags=	Using the pkgsrc CFLAGS and the unwrapped compiler for probes.
SUBST_FILES.cflags=	Makefile
SUBST_SED.cflags=	-e 's,^CFLAGS = -std=c11 -Wall -Wextra -O3 -g -Isrc$$,CFLAGS = -std=c11 -Wall -Wextra -Isrc $$(PKGSRC_CFLAGS),'
SUBST_SED.cflags+=	-e '/gen-sysinc-paths\.sh/s,"$$(CC)","$$(PROBE_CC)",'
SUBST_SED.cflags+=	-e '/gen-gcc-predefined\.sh/s,"$$(CC)","$$(PROBE_CC)",'

# The tinycc and c-testsuite submodules are not in the release tarball.
# The compliance tests compare with the system compiler. rcc links with
# the compiler driver: the tests need the real one, as the wrapper drops
# their -L directories in /tmp.
TEST_PATH=	${CCPATH:H}:/usr/bin:/bin

do-test:
	cd ${WRKSRC} && ${SETENV} PATH=${TEST_PATH:Q} \
		./run_tests ./rcc --unit-tests --parallel
	cd ${WRKSRC} && ${SETENV} PATH=${TEST_PATH:Q} GCC_FOR_TESTS=${CCPATH:Q} \
		./run_tests ./rcc --compliance --parallel
	cd ${WRKSRC} && ${SETENV} PATH=${TEST_PATH:Q} NO_NETWORK=1 \
		./test/test-link.sh ./rcc

.include "../../mk/bsd.pkg.mk"
